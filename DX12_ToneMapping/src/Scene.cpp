// =====================================================================================
//  シーンのジオメトリ生成
//  ・室内: 床 / 壁 / 天井 / 窓枠 / 家具 (ソファ・本棚・ローテーブル・フロアランプ等)
//  ・屋外: 地面 / 生け垣 / 木 / 遠景の街並み
//  すべてワールド座標で 1 つの頂点バッファ・インデックスバッファにまとめる。
// =====================================================================================

#include "Scene.h"

#include <cmath>
#include <utility>

using namespace DirectX;

namespace
{
XMFLOAT3 Sub(const XMFLOAT3& a, const XMFLOAT3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
XMFLOAT3 Cross(const XMFLOAT3& a, const XMFLOAT3& b)
{
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
float Dot(const XMFLOAT3& a, const XMFLOAT3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
XMFLOAT3 Scale(const XMFLOAT3& a, float s) { return { a.x * s, a.y * s, a.z * s }; }

class MeshBuilder
{
public:
    explicit MeshBuilder(SceneData& data) : m_data(data) {}

    uint32_t AddVertex(const XMFLOAT3& p, const XMFLOAT3& n, const XMFLOAT3& albedo, const XMFLOAT2& uv,
                       uint32_t material)
    {
        m_data.vertices.push_back({ p, n, albedo, uv, material });
        return static_cast<uint32_t>(m_data.vertices.size() - 1);
    }

    // refNormal 側から見て時計回り (= D3D の既定の表面) になるように三角形を追加する
    void AddTriangle(uint32_t i0, uint32_t i1, uint32_t i2, const XMFLOAT3& refNormal)
    {
        const XMFLOAT3& p0 = m_data.vertices[i0].position;
        const XMFLOAT3& p1 = m_data.vertices[i1].position;
        const XMFLOAT3& p2 = m_data.vertices[i2].position;
        const XMFLOAT3 n = Cross(Sub(p1, p0), Sub(p2, p0));
        if (Dot(n, refNormal) < 0.0f)
        {
            std::swap(i1, i2);
        }
        m_data.indices.push_back(i0);
        m_data.indices.push_back(i1);
        m_data.indices.push_back(i2);
    }

    // a -> b -> c -> d は四角形の外周順に並べる
    void AddQuad(const XMFLOAT3& a, const XMFLOAT3& b, const XMFLOAT3& c, const XMFLOAT3& d, const XMFLOAT3& n,
                 const XMFLOAT3& albedo, uint32_t material)
    {
        const uint32_t i0 = AddVertex(a, n, albedo, { 0.0f, 0.0f }, material);
        const uint32_t i1 = AddVertex(b, n, albedo, { 1.0f, 0.0f }, material);
        const uint32_t i2 = AddVertex(c, n, albedo, { 1.0f, 1.0f }, material);
        const uint32_t i3 = AddVertex(d, n, albedo, { 0.0f, 1.0f }, material);
        AddTriangle(i0, i1, i2, n);
        AddTriangle(i0, i2, i3, n);
    }

    void AddBox(const XMFLOAT3& mn, const XMFLOAT3& mx, const XMFLOAT3& albedo, uint32_t material)
    {
        // +X / -X
        AddQuad({ mx.x, mn.y, mn.z }, { mx.x, mx.y, mn.z }, { mx.x, mx.y, mx.z }, { mx.x, mn.y, mx.z }, { 1, 0, 0 },
                albedo, material);
        AddQuad({ mn.x, mn.y, mn.z }, { mn.x, mx.y, mn.z }, { mn.x, mx.y, mx.z }, { mn.x, mn.y, mx.z }, { -1, 0, 0 },
                albedo, material);
        // +Y / -Y
        AddQuad({ mn.x, mx.y, mn.z }, { mn.x, mx.y, mx.z }, { mx.x, mx.y, mx.z }, { mx.x, mx.y, mn.z }, { 0, 1, 0 },
                albedo, material);
        AddQuad({ mn.x, mn.y, mn.z }, { mn.x, mn.y, mx.z }, { mx.x, mn.y, mx.z }, { mx.x, mn.y, mn.z }, { 0, -1, 0 },
                albedo, material);
        // +Z / -Z
        AddQuad({ mn.x, mn.y, mx.z }, { mx.x, mn.y, mx.z }, { mx.x, mx.y, mx.z }, { mn.x, mx.y, mx.z }, { 0, 0, 1 },
                albedo, material);
        AddQuad({ mn.x, mn.y, mn.z }, { mx.x, mn.y, mn.z }, { mx.x, mx.y, mn.z }, { mn.x, mx.y, mn.z }, { 0, 0, -1 },
                albedo, material);
    }

    void AddSphere(const XMFLOAT3& c, float r, const XMFLOAT3& albedo, uint32_t material, int slices = 32,
                   int stacks = 16)
    {
        const uint32_t base = static_cast<uint32_t>(m_data.vertices.size());
        for (int i = 0; i <= stacks; ++i)
        {
            const float v = static_cast<float>(i) / stacks;
            const float phi = XM_PI * v;
            for (int j = 0; j <= slices; ++j)
            {
                const float u = static_cast<float>(j) / slices;
                const float theta = XM_2PI * u;
                const XMFLOAT3 n = { std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta) };
                AddVertex({ c.x + r * n.x, c.y + r * n.y, c.z + r * n.z }, n, albedo, { u, v }, material);
            }
        }
        for (int i = 0; i < stacks; ++i)
        {
            for (int j = 0; j < slices; ++j)
            {
                const uint32_t a = base + i * (slices + 1) + j;
                const uint32_t b = a + slices + 1;
                const XMFLOAT3 ref = Sub(m_data.vertices[b].position, c);
                if (i != 0)
                {
                    AddTriangle(a, b, a + 1, ref);
                }
                if (i != stacks - 1)
                {
                    AddTriangle(a + 1, b, b + 1, ref);
                }
            }
        }
    }

    // baseCenter: 底面の中心
    void AddCylinder(const XMFLOAT3& baseCenter, float r, float h, const XMFLOAT3& albedo, uint32_t material,
                     int segments = 32)
    {
        const XMFLOAT3& c = baseCenter;
        for (int j = 0; j < segments; ++j)
        {
            const float t0 = XM_2PI * j / segments;
            const float t1 = XM_2PI * (j + 1) / segments;
            const XMFLOAT3 n0 = { std::cos(t0), 0.0f, std::sin(t0) };
            const XMFLOAT3 n1 = { std::cos(t1), 0.0f, std::sin(t1) };
            const float u0 = static_cast<float>(j) / segments;
            const float u1 = static_cast<float>(j + 1) / segments;
            const uint32_t i0 = AddVertex({ c.x + r * n0.x, c.y, c.z + r * n0.z }, n0, albedo, { u0, 0 }, material);
            const uint32_t i1 = AddVertex({ c.x + r * n1.x, c.y, c.z + r * n1.z }, n1, albedo, { u1, 0 }, material);
            const uint32_t i2 = AddVertex({ c.x + r * n1.x, c.y + h, c.z + r * n1.z }, n1, albedo, { u1, 1 }, material);
            const uint32_t i3 = AddVertex({ c.x + r * n0.x, c.y + h, c.z + r * n0.z }, n0, albedo, { u0, 1 }, material);
            const XMFLOAT3 nm = { n0.x + n1.x, 0.0f, n0.z + n1.z };
            AddTriangle(i0, i1, i2, nm);
            AddTriangle(i0, i2, i3, nm);
        }
        // 上下のふた
        for (int cap = 0; cap < 2; ++cap)
        {
            const float y = cap == 0 ? c.y + h : c.y;
            const XMFLOAT3 n = { 0.0f, cap == 0 ? 1.0f : -1.0f, 0.0f };
            const uint32_t center = AddVertex({ c.x, y, c.z }, n, albedo, { 0.5f, 0.5f }, material);
            for (int j = 0; j < segments; ++j)
            {
                const float t0 = XM_2PI * j / segments;
                const float t1 = XM_2PI * (j + 1) / segments;
                const uint32_t a = AddVertex({ c.x + r * std::cos(t0), y, c.z + r * std::sin(t0) }, n, albedo,
                                             { 0.5f + 0.5f * std::cos(t0), 0.5f + 0.5f * std::sin(t0) }, material);
                const uint32_t b = AddVertex({ c.x + r * std::cos(t1), y, c.z + r * std::sin(t1) }, n, albedo,
                                             { 0.5f + 0.5f * std::cos(t1), 0.5f + 0.5f * std::sin(t1) }, material);
                AddTriangle(center, a, b, n);
            }
        }
    }

    void AddTree(float x, float z, float trunkHeight, float canopyRadius, const XMFLOAT3& leafColor)
    {
        using namespace SceneLayout;
        AddCylinder({ x, GroundY, z }, 0.09f + 0.05f * canopyRadius, trunkHeight + canopyRadius * 0.5f,
                    { 0.22f, 0.15f, 0.09f }, MAT_PLAIN, 12);
        const float cy = GroundY + trunkHeight + canopyRadius * 0.8f;
        AddSphere({ x, cy, z }, canopyRadius, leafColor, MAT_FOLIAGE, 24, 12);
        AddSphere({ x + canopyRadius * 0.55f, cy - canopyRadius * 0.35f, z + canopyRadius * 0.25f },
                  canopyRadius * 0.7f, leafColor, MAT_FOLIAGE, 20, 10);
        AddSphere({ x - canopyRadius * 0.5f, cy - canopyRadius * 0.3f, z - canopyRadius * 0.3f }, canopyRadius * 0.68f,
                  leafColor, MAT_FOLIAGE, 20, 10);
        AddSphere({ x - canopyRadius * 0.1f, cy + canopyRadius * 0.45f, z + canopyRadius * 0.1f },
                  canopyRadius * 0.6f, leafColor, MAT_FOLIAGE, 20, 10);
    }

private:
    SceneData& m_data;
};

// 再現性のある簡単な乱数
class Lcg
{
public:
    explicit Lcg(uint32_t seed) : m_state(seed) {}
    float Next()
    {
        m_state = m_state * 1664525u + 1013904223u;
        return static_cast<float>(m_state >> 8) / 16777216.0f;
    }

private:
    uint32_t m_state;
};
} // namespace

SceneData BuildScene()
{
    using namespace SceneLayout;

    SceneData data;
    data.vertices.reserve(64 * 1024);
    data.indices.reserve(128 * 1024);
    MeshBuilder mb(data);

    const float T = WallThickness;
    const float H = RoomHeight;

    const XMFLOAT3 plaster = { 0.72f, 0.70f, 0.66f };
    const XMFLOAT3 ceilingWhite = { 0.80f, 0.80f, 0.78f };
    const XMFLOAT3 trimWhite = { 0.84f, 0.84f, 0.82f };
    const XMFLOAT3 floorWood = { 0.42f, 0.27f, 0.15f };

    // ---------------------------------------------------------------------------------
    //  部屋 (床・天井・壁)。光漏れが無いように箱を重ねて閉じた空間にする
    // ---------------------------------------------------------------------------------
    mb.AddBox({ RoomMinX - T, GroundY, RoomMinZ - T }, { RoomMaxX + T, 0.0f, RoomMaxZ + T }, floorWood, MAT_WOOD_FLOOR);
    mb.AddBox({ RoomMinX - T, H, RoomMinZ - T }, { RoomMaxX + T, H + 0.25f, RoomMaxZ + T }, ceilingWhite, MAT_PLAIN);
    mb.AddBox({ RoomMinX - T, 0.0f, RoomMinZ - T }, { RoomMaxX + T, H, RoomMinZ }, plaster, MAT_PLAIN); // 奥の壁
    mb.AddBox({ RoomMinX - T, 0.0f, RoomMinZ }, { RoomMinX, H, RoomMaxZ }, plaster, MAT_PLAIN);         // 左の壁
    mb.AddBox({ RoomMaxX, 0.0f, RoomMinZ }, { RoomMaxX + T, H, RoomMaxZ }, plaster, MAT_PLAIN);         // 右の壁

    // 窓のある壁 (開口部の周囲を 4 つの箱で構成する)
    mb.AddBox({ RoomMinX - T, 0.0f, RoomMaxZ }, { WindowMinX, H, RoomMaxZ + T }, plaster, MAT_PLAIN);
    mb.AddBox({ WindowMaxX, 0.0f, RoomMaxZ }, { RoomMaxX + T, H, RoomMaxZ + T }, plaster, MAT_PLAIN);
    mb.AddBox({ WindowMinX, 0.0f, RoomMaxZ }, { WindowMaxX, WindowMinY, RoomMaxZ + T }, plaster, MAT_PLAIN);
    mb.AddBox({ WindowMinX, WindowMaxY, RoomMaxZ }, { WindowMaxX, H, RoomMaxZ + T }, plaster, MAT_PLAIN);

    // 幅木
    const XMFLOAT3 baseboard = { 0.30f, 0.22f, 0.15f };
    mb.AddBox({ RoomMinX, 0.0f, RoomMinZ }, { RoomMaxX, 0.08f, RoomMinZ + 0.015f }, baseboard, MAT_PLAIN);
    mb.AddBox({ RoomMinX, 0.0f, RoomMinZ }, { RoomMinX + 0.015f, 0.08f, RoomMaxZ }, baseboard, MAT_PLAIN);
    mb.AddBox({ RoomMaxX - 0.015f, 0.0f, RoomMinZ }, { RoomMaxX, 0.08f, RoomMaxZ }, baseboard, MAT_PLAIN);
    mb.AddBox({ RoomMinX, 0.0f, RoomMaxZ - 0.015f }, { RoomMaxX, 0.08f, RoomMaxZ }, baseboard, MAT_PLAIN);

    // ---------------------------------------------------------------------------------
    //  窓枠・窓台・カーテン
    // ---------------------------------------------------------------------------------
    {
        const float fz0 = RoomMaxZ + T * 0.35f;
        const float fz1 = RoomMaxZ + T * 0.65f;
        const float fw = 0.06f;
        mb.AddBox({ WindowMinX, WindowMinY, fz0 }, { WindowMinX + fw, WindowMaxY, fz1 }, trimWhite, MAT_PLAIN);
        mb.AddBox({ WindowMaxX - fw, WindowMinY, fz0 }, { WindowMaxX, WindowMaxY, fz1 }, trimWhite, MAT_PLAIN);
        mb.AddBox({ WindowMinX + fw, WindowMinY, fz0 }, { WindowMaxX - fw, WindowMinY + fw, fz1 }, trimWhite, MAT_PLAIN);
        mb.AddBox({ WindowMinX + fw, WindowMaxY - fw, fz0 }, { WindowMaxX - fw, WindowMaxY, fz1 }, trimWhite, MAT_PLAIN);
        const float midX = 0.5f * (WindowMinX + WindowMaxX);
        mb.AddBox({ midX - 0.03f, WindowMinY + fw, fz0 }, { midX + 0.03f, WindowMaxY - fw, fz1 }, trimWhite, MAT_PLAIN);
        const float transomY = WindowMinY + (WindowMaxY - WindowMinY) * 0.66f;
        mb.AddBox({ WindowMinX + fw, transomY - 0.025f, fz0 }, { WindowMaxX - fw, transomY + 0.025f, fz1 }, trimWhite,
                  MAT_PLAIN);

        // 窓台 (室内側に少し張り出す)
        mb.AddBox({ WindowMinX - 0.1f, WindowMinY, RoomMaxZ - 0.17f }, { WindowMaxX + 0.1f, WindowMinY + 0.035f, RoomMaxZ },
                  trimWhite, MAT_PLAIN);

        // カーテンとレール
        const XMFLOAT3 curtain = { 0.70f, 0.64f, 0.52f };
        mb.AddBox({ WindowMinX - 0.50f, 0.08f, RoomMaxZ - 0.15f }, { WindowMinX - 0.08f, H - 0.12f, RoomMaxZ - 0.09f },
                  curtain, MAT_CURTAIN);
        mb.AddBox({ WindowMaxX + 0.08f, 0.08f, RoomMaxZ - 0.15f }, { WindowMaxX + 0.50f, H - 0.12f, RoomMaxZ - 0.09f },
                  curtain, MAT_CURTAIN);
        mb.AddBox({ WindowMinX - 0.56f, H - 0.13f, RoomMaxZ - 0.14f }, { WindowMaxX + 0.56f, H - 0.105f, RoomMaxZ - 0.10f },
                  { 0.12f, 0.12f, 0.12f }, MAT_PLAIN);
    }

    // ---------------------------------------------------------------------------------
    //  本棚 (窓の左。明るい窓のすぐ隣の暗部ディテール)
    // ---------------------------------------------------------------------------------
    {
        const XMFLOAT3 shelfWood = { 0.20f, 0.13f, 0.08f };
        const float bx0 = RoomMinX + 0.05f;
        const float bx1 = WindowMinX - 0.58f;
        const float bz0 = RoomMaxZ - 0.38f;
        const float bz1 = RoomMaxZ;
        const float bh = 2.05f;
        const float th = 0.025f;
        mb.AddBox({ bx0, 0.0f, bz0 }, { bx0 + th, bh, bz1 }, shelfWood, MAT_PLAIN);
        mb.AddBox({ bx1 - th, 0.0f, bz0 }, { bx1, bh, bz1 }, shelfWood, MAT_PLAIN);
        mb.AddBox({ bx0, 0.0f, bz1 - 0.015f }, { bx1, bh, bz1 }, shelfWood, MAT_PLAIN);
        const float shelfY[] = { 0.0f, 0.45f, 0.88f, 1.31f, 1.74f, bh - th };
        for (float y : shelfY)
        {
            mb.AddBox({ bx0 + th, y, bz0 }, { bx1 - th, y + th, bz1 }, shelfWood, MAT_PLAIN);
        }

        const XMFLOAT3 bookColors[] = {
            { 0.45f, 0.08f, 0.06f }, { 0.10f, 0.20f, 0.40f }, { 0.55f, 0.45f, 0.20f }, { 0.12f, 0.30f, 0.15f },
            { 0.62f, 0.60f, 0.54f }, { 0.30f, 0.12f, 0.30f }, { 0.70f, 0.35f, 0.10f }, { 0.08f, 0.08f, 0.08f },
        };
        Lcg rng(20251219u);
        for (int s = 0; s < 5; ++s)
        {
            const float y0 = shelfY[s] + th;
            const float maxH = shelfY[s + 1] - y0 - 0.03f;
            float x = bx0 + th + 0.01f;
            for (;;)
            {
                const float w = 0.022f + rng.Next() * 0.035f;
                if (x + w > bx1 - th - 0.01f)
                {
                    break;
                }
                if (rng.Next() < 0.07f)
                {
                    x += 0.04f + rng.Next() * 0.08f; // ところどころ隙間
                    continue;
                }
                const float h = maxH * (0.62f + 0.38f * rng.Next());
                const float d = 0.20f + rng.Next() * 0.10f;
                const XMFLOAT3 c = Scale(bookColors[static_cast<int>(rng.Next() * 8.0f) % 8], 0.75f + 0.5f * rng.Next());
                mb.AddBox({ x, y0, bz1 - 0.015f - d }, { x + w, y0 + h, bz1 - 0.015f }, c, MAT_PLAIN);
                x += w + 0.002f;
            }
        }
    }

    // ---------------------------------------------------------------------------------
    //  ソファ (左の壁沿い)
    // ---------------------------------------------------------------------------------
    {
        const XMFLOAT3 sofa = { 0.16f, 0.24f, 0.27f };
        const XMFLOAT3 cushion = { 0.19f, 0.28f, 0.31f };
        const float sx0 = RoomMinX + 0.02f;
        const float sx1 = RoomMinX + 0.90f;
        const float sz0 = -0.40f;
        const float sz1 = 1.90f;
        mb.AddBox({ sx0, 0.0f, sz0 }, { sx1, 0.40f, sz1 }, sofa, MAT_PLAIN);
        mb.AddBox({ sx0, 0.40f, sz0 }, { sx0 + 0.22f, 0.86f, sz1 }, sofa, MAT_PLAIN);
        mb.AddBox({ sx0, 0.40f, sz0 }, { sx1, 0.62f, sz0 + 0.18f }, sofa, MAT_PLAIN);
        mb.AddBox({ sx0, 0.40f, sz1 - 0.18f }, { sx1, 0.62f, sz1 }, sofa, MAT_PLAIN);
        const float cz0 = sz0 + 0.18f;
        const float cz1 = sz1 - 0.18f;
        const float czm = 0.5f * (cz0 + cz1);
        mb.AddBox({ sx0 + 0.22f, 0.40f, cz0 + 0.01f }, { sx1 - 0.02f, 0.50f, czm - 0.005f }, cushion, MAT_PLAIN);
        mb.AddBox({ sx0 + 0.22f, 0.40f, czm + 0.005f }, { sx1 - 0.02f, 0.50f, cz1 - 0.01f }, cushion, MAT_PLAIN);
        mb.AddBox({ sx0 + 0.22f, 0.50f, cz0 + 0.10f }, { sx0 + 0.36f, 0.80f, cz0 + 0.52f }, { 0.75f, 0.52f, 0.12f },
                  MAT_PLAIN);
        mb.AddBox({ sx0 + 0.22f, 0.50f, cz1 - 0.52f }, { sx0 + 0.36f, 0.80f, cz1 - 0.10f }, { 0.70f, 0.25f, 0.20f },
                  MAT_PLAIN);
    }

    // 絵画 (ソファの上)
    mb.AddBox({ RoomMinX, 1.12f, 0.12f }, { RoomMinX + 0.035f, 1.88f, 1.38f }, { 0.08f, 0.06f, 0.05f }, MAT_PLAIN);
    mb.AddBox({ RoomMinX + 0.035f, 1.16f, 0.16f }, { RoomMinX + 0.040f, 1.84f, 1.34f }, { 0.8f, 0.8f, 0.8f }, MAT_PAINTING);

    // ---------------------------------------------------------------------------------
    //  フロアランプ (部屋の奥の暗がり)
    // ---------------------------------------------------------------------------------
    {
        const XMFLOAT3 metal = { 0.10f, 0.10f, 0.10f };
        mb.AddCylinder({ LampX, 0.0f, LampZ }, 0.16f, 0.03f, metal, MAT_PLAIN);
        mb.AddBox({ LampX - 0.015f, 0.03f, LampZ - 0.015f }, { LampX + 0.015f, 1.42f, LampZ + 0.015f }, metal, MAT_PLAIN);
        mb.AddCylinder({ LampX, LampBulbY - 0.15f, LampZ }, 0.21f, 0.30f, { 0.85f, 0.78f, 0.62f }, MAT_LAMP_SHADE);
    }

    // ---------------------------------------------------------------------------------
    //  ラグ・ローテーブル・小物 (日だまりの中)
    // ---------------------------------------------------------------------------------
    mb.AddBox({ -2.0f, 0.0f, 0.30f }, { 0.60f, 0.012f, 2.70f }, { 0.55f, 0.16f, 0.12f }, MAT_RUG);
    {
        const XMFLOAT3 tableWood = { 0.30f, 0.19f, 0.11f };
        const float tx0 = -1.25f, tx1 = -0.25f, tz0 = 1.65f, tz1 = 2.35f, ty = 0.42f;
        mb.AddBox({ tx0, ty, tz0 }, { tx1, ty + 0.04f, tz1 }, tableWood, MAT_PLAIN);
        const float lx[] = { tx0 + 0.04f, tx1 - 0.09f };
        const float lz[] = { tz0 + 0.04f, tz1 - 0.09f };
        for (float x : lx)
        {
            for (float z : lz)
            {
                mb.AddBox({ x, 0.0f, z }, { x + 0.05f, ty, z + 0.05f }, tableWood, MAT_PLAIN);
            }
        }
        // 白い陶器の球 (日なたに置き、明部の階調やハイライトの残り方が分かりやすいようにする)
        mb.AddSphere({ -0.55f, ty + 0.04f + 0.11f, 2.00f }, 0.11f, { 0.85f, 0.85f, 0.83f }, MAT_CERAMIC, 48, 24);
        // 本
        mb.AddBox({ -1.10f, ty + 0.04f, 1.80f }, { -0.82f, ty + 0.09f, 2.02f }, { 0.55f, 0.10f, 0.08f }, MAT_PLAIN);
        mb.AddBox({ -1.08f, ty + 0.09f, 1.82f }, { -0.84f, ty + 0.12f, 2.00f }, { 0.12f, 0.25f, 0.45f }, MAT_PLAIN);
    }

    // 観葉植物 (窓の右下)
    mb.AddCylinder({ 2.45f, 0.0f, 2.95f }, 0.22f, 0.45f, { 0.50f, 0.26f, 0.16f }, MAT_PLAIN);
    mb.AddSphere({ 2.45f, 0.85f, 2.95f }, 0.38f, { 0.10f, 0.22f, 0.07f }, MAT_FOLIAGE);
    mb.AddSphere({ 2.30f, 1.15f, 2.85f }, 0.26f, { 0.10f, 0.22f, 0.07f }, MAT_FOLIAGE);
    mb.AddSphere({ 2.62f, 1.08f, 3.08f }, 0.24f, { 0.10f, 0.22f, 0.07f }, MAT_FOLIAGE);

    // ---------------------------------------------------------------------------------
    //  屋外: 地面・生け垣・木・遠景の街並み
    // ---------------------------------------------------------------------------------
    mb.AddQuad({ -700.0f, GroundY, RoomMaxZ + T }, { 700.0f, GroundY, RoomMaxZ + T }, { 700.0f, GroundY, 1000.0f },
               { -700.0f, GroundY, 1000.0f }, { 0, 1, 0 }, { 0.30f, 0.30f, 0.28f }, MAT_GROUND);

    // 庭の生け垣
    mb.AddBox({ -40.0f, GroundY, 15.0f }, { 40.0f, 0.85f, 15.9f }, { 0.07f, 0.14f, 0.04f }, MAT_FOLIAGE);

    mb.AddTree(-4.6f, 9.5f, 2.2f, 1.35f, { 0.10f, 0.19f, 0.05f });
    mb.AddTree(5.6f, 12.0f, 2.6f, 1.6f, { 0.12f, 0.20f, 0.06f });
    mb.AddTree(-11.0f, 21.0f, 3.0f, 2.1f, { 0.09f, 0.17f, 0.05f });
    mb.AddTree(12.5f, 24.0f, 3.2f, 2.3f, { 0.11f, 0.19f, 0.06f });
    mb.AddTree(-1.5f, 27.0f, 3.0f, 1.9f, { 0.10f, 0.18f, 0.05f });
    mb.AddTree(22.0f, 31.0f, 3.4f, 2.4f, { 0.10f, 0.18f, 0.05f });
    mb.AddTree(-24.0f, 29.0f, 3.2f, 2.2f, { 0.11f, 0.19f, 0.06f });

    // 遠景の街並み。室内から窓越しに空と雲がよく見えるよう、遠く (200m 以上先) に低めに並べる
    {
        const XMFLOAT3 facadeColors[] = {
            { 0.82f, 0.80f, 0.76f }, { 0.74f, 0.70f, 0.62f }, { 0.60f, 0.64f, 0.70f },
            { 0.66f, 0.46f, 0.38f }, { 0.86f, 0.86f, 0.84f }, { 0.52f, 0.52f, 0.55f },
        };
        Lcg rng(7u);
        for (int i = 0; i < 46; ++i)
        {
            const float x = -560.0f + 1120.0f * rng.Next();
            const float z = 210.0f + 300.0f * rng.Next();
            const float w = 22.0f + 40.0f * rng.Next();
            const float d = 18.0f + 30.0f * rng.Next();
            const float dist = std::sqrt(x * x + z * z);
            const float h = dist * (0.018f + 0.042f * rng.Next() * rng.Next()); // 見かけの高さ 1〜3.4 度
            const XMFLOAT3 c = facadeColors[static_cast<int>(rng.Next() * 6.0f) % 6];
            mb.AddBox({ x - w * 0.5f, GroundY, z - d * 0.5f }, { x + w * 0.5f, GroundY + h, z + d * 0.5f }, c, MAT_FACADE);
        }
    }

    return data;
}
