// =====================================================================================
//  シーンのピクセルシェーダー: HDR (物理的な明るさの比率) でライティングする
//
//  ・屋外: 太陽 (シャドウマップ) + 空と地面からの環境光 + 大気のかすみ
//  ・室内: 窓から差し込む太陽 (シャドウマップ) + 窓 (空) を面光源とした照明
//          + 床の日だまりからの照り返し (面光源) + フロアランプ + わずかな環境光
//  面光源は「多角形の放射照度」を解析的に計算する (地平線クリップつき)。
//  室内と屋外の明るさの差は数十〜数百倍あり、これをトーンマッピングで画面に収める。
// =====================================================================================

#include "Common.hlsli"

Texture2D<float> shadowMap : register(t1);

// ---- 室内の家具による遮蔽 (窓・日だまりの面光源と、床の映り込みに対する簡易な影) ----
#define OCCLUDER_COUNT 4
static const float3 kOccluderMin[OCCLUDER_COUNT] = {
    float3(-1.25, 0.42, 1.65),  // ローテーブルの天板
    float3(-2.98, 0.00, -0.40), // ソファの座面
    float3(-2.98, 0.40, -0.40), // ソファの背もたれ
    float3(-2.95, 0.00, 3.12),  // 本棚
};
static const float3 kOccluderMax[OCCLUDER_COUNT] = {
    float3(-0.25, 0.46, 2.35),
    float3(-2.10, 0.50, 1.90),
    float3(-2.76, 0.86, 1.90),
    float3(-2.08, 2.05, 3.50),
};

// 線分 ro -> ro + rd (t = 0..1) が家具の箱に当たるか
bool SegmentBlocked(float3 ro, float3 rd)
{
    float3 inv = 1.0 / (rd + (abs(rd) < 1e-6) * 1e-6);
    bool blocked = false;
    [unroll]
    for (uint i = 0; i < OCCLUDER_COUNT; ++i)
    {
        float3 t0 = (kOccluderMin[i] - ro) * inv;
        float3 t1 = (kOccluderMax[i] - ro) * inv;
        float3 tn = min(t0, t1);
        float3 tf = max(t0, t1);
        float tNear = max(max(tn.x, tn.y), max(tn.z, 0.0));
        float tFar = min(min(tf.x, tf.y), min(tf.z, 1.0));
        blocked = blocked || (tNear < tFar);
    }
    return blocked;
}

// 窓のうちローテーブルの天板に遮られずに見える割合 (4x4 点で調べる)。
// テーブルの下の床が窓の光の影になるようにする (天板より低い所だけ)
float TableVisibility(float3 P, float3 N)
{
    float visible = 1.0;
    if (P.y < kOccluderMax[0].y)
    {
        float3 ro = P + N * 0.01;
        float3 c0 = windowQuad[0].xyz;
        float3 c1 = windowQuad[1].xyz;
        float3 c2 = windowQuad[2].xyz;
        float3 c3 = windowQuad[3].xyz;
        float count = 0.0;
        [unroll]
        for (uint k = 0; k < 16; ++k)
        {
            float2 st = (float2(k % 4, k / 4) + 0.5) / 4.0;
            float3 target = lerp(lerp(c0, c1, st.x), lerp(c3, c2, st.x), st.y);
            float3 rd = target - ro;
            float3 inv = 1.0 / (rd + (abs(rd) < 1e-6) * 1e-6);
            float3 t0 = (kOccluderMin[0] - ro) * inv;
            float3 t1 = (kOccluderMax[0] - ro) * inv;
            float3 tn = min(t0, t1);
            float3 tf = max(t0, t1);
            float tNear = max(max(tn.x, tn.y), max(tn.z, 0.0));
            float tFar = min(min(tf.x, tf.y), min(tf.z, 1.0));
            count += tNear < tFar ? 0.0 : 1.0;
        }
        visible = count / 16.0;
    }
    return visible;
}

// ---- 多角形光源の放射照度 (Lambert 面) ----
// 辺 v1 -> v2 の寄与: cross(v1, v2) * θ / (2π sinθ)  (acos を使わない近似, Heitz 2016)
float3 IntegrateEdgeVec(float3 v1, float3 v2)
{
    float x = dot(v1, v2);
    float y = abs(x);
    float a = 0.8543985 + (0.4965155 + 0.0145206 * y) * y;
    float b = 3.4175940 + (4.1616724 + y) * y;
    float v = a / b;
    float thetaSinTheta = (x > 0.0) ? v : 0.5 * rsqrt(max(1.0 - x * x, 1e-7)) - v;
    return cross(v1, v2) * thetaSinTheta;
}

// 四角形 (光る面の側から見て時計回りの順) の形態係数 0..1。放射照度 E = π L × 形態係数
// 受光面の地平線より下に回り込んだ部分は切り取ってから積分する
float QuadFormFactor(float3 P, float3 N, float3 c0, float3 c1, float3 c2, float3 c3)
{
    float3 q[4] = { c0 - P, c1 - P, c2 - P, c3 - P };
    float3 poly[6];
    uint n = 0;
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        float3 a = q[i];
        float3 b = q[(i + 1) & 3];
        float da = dot(N, a);
        float db = dot(N, b);
        if (da >= 0.0 && n < 6)
        {
            poly[n] = a;
            n++;
        }
        if ((da >= 0.0) != (db >= 0.0) && n < 6)
        {
            poly[n] = a + (b - a) * (da / (da - db));
            n++;
        }
    }
    float3 sum = 0.0;
    if (n >= 3)
    {
        [loop]
        for (uint k = 0; k < n; ++k)
        {
            float3 v1 = SafeNormalize(poly[k]);
            float3 v2 = SafeNormalize(poly[(k + 1) % n]);
            sum += IntegrateEdgeVec(v1, v2);
        }
    }
    return max(dot(N, sum), 0.0);
}

// ---- 太陽の影 (3x3 PCF) ----
float SunShadow(float3 P, float3 N)
{
    float3 offsetP = P + N * (shadowTexel * 2.0);
    float4 sp = mul(float4(offsetP, 1.0), sunViewProj);
    float3 ndc = sp.xyz / sp.w;
    float2 uv = ndc.xy * float2(0.5, -0.5) + 0.5;
    float lit = 1.0; // シャドウマップの範囲外 (遠景) は日なた扱い
    if (all(uv >= 0.0) && all(uv <= 1.0) && ndc.z <= 1.0)
    {
        float depth = ndc.z - 0.00004;
        const float texel = 1.0 / SHADOW_MAP_SIZE;
        float sum = 0.0;
        [unroll]
        for (int y = -1; y <= 1; ++y)
        {
            [unroll]
            for (int x = -1; x <= 1; ++x)
            {
                sum += shadowMap.SampleCmpLevelZero(ShadowSampler, uv + float2(x, y) * texel, depth);
            }
        }
        lit = sum / 9.0;
    }
    return lit;
}

// 部屋の隅ほど暗くする簡易アンビエントオクルージョン
float RoomAO(float3 P, float3 N)
{
    float d[6] = { P.x - roomMin.x, roomMax.x - P.x, P.y - roomMin.y, roomMax.y - P.y, P.z - roomMin.z, roomMax.z - P.z };
    float3 planeN[6] = { float3(1, 0, 0), float3(-1, 0, 0), float3(0, 1, 0), float3(0, -1, 0), float3(0, 0, 1), float3(0, 0, -1) };
    float ao = 1.0;
    [unroll]
    for (uint i = 0; i < 6; ++i)
    {
        ao *= 1.0 - 0.38 * (1.0 - abs(dot(N, planeN[i]))) * exp(-max(d[i], 0.0) / 0.32);
    }
    return ao;
}

float FresnelSchlick(float cosTheta, float f0)
{
    return f0 + (1.0 - f0) * pow(1.0 - saturate(cosTheta), 5.0);
}

// 床などに映る窓 (少しぼけた鏡面反射)
float3 WindowReflection(float3 P, float3 N, float3 V, float roughness, float f0)
{
    float3 R = reflect(-V, N);
    float3 reflection = 0.0;
    if (R.z > 1e-3)
    {
        float t = (roomMax.z - P.z) / R.z;
        float3 H = P + R * t;
        float blur = max(t * roughness, 0.005);
        float blurY = blur * 2.5; // 斜めから見た反射は視線方向に伸びる
        float2 wMin = windowQuad[0].xy;
        float2 wMax = windowQuad[2].xy;
        float mx = smoothstep(wMin.x - blur, wMin.x + blur, H.x) * (1.0 - smoothstep(wMax.x - blur, wMax.x + blur, H.x));
        float my = smoothstep(wMin.y - blurY, wMin.y + blurY, H.y) * (1.0 - smoothstep(wMax.y - blurY, wMax.y + blurY, H.y));
        if (mx * my > 0.0 && !SegmentBlocked(P + N * 0.01, H - P))
        {
            reflection = FresnelSchlick(dot(N, V), f0) * windowRadiance * (mx * my);
        }
    }
    return reflection;
}

// 環境光 (室内の多重反射をまとめた近似)
float3 InteriorAmbient(float3 N)
{
    float level = 0.20 * Luminance(windowRadiance) + 0.05 * Luminance(patchRadiance) + 0.04 * lampIntensity;
    return ambientInterior * level * (0.75 + 0.25 * N.y) * float3(1.0, 0.97, 0.93);
}

// 室内の照明 (戻り値: 拡散反射の放射照度 / π, つまりアルベドを掛ける前の値)
float3 InteriorIrradiance(float3 P, float3 N, float shadow, bool useAO)
{
    float3 E = sunColor * (sunIlluminance * saturate(dot(N, sunDir)) * shadow);

    // 窓 (空と屋外の景色) からの光
    float ffWindow = QuadFormFactor(P, N, windowQuad[0].xyz, windowQuad[1].xyz, windowQuad[2].xyz, windowQuad[3].xyz);
    if (ffWindow > 0.0)
    {
        ffWindow *= TableVisibility(P, N);
    }
    E += PI * windowRadiance * ffWindow;

    float ao = useAO ? RoomAO(P, N) : 1.0;

    // 床の日だまりからの照り返し (天井や壁が明るくなる)
    if (dot(patchRadiance, 1.0) > 0.0)
    {
        float ffPatch = QuadFormFactor(P, N, patchQuad[0].xyz, patchQuad[1].xyz, patchQuad[2].xyz, patchQuad[3].xyz);
        E += PI * patchRadiance * ffPatch * lerp(1.0, ao, 0.5);
    }

    // フロアランプ (傘があるので横方向は少し暗い)
    if (lampIntensity > 0.0)
    {
        float3 toLamp = lampPos - P;
        float d2 = max(dot(toLamp, toLamp), 0.04);
        float3 L = toLamp * rsqrt(d2);
        float shade = lerp(0.35, 1.0, smoothstep(0.25, 0.75, abs(L.y)));
        E += lampColor * (lampIntensity * saturate(dot(N, L)) * shade / d2);
    }

    return E / PI + InteriorAmbient(N) * ao;
}

// 屋外の照明 (アルベドを掛ける前の値)
// occlusion: 環境光の遮蔽 (木の葉の茂みの内側は暗い)
float3 ExteriorIrradiance(float3 N, float shadow, float occlusion)
{
    float3 sun = sunColor * (sunIlluminance * saturate(dot(N, sunDir)) * shadow);
    float3 skyAverage = 0.5 * (skyZenith + skyHorizon);
    float3 hemisphere = lerp(groundColor, skyAverage, 0.5 + 0.5 * N.y);
    return sun / PI + hemisphere * occlusion;
}

float4 main(SceneVSOutput input) : SV_Target
{
    float3 P = input.worldPos;
    float3 N = normalize(input.normal);
    float3 V = SafeNormalize(cameraPos - P);

    // 模様のアンチエイリアス用に、分岐の前で画素の大きさ (ワールド単位) を求めておく
    float3 dPdx = ddx(P);
    float3 dPdy = ddy(P);
    float footprint = max(length(dPdx), length(dPdy)) + 1e-5;

    float3 albedo = input.albedo;
    float3 emissive = 0.0;
    float glossRoughness = -1.0; // >= 0 なら窓の映り込みを足す
    float glossF0 = 0.04;
    float sunSpecular = 0.0;     // 陶器: 太陽の鏡面反射の強さ
    float translucency = 0.0;    // 葉: 逆光で透ける光
    uint material = input.material;

    // ---------------------------------------------------------------- マテリアル
    if (material == MAT_WOOD_FLOOR)
    {
        if (N.y > 0.5)
        {
            // フローリング: 幅 16cm, 長さ 1.4m の板を互い違いに並べる
            const float plankW = 0.16;
            const float plankL = 1.4;
            float row = floor(P.x / plankW);
            float along = P.z + Hash11(row * 3.17 + 0.5) * plankL;
            float seg = floor(along / plankL);
            float id = Hash12(float2(row, seg));
            float grain = 0.6 * ValueNoise(float2(P.x * 60.0, along * 3.0) + id * 17.0) +
                          0.4 * ValueNoise(float2(P.x * 180.0, along * 0.8) + id * 5.0);
            grain = lerp(grain, 0.5, saturate(footprint * 120.0 - 0.3));
            albedo *= lerp(0.86, 1.10, id) * lerp(0.74, 1.14, grain);

            float fx = frac(P.x / plankW);
            float fz = frac(along / plankL);
            float seamDist = min(min(fx, 1.0 - fx) * plankW, min(fz, 1.0 - fz) * plankL);
            float seam = saturate((seamDist - 0.0012) / footprint + 0.5);
            seam = lerp(seam, 0.97, saturate(footprint * 150.0 - 0.5));
            albedo *= lerp(0.40, 1.0, seam);
            glossRoughness = 0.10;
            glossF0 = 0.03;
        }
    }
    else if (material == MAT_FACADE)
    {
        if (abs(N.y) > 0.5)
        {
            albedo *= 0.55; // 屋上
        }
        else
        {
            // ビルの窓: 幅 3.2m x 高さ 3.1m ごとに 1 つ。遠くでは平均の色へ溶かす
            bool faceZ = abs(N.z) > 0.5;
            float h = faceZ ? P.x : P.z;
            float dh = faceZ ? abs(dPdx.x) + abs(dPdy.x) : abs(dPdx.z) + abs(dPdy.z);
            float dv = abs(dPdx.y) + abs(dPdy.y);
            float2 q = float2(h / 3.2, (P.y + 0.6) / 3.1);
            float2 f = frac(q);
            float2 fw = max(float2(dh / 3.2, dv / 3.1), 1e-4);
            float wx = saturate(min(f.x - 0.22, 0.78 - f.x) / fw.x + 0.5);
            float wy = saturate(min(f.y - 0.25, 0.80 - f.y) / fw.y + 0.5);
            float windowMask = wx * wy;
            windowMask = lerp(windowMask, 0.56 * 0.55, saturate(max(fw.x, fw.y) * 2.0 - 0.5));

            float2 cell = floor(q);
            float blind = Hash12(cell + float2(faceZ ? 13.0 : 71.0, floor(P.x + P.z) * 0.001));
            float3 glass = float3(0.035, 0.045, 0.06) * lerp(0.6, 2.2, blind);
            float3 R = reflect(-V, N);
            float3 reflection = FresnelSchlick(dot(N, V), 0.06) * SkyGradient(R) * 0.8;
            albedo = lerp(albedo, glass, windowMask);
            emissive += reflection * windowMask;
        }
    }
    else if (material == MAT_GROUND)
    {
        if (P.z < 8.5 && abs(P.x) < 7.0)
        {
            // テラスの石畳 (60cm 角)
            float2 q = P.xz / 0.6;
            float2 f = frac(q);
            float jointDist = min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)) * 0.6;
            float joint = saturate((jointDist - 0.008) / footprint + 0.5);
            joint = lerp(joint, 0.95, saturate(footprint * 40.0 - 0.5));
            float id = Hash12(floor(q));
            albedo = float3(0.42, 0.40, 0.37) * lerp(0.82, 1.12, id) * lerp(0.55, 1.0, joint);
        }
        else
        {
            // 芝生
            float n = Fbm(P.xz * 0.35, 4);
            float detail = lerp(ValueNoise(P.xz * 7.0), 0.5, saturate(footprint * 6.0));
            albedo = float3(0.085, 0.15, 0.045) * (0.65 + 0.7 * n) * (0.85 + 0.3 * detail);
        }
    }
    else if (material == MAT_LAMP_SHADE)
    {
        // 光を透かす布の傘: 内側の電球で光る (上下の開口部はより明るい)
        float strength = abs(N.y) > 0.5 ? 1.8 : 0.9;
        emissive += lampColor * lampIntensity * strength;
    }
    else if (material == MAT_RUG)
    {
        float2 r = float2((P.x + 2.0) / 2.6, (P.z - 0.3) / 2.4);
        float edge = min(min(r.x, 1.0 - r.x) * 2.6, min(r.y, 1.0 - r.y) * 2.4);
        float3 cream = float3(0.72, 0.62, 0.42);
        float3 navy = float3(0.10, 0.14, 0.28);
        float band = smoothstep(0.055, 0.065, edge) * (1.0 - smoothstep(0.155, 0.165, edge));
        float2 c = abs(r - 0.5) * float2(2.6, 2.4);
        float diamond = 1.0 - smoothstep(0.55, 0.57, c.x + c.y);
        float inner = 1.0 - smoothstep(0.30, 0.32, c.x + c.y);
        albedo = lerp(albedo, cream, band);
        albedo = lerp(albedo, navy, saturate(diamond - inner));
        albedo = lerp(albedo, cream * 0.9, inner);
        float fiber = lerp(ValueNoise(P.xz * 220.0), 0.5, saturate(footprint * 300.0 - 0.5));
        albedo *= 0.86 + 0.28 * fiber;
    }
    else if (material == MAT_PAINTING)
    {
        // 色面の抽象画 (横長のキャンバス)
        float2 c = float2((P.z - 0.16) / 1.18, (P.y - 1.16) / 0.68);
        float3 base = float3(0.50, 0.17, 0.09);
        float3 top = float3(0.30, 0.05, 0.05);
        float3 bottom = float3(0.80, 0.40, 0.09);
        float noise = ValueNoise(c * float2(30.0, 9.0));
        float soft = 0.025;
        float r1 = smoothstep(0.07 - soft, 0.07 + soft, c.x) * (1.0 - smoothstep(0.93 - soft, 0.93 + soft, c.x)) *
                   smoothstep(0.53 - soft, 0.53 + soft, c.y + noise * 0.02) * (1.0 - smoothstep(0.91 - soft, 0.91 + soft, c.y));
        float r2 = smoothstep(0.07 - soft, 0.07 + soft, c.x) * (1.0 - smoothstep(0.93 - soft, 0.93 + soft, c.x)) *
                   smoothstep(0.09 - soft, 0.09 + soft, c.y) * (1.0 - smoothstep(0.46 - soft, 0.46 + soft, c.y + noise * 0.02));
        albedo = lerp(base, top, r1);
        albedo = lerp(albedo, bottom, r2);
        albedo *= 0.9 + 0.2 * noise;
    }
    else if (material == MAT_FOLIAGE)
    {
        float n = Fbm(P.xz * 5.0 + P.y * 3.1, 3);
        n = lerp(n, 0.5, saturate(footprint * 8.0 - 0.3));
        albedo *= 0.55 + 0.9 * n;
        translucency = 0.35;
    }
    else if (material == MAT_CURTAIN)
    {
        albedo *= 0.80 + 0.20 * (0.5 + 0.5 * sin(P.x * 55.0));
        emissive += albedo * windowRadiance * 0.05; // 窓の光が少し透ける
    }
    else if (material == MAT_CERAMIC)
    {
        sunSpecular = 1.0;
        glossRoughness = 0.015;
        glossF0 = 0.05;
    }

    // ---------------------------------------------------------------- ライティング
    float shadow = SunShadow(P, N);

    const float eps = 0.02;
    bool interior = all(P > roomMin.xyz - eps) && all(P < roomMax.xyz + eps);
    bool inOpening = P.x > windowQuad[0].x - eps && P.x < windowQuad[2].x + eps &&
                     P.y > windowQuad[0].y - eps && P.y < windowQuad[2].y + eps;
    bool windowZone = !interior && inOpening && P.z < roomMax.w + eps;

    float3 color;
    if (interior || windowZone)
    {
        float3 irradiance = InteriorIrradiance(P, N, shadow, interior);
        if (windowZone)
        {
            // 窓の開口部 (壁の厚みの部分): 外に近いほど空がよく見える
            float t = saturate((P.z - roomMax.z) / (roomMax.w - roomMax.z));
            float openness = saturate(0.5 + 0.5 * N.z) * lerp(0.35, 0.75, t) + 0.05;
            float3 skyAverage = 0.5 * (skyZenith + skyHorizon);
            irradiance += lerp(groundColor, skyAverage, 0.5 + 0.5 * N.y) * openness;
        }
        color = albedo * irradiance;
        if (glossRoughness >= 0.0)
        {
            color += WindowReflection(P, N, V, glossRoughness, glossF0);
        }
    }
    else
    {
        color = albedo * ExteriorIrradiance(N, shadow, translucency > 0.0 ? 0.45 : 1.0);
        if (translucency > 0.0)
        {
            // 逆光の葉が透ける
            color += albedo * sunColor * (sunIlluminance / PI * translucency * saturate(-dot(N, sunDir)) * (0.3 + 0.7 * shadow));
        }
    }

    if (sunSpecular > 0.0)
    {
        // 太陽の鏡面ハイライト (正規化 Blinn-Phong)。日なたの陶器は非常に明るくなる
        float3 H = SafeNormalize(sunDir + V);
        const float power = 600.0;
        float nh = saturate(dot(N, H));
        float nl = saturate(dot(N, sunDir));
        float spec = (power + 8.0) / (8.0 * PI) * pow(nh, power) * FresnelSchlick(dot(H, V), glossF0);
        color += sunColor * (sunIlluminance * nl * shadow * spec * sunSpecular);
    }

    color += emissive;

    if (!(interior || windowZone))
    {
        // 遠景の大気のかすみ
        float dist = length(P - cameraPos);
        float haze = 1.0 - exp(-dist * 0.0016);
        color = lerp(color, skyHorizon * 0.92, haze);
    }

    return float4(max(color, 0.0), 1.0);
}
