// video_yuv_v2.slang - GPU planar YUV (NV12 / NV21 / I420) & packed video shader for Dong v2.
//
// Design invariants:
//   - Instanced triangle strip: SV_VertexID 0..3, zero index/vertex buffer.
//   - Output: premultiplied RGBA (target blend state: One, InvSrcAlpha, Add).
//   - Independent 4-corner rounded SDF mask + 4-corner anti-aliased rounded clipping.
//   - All fwidth() calls execute in uniform control flow (WGSL-compliant).

static const uint FMT_RGBA8  = 1u;
static const uint FMT_BGRA8  = 2u;
static const uint FMT_NV12   = 3u;
static const uint FMT_NV21   = 4u;
static const uint FMT_I420   = 5u;

static const uint CS_BT601   = 1u;
static const uint CS_BT709   = 2u;
static const uint CS_BT2020  = 3u;

static const uint RANGE_FULL = 2u;

static const uint VFLAG_FLIP_Y           = 1u << 0;
static const uint VFLAG_ELLIPTICAL_RADII = 1u << 1;
static const uint VFLAG_PREMULTIPLIED    = 1u << 2;
static const uint VFLAG_ELLIPTICAL_CLIP  = 1u << 3;

struct VideoYuvInstanceV2 {
    float4 rect;
    float4 uv_rect;
    float4 radii;
    float4 clip_rect;
    float4 clip_radii;
    float4 tint;
    uint   format;
    uint   color_space;
    uint   color_range;
    uint   flags;
    uint4  pad;
};

cbuffer VideoYuvUniforms {
    float4 uViewport;
    column_major float4x4 uTransform;
};

StructuredBuffer<VideoYuvInstanceV2> uInstances;
Texture2D<float4>                    uTexY;
Texture2D<float4>                    uTexU;
Texture2D<float4>                    uTexV;
SamplerState                         uVideoSampler;

struct VSOutput {
    float4 position    : SV_Position;
    float2 pos_in_rect : TEXCOORD0;
    float2 pixel       : TEXCOORD1;
    nointerpolation uint instance_id : TEXCOORD2;
};

float sdRoundedBox4(float2 p, float2 halfSize, float4 radii) {
    float2 rLR = (p.x < 0.0) ? float2(radii.x, radii.w) : float2(radii.y, radii.z);
    float r = (p.y < 0.0) ? rLR.x : rLR.y;
    r = clamp(r, 0.0, max(min(halfSize.x, halfSize.y), 0.0));
    float2 q = abs(p) - (halfSize - r);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float clipCoverage4(float2 px, float4 clipRect, float4 clipRadii, bool isEllipClip) {
    bool hasClip = (clipRect.z > clipRect.x) && (clipRect.w > clipRect.y);
    float2 clipSize = max(clipRect.zw - clipRect.xy, float2(1e-5, 1e-5));
    float2 halfSize = clipSize * 0.5;
    float2 center = clipRect.xy + halfSize;
    float minDim = min(clipSize.x, clipSize.y);
    float2 eScale = isEllipClip ? float2(minDim / clipSize.x, minDim / clipSize.y) : float2(1.0, 1.0);
    float d = hasClip ? sdRoundedBox4((px - center) * eScale, halfSize * eScale, clipRadii) : -1.0;
    float clipAA = max(fwidth(d), 1e-4);
    return hasClip ? clamp(0.5 - d / clipAA, 0.0, 1.0) : 1.0;
}

float3 yuvToRgb(float y, float u, float v, uint colorSpace, uint colorRange) {
    float yy = (colorRange == RANGE_FULL) ? y : (1.16438356 * (y - 0.06274510));
    float cb = (colorRange == RANGE_FULL) ? (u - 0.5) : (1.13839286 * (u - 0.50196078));
    float cr = (colorRange == RANGE_FULL) ? (v - 0.5) : (1.13839286 * (v - 0.50196078));

    float3 rgb;
    if (colorSpace == CS_BT601) {
        rgb.r = yy + 1.40200 * cr;
        rgb.g = yy - 0.34414 * cb - 0.71414 * cr;
        rgb.b = yy + 1.77200 * cb;
    } else if (colorSpace == CS_BT2020) {
        rgb.r = yy + 1.47460 * cr;
        rgb.g = yy - 0.16455 * cb - 0.57135 * cr;
        rgb.b = yy + 1.88140 * cb;
    } else {
        // Default BT.709
        rgb.r = yy + 1.57480 * cr;
        rgb.g = yy - 0.18732 * cb - 0.46812 * cr;
        rgb.b = yy + 1.85560 * cb;
    }
    return saturate(rgb);
}

[shader("vertex")]
VSOutput vsMain(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID) {
    VideoYuvInstanceV2 inst = uInstances[instanceID];

    float2 local = float2((vertexID & 1u) != 0u ? 1.0 : 0.0,
                          (vertexID & 2u) != 0u ? 1.0 : 0.0);
    float2 pos = inst.rect.xy + local * inst.rect.zw;
    float4 worldPos = mul(uTransform, float4(pos, 0.0, 1.0));
    float2 px = worldPos.xy / max(worldPos.w, 1e-6);

    float2 ndc;
    ndc.x = (px.x / max(uViewport.x, 1e-6)) * 2.0 - 1.0;
    ndc.y = 1.0 - (px.y / max(uViewport.y, 1e-6)) * 2.0;

    VSOutput o;
    o.position = float4(ndc, 0.0, 1.0);
    o.pos_in_rect = pos - inst.rect.xy;
    o.pixel = pos;
    o.instance_id = instanceID;
    return o;
}

[shader("fragment")]
float4 fsMain(VSOutput input) : SV_Target0 {
    VideoYuvInstanceV2 inst = uInstances[input.instance_id];

    bool isEllipClip = (inst.flags & VFLAG_ELLIPTICAL_CLIP) != 0u;
    float clipCov = clipCoverage4(input.pixel, inst.clip_rect, inst.clip_radii, isEllipClip);
    float2 rectSize = max(inst.rect.zw, float2(1e-5, 1e-5));
    float2 halfSize = rectSize * 0.5;
    float2 p = input.pos_in_rect - halfSize;
    bool isEllip = (inst.flags & VFLAG_ELLIPTICAL_RADII) != 0u;
    float minDim = min(rectSize.x, rectSize.y);
    float2 eScale = isEllip ? float2(minDim / rectSize.x, minDim / rectSize.y) : float2(1.0, 1.0);
    float outerDist = sdRoundedBox4(p * eScale, halfSize * eScale, inst.radii);
    float outerAA = max(fwidth(outerDist), 1e-4);

    if (clipCov <= 0.0) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float2 localUv = saturate(input.pos_in_rect / rectSize);
    if ((inst.flags & VFLAG_FLIP_Y) != 0u) {
        localUv.y = 1.0 - localUv.y;
    }
    float2 uv = lerp(inst.uv_rect.xy, inst.uv_rect.zw, localUv);

    float4 texColor;
    if (inst.format == FMT_NV12) {
        float y = uTexY.SampleLevel(uVideoSampler, uv, 0.0).r;
        float2 uvPair = uTexU.SampleLevel(uVideoSampler, uv, 0.0).rg;
        texColor = float4(yuvToRgb(y, uvPair.x, uvPair.y, inst.color_space, inst.color_range), 1.0);
    } else if (inst.format == FMT_NV21) {
        float y = uTexY.SampleLevel(uVideoSampler, uv, 0.0).r;
        float2 vuPair = uTexU.SampleLevel(uVideoSampler, uv, 0.0).rg;
        texColor = float4(yuvToRgb(y, vuPair.y, vuPair.x, inst.color_space, inst.color_range), 1.0);
    } else if (inst.format == FMT_I420) {
        float y = uTexY.SampleLevel(uVideoSampler, uv, 0.0).r;
        float u = uTexU.SampleLevel(uVideoSampler, uv, 0.0).r;
        float v = uTexV.SampleLevel(uVideoSampler, uv, 0.0).r;
        texColor = float4(yuvToRgb(y, u, v, inst.color_space, inst.color_range), 1.0);
    } else if (inst.format == FMT_BGRA8) {
        float4 s = uTexY.SampleLevel(uVideoSampler, uv, 0.0);
        bool isPremul = (inst.flags & VFLAG_PREMULTIPLIED) != 0u;
        texColor = isPremul ? float4(s.b, s.g, s.r, s.a) : float4(s.b * s.a, s.g * s.a, s.r * s.a, s.a);
    } else {
        float4 s = uTexY.SampleLevel(uVideoSampler, uv, 0.0);
        bool isPremul = (inst.flags & VFLAG_PREMULTIPLIED) != 0u;
        texColor = isPremul ? s : float4(s.rgb * s.a, s.a);
    }

    float mask = clamp(0.5 - outerDist / outerAA, 0.0, 1.0);
    return (texColor * inst.tint) * (mask * clipCov);
}
