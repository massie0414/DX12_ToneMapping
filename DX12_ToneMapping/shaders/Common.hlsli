// =====================================================================================
//  全シェーダー共通の定義
//  ※ 定数バッファのレイアウトは src/SharedTypes.h と一致させること
// =====================================================================================

#ifndef COMMON_HLSLI
#define COMMON_HLSLI

// C++ 側 (DirectXMath) の行列をそのまま渡し、mul(v, M) で使う
#pragma pack_matrix(row_major)

#define PI 3.14159265359

#define MAT_PLAIN      0
#define MAT_WOOD_FLOOR 1
#define MAT_FACADE     2
#define MAT_GROUND     3
#define MAT_LAMP_SHADE 4
#define MAT_RUG        5
#define MAT_PAINTING   6
#define MAT_FOLIAGE    7
#define MAT_CURTAIN    8
#define MAT_CERAMIC    9

#define HISTOGRAM_BINS  256
#define MSAA_SAMPLES    4
#define SHADOW_MAP_SIZE 4096

cbuffer FrameConstants : register(b0)
{
    float4x4 viewProj;
    float4x4 invViewProj;
    float4x4 sunViewProj;

    float3 cameraPos;
    float  time;
    float3 sunDir;
    float  sunIlluminance;
    float3 sunColor;
    float  shadowTexel;
    float3 lampPos;
    float  lampIntensity;
    float3 lampColor;
    float  cloudCoverage;
    float3 skyZenith;
    float  sunDiskRadiance;
    float3 skyHorizon;
    float  ambientInterior;
    float3 groundColor;
    float  sunAngularRadius;
    float3 windowRadiance;
    float  pad0;
    float3 patchRadiance;
    float  pad1;
    float4 roomMin;
    float4 roomMax;
    float4 windowQuad[4];
    float4 patchQuad[4];
};

cbuffer PostConstants : register(b1)
{
    uint   op;
    uint   compareOp;
    uint   splitEnabled;
    uint   zebraEnabled;

    float  whitePoint;
    float  manualExposure;
    uint   autoExposure;
    float  exposureCompensation;

    float2 screenSize;
    float  splitX;
    float  deltaTime;

    float  histMinLog2;
    float  histRangeLog2;
    float  adaptSpeedUp;
    float  adaptSpeedDown;

    float  lowPercent;
    float  highPercent;
    uint   resetAdaptation;
    float  postTime;

    float4 graphRect;
    float4 plotRect;
    float2 graphLogRange;
    float  uiScale;
    uint   panelCount;
    float4 panels[4];
};

struct ExposureData
{
    float adaptedLuminance;
    float targetLuminance;
    float exposure;
    float histogramMax;
    float lowLuminance;
    float highLuminance;
    float pixelCount;
    float pad;
};

SamplerState           LinearClamp  : register(s0);
SamplerState           PointClamp   : register(s1);
SamplerComparisonState ShadowSampler : register(s2);

struct FullscreenVSOutput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

struct SceneVSOutput
{
    float4 position : SV_Position;
    float3 worldPos : TEXCOORD1;
    float3 normal   : NORMAL;
    float3 albedo   : COLOR0;
    float2 uv       : TEXCOORD0;
    nointerpolation uint material : MATERIAL;
};

// Rec.709 / sRGB の輝度
float Luminance(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float3 LinearToSrgb(float3 c)
{
    c = saturate(c);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

// 乗算済みアルファの「上に重ねる」合成
float4 Over(float4 top, float4 bottom)
{
    return top + bottom * (1.0 - top.a);
}

float Hash11(float p)
{
    p = frac(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return frac(p);
}

float Hash12(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float ValueNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = Hash12(i);
    float b = Hash12(i + float2(1, 0));
    float c = Hash12(i + float2(0, 1));
    float d = Hash12(i + float2(1, 1));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float Fbm(float2 p, int octaves)
{
    float sum = 0.0;
    float amp = 0.5;
    [loop]
    for (int i = 0; i < octaves; ++i)
    {
        sum += amp * ValueNoise(p);
        p = p * 2.03 + float2(17.1, 9.7);
        amp *= 0.5;
    }
    return sum;
}

float3 SafeNormalize(float3 v)
{
    float len2 = dot(v, v);
    return len2 > 1e-12 ? v * rsqrt(len2) : float3(0, 0, 0);
}

// 空の明るさ (雲と太陽円盤を除いた部分)。空の描画と、ガラス等の映り込みで使う
float3 SkyGradient(float3 dir)
{
    float3 col;
    if (dir.y >= 0.0)
    {
        col = lerp(skyHorizon, skyZenith, pow(saturate(dir.y), 0.5));
    }
    else
    {
        col = lerp(skyHorizon * 0.9, groundColor, saturate(-dir.y * 6.0));
    }
    // 太陽のまわりの光輪 (ミー散乱っぽいもの)
    float mu = saturate(dot(dir, sunDir));
    col += sunColor * (0.35 * pow(mu, 6.0) + 1.6 * pow(mu, 48.0) + 8.0 * pow(mu, 600.0));
    return col;
}

#endif // COMMON_HLSLI
