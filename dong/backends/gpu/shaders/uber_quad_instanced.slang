cbuffer UberQuadBatchUniforms {
    float4 uViewport;
    float4 uTransform[2];
    float4 uClipRects[4];
    float4 uClipRadii;
    float4 uClipMeta; // x=clip_count, y=layer_opacity (default 1.0 when <=0), z=use_opacity_scale
};

struct VSInput {
    float4 iRect   : TEXCOORD0;
    float4 iColor  : TEXCOORD1;
    float4 iParams : TEXCOORD2; // x=material (0=solid, 1=rounded, 2=shadow), y=radius, z=stroke, w=blur
};

struct VSOutput {
    float4 position : SV_Position;
    float2 local : TEXCOORD0;
    nointerpolation float2 size : TEXCOORD1;
    nointerpolation float4 params : TEXCOORD2;
    float4 color : COLOR0;
    float2 pixel : TEXCOORD3;
};

float sdRoundRect(float2 p, float2 halfSize, float rad) {
    float2 q = abs(p) - (halfSize - rad);
    float2 qmax = float2(max(q.x, 0.0), max(q.y, 0.0));
    return length(qmax) + min(max(q.x, q.y), 0.0) - rad;
}

float sdRoundedClip(float2 pt, float4 rc, float rad) {
    float2 halfSize = float2((rc.z - rc.x) * 0.5, (rc.w - rc.y) * 0.5);
    float2 center = float2(rc.x, rc.y) + halfSize;
    return sdRoundRect(pt - center, halfSize, rad);
}

bool discardByClip(float2 px) {
    uint clipCount = (uint)uClipMeta.x;
    for (uint i = 0; i < clipCount; ++i) {
        float rad = uClipRadii[i];
        float4 rc = uClipRects[i];
        if (rad <= 0.0f) {
            if (px.x < rc.x || px.x > rc.z || px.y < rc.y || px.y > rc.w) {
                return true;
            }
            continue;
        }
        if (sdRoundedClip(px, rc, rad) > 0.0f) {
            return true;
        }
    }
    return false;
}

[shader("vertex")]
VSOutput vsMain(uint vertexID : SV_VertexID, VSInput inst) {
    float2 corner;
    if (vertexID == 0) { corner = float2(0.0, 0.0); }
    else if (vertexID == 1) { corner = float2(1.0, 0.0); }
    else if (vertexID == 2) { corner = float2(0.0, 1.0); }
    else { corner = float2(1.0, 1.0); }

    int material = (int)(inst.iParams.x + 0.5);
    float blur = inst.iParams.w;

    float2 rect_pos = inst.iRect.xy;
    float2 rect_size = inst.iRect.zw;
    if (material == 2 && blur > 0.0) {
        rect_pos -= blur;
        rect_size += blur * 2.0;
    }

    float2 pos = rect_pos + corner * rect_size;
    float2 transformed;
    transformed.x = uTransform[0].x * pos.x + uTransform[0].y * pos.y + uTransform[0].z;
    transformed.y = uTransform[1].x * pos.x + uTransform[1].y * pos.y + uTransform[1].z;

    float2 ndc;
    ndc.x = (transformed.x / uViewport.x) * 2.0 - 1.0;
    ndc.y = 1.0 - (transformed.y / uViewport.y) * 2.0;

    float minDim = min(inst.iRect.z, inst.iRect.w);
    float radius = max(0.0, min(inst.iParams.y, minDim * 0.5 - 0.5));
    float stroke = max(0.0, min(inst.iParams.z, minDim * 0.5 - 0.5));

    float4 col = inst.iColor;
    if (uClipMeta.z > 0.5) {
        col.a *= uClipMeta.y;
    }

    VSOutput o;
    o.position = float4(ndc, 0.0, 1.0);
    o.color = col;
    o.pixel = transformed;
    o.size = inst.iRect.zw;
    o.params = float4((float)material, radius, stroke, blur);

    if (material == 2 && blur > 0.0) {
        o.local = (corner * rect_size - blur) / max(inst.iRect.zw, float2(1e-6, 1e-6));
    } else {
        o.local = corner;
    }
    return o;
}

float4 materialRoundedRect(VSOutput input) {
    float2 size = input.size;
    float2 p = (input.local - 0.5) * size;
    float r = input.params.y;
    float stroke = input.params.z;
    float2 halfSize = size * 0.5;

    float distOuter = sdRoundRect(p, halfSize, r);
    float aa = max(fwidth(distOuter), 1e-4);
    float alpha = saturate(0.5 - distOuter / aa);

    if (stroke > 0.0) {
        float2 innerHalf = halfSize - stroke;
        if (innerHalf.x > 0.0 && innerHalf.y > 0.0) {
            float innerR = max(r - stroke, 0.0);
            innerR = min(innerR, min(innerHalf.x, innerHalf.y) - 0.5);
            innerR = max(innerR, 0.0);

            float distInner = sdRoundRect(p, innerHalf, innerR);
            float distRing = max(distOuter, -distInner);
            aa = max(fwidth(distRing), 1e-4);
            alpha = saturate(0.5 - distRing / aa);
        }
    }

    float4 base = input.color;
    base.a *= alpha;
    return base;
}

float4 materialShadow(VSOutput input) {
    float2 size = input.size;
    float2 p = (input.local - 0.5) * size;
    float r = input.params.y;
    float blur = input.params.w;
    float2 halfSize = size * 0.5;

    float dist = sdRoundRect(p, halfSize, r);
    float sigma = max(blur * 0.33333334, 0.5);
    float alpha = 1.0 - smoothstep(-sigma, sigma, dist);

    float4 base = input.color;
    base.a *= alpha;
    return base;
}

[shader("fragment")]
float4 fsMain(VSOutput input) : SV_Target0 {
    if (discardByClip(input.pixel)) {
        discard;
    }

    int material = (int)(input.params.x + 0.5);
    if (material == 0) {
        return input.color;
    }
    if (material == 1) {
        return materialRoundedRect(input);
    }
    if (material == 2) {
        return materialShadow(input);
    }
    return input.color;
}
