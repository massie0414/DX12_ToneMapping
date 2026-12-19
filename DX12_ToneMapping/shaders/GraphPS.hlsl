// =====================================================================================
//  トーンカーブとヒストグラムのグラフ (画面右下, ビューポートをグラフの矩形に絞って描く)
//  横軸: シーンの輝度 (露出前, log2), 縦軸: 表示値 (sRGB 0..1)
//  ・ヒストグラム: いまの画面にどの明るさの画素がどれだけあるか
//  ・中間グレー (緑): 露出で 0.18 になるシーン輝度
//  ・白色点 (橙): 露出後に W になるシーン輝度 (ここで真っ白になる)
//  ・赤い帯: トーンマップ後に 1.0 に張り付く (白飛びする) 輝度の範囲
// =====================================================================================

#include "Common.hlsli"
#include "ToneMapOperators.hlsli"

StructuredBuffer<ExposureData> exposureIn : register(t2);
StructuredBuffer<float> histogramDisplay : register(t3);

float CurveValue(uint opIndex, float log2L, float exposure)
{
    float x = exp2(log2L) * exposure;
    float3 m = ApplyToneMap(opIndex, x.xxx, whitePoint);
    return LinearToSrgb(Luminance(m).xxx).x;
}

// 太さ widthPx の線でカーブを描く (画素からカーブまでの距離で塗る)
float4 CurveLayer(uint opIndex, float2 local, float4 plot, float exposure, float3 color, float widthPx)
{
    float plotW = plot.z - plot.x;
    float plotH = plot.w - plot.y;
    float dl = (graphLogRange.y - graphLogRange.x) / plotW;
    float l2 = lerp(graphLogRange.x, graphLogRange.y, (local.x - plot.x) / plotW);
    float y0 = CurveValue(opIndex, l2 - dl, exposure);
    float y1 = CurveValue(opIndex, l2, exposure);
    float y2 = CurveValue(opIndex, l2 + dl, exposure);
    float py = plot.w - y1 * plotH;
    float slope = (y2 - y0) * 0.5 * plotH;
    float dist = abs(local.y - py) / sqrt(1.0 + slope * slope);
    float a = saturate(widthPx * 0.5 + 0.5 - dist);
    return float4(color * a, a);
}

float4 VerticalLine(float l2, float markerLog2, float dl, float3 color, float alpha, float widthPx)
{
    float d = abs(l2 - markerLog2) / dl;
    float a = saturate(widthPx * 0.5 + 0.5 - d) * alpha;
    return float4(color * a, a);
}

float4 main(FullscreenVSOutput input) : SV_Target
{
    float2 local = input.position.xy - graphRect.xy;
    float2 size = graphRect.zw;
    float s = uiScale;

    // 角の丸い背景パネル
    float radius = 10.0 * s;
    float2 q = abs(local - size * 0.5) - (size * 0.5 - radius);
    float sd = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
    float panel = saturate(0.5 - sd);
    if (panel <= 0.0)
    {
        return 0.0;
    }
    float4 result = float4(0.030, 0.034, 0.042, 1.0) * (0.82 * panel);
    float border = saturate(1.0 - abs(sd + 0.75)) * panel;
    result = Over(float4(0.30, 0.33, 0.38, 1.0) * (0.55 * border), result);

    float4 plot = plotRect;
    if (any(local < plot.xy - 1.0) || any(local > plot.zw + 1.0))
    {
        return result;
    }

    float exposure = exposureIn[0].exposure;
    float plotW = plot.z - plot.x;
    float plotH = plot.w - plot.y;
    float dl = (graphLogRange.y - graphLogRange.x) / plotW; // 1 画素あたりの log2 輝度
    float l2 = lerp(graphLogRange.x, graphLogRange.y, (local.x - plot.x) / plotW);
    float yv = (plot.w - local.y) / plotH;
    bool inside = all(local >= plot.xy) && all(local <= plot.zw);

    if (inside)
    {
        result = Over(float4(0.06, 0.065, 0.08, 1.0) * 0.6, result);

        // 白飛びする輝度の範囲
        float3 mappedHere = ApplyToneMap(op, (exp2(l2) * exposure).xxx, whitePoint);
        if (max(mappedHere.r, max(mappedHere.g, mappedHere.b)) >= 0.995)
        {
            result = Over(float4(1.0, 0.35, 0.47, 1.0) * 0.16, result);
        }

        // ヒストグラム (小さい山も見えるよう平方根で表示)
        float binF = 1.0 + round(saturate((l2 - histMinLog2) / histRangeLog2) * (HISTOGRAM_BINS - 2));
        float h = sqrt(histogramDisplay[(uint)binF]) * 0.92;
        if (yv <= h)
        {
            result = Over(float4(0.55, 0.65, 0.80, 1.0) * 0.42, result);
        }

        // 目盛り線 (2 EV ごと, 4 EV ごとに濃く) と 0 / 0.5 / 1.0 の水平線
        float d2 = abs(l2 - 2.0 * round(l2 / 2.0)) / dl;
        float d4 = abs(l2 - 4.0 * round(l2 / 4.0)) / dl;
        float grid = max(saturate(1.0 - d2) * 0.10, saturate(1.0 - d4) * 0.22);
        float dy = min(min(abs(yv), abs(yv - 0.5)), abs(yv - 1.0)) * plotH;
        grid = max(grid, saturate(1.0 - dy) * 0.22);
        result = Over(float4(1.0, 1.0, 1.0, 1.0) * grid, result);
    }

    // 中間グレーと白色点のマーカー
    result = Over(VerticalLine(l2, log2(0.18 / exposure), dl, float3(0.47, 0.90, 0.55), 0.9, 1.6 * s), result);
    if (UsesWhitePoint(op))
    {
        result = Over(VerticalLine(l2, log2(whitePoint / exposure), dl, float3(1.0, 0.63, 0.27), 0.95, 1.6 * s), result);
    }

    // トーンカーブ (比較が有効なら左側の演算子も重ねる)
    if (splitEnabled != 0 && compareOp != op)
    {
        result = Over(CurveLayer(compareOp, local, plot, exposure, float3(0.43, 0.82, 1.0), 2.0 * s), result);
    }
    result = Over(CurveLayer(op, local, plot, exposure, float3(1.0, 0.84, 0.35), 2.4 * s), result);

    return result * panel;
}
