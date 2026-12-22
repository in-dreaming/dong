// filter_blur_v2.slang - Separable Gaussian blur + CSS color matrix shader for Dong v2.
//
// Used for both CSS `backdrop-filter` and element `filter` (blur, brightness,
// contrast, grayscale, saturate, sepia, invert, hue-rotate, opacity).
// Output: premultiplied RGBA (target blend state: One, InvSrcAlpha, Add).

static const uint FFLAG_ELLIPTICAL_RADII = 1u << 0;
static const uint FFLAG_APPLY_COLOR_MTX  = 1u << 1;

cbuffer FilterUniformsV2 {
    float4 uViewport;       // xy = target size (px), zw = inv target size
    float4 uRect;           // destination quad (x, y, w, h) in target px
    float4 uUvRect;         // source texture UV (u0, v0, u1, v1)
    float4 uRadii;          // tl, tr, br, bl (px)
    float4 uClipRect;       // x0, y0, x1, y1 (disabled when x1 <= x0 || y1 <= y0)
    float4 uClipRadii;      // tl, tr, br, bl (px)
    float4 uBlurDirSigma;   // xy = uv step per pixel along blur axis, z = blur radius px, w = flags
    float4 uColorRow0;      // xyz = R weights
    float4 uColorRow1;      // xyz = G weights
    float4 uColorRow2;      // xyz = B weights
    float4 uColorOffset;    // xyz = RGB bias, w = opacity multiplier
};

Texture2D<float4> uSourceTexture;
SamplerState      uSourceSampler;

struct VSOutput {
    float4 position    : SV_Position;
    float2 pos_in_rect : TEXCOORD0;
    float2 pixel       : TEXCOORD1;
};

float sdRoundedBox4(float2 p, float2 halfSize, float4 radii) {
    float2 rLR = (p.x < 0.0) ? float2(radii.x, radii.w) : float2(radii.y, radii.z);
    float r = (p.y < 0.0) ? rLR.x : rLR.y;
    r = clamp(r, 0.0, max(min(halfSize.x, halfSize.y), 0.0));
    float2 q = abs(p) - (halfSize - r);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float clipCoverage4(float2 px, float4 clipRect, float4 clipRadii) {
    bool hasClip = (clipRect.z > clipRect.x) && (clipRect.w > clipRect.y);
    float2 halfSize = max((clipRect.zw - clipRect.xy) * 0.5, float2(0.0, 0.0));
    float2 center = clipRect.xy + halfSize;
    float d = hasClip ? sdRoundedBox4(px - center, halfSize, clipRadii) : -1.0;
    float clipAA = max(fwidth(d), 1e-4);
    return hasClip ? clamp(0.5 - d / clipAA, 0.0, 1.0) : 1.0;
}

[shader("vertex")]
VSOutput vsMain(uint vertexID : SV_VertexID) {
    float2 local = float2((vertexID & 1u) != 0u ? 1.0 : 0.0,
                          (vertexID & 2u) != 0u ? 1.0 : 0.0);
    float2 pos = uRect.xy + local * uRect.zw;

    float2 ndc;
    ndc.x = (pos.x / max(uViewport.x, 1e-6)) * 2.0 - 1.0;
    ndc.y = 1.0 - (pos.y / max(uViewport.y, 1e-6)) * 2.0;

    VSOutput o;
    o.position = float4(ndc, 0.0, 1.0);
    o.pos_in_rect = pos - uRect.xy;
    o.pixel = pos;
    return o;
}

[shader("fragment")]
float4 fsMain(VSOutput input) : SV_Target0 {
    uint flags = (uint)(uBlurDirSigma.w + 0.5);
    float clipCov = clipCoverage4(input.pixel, uClipRect, uClipRadii);

    float2 rectSize = max(uRect.zw, float2(1e-5, 1e-5));
    float2 halfSize = rectSize * 0.5;
    float2 p = input.pos_in_rect - halfSize;
    bool isEllip = (flags & FFLAG_ELLIPTICAL_RADII) != 0u;
    float minDim = min(rectSize.x, rectSize.y);
    float2 eScale = isEllip ? float2(minDim / rectSize.x, minDim / rectSize.y) : float2(1.0, 1.0);
    float outerDist = sdRoundedBox4(p * eScale, halfSize * eScale, uRadii);
    float outerAA = max(fwidth(outerDist), 1e-4);

    if (clipCov <= 0.0) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float2 localUv = saturate(input.pos_in_rect / rectSize);
    float2 uv = lerp(uUvRect.xy, uUvRect.zw, localUv);
    float2 uvMin = min(uUvRect.xy, uUvRect.zw);
    float2 uvMax = max(uUvRect.xy, uUvRect.zw);

    float blurRadius = max(uBlurDirSigma.z, 0.0);
    float2 dirStep = uBlurDirSigma.xy;
    float4 accum = float4(0.0, 0.0, 0.0, 0.0);

    if (blurRadius > 0.05 && (abs(dirStep.x) > 0.0 || abs(dirStep.y) > 0.0)) {
        // 13-tap separable Gaussian kernel scaled to cover +/- 2.5*sigma smoothly.
        float sigma = max(blurRadius * 0.5, 0.5);
        float maxSpan = min(blurRadius * 2.5, 48.0);
        float tapStep = maxSpan / 6.0;
        float invTwoSigmaSq = 1.0 / (2.0 * sigma * sigma);
        float weightSum = 0.0;

        for (int i = -6; i <= 6; ++i) {
            float offPx = float(i) * tapStep;
            float w = exp(-(offPx * offPx) * invTwoSigmaSq);
            float2 sampleUv = clamp(uv + dirStep * offPx, uvMin, uvMax);
            accum += uSourceTexture.SampleLevel(uSourceSampler, sampleUv, 0.0) * w;
            weightSum += w;
        }
        accum /= max(weightSum, 1e-5);
    } else {
        accum = uSourceTexture.SampleLevel(uSourceSampler, uv, 0.0);
    }

    if ((flags & FFLAG_APPLY_COLOR_MTX) != 0u) {
        float a = accum.a;
        float3 straight = (a > 1e-5) ? (accum.rgb / a) : float3(0.0, 0.0, 0.0);
        float3 mapped;
        mapped.r = dot(straight, uColorRow0.xyz) + uColorOffset.x;
        mapped.g = dot(straight, uColorRow1.xyz) + uColorOffset.y;
        mapped.b = dot(straight, uColorRow2.xyz) + uColorOffset.z;
        mapped = saturate(mapped);
        float outA = saturate(a * uColorOffset.w);
        accum = float4(mapped * outA, outA);
    }

    float mask = clamp(0.5 - outerDist / outerAA, 0.0, 1.0);
    return accum * (mask * clipCov);
}
