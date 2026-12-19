// =====================================================================================
//  自動露出 (目の順応)
//  1. ヒストグラムから、暗い側 lowPercent と明るい側 (1 - highPercent) を除いた画素の
//     平均 log2 輝度を求める (窓の外や真っ黒な影に引っぱられないように)
//  2. 時間をかけて順応させる (明るい所へは速く、暗い所へはゆっくり)
//  3. 露出 = 0.18 / 順応輝度 × 露出補正  (平均的な明るさを中間グレー 0.18 に合わせる)
// =====================================================================================

#include "Common.hlsli"

RWStructuredBuffer<uint> histogram : register(u0);
RWStructuredBuffer<ExposureData> exposureData : register(u1);
RWStructuredBuffer<float> histogramDisplay : register(u2);

groupshared uint gBins[HISTOGRAM_BINS];
groupshared uint gMax;

float BinToLog2(uint bin)
{
    // bin 0 (ほぼ真っ黒) は範囲の下端として扱う
    return histMinLog2 + float(max(bin, 1u) - 1) / float(HISTOGRAM_BINS - 2) * histRangeLog2;
}

[numthreads(HISTOGRAM_BINS, 1, 1)]
void main(uint groupIndex : SV_GroupIndex)
{
    uint count = histogram[groupIndex];
    gBins[groupIndex] = count;
    histogram[groupIndex] = 0; // 次のフレームのためにクリア
    if (groupIndex == 0)
    {
        gMax = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    if (groupIndex > 0)
    {
        InterlockedMax(gMax, count);
    }
    GroupMemoryBarrierWithGroupSync();

    // グラフ表示用 (最大の bin を 1 に正規化。bin 0 は表示しない)
    histogramDisplay[groupIndex] = groupIndex == 0 ? 0.0 : float(count) / max(float(gMax), 1.0);

    if (groupIndex != 0)
    {
        return;
    }

    float total = 0.0;
    [loop]
    for (uint b = 0; b < HISTOGRAM_BINS; ++b)
    {
        total += float(gBins[b]);
    }

    float lowCount = total * lowPercent;
    float highCount = total * highPercent;
    float accumulated = 0.0;
    float sumLog = 0.0;
    float sumWeight = 0.0;
    float lowLog = histMinLog2;
    float highLog = histMinLog2;
    bool lowFound = false;
    bool highFound = false;
    [loop]
    for (uint i = 0; i < HISTOGRAM_BINS; ++i)
    {
        float c = float(gBins[i]);
        float binStart = accumulated;
        float binEnd = accumulated + c;
        float inside = max(0.0, min(binEnd, highCount) - max(binStart, lowCount));
        float l2 = BinToLog2(i);
        sumLog += inside * l2;
        sumWeight += inside;
        if (!lowFound && c > 0.0 && binEnd >= lowCount)
        {
            lowLog = l2;
            lowFound = true;
        }
        if (!highFound && c > 0.0 && binEnd >= highCount)
        {
            highLog = l2;
            highFound = true;
        }
        accumulated = binEnd;
    }

    float averageLog = sumWeight > 0.0 ? sumLog / sumWeight : log2(0.18);
    float target = exp2(averageLog);

    ExposureData previous = exposureData[0];
    float adapted = target;
    if (resetAdaptation == 0 && previous.adaptedLuminance > 0.0 && previous.adaptedLuminance < 1e8)
    {
        float speed = target > previous.adaptedLuminance ? adaptSpeedUp : adaptSpeedDown;
        float k = 1.0 - exp(-deltaTime * speed);
        adapted = exp2(lerp(log2(previous.adaptedLuminance), averageLog, k));
    }

    float exposure = autoExposure != 0 ? 0.18 / max(adapted, 1e-5) * exposureCompensation : manualExposure;
    exposure = clamp(exposure, exp2(-16.0), exp2(16.0));

    ExposureData result;
    result.adaptedLuminance = adapted;
    result.targetLuminance = target;
    result.exposure = exposure;
    result.histogramMax = float(gMax);
    result.lowLuminance = exp2(lowLog);
    result.highLuminance = exp2(highLog);
    result.pixelCount = total;
    result.pad = 0.0;
    exposureData[0] = result;
}
