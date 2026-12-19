// =====================================================================================
//  太陽のシャドウマップ (深度のみ)
// =====================================================================================

#include "Common.hlsli"

struct VSInput
{
    float3 position : POSITION;
};

float4 main(VSInput input) : SV_Position
{
    return mul(float4(input.position, 1.0), sunViewProj);
}
