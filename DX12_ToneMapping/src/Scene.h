#pragma once
// =====================================================================================
//  シーン (薄暗い部屋 + 窓の外の明るい屋外) のジオメトリ生成
// =====================================================================================

#include <DirectXMath.h>
#include <cstdint>
#include <vector>

struct Vertex
{
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT3 normal;
    DirectX::XMFLOAT3 albedo;
    DirectX::XMFLOAT2 uv;
    uint32_t material;
};
static_assert(sizeof(Vertex) == 48, "Vertex layout mismatch");

// マテリアル (シェーダー側で手続き的に模様を付ける)。Common.hlsli の MAT_* と一致させる
enum MaterialId : uint32_t
{
    MAT_PLAIN = 0,
    MAT_WOOD_FLOOR = 1,
    MAT_FACADE = 2,
    MAT_GROUND = 3,
    MAT_LAMP_SHADE = 4,
    MAT_RUG = 5,
    MAT_PAINTING = 6,
    MAT_FOLIAGE = 7,
    MAT_CURTAIN = 8,
    MAT_CERAMIC = 9, // つやのある陶器 (太陽と窓のハイライトが出る)
};

struct SceneData
{
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};

// 部屋の寸法 (シェーダー定数や影の計算でも使う)
namespace SceneLayout
{
constexpr float RoomMinX = -3.0f;
constexpr float RoomMaxX = 3.0f;
constexpr float RoomMinZ = -3.5f;
constexpr float RoomMaxZ = 3.5f; // 窓のある壁の内側の面
constexpr float RoomHeight = 2.7f;
constexpr float WallThickness = 0.2f;

constexpr float WindowMinX = -1.5f;
constexpr float WindowMaxX = 1.5f;
constexpr float WindowMinY = 0.7f;
constexpr float WindowMaxY = 2.3f;

constexpr float GroundY = -0.4f; // 屋外の地面 (室内の床より少し低い)

constexpr float LampX = -2.5f;
constexpr float LampZ = -1.05f;
constexpr float LampBulbY = 1.55f;
} // namespace SceneLayout

SceneData BuildScene();
