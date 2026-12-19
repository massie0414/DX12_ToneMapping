#pragma once
// =====================================================================================
//  一人称視点の簡単なカメラ (左手座標系: x 右, y 上, z 奥)
// =====================================================================================

#include <DirectXMath.h>
#include <cmath>

class Camera
{
public:
    DirectX::XMFLOAT3 position = { 0.0f, 1.6f, 0.0f };
    float yaw = 0.0f;   // ラジアン。0 で +Z 方向, 正で +X 側へ回る
    float pitch = 0.0f; // ラジアン。正で上を向く
    float fovY = DirectX::XMConvertToRadians(62.0f);
    float nearZ = 0.03f;
    float farZ = 3000.0f;

    DirectX::XMVECTOR Forward() const
    {
        const float cp = std::cos(pitch);
        return DirectX::XMVectorSet(cp * std::sin(yaw), std::sin(pitch), cp * std::cos(yaw), 0.0f);
    }

    DirectX::XMMATRIX View() const
    {
        return DirectX::XMMatrixLookToLH(DirectX::XMLoadFloat3(&position), Forward(),
                                         DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    }

    // Reversed-Z (手前 = 1, 奥 = 0)。遠景まで深度精度を確保するため near と far を入れ替えて渡す
    DirectX::XMMATRIX Projection(float aspect) const
    {
        return DirectX::XMMatrixPerspectiveFovLH(fovY, aspect, farZ, nearZ);
    }
};
