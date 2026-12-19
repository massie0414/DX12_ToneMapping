// =====================================================================================
//  HUD: GDI で描いた文字 (黒地に色文字) を、影と半透明パネル付きで重ねる
//  文字の不透明度は「RGB の最大値」から求める (乗算済みアルファとして合成)
// =====================================================================================

#include "Common.hlsli"

Texture2D<float4> hudTexture : register(t4);

float Coverage(float3 c)
{
    return saturate(max(c.r, max(c.g, c.b)) * 1.45);
}

float4 main(FullscreenVSOutput input) : SV_Target
{
    float2 pixel = input.position.xy;
    float4 result = 0.0;

    // 半透明のパネル (角丸)
    [loop]
    for (uint i = 0; i < panelCount; ++i)
    {
        float4 r = panels[i];
        float2 center = (r.xy + r.zw) * 0.5;
        float2 halfSize = (r.zw - r.xy) * 0.5;
        float radius = min(7.0 * uiScale, min(halfSize.x, halfSize.y));
        float2 q = abs(pixel - center) - (halfSize - radius);
        float sd = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
        float a = saturate(0.5 - sd) * 0.66;
        result = Over(float4(0.015, 0.018, 0.024, 1.0) * a, result);
    }

    int2 p = int2(pixel);
    int offset = max(1, (int)round(uiScale));
    float3 text = hudTexture.Load(int3(p, 0)).rgb;
    float3 shadow = hudTexture.Load(int3(p - int2(offset, offset), 0)).rgb;

    result = Over(float4(0.0, 0.0, 0.0, Coverage(shadow) * 0.85), result);
    result = Over(float4(text, Coverage(text)), result);
    return result;
}
