// =====================================================================================
//  輝度ヒストグラム (自動露出とグラフ表示用)
//  bin 0: ほぼ真っ黒, bin 1-255: log2(輝度) を histMinLog2 .. histMinLog2 + histRangeLog2 で等分
// =====================================================================================

#include "Common.hlsli"

Texture2D<float4> hdrScene : register(t0);
RWStructuredBuffer<uint> histogram : register(u0);

groupshared uint gBins[HISTOGRAM_BINS];

uint LuminanceToBin(float lum)
{
    uint bin = 0;
    if (lum > exp2(histMinLog2)) // NaN もここで bin 0 になる
    {
        float t = saturate((log2(lum) - histMinLog2) / histRangeLog2);
        bin = 1 + (uint)(t * (HISTOGRAM_BINS - 2) + 0.5);
    }
    return bin;
}

[numthreads(16, 16, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID, uint groupIndex : SV_GroupIndex)
{
    gBins[groupIndex] = 0;
    GroupMemoryBarrierWithGroupSync();

    if (dispatchId.x < (uint)screenSize.x && dispatchId.y < (uint)screenSize.y)
    {
        float3 c = hdrScene.Load(int3(dispatchId.xy, 0)).rgb;
        InterlockedAdd(gBins[LuminanceToBin(Luminance(c))], 1);
    }
    GroupMemoryBarrierWithGroupSync();

    uint count = gBins[groupIndex];
    if (count > 0)
    {
        InterlockedAdd(histogram[groupIndex], count);
    }
}
