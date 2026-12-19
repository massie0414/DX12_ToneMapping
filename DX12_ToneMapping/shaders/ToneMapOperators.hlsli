// =====================================================================================
//  トーンマッピング演算子
//
//  入力 x : 露出を掛けた後のシーン輝度 (リニア, 0 〜 数千)
//  出力   : 表示用のリニア値 (0 〜 1)。最後に sRGB へエンコードする
//  W      : 白色点。「露出後の値がいくつで真っ白 (1.0) になるか」
//           W を大きくするほど明るい部分の階調が残り、小さくするほど早く白飛びする
// =====================================================================================

#ifndef TONEMAP_OPERATORS_HLSLI
#define TONEMAP_OPERATORS_HLSLI

#define TM_LINEAR            0
#define TM_REINHARD          1
#define TM_REINHARD_EXTENDED 2
#define TM_HABLE             3
#define TM_ACES              4
#define TM_LOTTES            5
#define TM_AGX               6

// ---- 0. なし: 1.0 を超えたら単純にクリップ ----
float3 TonemapLinear(float3 x)
{
    return saturate(x);
}

// ---- 1. Reinhard: x / (1 + x)  (どんなに明るくても 1.0 に届かない) ----
float3 TonemapReinhard(float3 x)
{
    return x / (1.0 + x);
}

// ---- 2. Reinhard 拡張: x (1 + x / W^2) / (1 + x)  (x = W でちょうど 1.0) ----
float3 TonemapReinhardExtended(float3 x, float W)
{
    return saturate(x * (1.0 + x / (W * W)) / (1.0 + x));
}

// ---- 3. Hable (Uncharted 2) フィルミック ----
float3 HableCurve(float3 x)
{
    const float A = 0.15; // ショルダーの強さ
    const float B = 0.50; // リニア部分の強さ
    const float C = 0.10; // リニア部分の角度
    const float D = 0.20; // トゥの強さ
    const float E = 0.02; // トゥの分子
    const float F = 0.30; // トゥの分母
    return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
}

float3 TonemapHable(float3 x, float W)
{
    const float exposureBias = 2.0; // 原典 (John Hable) と同じ露出バイアス
    float3 curr = HableCurve(exposureBias * x);
    float3 whiteScale = 1.0 / HableCurve(exposureBias * W).xxx;
    return saturate(curr * whiteScale);
}

// ---- 4. ACES フィルミック (Stephen Hill による RRT + ODT のフィット) ----
static const float3x3 ACESInputMat = {
    { 0.59719, 0.35458, 0.04823 },
    { 0.07600, 0.90834, 0.01566 },
    { 0.02840, 0.13383, 0.83777 }
};
static const float3x3 ACESOutputMat = {
    {  1.60475, -0.53108, -0.07367 },
    { -0.10208,  1.10813, -0.00605 },
    { -0.00327, -0.07276,  1.07602 }
};

float3 RRTAndODTFit(float3 v)
{
    float3 a = v * (v + 0.0245786) - 0.000090537;
    float3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
    return a / b;
}

float3 TonemapACES(float3 x)
{
    float3 c = mul(ACESInputMat, x); // sRGB -> ACES (AP1) 相当
    c = RRTAndODTFit(c);
    c = mul(ACESOutputMat, c);       // -> sRGB
    return saturate(c);
}

// ---- 5. AMD Lottes (中間グレーの出力を固定し、hdrMax = W で 1.0 になる) ----
float3 TonemapLottes(float3 x, float W)
{
    const float a = 1.6;      // コントラスト
    const float d = 0.977;    // ショルダー
    const float midIn = 0.18;
    const float midOut = 0.267;
    const float hdrMax = max(W, 0.5);

    const float ad = a * d;
    const float midInA = pow(midIn, a);
    const float midInAD = pow(midIn, ad);
    const float hdrMaxA = pow(hdrMax, a);
    const float hdrMaxAD = pow(hdrMax, ad);

    const float b = (-midInA + hdrMaxA * midOut) / ((hdrMaxAD - midInAD) * midOut);
    const float c = (hdrMaxAD * midInA - hdrMaxA * midInAD * midOut) / ((hdrMaxAD - midInAD) * midOut);

    x = max(x, 0.0);
    return saturate(pow(x, a) / (pow(x, ad) * b + c));
}

// ---- 6. AgX (Troy Sobotka 考案 / 多項式近似版) ----
float3 AgxContrastApprox(float3 x)
{
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return 15.5 * x4 * x2
         - 40.14 * x4 * x
         + 31.96 * x4
         - 6.868 * x2 * x
         + 0.4298 * x2
         + 0.1191 * x
         - 0.00232;
}

float3 TonemapAgX(float3 x, float W)
{
    // 入力側の変換 (inset): 原色を少し内側へ寄せ、明部で自然に白へ脱色させる
    static const float3x3 agxInset = {
        { 0.842479062253094, 0.0423282422610123, 0.0423756549057051 },
        { 0.0784335999999992, 0.878468636469772, 0.0784336 },
        { 0.0792237451477643, 0.0791661274605434, 0.879142973793104 }
    };
    // 出力側の変換 (outset)
    static const float3x3 agxOutset = {
        { 1.19687900512017, -0.0528968517574562, -0.0529716355144438 },
        { -0.0980208811401368, 1.15190312990417, -0.0980434501171241 },
        { -0.0990297440797205, -0.0989611768448433, 1.15107367264116 }
    };
    const float minEv = -12.47393;            // 中間グレー 0.18 の約 10 段下
    const float maxEv = log2(max(W, 1.0));    // 既定の AgX は 4.026 (= 約 16.3)

    float3 v = mul(max(x, 0.0), agxInset);
    v = clamp(log2(max(v, 1e-10)), minEv, maxEv);
    v = (v - minEv) / (maxEv - minEv);
    v = AgxContrastApprox(v);
    v = mul(saturate(v), agxOutset);
    return saturate(pow(saturate(v), 2.2)); // 表示ガンマ 2.2 で線形へ戻す
}

// ---- 演算子の切り替え ----
float3 ApplyToneMap(uint opIndex, float3 x, float W)
{
    switch (opIndex)
    {
    case TM_REINHARD:          return TonemapReinhard(x);
    case TM_REINHARD_EXTENDED: return TonemapReinhardExtended(x, W);
    case TM_HABLE:             return TonemapHable(x, W);
    case TM_ACES:              return TonemapACES(x);
    case TM_LOTTES:            return TonemapLottes(x, W);
    case TM_AGX:               return TonemapAgX(x, W);
    default:                   return TonemapLinear(x);
    }
}

bool UsesWhitePoint(uint opIndex)
{
    return opIndex == TM_REINHARD_EXTENDED || opIndex == TM_HABLE || opIndex == TM_LOTTES || opIndex == TM_AGX;
}

#endif // TONEMAP_OPERATORS_HLSLI
