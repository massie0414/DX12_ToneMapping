#pragma once
// =====================================================================================
//  WIC を使った PNG 保存
// =====================================================================================

#include <cstdint>
#include <string>

// RGBA8 の画素 (rowPitch バイト間隔) を PNG として保存する。成功したら true
bool SavePngFromRgba8(const std::wstring& path, const uint8_t* rgba, uint32_t width, uint32_t height,
                      uint32_t rowPitch);
