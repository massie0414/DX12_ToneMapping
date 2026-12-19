// =====================================================================================
//  空: グラデーション + 雲 + 太陽円盤 (HDR)
//  雲は青空の数倍、太陽円盤は数千倍の明るさにして、明部の階調の違いが分かるようにする
// =====================================================================================

#include "Common.hlsli"

float4 main(FullscreenVSOutput input) : SV_Target
{
    float2 ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    float4 world = mul(float4(ndc, 0.5, 1.0), invViewProj);
    float3 dir = normalize(world.xyz / world.w - cameraPos);

    float3 col = SkyGradient(dir);
    float mu = dot(dir, sunDir);

    // ---- 雲 (高さ一定の雲の層に投影した fBm) ----
    float density = 0.0;
    if (dir.y > 0.0)
    {
        float2 uv = dir.xz / (dir.y + 0.08) * 0.9 + float2(time * 0.004, time * 0.0015);
        float n = Fbm(uv * 1.3, 5);
        density = smoothstep(cloudCoverage, cloudCoverage + 0.28, n) * smoothstep(0.0, 0.035, dir.y);
        // 太陽の方向へ少しずらした位置との差で、雲の陰影 (日の当たる側が明るい) を付ける
        float n2 = Fbm(uv * 1.3 + sunDir.xz * 0.08, 5);
        float lit = saturate(0.55 + (n - n2) * 3.5);
        // 日の当たる雲は青空の 2〜4 倍明るい (白色点を上げると雲の陰影が残る)
        float3 cloud = sunColor * (sunIlluminance * 0.14) * lerp(0.35, 1.1, lit) + skyZenith * 0.35;
        cloud += sunColor * (30.0 * pow(saturate(mu), 16.0)) * (1.0 - density * 0.6); // 太陽の近くの縁が光る
        col = lerp(col, cloud, density * 0.92);
    }

    // ---- 太陽円盤 ----
    float cosR = cos(sunAngularRadius);
    float edge = max(fwidth(mu), 1e-6);
    float disk = smoothstep(cosR - edge, cosR + edge, mu);
    col += sunColor * (sunDiskRadiance * disk * (1.0 - density * 0.97));

    return float4(col, 1.0);
}
