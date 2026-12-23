// uber_quad_v2.slang - Unified instanced UI quad shader (M6-3).
//
// Design invariants:
//   - Instanced triangle strip: SV_VertexID 0..3, zero index/vertex buffer.
//   - Output: premultiplied RGBA (target blend state: One, InvSrcAlpha, Add).
//   - Independent 4-corner radii: float4(tl, tr, br, bl).
//   - Anti-aliased 4-corner rounded clipping: alpha *= clamp(0.5 - d, 0.0, 1.0)
//     (no hard discard on clip boundaries).
//   - Matches DongUberQuadInstanceV2 / DongGradientStopV2 / DongNineSliceParamsV2
//     in dong_shader_types_v2.h (compiled with -matrix-layout-column-major).

static const uint MAT_SOLID_RECT          = 0u;
static const uint MAT_ROUNDED_RECT_FILL   = 1u;
static const uint MAT_ROUNDED_RECT_STROKE = 2u;
static const uint MAT_OUTER_BOX_SHADOW    = 3u;
static const uint MAT_INSET_BOX_SHADOW    = 4u;
static const uint MAT_LINEAR_GRADIENT     = 5u;
static const uint MAT_RADIAL_GRADIENT     = 6u;
static const uint MAT_CONIC_GRADIENT      = 7u;
static const uint MAT_IMAGE_ATLAS         = 8u;
static const uint MAT_NINE_SLICE          = 9u;

static const uint FLAG_REPEATING          = 1u << 0;
static const uint FLAG_TEXTURE_PREMUL     = 1u << 1;
static const uint FLAG_GRAD_STOP_STRAIGHT = 1u << 2;
static const uint FLAG_STROKE_DASHED      = 1u << 3;
static const uint FLAG_STROKE_DOTTED      = 1u << 4;
static const uint FLAG_ELLIPTICAL_RADII   = 1u << 5;
static const uint FLAG_ELLIPTICAL_CLIP    = 1u << 6;

static const float kPi    = 3.14159265358979323846;
static const float kTwoPi = 6.28318530717958647692;
static const float kHalfPi = 1.57079632679489661923;

// 128 bytes, matches DongUberQuadInstanceV2 exactly.
struct UberQuadInstanceV2 {
    float4 rect;       // offset 0:  x, y, w, h (logical px)
    float4 color;      // offset 16: premultiplied RGBA (r*a, g*a, b*a, a)
    float4 radii;      // offset 32: tl, tr, br, bl (px)
    float4 params;     // offset 48: x=material_type, y=stroke_width, z=blur_radius, w=spread
    float4 uv_or_grad; // offset 64: material-specific params (see dong_shader_types_v2.h)
    float4 clip_rect;  // offset 80: x0, y0, x1, y1 (disabled when x1 <= x0 || y1 <= y0)
    float4 clip_radii; // offset 96: tl, tr, br, bl (px)
    uint   aux_index;  // offset 112
    uint   aux_count;  // offset 116
    uint   flags;      // offset 120
    uint   reserved;   // offset 124
};

// 32 bytes, matches DongGradientStopV2.
struct GradientStopV2 {
    float4 color;
    float  pos;
    float  pad0;
    float  pad1;
    float  pad2;
};

// 32 bytes, matches DongNineSliceParamsV2.
struct NineSliceParamsV2 {
    float4 slice_uv;  // top, right, bottom, left in [0..1] of source sub-rect
    float4 border_px; // top, right, bottom, left in destination pixels
};

cbuffer UberQuadUniforms {
    float4 uViewport;          // xy = viewport size (px), zw = inv viewport size
    column_major float4x4 uTransform; // 2D/3D view transform (identity = logical px)
};

StructuredBuffer<UberQuadInstanceV2> uInstances;
StructuredBuffer<GradientStopV2>     uGradientStops;
StructuredBuffer<NineSliceParamsV2>  uNineSlices;
Texture2D<float4>                    uAtlasTexture;
SamplerState                         uAtlasSampler;

struct VSOutput {
    float4 position     : SV_Position;
    float2 local        : TEXCOORD0; // [0..1] over the expanded vertex quad
    float2 pos_in_rect  : TEXCOORD1; // px relative to instance rect top-left
    float2 pixel        : TEXCOORD2; // transformed viewport pixel position
    nointerpolation uint instance_id : TEXCOORD3;
};

// Exact analytic 4-corner rounded box SDF (screen coords: +x right, +y down).
// radii = (tl, tr, br, bl).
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

// Fast smooth error-function-like shadow falloff approximating Gaussian blur.
float gaussianFalloff(float dist, float blur) {
    if (blur <= 0.001) {
        return clamp(0.5 - dist, 0.0, 1.0);
    }
    float sigma = max(blur * 0.5, 0.5);
    // Logistic approximation to 0.5 * erfc(dist / (sigma * sqrt(2))).
    float k = 1.6 / sigma;
    return 1.0 / (1.0 + exp(clamp(dist * k, -16.0, 16.0)));
}

float4 loadStopColor(uint idx, bool straight) {
    float4 c = uGradientStops[idx].color;
    if (straight) {
        c.rgb *= c.a;
    }
    return c;
}

float4 evalGradientStops(float t, uint startIdx, uint count, uint flags) {
    if (count == 0u) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    bool straight = (flags & FLAG_GRAD_STOP_STRAIGHT) != 0u;
    if (count == 1u) {
        return loadStopColor(startIdx, straight);
    }

    float t0 = uGradientStops[startIdx].pos;
    float tN = uGradientStops[startIdx + count - 1u].pos;
    float lo = min(t0, tN);
    float hi = max(t0, tN);
    float span = hi - lo;
    if ((flags & FLAG_REPEATING) != 0u) {
        if (span <= 1e-5) {
            return loadStopColor(startIdx + count - 1u, straight);
        }
        t = lo + frac((t - lo) / span) * span;
    } else {
        t = clamp(t, lo, hi);
    }

    float4 prevColor = loadStopColor(startIdx, straight);
    float prevPos = t0;
    for (uint i = 1u; i < count; ++i) {
        float nextPos = uGradientStops[startIdx + i].pos;
        float4 nextColor = loadStopColor(startIdx + i, straight);
        if (t <= nextPos) {
            float range = nextPos - prevPos;
            float factor = (range > 1e-5) ? saturate((t - prevPos) / range) : 0.0;
            return lerp(prevColor, nextColor, factor);
        }
        prevColor = nextColor;
        prevPos = nextPos;
    }
    return prevColor;
}

[shader("vertex")]
VSOutput vsMain(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID) {
    UberQuadInstanceV2 inst = uInstances[instanceID];

    float2 local = float2((vertexID & 1u) != 0u ? 1.0 : 0.0,
                          (vertexID & 2u) != 0u ? 1.0 : 0.0);

    float2 qOrigin = inst.rect.xy;
    float2 qSize = inst.rect.zw;
    uint mat = (uint)(inst.params.x + 0.5);

    if (mat == MAT_OUTER_BOX_SHADOW) {
        float blur = max(inst.params.z, 0.0);
        float spread = inst.params.w;
        float2 offset = inst.uv_or_grad.xy;
        float pad = blur * 2.0 + max(spread, 0.0) + 1.0;
        qOrigin += offset - pad;
        qSize += pad * 2.0;
    }

    float2 pos = qOrigin + local * qSize;
    float4 worldPos = mul(uTransform, float4(pos, 0.0, 1.0));
    float2 px = worldPos.xy / max(worldPos.w, 1e-6);

    float2 ndc;
    ndc.x = (px.x / max(uViewport.x, 1e-6)) * 2.0 - 1.0;
    ndc.y = 1.0 - (px.y / max(uViewport.y, 1e-6)) * 2.0;

    VSOutput o;
    o.position = float4(ndc, 0.0, 1.0);
    o.local = local;
    o.pos_in_rect = pos - inst.rect.xy;
    o.pixel = pos;
    o.instance_id = instanceID;
    return o;
}

[shader("fragment")]
float4 fsMain(VSOutput input) : SV_Target0 {
    UberQuadInstanceV2 inst = uInstances[input.instance_id];

    bool isEllipClip = (inst.flags & FLAG_ELLIPTICAL_CLIP) != 0u;
    float clipCov = clipCoverage4(input.pixel, inst.clip_rect, inst.clip_radii, isEllipClip);
    // Compute derivative in uniform control flow for strict WGSL compatibility.
    float2 rectSize = max(inst.rect.zw, float2(1e-5, 1e-5));
    float2 halfSize = rectSize * 0.5;
    float2 p = input.pos_in_rect - halfSize;
    bool isEllip = (inst.flags & FLAG_ELLIPTICAL_RADII) != 0u;
    float minDim = min(rectSize.x, rectSize.y);
    float2 eScale = isEllip ? float2(minDim / rectSize.x, minDim / rectSize.y) : float2(1.0, 1.0);
    float2 pSdf = p * eScale;
    float2 halfSdf = halfSize * eScale;
    float outerDist = sdRoundedBox4(pSdf, halfSdf, inst.radii);
    float outerAA = max(fwidth(outerDist), 1e-4);

    if (clipCov <= 0.0) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    uint mat = (uint)(inst.params.x + 0.5);
    float4 outPremul = float4(0.0, 0.0, 0.0, 0.0);

    if (mat == MAT_SOLID_RECT) {
        float cov = clamp(0.5 - max(abs(p.x) - halfSize.x, abs(p.y) - halfSize.y) / outerAA, 0.0, 1.0);
        outPremul = inst.color * cov;
    } else if (mat == MAT_ROUNDED_RECT_FILL) {
        float cov = clamp(0.5 - outerDist / outerAA, 0.0, 1.0);
        outPremul = inst.color * cov;
    } else if (mat == MAT_ROUNDED_RECT_STROKE) {
        float stroke = max(inst.params.y, 0.0);
        float cov = clamp(0.5 - outerDist / outerAA, 0.0, 1.0);
        float ringDist = outerDist;
        if (stroke > 0.0) {
            float2 innerHalf = halfSize - stroke;
            if (innerHalf.x > 0.0 && innerHalf.y > 0.0) {
                float4 innerRadii = max(inst.radii - stroke, float4(0.0, 0.0, 0.0, 0.0));
                float innerDist = sdRoundedBox4(pSdf, innerHalf * eScale, innerRadii);
                ringDist = max(outerDist, -innerDist);
                cov = clamp(0.5 - ringDist / outerAA, 0.0, 1.0);
            }
            bool isDashed = (inst.flags & FLAG_STROKE_DASHED) != 0u;
            bool isDotted = (inst.flags & FLAG_STROKE_DOTTED) != 0u;
            if ((isDashed || isDotted) && cov > 0.0) {
                float totalPerim = max(2.0 * (rectSize.x + rectSize.y), 1.0);
                float dxEdge = halfSize.x - abs(p.x);
                float dyEdge = halfSize.y - abs(p.y);
                float s = 0.0;
                if (dyEdge <= dxEdge) {
                    if (p.y <= 0.0) {
                        s = p.x + halfSize.x;
                    } else {
                        s = rectSize.x + rectSize.y + (halfSize.x - p.x);
                    }
                } else {
                    if (p.x >= 0.0) {
                        s = rectSize.x + (p.y + halfSize.y);
                    } else {
                        s = 2.0 * rectSize.x + rectSize.y + (halfSize.y - p.y);
                    }
                }
                if (isDashed) {
                    float nomPeriod = max(stroke * 5.0, 7.0);
                    float segs = max(round(totalPerim / nomPeriod), 4.0);
                    float period = totalPerim / segs;
                    float dashW = period * 0.6;
                    float phase = frac(s / period) * period;
                    float dDash = (phase <= dashW)
                                      ? max(-phase, phase - dashW)
                                      : min(phase - dashW, period - phase);
                    float patCov = clamp(0.5 - dDash / max(outerAA, 1.0), 0.0, 1.0);
                    cov *= patCov;
                } else {
                    float nomPeriod = max(stroke * 2.1, 3.0);
                    float segs = max(round(totalPerim / nomPeriod), 4.0);
                    float period = totalPerim / segs;
                    float phase = (frac(s / period) - 0.5) * period;
                    float radial = outerDist + stroke * 0.5;
                    float dotDist = length(float2(phase, radial)) - stroke * 0.48;
                    float dotCov = clamp(0.5 - dotDist / max(outerAA, 0.75), 0.0, 1.0);
                    cov *= dotCov;
                }
            }
        }
        outPremul = inst.color * cov;
    } else if (mat == MAT_OUTER_BOX_SHADOW) {
        float blur = max(inst.params.z, 0.0);
        float spread = inst.params.w;
        float2 offset = inst.uv_or_grad.xy;
        float2 shadowHalf = halfSize + spread;
        if (shadowHalf.x <= 0.0 || shadowHalf.y <= 0.0) {
            outPremul = float4(0.0, 0.0, 0.0, 0.0);
        } else {
            float4 shadowRadii = max(inst.radii + spread, float4(0.0, 0.0, 0.0, 0.0));
            float dShadow = sdRoundedBox4((p - offset) * eScale, shadowHalf * eScale, shadowRadii);
            float shadowAlpha = gaussianFalloff(dShadow, blur);
            // Cut out caster box interior so transparent/translucent boxes don't show shadow bleed.
            float outsideMask = clamp(0.5 + outerDist / outerAA, 0.0, 1.0);
            outPremul = inst.color * (shadowAlpha * outsideMask);
        }
    } else if (mat == MAT_INSET_BOX_SHADOW) {
        float blur = max(inst.params.z, 0.0);
        float spread = inst.params.w;
        float2 offset = inst.uv_or_grad.xy;
        // Inside the outer rounded box, cast shadow from the shrunken inner cutout.
        float outerMask = clamp(0.5 - outerDist / outerAA, 0.0, 1.0);
        float2 innerHalf = max(halfSize - spread, float2(0.0, 0.0));
        float4 innerRadii = max(inst.radii - spread, float4(0.0, 0.0, 0.0, 0.0));
        float dCutout = sdRoundedBox4((p - offset) * eScale, innerHalf * eScale, innerRadii);
        // Shadow is 1 outside the inner cutout (dCutout > 0), fading inside (dCutout < 0).
        float insetAlpha = (innerHalf.x <= 0.0 || innerHalf.y <= 0.0)
                               ? 1.0
                               : gaussianFalloff(-dCutout, blur);
        outPremul = inst.color * (outerMask * insetAlpha);
    } else if (mat == MAT_LINEAR_GRADIENT) {
        float angle = inst.uv_or_grad.x;
        float2 dir = float2(sin(angle), -cos(angle));
        float lineLen = max(abs(rectSize.x * dir.x) + abs(rectSize.y * dir.y), 1e-5);
        float t = dot(p, dir) / lineLen + 0.5;
        float4 col = evalGradientStops(t, inst.aux_index, inst.aux_count, inst.flags);
        float mask = clamp(0.5 - outerDist / outerAA, 0.0, 1.0);
        outPremul = col * mask;
    } else if (mat == MAT_RADIAL_GRADIENT) {
        float2 center = inst.uv_or_grad.xy;
        float2 radius = max(inst.uv_or_grad.zw, float2(1e-5, 1e-5));
        float2 uv = input.pos_in_rect / rectSize;
        float t = length((uv - center) / radius);
        float4 col = evalGradientStops(t, inst.aux_index, inst.aux_count, inst.flags);
        float mask = clamp(0.5 - outerDist / outerAA, 0.0, 1.0);
        outPremul = col * mask;
    } else if (mat == MAT_CONIC_GRADIENT) {
        float fromRad = inst.uv_or_grad.x;
        float2 centerPx = inst.uv_or_grad.yz * rectSize;
        float2 d = input.pos_in_rect - centerPx;
        float t = (length(d) < 0.25) ? 0.0 : frac((atan2(d.y, d.x) + kHalfPi - fromRad) / kTwoPi + 1.0);
        float4 col = evalGradientStops(t, inst.aux_index, inst.aux_count, inst.flags);
        float mask = clamp(0.5 - outerDist / outerAA, 0.0, 1.0);
        outPremul = col * mask;
    } else if (mat == MAT_IMAGE_ATLAS) {
        float2 uv = input.pos_in_rect / rectSize;
        float2 atlasUV = lerp(inst.uv_or_grad.xy, inst.uv_or_grad.zw, saturate(uv));
        float4 tex = uAtlasTexture.SampleLevel(uAtlasSampler, atlasUV, 0.0);
        if ((inst.flags & FLAG_TEXTURE_PREMUL) == 0u) {
            tex.rgb *= tex.a;
        }
        float mask = clamp(0.5 - outerDist / outerAA, 0.0, 1.0);
        outPremul = (tex * inst.color) * mask;
    } else if (mat == MAT_NINE_SLICE) {
        NineSliceParamsV2 ns = uNineSlices[inst.aux_index];
        float2 uv = saturate(input.pos_in_rect / rectSize);
        float st = ns.slice_uv.x;
        float sr = ns.slice_uv.y;
        float sb = ns.slice_uv.z;
        float sl = ns.slice_uv.w;

        float wt = max(ns.border_px.x, 0.0) / rectSize.y;
        float wr = max(ns.border_px.y, 0.0) / rectSize.x;
        float wb = max(ns.border_px.z, 0.0) / rectSize.y;
        float wl = max(ns.border_px.w, 0.0) / rectSize.x;
        float sumX = wl + wr;
        if (sumX > 1.0) {
            float inv = 1.0 / sumX;
            wl *= inv;
            wr *= inv;
        }
        float sumY = wt + wb;
        if (sumY > 1.0) {
            float inv = 1.0 / sumY;
            wt *= inv;
            wb *= inv;
        }

        float2 src;
        if (uv.x < wl) {
            src.x = (wl > 1e-6) ? (uv.x / wl) * sl : 0.0;
        } else if (uv.x > (1.0 - wr)) {
            src.x = 1.0 - sr + ((wr > 1e-6) ? ((uv.x - (1.0 - wr)) / wr) * sr : 0.0);
        } else {
            float denom = 1.0 - wl - wr;
            float t = (denom > 1e-6) ? (uv.x - wl) / denom : 0.0;
            src.x = sl + t * (1.0 - sl - sr);
        }

        if (uv.y < wt) {
            src.y = (wt > 1e-6) ? (uv.y / wt) * st : 0.0;
        } else if (uv.y > (1.0 - wb)) {
            src.y = 1.0 - sb + ((wb > 1e-6) ? ((uv.y - (1.0 - wb)) / wb) * sb : 0.0);
        } else {
            float denom = 1.0 - wt - wb;
            float t = (denom > 1e-6) ? (uv.y - wt) / denom : 0.0;
            src.y = st + t * (1.0 - st - sb);
        }

        float2 atlasUV = lerp(inst.uv_or_grad.xy, inst.uv_or_grad.zw, src);
        float4 tex = uAtlasTexture.SampleLevel(uAtlasSampler, atlasUV, 0.0);
        if ((inst.flags & FLAG_TEXTURE_PREMUL) == 0u) {
            tex.rgb *= tex.a;
        }
        float mask = clamp(0.5 - outerDist / outerAA, 0.0, 1.0);
        outPremul = (tex * inst.color) * mask;
    }

    return outPremul * clipCov;
}
