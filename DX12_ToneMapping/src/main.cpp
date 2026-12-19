// =====================================================================================
//  エントリーポイント: ウィンドウの作成、メッセージループ、コマンドライン引数
// =====================================================================================

#include "ToneMappingApp.h"

#include <shellapi.h>

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <vector>

namespace
{
const wchar_t* const kWindowClass = L"DX12ToneMappingWindow";
const wchar_t* const kWindowTitle = L"DirectX 12 トーンマッピング デモ";

std::exception_ptr g_pendingException;

const wchar_t* const kUsage =
    L"使い方: DX12_ToneMapping.exe [オプション]\n"
    L"\n"
    L"  --op N              トーンマッピング演算子 (1-7)\n"
    L"  --compare N         左右比較の左側の演算子 (1-7)\n"
    L"  --split             左右比較を有効にする\n"
    L"  --white W           白色点 (シーン輝度, 例: 8)\n"
    L"  --ev E              自動露出の露出補正 (EV)\n"
    L"  --manual E          手動露出 (EV) にする\n"
    L"  --zebra             白飛び (クリップ) 表示\n"
    L"  --nohud / --nograph HUD / グラフを隠す\n"
    L"  --lampoff           室内のランプを消す\n"
    L"  --sun 高度 方位     太陽の向き (度)\n"
    L"  --cam x,y,z,yaw,pitch  カメラ位置と向き (度)\n"
    L"  --size WxH          クライアント領域の大きさ (ピクセル)\n"
    L"  --capture file.png  --frames 枚目を PNG に保存して終了\n"
    L"  --frames N          --capture で保存するフレーム (既定 90)\n"
    L"  --warp              WARP (ソフトウェア) デバイスを使う\n"
    L"  --debuglog file     Debug ビルドでデバッグレイヤーの出力をファイルへ\n";

std::wstring Widen(const char* text)
{
    // /utf-8 でビルドしているので、ナローな文字列は UTF-8
    const int length = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (length <= 0)
    {
        return L"(unknown error)";
    }
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, -1, result.data(), length);
    result.resize(static_cast<size_t>(length - 1));
    return result;
}

// --capture で自動実行しているときはダイアログで止まらないよう、ファイルへ書き出す
void ReportError(const std::wstring& message, const AppOptions& options)
{
    OutputDebugStringW((message + L"\n").c_str());
    if (!options.capturePath.empty())
    {
        FILE* file = nullptr;
        if (_wfopen_s(&file, (options.capturePath + L".error.txt").c_str(), L"w, ccs=UTF-8") == 0 && file)
        {
            std::fputws(message.c_str(), file);
            std::fclose(file);
        }
        return;
    }
    MessageBoxW(nullptr, message.c_str(), kWindowTitle, MB_OK | MB_ICONERROR);
}

std::wstring FullPath(const std::wstring& path)
{
    wchar_t buffer[MAX_PATH * 2] = {};
    const DWORD length = GetFullPathNameW(path.c_str(), static_cast<DWORD>(std::size(buffer)), buffer, nullptr);
    return (length > 0 && length < std::size(buffer)) ? std::wstring(buffer) : path;
}

bool ParseFloat(const std::wstring& text, float& out)
{
    wchar_t* end = nullptr;
    const float v = std::wcstof(text.c_str(), &end);
    if (end == text.c_str() || *end != L'\0')
    {
        return false;
    }
    out = v;
    return true;
}

bool ParseInt(const std::wstring& text, int& out)
{
    wchar_t* end = nullptr;
    const long v = std::wcstol(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != L'\0')
    {
        return false;
    }
    out = static_cast<int>(v);
    return true;
}

std::vector<std::wstring> Split(const std::wstring& text, wchar_t separator)
{
    std::vector<std::wstring> parts;
    size_t start = 0;
    while (true)
    {
        const size_t pos = text.find(separator, start);
        parts.push_back(text.substr(start, pos == std::wstring::npos ? std::wstring::npos : pos - start));
        if (pos == std::wstring::npos)
        {
            break;
        }
        start = pos + 1;
    }
    return parts;
}

// 戻り値: エラーメッセージ (空なら成功)
std::wstring ParseCommandLine(AppOptions& o, bool& showHelp)
{
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
    {
        return {};
    }
    std::vector<std::wstring> args(argv + 1, argv + argc);
    LocalFree(argv);

    for (size_t i = 0; i < args.size(); ++i)
    {
        const std::wstring& a = args[i];
        auto next = [&](std::wstring& value) {
            if (i + 1 >= args.size())
            {
                return false;
            }
            value = args[++i];
            return true;
        };
        std::wstring v;
        std::wstring v2;
        const std::wstring bad = L"引数が正しくありません: " + a;

        if (a == L"--help" || a == L"-h" || a == L"/?")
        {
            showHelp = true;
        }
        else if (a == L"--op" || a == L"--compare")
        {
            int n = 0;
            if (!next(v) || !ParseInt(v, n) || n < 1 || n > static_cast<int>(TM_Count))
            {
                return bad;
            }
            (a == L"--op" ? o.op : o.compareOp) = n - 1;
        }
        else if (a == L"--white")
        {
            if (!next(v) || !ParseFloat(v, o.whitePoint) || o.whitePoint <= 0.0f)
            {
                return bad;
            }
        }
        else if (a == L"--ev")
        {
            if (!next(v) || !ParseFloat(v, o.exposureEv))
            {
                return bad;
            }
            o.hasExposureEv = true;
        }
        else if (a == L"--manual")
        {
            if (!next(v) || !ParseFloat(v, o.manualEv))
            {
                return bad;
            }
            o.hasManualEv = true;
        }
        else if (a == L"--split")
        {
            o.split = true;
        }
        else if (a == L"--zebra")
        {
            o.zebra = true;
        }
        else if (a == L"--nohud")
        {
            o.hideHud = true;
        }
        else if (a == L"--nograph")
        {
            o.hideGraph = true;
        }
        else if (a == L"--lampoff")
        {
            o.lampOff = true;
        }
        else if (a == L"--sun")
        {
            if (!next(v) || !next(v2) || !ParseFloat(v, o.sunElevation) || !ParseFloat(v2, o.sunAzimuth))
            {
                return bad;
            }
            o.hasSun = true;
        }
        else if (a == L"--cam")
        {
            if (!next(v))
            {
                return bad;
            }
            const std::vector<std::wstring> parts = Split(v, L',');
            if (parts.size() != 5)
            {
                return bad;
            }
            for (size_t k = 0; k < 5; ++k)
            {
                if (!ParseFloat(parts[k], o.camera[k]))
                {
                    return bad;
                }
            }
            o.hasCamera = true;
        }
        else if (a == L"--size")
        {
            if (!next(v))
            {
                return bad;
            }
            const std::vector<std::wstring> parts = Split(v, L'x');
            if (parts.size() != 2 || !ParseInt(parts[0], o.width) || !ParseInt(parts[1], o.height) ||
                o.width < 320 || o.height < 200)
            {
                return bad;
            }
        }
        else if (a == L"--capture")
        {
            if (!next(v))
            {
                return bad;
            }
            o.capturePath = FullPath(v);
        }
        else if (a == L"--frames")
        {
            if (!next(v) || !ParseInt(v, o.captureFrames) || o.captureFrames < 1)
            {
                return bad;
            }
        }
        else if (a == L"--warp")
        {
            o.warp = true;
        }
        else if (a == L"--debuglog")
        {
            if (!next(v))
            {
                return bad;
            }
            o.debugLogPath = FullPath(v);
        }
        else
        {
            return L"不明な引数です: " + a;
        }
    }
    return {};
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCCREATE)
    {
        const CREATESTRUCTW* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }

    ToneMappingApp* app = reinterpret_cast<ToneMappingApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (app && !g_pendingException)
    {
        try
        {
            LRESULT result = 0;
            if (app->HandleMessage(msg, wParam, lParam, result))
            {
                return result;
            }
        }
        catch (...)
        {
            // 例外はウィンドウプロシージャの外 (メッセージループ) で投げ直す
            g_pendingException = std::current_exception();
            PostQuitMessage(1);
        }
    }

    if (msg == WM_DESTROY)
    {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

HWND CreateMainWindow(HINSTANCE instance, ToneMappingApp* app, const AppOptions& options)
{
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc))
    {
        ThrowIfFailed(HRESULT_FROM_WIN32(GetLastError()));
    }

    const DWORD style = WS_OVERLAPPEDWINDOW;
    const DWORD exStyle = 0;
    HWND hwnd = CreateWindowExW(exStyle, kWindowClass, kWindowTitle, style, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 720,
                                nullptr, nullptr, instance, app);
    if (!hwnd)
    {
        ThrowIfFailed(HRESULT_FROM_WIN32(GetLastError()));
    }

    // ウィンドウのあるモニターの DPI に合わせて大きさを決め、作業領域の中央に置く
    const UINT dpi = GetDpiForWindow(hwnd);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    const LONG workW = mi.rcWork.right - mi.rcWork.left;
    const LONG workH = mi.rcWork.bottom - mi.rcWork.top;

    LONG clientW = 0;
    LONG clientH = 0;
    if (options.width > 0 && options.height > 0)
    {
        clientW = options.width;
        clientH = options.height;
    }
    else
    {
        clientW = MulDiv(1600, static_cast<int>(dpi), 96);
        clientH = MulDiv(900, static_cast<int>(dpi), 96);
        const float fit = std::min({ 1.0f, 0.92f * static_cast<float>(workW) / static_cast<float>(clientW),
                                     0.92f * static_cast<float>(workH) / static_cast<float>(clientH) });
        clientW = static_cast<LONG>(static_cast<float>(clientW) * fit);
        clientH = static_cast<LONG>(static_cast<float>(clientH) * fit);
    }

    RECT rc = { 0, 0, clientW, clientH };
    AdjustWindowRectExForDpi(&rc, style, FALSE, exStyle, dpi);
    const LONG windowW = rc.right - rc.left;
    const LONG windowH = rc.bottom - rc.top;
    const LONG x = mi.rcWork.left + std::max(0L, (workW - windowW) / 2);
    const LONG y = mi.rcWork.top + std::max(0L, (workH - windowH) / 2);
    SetWindowPos(hwnd, nullptr, x, y, windowW, windowH, SWP_NOZORDER | SWP_NOACTIVATE);
    return hwnd;
}

int Run(HINSTANCE instance, const AppOptions& options)
{
    ToneMappingApp app(options);
    HWND hwnd = CreateMainWindow(instance, &app, options);
    app.Initialize(hwnd);
    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);

    MSG msg = {};
    while (true)
    {
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        if (g_pendingException)
        {
            break;
        }
        if (IsIconic(hwnd))
        {
            WaitMessage(); // 最小化中は描画しない
            continue;
        }
        app.Tick();
    }

    if (g_pendingException)
    {
        std::exception_ptr e = g_pendingException;
        g_pendingException = nullptr;
        if (IsWindow(hwnd))
        {
            DestroyWindow(hwnd);
        }
        std::rethrow_exception(e);
    }
    return static_cast<int>(msg.wParam);
}
} // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT coInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    AppOptions options;
    bool showHelp = false;
    const std::wstring parseError = ParseCommandLine(options, showHelp);
    if (!parseError.empty() || showHelp)
    {
        if (showHelp)
        {
            MessageBoxW(nullptr, kUsage, kWindowTitle, MB_OK | MB_ICONINFORMATION);
        }
        else
        {
            ReportError(parseError + L"\n\n" + kUsage, options);
        }
        if (SUCCEEDED(coInit))
        {
            CoUninitialize();
        }
        return showHelp ? 0 : 2;
    }

    // 出力先 (スクリーンショット・ログ) のフォルダーを用意しておく
    for (const std::wstring* path : { &options.capturePath, &options.debugLogPath })
    {
        if (!path->empty())
        {
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::path(*path).parent_path(), ec);
        }
    }

    int exitCode = 0;
    try
    {
        exitCode = Run(instance, options);
    }
    catch (const HrError& e)
    {
        std::wstring message = L"DirectX 12 の処理でエラーが発生しました。\n\n" + Widen(e.what());
        if (e.Code() == DXGI_ERROR_UNSUPPORTED || e.Code() == E_NOINTERFACE)
        {
            message += L"\n\nこの PC の GPU / ドライバーが DirectX 12 (機能レベル 11_0 以上) に対応していない可能性があります。"
                       L" --warp オプションでソフトウェア描画を試せます。";
        }
        ReportError(message, options);
        exitCode = 1;
    }
    catch (const std::exception& e)
    {
        ReportError(L"エラーが発生しました。\n\n" + Widen(e.what()), options);
        exitCode = 1;
    }

    if (SUCCEEDED(coInit))
    {
        CoUninitialize();
    }
    return exitCode;
}
