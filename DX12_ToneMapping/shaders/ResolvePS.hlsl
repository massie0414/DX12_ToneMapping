// =====================================================================================
//  MSAA リゾルブ
//  HDR のまま単純平均すると、明るい窓と暗い窓枠の境界がトーンマップ後にギザギザに戻ってしまう。
//  そこで「露出後の明るさ」が大きいサンプルほど重みを下げて平均する (Karis の手法)。
// =====================================================================================

#include "Common.hlsli"

Texture2DMS<float4, MSAA_SAMPLES> msaaScene : register(t5);
StructuredBuffer<ExposureData> exposureIn : register(t2);

float4 main(FullscreenVSOutput input) : SV_Target
{
    int2 p = int2(input.position.xy);
    float exposure = exposureIn[0].exposure;

    float3 sum = 0.0;
    float weightSum = 0.0;
    [unroll]
    for (int s = 0; s < MSAA_SAMPLES; ++s)
    {
        float3 c = max(msaaScene.Load(p, s).rgb, 0.0);
        float w = 1.0 / (1.0 + Luminance(c) * exposure);
        sum += c * w;
        weightSum += w;
    }
    return float4(sum / weightSum, 1.0);
}
