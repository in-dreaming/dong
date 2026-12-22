// scene3d_textured_v2.slang - Precompiled 3D HTML screen, studio floor grid & 2D HUD overlay shader.
//
// Modes controlled by uHighlight:
//   - uHighlight.x > 0.5 : hovered 3D screen glowing cyan/blue selection border
//   - uHighlight.y > 0.5 : 2D HUD overlay quad (UVs (0,0) top-left .. (1,1) bottom-right)
//   - uHighlight.z > 0.5 : 3D procedural anti-aliased studio floor grid (worldPos.xz)
//
// All host matrices are column-major (-matrix-layout-column-major).
// Output is premultiplied RGBA (matches ONE, ONE_MINUS_SRC_ALPHA blend state).

Texture2D    screenTexture : register(t0, space0);
SamplerState screenSampler : register(s1, space0);

cbuffer uniforms : register(b2, space0) {
    column_major float4x4 uMVP;
    column_major float4x4 uModel;
    float4 uColor;
    float4 uHighlight;
};

struct VSOutput {
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
    float3 worldPos : TEXCOORD1;
};

static const float3 kPositions[6] = {
    float3(-0.5, -0.5, 0.0),
    float3( 0.5, -0.5, 0.0),
    float3( 0.5,  0.5, 0.0),
    float3(-0.5, -0.5, 0.0),
    float3( 0.5,  0.5, 0.0),
    float3(-0.5,  0.5, 0.0),
};

// 3D screens: +Y is up in world space, so top edge (pos.y = +0.5) maps to texture row 0 (uv.y = 0).
static const float2 kUVs3D[6] = {
    float2(0.0, 1.0),
    float2(1.0, 1.0),
    float2(1.0, 0.0),
    float2(0.0, 1.0),
    float2(1.0, 0.0),
    float2(0.0, 0.0),
};

// 2D overlays in Vulkan clip space (positive viewport height): y = -1 is top, y = +1 is bottom.
// Top-left (-0.5, -0.5) maps to uv (0, 0); bottom-right (+0.5, +0.5) maps to uv (1, 1).
static const float2 kUVsOverlay[6] = {
    float2(0.0, 0.0),
    float2(1.0, 0.0),
    float2(1.0, 1.0),
    float2(0.0, 0.0),
    float2(1.0, 1.0),
    float2(0.0, 1.0),
};

[shader("vertex")]
VSOutput vsMain(uint vertexID : SV_VertexID) {
    VSOutput o;
    float3 pos = kPositions[vertexID];
    o.position = mul(uMVP, float4(pos, 1.0));
    o.uv = (uHighlight.y > 0.5) ? kUVsOverlay[vertexID] : kUVs3D[vertexID];
    o.worldPos = mul(uModel, float4(pos, 1.0)).xyz;
    return o;
}

[shader("fragment")]
float4 fsMain(VSOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target0 {
    // Evaluate texture sample & screen-space derivatives in uniform control flow (WGSL compliance).
    float4 texColor = screenTexture.Sample(screenSampler, input.uv);
    float2 coord1 = input.worldPos.xz;
    float2 deriv1 = max(abs(ddx(coord1)) + abs(ddy(coord1)), float2(1e-4, 1e-4));
    float2 coord5 = coord1 * 0.2;
    float2 deriv5 = max(abs(ddx(coord5)) + abs(ddy(coord5)), float2(1e-4, 1e-4));

    if (uHighlight.z > 0.5) {
        float2 grid1 = abs(frac(coord1 - 0.5) - 0.5) / deriv1;
        float line1 = 1.0 - min(min(grid1.x, grid1.y), 1.0);

        float2 grid5 = abs(frac(coord5 - 0.5) - 0.5) / deriv5;
        float line5 = 1.0 - min(min(grid5.x, grid5.y), 1.0);

        // Radial fade from quad center so the studio floor blends smoothly into bg_color.
        float distNorm = length((input.uv - float2(0.5, 0.5)) * 2.0);
        float fade = 1.0 - smoothstep(0.25, 0.98, distNorm);

        float3 baseFloor = float3(0.09, 0.11, 0.17);
        float3 minorCol  = float3(0.22, 0.32, 0.52);
        float3 majorCol  = float3(0.32, 0.62, 0.92);

        float lineStrength = saturate(max(line1 * 0.35, line5 * 0.85));
        float3 lineCol = lerp(minorCol, majorCol, saturate(line5));
        float3 rgb = lerp(baseFloor, lineCol, lineStrength);
        float alpha = saturate((0.36 + lineStrength * 0.54) * fade);

        return float4(rgb * alpha, alpha) * uColor;
    }

    // 2D HUD overlay mode: pass through premultiplied texture * opacity without backface/discard effects.
    if (uHighlight.y > 0.5) {
        return texColor * uColor;
    }

    // 3D HTML screen: discard fully transparent pixels (rounded billboard corners) so depth isn't polluted.
    float4 c = texColor * uColor;
    if (c.a <= 0.004) {
        discard;
    }

    // Rear face of 3D HTML screen: sleek dark metallic backing instead of mirrored text.
    if (!isFrontFace) {
        float edge = min(min(input.uv.x, 1.0 - input.uv.x),
                         min(input.uv.y, 1.0 - input.uv.y));
        float rim = 1.0 - smoothstep(0.012, 0.032, edge);
        float3 backRgb = lerp(float3(0.075, 0.095, 0.145), float3(0.16, 0.22, 0.34), rim);
        return float4(backRgb * c.a, c.a);
    }

    if (uHighlight.x > 0.5) {
        float edgeDist = min(min(input.uv.x, 1.0 - input.uv.x),
                             min(input.uv.y, 1.0 - input.uv.y));
        float borderWidth = 0.018;
        float glowWidth   = 0.048;
        float borderMask  = 1.0 - smoothstep(borderWidth * 0.65, borderWidth, edgeDist);
        float glowMask    = (1.0 - smoothstep(borderWidth, glowWidth, edgeDist)) * 0.40;
        float3 cyanCore   = float3(0.25, 0.86, 1.00);
        float3 blueGlow   = float3(0.18, 0.54, 1.00);
        float3 highlightRgb = lerp(blueGlow, cyanCore, borderMask);
        float mask = saturate(max(borderMask * 0.92, glowMask));
        // Premultiplied-alpha preserving highlight blend along visible panel silhouette.
        c.rgb = lerp(c.rgb, highlightRgb * c.a, mask);
    }

    return c;
}
