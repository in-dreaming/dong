// slug_text_v2.slang - Instanced GPU vector text shader (M5-3 + M6-3).
//
// Upgrades over slug_text.slang:
//   - Instanced quad (SV_VertexID 0..3 triangle strip, zero index/vertex buffer).
//   - StructuredBuffer<SlugGlyphInstanceV2> (64 B/glyph vs 480 B/glyph expanded mesh).
//   - Curve texture: Texture2D<float4> (RGBA16_FLOAT, 8 B/texel, integer Load()).
//   - Band texture:  Texture2D<uint2>  (RG16_UINT,    4 B/texel, integer Load(), no sampler!).
//   - Premultiplied alpha output (target blend state: One, InvSrcAlpha, Add).
//   - Anti-aliased 4-corner rounded clipping via shared ClipRectV2 buffer
//     (adjacent runs with different clips batch into 1 instanced draw call).

static const uint kLogBandTextureWidth = 12u;
static const uint kNoClipIndex = 0xFFFFFFFFu;

// 64 bytes, matches DongSlugGlyphInstanceV2 in dong_shader_types_v2.h.
struct SlugGlyphInstanceV2 {
    float4 rect;             // offset 0:  x, y, w, h (logical px)
    float4 em_rect;          // offset 16: em_x0, em_y_top, em_x1, em_y_bottom
    float4 band_transform;   // offset 32: scale_x, scale_y, offset_x, offset_y
    uint   packed_glyph_loc; // offset 48: band_loc_x | (band_loc_y << 16)
    uint   packed_band_max;  // offset 52: vband_max | ((hband_max & 0xFF) << 16) | ((flags & 0xFF) << 24)
    uint   color_rgba8;      // offset 56: premultiplied 0xRRGGBBAA
    uint   clip_index;       // offset 60: index in uClipRects or kNoClipIndex
};

// 32 bytes, matches DongClipRectV2 in dong_shader_types_v2.h.
struct ClipRectV2 {
    float4 rect;  // x0, y0, x1, y1 (viewport px)
    float4 radii; // tl, tr, br, bl (px)
};

cbuffer SlugUniformsV2 {
    float4 uViewport;                 // xy = viewport size (px), zw = inv viewport size
    column_major float4x4 uTransform; // view/model transform
};

StructuredBuffer<SlugGlyphInstanceV2> uGlyphs;
StructuredBuffer<ClipRectV2>          uClipRects;
Texture2D<float4>                     uCurveTexture; // RGBA16_FLOAT
[[vk::image_format("unknown")]] Texture2D<uint2> uBandTexture;  // RG16_UINT

struct VSOutput {
    float4 position                 : SV_Position;
    float2 texcoord                 : TEXCOORD0;
    float2 pixel                    : TEXCOORD1;
    nointerpolation float4 color    : COLOR0;
    nointerpolation float4 banding  : TEXCOORD2;
    nointerpolation int4   glyph    : TEXCOORD3; // xy = band_loc, z = vband_max, w = hband_max | (flags << 8)
    nointerpolation uint   clip_idx : TEXCOORD4;
};

float4 unpackPremulRgba8(uint c) {
    return float4(
        float((c >> 24) & 0xFFu),
        float((c >> 16) & 0xFFu),
        float((c >> 8)  & 0xFFu),
        float(c & 0xFFu)
    ) * (1.0 / 255.0);
}

float sdRoundedBox4(float2 p, float2 halfSize, float4 radii) {
    float2 rLR = (p.x < 0.0) ? float2(radii.x, radii.w) : float2(radii.y, radii.z);
    float r = (p.y < 0.0) ? rLR.x : rLR.y;
    r = clamp(r, 0.0, max(min(halfSize.x, halfSize.y), 0.0));
    float2 q = abs(p) - (halfSize - r);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float clipCoverage4(float2 px, uint clipIdx) {
    bool validClip = false;
    float d = -1.0;
    if (clipIdx != kNoClipIndex) {
        ClipRectV2 c = uClipRects[clipIdx];
        if (c.rect.z > c.rect.x && c.rect.w > c.rect.y) {
            float2 clipSize = max(c.rect.zw - c.rect.xy, float2(1e-5, 1e-5));
            float2 halfSize = clipSize * 0.5;
            float2 center = c.rect.xy + halfSize;
            bool isEllipClip = (c.radii.x < -0.5);
            float4 radii = c.radii;
            if (isEllipClip) {
                radii.x = -radii.x - 1.0;
            }
            float minDim = min(clipSize.x, clipSize.y);
            float2 eScale = isEllipClip ? float2(minDim / clipSize.x, minDim / clipSize.y) : float2(1.0, 1.0);
            d = sdRoundedBox4((px - center) * eScale, halfSize * eScale, radii);
            validClip = true;
        }
    }
    float clipAA = max(fwidth(d), 1e-4);
    return validClip ? clamp(0.5 - d / clipAA, 0.0, 1.0) : 1.0;
}

uint CalcRootCode(float y1, float y2, float y3) {
    uint i1 = asuint(y1) >> 31u;
    uint i2 = asuint(y2) >> 30u;
    uint i3 = asuint(y3) >> 29u;
    uint shift = (i2 & 2u) | (i1 & ~2u);
    shift = (i3 & 4u) | (shift & ~4u);
    return (0x2E74u >> shift) & 0x0101u;
}

float2 SolveHorizPoly(float4 p12, float2 p3) {
    float2 a = p12.xy - p12.zw * 2.0 + p3;
    float2 b = p12.xy - p12.zw;
    float t1;
    float t2;
    if (abs(a.y) < 1.0 / 65536.0) {
        if (abs(b.y) < 1.0 / 65536.0) {
            return float2(-1e6, -1e6);
        }
        t1 = t2 = p12.y * (0.5 / b.y);
    } else {
        float ra = 1.0 / a.y;
        float d = sqrt(max(b.y * b.y - a.y * p12.y, 0.0));
        t1 = (b.y - d) * ra;
        t2 = (b.y + d) * ra;
    }
    return float2(
        (a.x * t1 - b.x * 2.0) * t1 + p12.x,
        (a.x * t2 - b.x * 2.0) * t2 + p12.x
    );
}

float2 SolveVertPoly(float4 p12, float2 p3) {
    float2 a = p12.xy - p12.zw * 2.0 + p3;
    float2 b = p12.xy - p12.zw;
    float t1;
    float t2;
    if (abs(a.x) < 1.0 / 65536.0) {
        if (abs(b.x) < 1.0 / 65536.0) {
            return float2(-1e6, -1e6);
        }
        t1 = t2 = p12.x * (0.5 / b.x);
    } else {
        float ra = 1.0 / a.x;
        float d = sqrt(max(b.x * b.x - a.x * p12.x, 0.0));
        t1 = (b.x - d) * ra;
        t2 = (b.x + d) * ra;
    }
    return float2(
        (a.y * t1 - b.y * 2.0) * t1 + p12.y,
        (a.y * t2 - b.y * 2.0) * t2 + p12.y
    );
}

int2 CalcBandLoc(int2 glyphLoc, uint offset) {
    int2 bandLoc = int2(glyphLoc.x + int(offset), glyphLoc.y);
    bandLoc.y += bandLoc.x >> kLogBandTextureWidth;
    bandLoc.x &= int((1u << kLogBandTextureWidth) - 1u);
    return bandLoc;
}

float CalcCoverage(float xcov, float ycov, float xwgt, float ywgt, uint flags) {
    float coverage = max(
        abs(xcov * xwgt + ycov * ywgt) / max(xwgt + ywgt, 1.0 / 65536.0),
        min(abs(xcov), abs(ycov))
    );
    if ((flags & 1u) != 0u) {
        // Optional even-odd fill flag reserved in flags bit 0.
        coverage = 1.0 - abs(1.0 - frac(abs(coverage) * 0.5) * 2.0);
    }
    return saturate(coverage);
}

void ProcessHorizontalBands(float2 renderCoord, float2 pixelsPerEm, int2 glyphLoc, int bandIndex,
                            inout float xcov, inout float xwgt) {
    uint2 hbandData = uBandTexture.Load(int3(glyphLoc.x + bandIndex, glyphLoc.y, 0));
    int2 hbandLoc = CalcBandLoc(glyphLoc, hbandData.y);

    for (int ci = 0; ci < int(hbandData.x); ++ci) {
        int2 curveLoc = int2(uBandTexture.Load(int3(hbandLoc.x + ci, hbandLoc.y, 0)));
        float4 p12 = uCurveTexture.Load(int3(curveLoc, 0)) - float4(renderCoord, renderCoord);
        float2 p3 = uCurveTexture.Load(int3(curveLoc.x + 1, curveLoc.y, 0)).xy - renderCoord;

        if (max(max(p12.x, p12.z), p3.x) * pixelsPerEm.x < -0.5) {
            break;
        }

        uint code = CalcRootCode(p12.y, p12.w, p3.y);
        if (code != 0u) {
            float2 r = SolveHorizPoly(p12, p3) * pixelsPerEm.x;
            if ((code & 1u) != 0u) {
                xcov += saturate(r.x + 0.5);
                xwgt = max(xwgt, saturate(1.0 - abs(r.x) * 2.0));
            }
            if (code > 1u) {
                xcov -= saturate(r.y + 0.5);
                xwgt = max(xwgt, saturate(1.0 - abs(r.y) * 2.0));
            }
        }
    }
}

void ProcessVerticalBands(float2 renderCoord, float2 pixelsPerEm, int2 glyphLoc, int bandIndex, int2 bandMax,
                          inout float ycov, inout float ywgt) {
    uint2 vbandData = uBandTexture.Load(int3(glyphLoc.x + bandMax.y + 1 + bandIndex, glyphLoc.y, 0));
    int2 vbandLoc = CalcBandLoc(glyphLoc, vbandData.y);

    for (int ci = 0; ci < int(vbandData.x); ++ci) {
        int2 curveLoc = int2(uBandTexture.Load(int3(vbandLoc.x + ci, vbandLoc.y, 0)));
        float4 p12 = uCurveTexture.Load(int3(curveLoc, 0)) - float4(renderCoord, renderCoord);
        float2 p3 = uCurveTexture.Load(int3(curveLoc.x + 1, curveLoc.y, 0)).xy - renderCoord;

        if (max(max(p12.y, p12.w), p3.y) * pixelsPerEm.y < -0.5) {
            break;
        }

        uint code = CalcRootCode(p12.x, p12.z, p3.x);
        if (code != 0u) {
            float2 r = SolveVertPoly(p12, p3) * pixelsPerEm.y;
            if ((code & 1u) != 0u) {
                ycov -= saturate(r.x + 0.5);
                ywgt = max(ywgt, saturate(1.0 - abs(r.x) * 2.0));
            }
            if (code > 1u) {
                ycov += saturate(r.y + 0.5);
                ywgt = max(ywgt, saturate(1.0 - abs(r.y) * 2.0));
            }
        }
    }
}

[shader("vertex")]
VSOutput vsMain(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID) {
    SlugGlyphInstanceV2 g = uGlyphs[instanceID];

    float2 local = float2((vertexID & 1u) != 0u ? 1.0 : 0.0,
                          (vertexID & 2u) != 0u ? 1.0 : 0.0);

    float2 pos = g.rect.xy + local * g.rect.zw;
    float4 worldPos = mul(uTransform, float4(pos, 0.0, 1.0));
    float2 px = worldPos.xy / max(worldPos.w, 1e-6);

    float2 ndc;
    ndc.x = (px.x / max(uViewport.x, 1e-6)) * 2.0 - 1.0;
    ndc.y = 1.0 - (px.y / max(uViewport.y, 1e-6)) * 2.0;

    int locX = int(g.packed_glyph_loc & 0xFFFFu);
    int locY = int((g.packed_glyph_loc >> 16) & 0xFFFFu);
    int vbandMax = int(g.packed_band_max & 0xFFFFu);
    int hbandMaxAndFlags = int((g.packed_band_max >> 16) & 0xFFFFu);

    VSOutput o;
    o.position = float4(ndc, 0.0, 1.0);
    o.texcoord = float2(lerp(g.em_rect.x, g.em_rect.z, local.x),
                        lerp(g.em_rect.y, g.em_rect.w, local.y));
    o.pixel = pos;
    o.color = unpackPremulRgba8(g.color_rgba8);
    o.banding = g.band_transform;
    o.glyph = int4(locX, locY, vbandMax, hbandMaxAndFlags);
    o.clip_idx = g.clip_index;
    return o;
}

[shader("fragment")]
float4 fsMain(VSOutput input) : SV_Target0 {
    // Compute derivatives in uniform control flow for strict WGSL/MSL compatibility.
    float2 emsPerPixel = abs(ddx(input.texcoord)) + abs(ddy(input.texcoord));
    float2 pixelsPerEm = 1.0 / max(emsPerPixel, float2(1e-10, 1e-10));

    float clipCov = clipCoverage4(input.pixel, input.clip_idx);
    if (clipCov <= 0.0) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    int2 bandMax = input.glyph.zw;
    uint flags = uint(bandMax.y) >> 8u;
    bandMax.y &= 0x00FF;

    int2 bandIndex = clamp(
        int2(input.texcoord * input.banding.xy + input.banding.zw),
        int2(0, 0), bandMax
    );
    int2 glyphLoc = input.glyph.xy;

    float xcov = 0.0, xwgt = 0.0;
    ProcessHorizontalBands(input.texcoord, pixelsPerEm, glyphLoc, bandIndex.y, xcov, xwgt);

    float ycov = 0.0, ywgt = 0.0;
    ProcessVerticalBands(input.texcoord, pixelsPerEm, glyphLoc, bandIndex.x, bandMax, ycov, ywgt);

    float coverage = CalcCoverage(xcov, ycov, xwgt, ywgt, flags) * clipCov;
    return input.color * coverage;
}
