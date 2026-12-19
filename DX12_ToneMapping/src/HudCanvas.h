#pragma once
// =====================================================================================
//  GDI で文字を描くための CPU 側キャンバス (32bit DIB)
//  黒背景に色付きの文字をアンチエイリアス付きで描き、
//  シェーダー側で「RGB の最大値 = 不透明度」とみなして乗算済みアルファ合成する。
// =====================================================================================

#include "D3DUtil.h"

#include <map>
#include <string>
#include <utility>

class HudCanvas
{
public:
    HudCanvas() = default;
    ~HudCanvas();

    HudCanvas(const HudCanvas&) = delete;
    HudCanvas& operator=(const HudCanvas&) = delete;

    void Resize(int width, int height);
    void Clear();
    void SetFont(int pixelHeight, bool bold);
    SIZE Measure(const std::wstring& text) const;
    void DrawText(int x, int y, const std::wstring& text, COLORREF color);
    void Flush();

    const uint8_t* Pixels() const { return static_cast<const uint8_t*>(m_bits); }
    int Width() const { return m_width; }
    int Height() const { return m_height; }
    int Pitch() const { return m_width * 4; }

private:
    void Release();
    const wchar_t* FaceName();

    HDC m_dc = nullptr;
    HBITMAP m_bitmap = nullptr;
    HGDIOBJ m_oldBitmap = nullptr;
    HGDIOBJ m_oldFont = nullptr;
    void* m_bits = nullptr;
    int m_width = 0;
    int m_height = 0;
    std::map<std::pair<int, bool>, HFONT> m_fonts;
    std::wstring m_faceName;
};
