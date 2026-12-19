#pragma once
// =====================================================================================
//  D3D12 の小さなヘルパー群 (d3dx12.h を使わずに済むようにする最小限のもの)
// =====================================================================================

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>

using Microsoft::WRL::ComPtr;

// HRESULT が失敗したときに投げる例外
class HrError : public std::runtime_error
{
public:
    HrError(HRESULT hr, const char* expr, const char* file, int line)
        : std::runtime_error(Format(hr, expr, file, line)), m_hr(hr)
    {
    }
    HRESULT Code() const { return m_hr; }

private:
    static std::string Format(HRESULT hr, const char* expr, const char* file, int line)
    {
        char buf[1024];
        std::snprintf(buf, sizeof(buf), "HRESULT = 0x%08X\n%s\n%s(%d)", static_cast<unsigned>(hr), expr, file, line);
        return buf;
    }
    HRESULT m_hr;
};

#define ThrowIfFailed(expr)                                          \
    do                                                               \
    {                                                                \
        const HRESULT hr__ = (expr);                                 \
        if (FAILED(hr__))                                            \
        {                                                            \
            throw HrError(hr__, #expr, __FILE__, __LINE__);          \
        }                                                            \
    } while (0)

// 状態を追跡するリソース
struct GpuResource
{
    ComPtr<ID3D12Resource> resource;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;

    ID3D12Resource* Get() const { return resource.Get(); }
    void Reset()
    {
        resource.Reset();
        state = D3D12_RESOURCE_STATE_COMMON;
    }
};

namespace d3d
{
inline UINT64 AlignUp(UINT64 value, UINT64 alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

inline D3D12_HEAP_PROPERTIES HeapProperties(D3D12_HEAP_TYPE type)
{
    D3D12_HEAP_PROPERTIES p = {};
    p.Type = type;
    p.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    p.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    p.CreationNodeMask = 1;
    p.VisibleNodeMask = 1;
    return p;
}

inline D3D12_RESOURCE_DESC BufferDesc(UINT64 size, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE)
{
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Alignment = 0;
    d.Width = size;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = DXGI_FORMAT_UNKNOWN;
    d.SampleDesc.Count = 1;
    d.SampleDesc.Quality = 0;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    d.Flags = flags;
    return d;
}

inline D3D12_RESOURCE_DESC Texture2DDesc(DXGI_FORMAT format, UINT64 width, UINT height, UINT sampleCount = 1,
                                         D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE)
{
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Alignment = 0;
    d.Width = width;
    d.Height = height;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = format;
    d.SampleDesc.Count = sampleCount;
    d.SampleDesc.Quality = 0;
    d.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    d.Flags = flags;
    return d;
}

inline D3D12_RESOURCE_BARRIER TransitionBarrier(ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                                                D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    b.Transition.pResource = resource;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    return b;
}

inline D3D12_RESOURCE_BARRIER UavBarrier(ID3D12Resource* resource)
{
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    b.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    b.UAV.pResource = resource;
    return b;
}

// バリアをまとめて発行するための小さなバッチ
class BarrierBatch
{
public:
    void Transition(GpuResource& r, D3D12_RESOURCE_STATES after)
    {
        if (r.state == after)
        {
            return;
        }
        Push(TransitionBarrier(r.Get(), r.state, after));
        r.state = after;
    }
    void Uav(GpuResource& r) { Push(UavBarrier(r.Get())); }
    void Flush(ID3D12GraphicsCommandList* cl)
    {
        if (m_count > 0)
        {
            cl->ResourceBarrier(m_count, m_barriers);
            m_count = 0;
        }
    }

private:
    void Push(const D3D12_RESOURCE_BARRIER& b)
    {
        assert(m_count < kMax);
        m_barriers[m_count++] = b;
    }
    static constexpr UINT kMax = 32;
    D3D12_RESOURCE_BARRIER m_barriers[kMax] = {};
    UINT m_count = 0;
};
} // namespace d3d
