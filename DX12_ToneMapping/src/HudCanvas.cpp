#include "HudCanvas.h"

#include <cstring>

namespace
{
int CALLBACK EnumFontProc(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lParam)
{
    *reinterpret_cast<bool*>(lParam) = true;
    return 0; // 1 つ見つかれば十分
}

bool FontExists(const wchar_t* face)
{
    HDC dc = GetDC(nullptr);
    LOGFONTW lf = {};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(lf.lfFaceName, face, _TRUNCATE);
    bool found = false;
    EnumFontFamiliesExW(dc, &lf, EnumFontProc, reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}
} // namespace

HudCanvas::~HudCanvas()
{
    Release();
    for (auto& kv : m_fonts)
    {
        DeleteObject(kv.second);
    }
    m_fonts.clear();
}

void HudCanvas::Release()
{
    if (m_dc)
    {
        if (m_oldFont)
        {
            SelectObject(m_dc, m_oldFont);
            m_oldFont = nullptr;
        }
        if (m_oldBitmap)
        {
            SelectObject(m_dc, m_oldBitmap);
            m_oldBitmap = nullptr;
        }
        DeleteDC(m_dc);
        m_dc = nullptr;
    }
    if (m_bitmap)
    {
        DeleteObject(m_bitmap);
        m_bitmap = nullptr;
    }
    m_bits = nullptr;
    m_width = m_height = 0;
}

void HudCanvas::Resize(int width, int height)
{
    Release();
    m_width = width;
    m_height = height;

    m_dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height; // トップダウン
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    m_bitmap = CreateDIBSection(m_dc, &bmi, DIB_RGB_COLORS, &m_bits, nullptr, 0);
    if (!m_bitmap || !m_bits)
    {
        throw std::runtime_error("CreateDIBSection failed");
    }
    m_oldBitmap = SelectObject(m_dc, m_bitmap);
    SetBkMode(m_dc, TRANSPARENT);
    SetTextAlign(m_dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    Clear();
}

void HudCanvas::Clear()
{
    if (m_bits)
    {
        std::memset(m_bits, 0, static_cast<size_t>(Pitch()) * m_height);
    }
}

const wchar_t* HudCanvas::FaceName()
{
    if (m_faceName.empty())
    {
        // GDI でも読みやすい日本語 UI フォントを優先して使う
        const wchar_t* candidates[] = { L"Meiryo UI", L"Yu Gothic UI", L"MS UI Gothic", L"Segoe UI" };
        m_faceName = L"Segoe UI";
        for (const wchar_t* face : candidates)
        {
            if (FontExists(face))
            {
                m_faceName = face;
                break;
            }
        }
    }
    return m_faceName.c_str();
}

void HudCanvas::SetFont(int pixelHeight, bool bold)
{
    if (!m_dc)
    {
        return;
    }
    const auto key = std::make_pair(pixelHeight, bold);
    auto it = m_fonts.find(key);
    if (it == m_fonts.end())
    {
        // ClearType ではなくグレースケールのアンチエイリアス (RGB を被覆率として使えるように)
        HFONT font = CreateFontW(-pixelHeight, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                 DEFAULT_PITCH | FF_DONTCARE, FaceName());
        it = m_fonts.emplace(key, font).first;
    }
    HGDIOBJ old = SelectObject(m_dc, it->second);
    if (!m_oldFont)
    {
        m_oldFont = old;
    }
}

SIZE HudCanvas::Measure(const std::wstring& text) const
{
    SIZE size = {};
    if (m_dc && !text.empty())
    {
        GetTextExtentPoint32W(m_dc, text.c_str(), static_cast<int>(text.size()), &size);
    }
    return size;
}

void HudCanvas::DrawText(int x, int y, const std::wstring& text, COLORREF color)
{
    if (!m_dc || text.empty())
    {
        return;
    }
    SetTextColor(m_dc, color);
    ExtTextOutW(m_dc, x, y, 0, nullptr, text.c_str(), static_cast<UINT>(text.size()), nullptr);
}

void HudCanvas::Flush()
{
    GdiFlush();
}
