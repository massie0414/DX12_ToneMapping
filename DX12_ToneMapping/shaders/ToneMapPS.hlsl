// =====================================================================================
//  トーンマッピング: HDR シーン × 露出 -> トーンカーブ -> sRGB
//  左右比較が有効なら、分割線の左側は比較用の演算子で表示する
// =====================================================================================

#include "Common.hlsli"
#include "ToneMapOperators.hlsli"

Texture2D<float4> hdrScene : register(t0);
StructuredBuffer<ExposureData> exposureIn : register(t2);

float4 main(FullscreenVSOutput input) : SV_Target
{
    float2 pixel = input.position.xy;
    float3 hdr = hdrScene.Load(int3(pixel, 0)).rgb;
    float3 x = hdr * exposureIn[0].exposure;

    uint useOp = (splitEnabled != 0 && pixel.x < splitX) ? compareOp : op;
    float3 mapped = ApplyToneMap(useOp, x, whitePoint);

    // 白飛び (どれかの色成分が 1.0 に張り付いた所) をしま模様で表示
    if (zebraEnabled != 0 && max(mapped.r, max(mapped.g, mapped.b)) >= 0.995)
    {
        float stripe = frac((pixel.x + pixel.y) / (9.0 * uiScale) - postTime * 1.5);
        mapped = lerp(mapped, stripe < 0.5 ? float3(1.0, 0.08, 0.35) : float3(0.15, 0.0, 0.05), 0.75);
    }

    float3 srgb = LinearToSrgb(mapped);

    // 分割線
    if (splitEnabled != 0)
    {
        float d = abs(pixel.x + 0.5 - splitX);
        float lineMask = saturate(1.5 * uiScale - d);
        srgb = lerp(srgb, float3(1.0, 1.0, 1.0), lineMask * 0.9);
    }

    // 8bit 出力のバンディングを抑える微小なディザ
    srgb += (Hash12(pixel) - 0.5) / 255.0;
    return float4(srgb, 1.0);
}
