// =====================================================================================
//  画面全体を覆う三角形 (頂点バッファ不要)。ポストプロセス・空・UI で共通に使う
// =====================================================================================

#include "Common.hlsli"

FullscreenVSOutput main(uint vertexId : SV_VertexID)
{
    FullscreenVSOutput output;
    float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    // z = 0: Reversed-Z では「いちばん奥」。空は何も描かれていない画素にだけ描かれる
    output.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    output.uv = uv;
    return output;
}
