// =====================================================================================
//  シーンの頂点シェーダー (頂点はすべてワールド座標で格納済み)
// =====================================================================================

#include "Common.hlsli"

struct VSInput
{
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float3 albedo   : COLOR;
    float2 uv       : TEXCOORD;
    uint   material : MATERIAL;
};

SceneVSOutput main(VSInput input)
{
    SceneVSOutput output;
    output.position = mul(float4(input.position, 1.0), viewProj);
    output.worldPos = input.position;
    output.normal = input.normal;
    output.albedo = input.albedo;
    output.uv = input.uv;
    output.material = input.material;
    return output;
}
