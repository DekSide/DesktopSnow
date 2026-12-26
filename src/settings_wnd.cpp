#include "settings_wnd.h"
#include "dynamic_island.h"
#include "chibi_engine.h"
#include <dwmapi.h>
#include <stdio.h>

#pragma comment(lib, "dwmapi.lib")

namespace ds {

namespace {
constexpr wchar_t kSettingsClass[] = L"DesktopSnowSettingsWnd";
constexpr COLORREF kBgColor   = RGB(15, 19, 29);
constexpr COLORREF kCardBg    = RGB(23, 29, 43);
constexpr COLORREF kCardHover = RGB(34, 43, 63);
constexpr COLORREF kBorder    = RGB(48, 60, 84);
constexpr COLORREF kDivider   = RGB(36, 46, 66);
constexpr COLORREF kTextMain  = RGB(242, 247, 255);
constexpr COLORREF kTextMuted = RGB(148, 166, 194);
constexpr COLORREF kAccent    = RGB(94, 198, 255);
constexpr COLORREF kAccentBg  = RGB(31, 64, 96);
constexpr COLORREF kDangerBg  = RGB(74, 29, 38);
constexpr COLORREF kDangerHov = RGB(108, 38, 50);
constexpr COLORREF kDangerBd  = RGB(196, 78, 94);

bool g_clsRegistered = false;

HFONT MakeUiFont(int px, int weight) {
    return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}
} // namespace

void SettingsWindow::OpenOrFocus(HINSTANCE hInst, HWND owner, AppSettings* settings,
                                 bool isPerched, bool isAutostart, float dpiScale,
                                 T9Engine* t9Ref, SettingsActionCb cb, void* cbCtx) {
    m_hInst = hInst;
    if (settings) m_state = *settings;
    m_isPerched = isPerched;
    m_isAutostart = isAutostart;
    m_dpi = dpiScale >= 0.75f ? dpiScale : 1.0f;
    m_t9 = t9Ref;
    m_cb = cb;
    m_cbCtx = cbCtx;

    if (m_hwnd && IsWindow(m_hwnd)) {
        if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
        ShowWindow(m_hwnd, SW_SHOW);
        SetForegroundWindow(m_hwnd);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (!g_clsRegistered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
        wc.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kSettingsClass;
        RegisterClassExW(&wc);
        g_clsRegistered = true;
    }

    RECT wr = { 0, 0, static_cast<LONG>(680.0f * m_dpi), static_cast<LONG>(562.0f * m_dpi) };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    int w = wr.right - wr.left;
    int h = wr.bottom - wr.top;
    int sx = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    m_hwnd = CreateWindowExW(
        0, kSettingsClass, L"DesktopSnow — Настройки",
        style,
        sx, sy, w, h,
        owner, nullptr, hInst, this);
    if (!m_hwnd) return;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(m_hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    DWORD corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(m_hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));

    ShowWindow(m_hwnd, SW_SHOW);
    UpdateWindow(m_hwnd);
    SetForegroundWindow(m_hwnd);
}

void SettingsWindow::Sync(const AppSettings& settings, bool isPerched, bool isAutostart) {
    m_state = settings;
    m_isPerched = isPerched;
    m_isAutostart = isAutostart;
    if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void SettingsWindow::SetUpdateStatus(const wchar_t* status) {
    lstrcpynW(m_updateStatus, status ? status : L"", 96);
    if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void SettingsWindow::Close() {
    if (m_hwnd && IsWindow(m_hwnd)) DestroyWindow(m_hwnd);
    m_hwnd = nullptr;
}

void SettingsWindow::AddHit(int x0, int y0, int x1, int y1, SettingsAction act, int val, int tabSw) {
    if (m_hitCount >= 72) return;
    HitItem& hi = m_hits[m_hitCount++];
    hi.rc = { x0, y0, x1, y1 };
    hi.act = act;
    hi.val = val;
    hi.tabSwitch = tabSw;
}

void SettingsWindow::DrawPill(HDC hdc, int x0, int y0, int x1, int y1, const wchar_t* label,
                              bool active, bool hovered, int rad, COLORREF accent, bool isAccentText) {
    COLORREF bg = active ? kAccentBg : (hovered ? kCardHover : kCardBg);
    COLORREF bd = active ? accent : (hovered ? RGB(84, 108, 146) : kBorder);
    HBRUSH br = CreateSolidBrush(bg);
    HPEN pen = CreatePen(PS_SOLID, active ? 2 : 1, bd);
    HGDIOBJ oldB = SelectObject(hdc, br);
    HGDIOBJ oldP = SelectObject(hdc, pen);
    RoundRect(hdc, x0, y0, x1, y1, rad, rad);
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(br);
    DeleteObject(pen);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, active ? (isAccentText ? accent : RGB(255, 255, 255)) : kTextMain);
    SelectObject(hdc, m_fBtn);
    RECT rc = { x0 + 6, y0, x1 - 6, y1 };
    DrawTextW(hdc, label, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

void SettingsWindow::DrawToggleRow(HDC hdc, int x, int y, int w, const wchar_t* title, const wchar_t* desc,
                                   bool on, SettingsAction act, int idx) {
    int h = static_cast<int>(48.0f * m_dpi);
    bool hov = (m_hoverIdx == idx);
    HBRUSH br = CreateSolidBrush(hov ? kCardHover : kCardBg);
    HPEN pen = CreatePen(PS_SOLID, 1, on ? RGB(72, 134, 184) : kBorder);
    HGDIOBJ ob = SelectObject(hdc, br), op = SelectObject(hdc, pen);
    int r = static_cast<int>(10.0f * m_dpi);
    RoundRect(hdc, x, y, x + w, y + h, r, r);
    SelectObject(hdc, ob); SelectObject(hdc, op);
    DeleteObject(br); DeleteObject(pen);

    SetBkMode(hdc, TRANSPARENT);
    SelectObject(hdc, m_fBtn);
    SetTextColor(hdc, kTextMain);
    RECT rt = { x + static_cast<int>(13 * m_dpi), y + static_cast<int>(6 * m_dpi),
                x + w - static_cast<int>(60 * m_dpi), y + static_cast<int>(25 * m_dpi) };
    DrawTextW(hdc, title, -1, &rt, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

    SelectObject(hdc, m_fSmall);
    SetTextColor(hdc, kTextMuted);
    RECT rd = { x + static_cast<int>(13 * m_dpi), y + static_cast<int>(24 * m_dpi),
                x + w - static_cast<int>(60 * m_dpi), y + h - static_cast<int>(6 * m_dpi) };
    DrawTextW(hdc, desc, -1, &rd, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

    int swW = static_cast<int>(40 * m_dpi), swH = static_cast<int>(20 * m_dpi);
    int swX = x + w - swW - static_cast<int>(12 * m_dpi);
    int swY = y + (h - swH) / 2;
    HBRUSH sb = CreateSolidBrush(on ? RGB(58, 174, 240) : RGB(54, 64, 84));
    HPEN sp = CreatePen(PS_SOLID, 1, on ? RGB(108, 212, 255) : RGB(78, 90, 112));
    ob = SelectObject(hdc, sb); op = SelectObject(hdc, sp);
    RoundRect(hdc, swX, swY, swX + swW, swY + swH, swH, swH);
    SelectObject(hdc, ob); SelectObject(hdc, op);
    DeleteObject(sb); DeleteObject(sp);

    int kn = swH - 6;
    int kx = on ? (swX + swW - kn - 3) : (swX + 3);
    HBRUSH kb = CreateSolidBrush(RGB(248, 252, 255));
    HPEN kp = CreatePen(PS_NULL, 0, 0);
    ob = SelectObject(hdc, kb); op = SelectObject(hdc, kp);
    Ellipse(hdc, kx, swY + 3, kx + kn, swY + 3 + kn);
    SelectObject(hdc, ob); SelectObject(hdc, op);
    DeleteObject(kb); DeleteObject(kp);

    AddHit(x, y, x + w, y + h, act, on ? 0 : 1);
}

void SettingsWindow::DrawStylePreview(HDC hdc, int x0, int y0, int x1, int y1, IslandTheme th, bool active, bool hovered) {
    COLORREF cardBg = active ? kAccentBg : (hovered ? kCardHover : kCardBg);
    COLORREF cardBd = active ? kAccent : (hovered ? RGB(92, 114, 154) : kBorder);
    HBRUSH br = CreateSolidBrush(cardBg);
    HPEN pen = CreatePen(PS_SOLID, active ? 2 : 1, cardBd);
    HGDIOBJ ob = SelectObject(hdc, br), op = SelectObject(hdc, pen);
    int r = static_cast<int>(10 * m_dpi);
    RoundRect(hdc, x0, y0, x1, y1, r, r);
    SelectObject(hdc, ob); SelectObject(hdc, op);
    DeleteObject(br); DeleteObject(pen);

    int pw = (x1 - x0) - static_cast<int>(28 * m_dpi);
    int ph = static_cast<int>(20 * m_dpi);
    int px = x0 + ((x1 - x0) - pw) / 2;
    int py = y0 + static_cast<int>(10 * m_dpi);

    COLORREF fillC = RGB(20, 26, 42), rimC = RGB(120, 224, 255);
    int rad = ph;
    bool chamfer = false, brackets = false, doubleRim = false;
    switch (th) {
    case IslandTheme::AutoSeason:  fillC = RGB(22, 34, 52); rimC = RGB(128, 226, 255); rad = ph; break;
    case IslandTheme::LiquidGlass: fillC = RGB(18, 28, 48); rimC = RGB(214, 240, 255); rad = ph; break;
    case IslandTheme::FrostBreeze: fillC = RGB(18, 34, 58); rimC = RGB(130, 238, 255); chamfer = true; doubleRim = true; break;
    case IslandTheme::SakuraGlow:  fillC = RGB(48, 22, 46); rimC = RGB(255, 162, 208); rad = ph; doubleRim = true; break;
    case IslandTheme::EmeraldSun:  fillC = RGB(16, 38, 34); rimC = RGB(92, 238, 166); rad = static_cast<int>(9 * m_dpi); doubleRim = true; break;
    case IslandTheme::AutumnAmber: fillC = RGB(42, 24, 18); rimC = RGB(255, 178, 86); rad = static_cast<int>(7 * m_dpi); doubleRim = true; break;
    case IslandTheme::CyberNeon:   fillC = RGB(24, 14, 46); rimC = RGB(242, 88, 255); chamfer = true; brackets = true; break;
    case IslandTheme::Obsidian:    fillC = RGB(16, 18, 22); rimC = RGB(178, 190, 208); rad = static_cast<int>(5 * m_dpi); break;
    case IslandTheme::WinterSnowFrame: fillC = RGB(20, 38, 68); rimC = RGB(236, 246, 255); rad = static_cast<int>(8 * m_dpi); doubleRim = true; break;
    case IslandTheme::SpringBonsai:    fillC = RGB(52, 28, 46); rimC = RGB(255, 174, 210); rad = ph; doubleRim = true; break;
    case IslandTheme::SummerSunflower: fillC = RGB(26, 52, 28); rimC = RGB(255, 214, 62); rad = static_cast<int>(9 * m_dpi); doubleRim = true; break;
    case IslandTheme::AutumnPumpkin:   fillC = RGB(48, 24, 14); rimC = RGB(255, 148, 42); rad = static_cast<int>(8 * m_dpi); doubleRim = true; break;
    }

    HBRUSH ib = CreateSolidBrush(fillC);
    HPEN ip = CreatePen(PS_SOLID, doubleRim ? 2 : 1, rimC);
    ob = SelectObject(hdc, ib); op = SelectObject(hdc, ip);
    if (chamfer) {
        int c = static_cast<int>(6 * m_dpi);
        POINT pts[8] = {
            { px + c, py }, { px + pw - c, py },
            { px + pw, py + c }, { px + pw, py + ph - c },
            { px + pw - c, py + ph }, { px + c, py + ph },
            { px, py + ph - c }, { px, py + c }
        };
        Polygon(hdc, pts, 8);
    } else {
        RoundRect(hdc, px, py, px + pw, py + ph, rad, rad);
    }
    SelectObject(hdc, ob); SelectObject(hdc, op);
    DeleteObject(ib); DeleteObject(ip);

    if (brackets) {
        HPEN bp = CreatePen(PS_SOLID, 2, RGB(68, 238, 255));
        op = SelectObject(hdc, bp);
        int bl = static_cast<int>(6 * m_dpi);
        MoveToEx(hdc, px - 2, py + bl, nullptr); LineTo(hdc, px - 2, py - 2); LineTo(hdc, px + bl, py - 2);
        MoveToEx(hdc, px + pw + 2, py + ph - bl, nullptr); LineTo(hdc, px + pw + 2, py + ph + 2); LineTo(hdc, px + pw - bl, py + ph + 2);
        SelectObject(hdc, op); DeleteObject(bp);
    }

    // Seasonal mini accents on the 4 new rich-frame previews!
    if (th == IslandTheme::WinterSnowFrame || th == IslandTheme::SpringBonsai ||
        th == IslandTheme::SummerSunflower || th == IslandTheme::AutumnPumpkin) {
        HPEN np = CreatePen(PS_NULL, 0, 0);
        COLORREF dc = (th == IslandTheme::WinterSnowFrame) ? RGB(236, 246, 255)
                    : (th == IslandTheme::SpringBonsai)    ? RGB(255, 168, 206)
                    : (th == IslandTheme::SummerSunflower) ? RGB(255, 214, 48)
                                                           : RGB(255, 142, 34);
        HBRUSH db = CreateSolidBrush(dc);
        ob = SelectObject(hdc, db); op = SelectObject(hdc, np);
        if (th == IslandTheme::WinterSnowFrame) {
            for (int k = 0; k < 5; ++k) {
                int bx = px + 8 + k * ((pw - 16) / 4);
                Ellipse(hdc, bx - 5, py - 3, bx + 5, py + 4);
            }
        } else if (th == IslandTheme::SpringBonsai) {
            Ellipse(hdc, px - 2, py - 2, px + 8, py + 8);
            Ellipse(hdc, px + pw - 8, py + ph - 8, px + pw + 2, py + ph + 2);
        } else if (th == IslandTheme::SummerSunflower) {
            Ellipse(hdc, px - 2, py + ph - 8, px + 8, py + ph + 2);
            Ellipse(hdc, px + pw - 8, py + ph - 8, px + pw + 2, py + ph + 2);
        } else {
            Ellipse(hdc, px - 2, py + ph - 8, px + 9, py + ph + 2);
            Ellipse(hdc, px + pw - 9, py + ph - 8, px + pw + 2, py + ph + 2);
        }
        SelectObject(hdc, ob); SelectObject(hdc, op);
        DeleteObject(db); DeleteObject(np);
    }

    SetBkMode(hdc, TRANSPARENT);
    SelectObject(hdc, m_fSmall);
    SetTextColor(hdc, active ? RGB(255, 255, 255) : kTextMain);
    RECT rl = { x0 + 4, py + ph + static_cast<int>(4 * m_dpi), x1 - 4, y1 - 3 };
    DrawTextW(hdc, DynamicIsland::GetThemeDisplayName(th), -1, &rl, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

void SettingsWindow::Paint(HDC hdc) {
    RECT cli = {};
    GetClientRect(m_hwnd, &cli);
    int W = cli.right, H = cli.bottom;

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    HBRUSH bgBr = CreateSolidBrush(kBgColor);
    FillRect(mem, &cli, bgBr);
    DeleteObject(bgBr);

    m_hitCount = 0;
    float s = m_dpi;
    int pad = static_cast<int>(20 * s);
    int cw = W - pad * 2;
    int gap = static_cast<int>(7 * s);

    // Header
    HICON hIco = static_cast<HICON>(LoadImageW(m_hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                               static_cast<int>(30 * s), static_cast<int>(30 * s), LR_DEFAULTCOLOR));
    int titleX = pad;
    if (hIco) {
        DrawIconEx(mem, pad, static_cast<int>(14 * s), hIco, static_cast<int>(30 * s), static_cast<int>(30 * s), 0, nullptr, DI_NORMAL);
        DestroyIcon(hIco);
        titleX += static_cast<int>(40 * s);
    }

    SetBkMode(mem, TRANSPARENT);
    SelectObject(mem, m_fTitle);
    SetTextColor(mem, kTextMain);
    RECT rT = { titleX, static_cast<int>(11 * s), W - pad, static_cast<int>(35 * s) };
    DrawTextW(mem, L"DesktopSnow", -1, &rT, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(mem, m_fSmall);
    SetTextColor(mem, kTextMuted);
    RECT rS = { titleX, static_cast<int>(33 * s), W - pad, static_cast<int>(49 * s) };
    DrawTextW(mem, L"Осадки, Dynamic Island, 19 чиби, словарь Т9, профили и бэкап", -1, &rS, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // 5 Navigation Tabs
    const wchar_t* tabs[5] = { L"Осадки", L"Остров", L"Персонажи (25)", L"Т9 и словарь", L"Система" };
    int tabY = static_cast<int>(58 * s), tabH = static_cast<int>(32 * s);
    int tabW = (cw - gap * 4) / 5;
    for (int i = 0; i < 5; ++i) {
        int tx = pad + i * (tabW + gap);
        DrawPill(mem, tx, tabY, tx + tabW, tabY + tabH, tabs[i], m_tab == i, m_hoverIdx == m_hitCount, static_cast<int>(9 * s), kAccent);
        AddHit(tx, tabY, tx + tabW, tabY + tabH, SettingsAction::None, 0, i);
    }

    int cy = static_cast<int>(104 * s);
    int halfW = (cw - gap) / 2;

    if (m_tab == 0) {
        // === ОСАДКИ ===
        SelectObject(mem, m_fSec); SetTextColor(mem, kTextMuted);
        RECT rs = { pad, cy, W - pad, cy + static_cast<int>(16 * s) };
        DrawTextW(mem, L"ВРЕМЯ ГОДА", -1, &rs, DT_LEFT | DT_SINGLELINE);
        cy += static_cast<int>(20 * s);

        const wchar_t* sLbl[4] = { L"❄ Зима", L"🌸 Весна", L"🍃 Лето", L"🍁 Осень" };
        int sw = (cw - gap * 3) / 4, sh = static_cast<int>(32 * s);
        for (int i = 0; i < 4; ++i) {
            int x0 = pad + i * (sw + gap);
            DrawPill(mem, x0, cy, x0 + sw, cy + sh, sLbl[i], static_cast<int>(m_state.season) == i,
                     m_hoverIdx == m_hitCount, static_cast<int>(9 * s), kAccent);
            AddHit(x0, cy, x0 + sw, cy + sh, SettingsAction::SetSeason, i);
        }
        cy += sh + static_cast<int>(12 * s);

        auto drawTriRow = [&](const wchar_t* title, const wchar_t* const labels[3], int curVal, SettingsAction act, const int vals[3]) {
            SelectObject(mem, m_fSec); SetTextColor(mem, kTextMuted);
            RECT rl = { pad, cy, pad + static_cast<int>(142 * s), cy + static_cast<int>(28 * s) };
            DrawTextW(mem, title, -1, &rl, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            int bx0 = pad + static_cast<int>(148 * s);
            int bw = (cw - static_cast<int>(148 * s) - gap * 2) / 3;
            int bh = static_cast<int>(28 * s);
            for (int i = 0; i < 3; ++i) {
                int x = bx0 + i * (bw + gap);
                DrawPill(mem, x, cy, x + bw, cy + bh, labels[i], curVal == vals[i],
                         m_hoverIdx == m_hitCount, static_cast<int>(8 * s), kAccent);
                AddHit(x, cy, x + bw, cy + bh, act, vals[i]);
            }
            cy += bh + static_cast<int>(8 * s);
        };
        const wchar_t* dL[3] = { L"Лёгкий", L"Средний", L"Сильный" };
        const int dV[3] = { 0, 1, 2 };
        drawTriRow(L"ИНТЕНСИВНОСТЬ", dL, static_cast<int>(m_state.density), SettingsAction::SetDensity, dV);
        const wchar_t* tL[3] = { L"Быстро", L"Средне", L"Много" };
        drawTriRow(L"ПОРОГ УБОРЩИКА", tL, static_cast<int>(m_state.threshold), SettingsAction::SetThreshold, dV);
        const wchar_t* fL[3] = { L"24 FPS (Эко)", L"30 FPS (Норма)", L"60 FPS (Плавно)" };
        const int fV[3] = { 24, 30, 60 };
        drawTriRow(L"ЧАСТОТА КАДРОВ", fL, m_state.targetFps, SettingsAction::SetFps, fV);

        cy += static_cast<int>(4 * s);
        SelectObject(mem, m_fSec); SetTextColor(mem, kTextMuted);
        RECT rwx = { pad, cy, W - pad, cy + static_cast<int>(16 * s) };
        DrawTextW(mem, L"АТМОСФЕРА / ПОГОДА ВРУЧНУЮ (Alt+перетаскивание двигает фигурку на окно)", -1, &rwx, DT_LEFT | DT_SINGLELINE);
        cy += static_cast<int>(20 * s);
        const wchar_t* wxL[6] = { L"Авто", L"Ясно", L"Дождь", L"Метель", L"Гроза", L"Звездопад" };
        int wxW = (cw - gap * 5) / 6;
        for (int i = 0; i < 6; ++i) {
            int x0 = pad + i * (wxW + gap);
            DrawPill(mem, x0, cy, x0 + wxW, cy + static_cast<int>(28 * s), wxL[i],
                     static_cast<int>(m_state.weatherOverride) == i, m_hoverIdx == m_hitCount, static_cast<int>(8 * s), kAccent);
            AddHit(x0, cy, x0 + wxW, cy + static_cast<int>(28 * s), SettingsAction::SetWeatherOverride, i);
        }
        cy += static_cast<int>(38 * s);

        DrawToggleRow(mem, pad, cy, halfW, L"Пауза осадков", L"Остановить снег / листья", m_state.paused, SettingsAction::TogglePause, m_hitCount);
        DrawToggleRow(mem, pad + halfW + gap, cy, halfW, L"Поверх развёрнутых", L"Падать на максимиз. окна", m_state.snowOverMaximized, SettingsAction::ToggleOverMax, m_hitCount);
        cy += static_cast<int>(54 * s);
        DrawToggleRow(mem, pad, cy, halfW, L"Пауза в играх", L"Прятать в полноэкр. режиме", m_state.hideInFullscreen, SettingsAction::ToggleHideFullscreen, m_hitCount);
        DrawToggleRow(mem, pad + halfW + gap, cy, halfW, L"Живая погода", L"Дождь / ветер / гроза из сети", m_state.liveWeatherSync, SettingsAction::ToggleLiveWeather, m_hitCount);
        cy += static_cast<int>(56 * s);

        int bh = static_cast<int>(34 * s);
        DrawPill(mem, pad, cy, pad + halfW, cy + bh, L"🚜 Вызвать уборщика сейчас", false, m_hoverIdx == m_hitCount, static_cast<int>(10 * s), kAccent);
        AddHit(pad, cy, pad + halfW, cy + bh, SettingsAction::PlowNow);
        DrawPill(mem, pad + halfW + gap, cy, pad + cw, cy + bh, L"🧹 Убрать всё с экрана", false, m_hoverIdx == m_hitCount, static_cast<int>(10 * s), kAccent);
        AddHit(pad + halfW + gap, cy, pad + cw, cy + bh, SettingsAction::ClearScreen);
    } else if (m_tab == 1) {
        // === ОСТРОВ И СТИЛИ (12 стилей включая 4 сезонных рамки!) ===
        DrawToggleRow(mem, pad, cy, halfW, L"Dynamic Island", L"Показывать остров сверху", m_state.islandEnabled, SettingsAction::ToggleIsland, m_hitCount);
        DrawToggleRow(mem, pad + halfW + gap, cy, halfW, L"Поверх всех окон", L"Удерживать даже над играми", m_state.islandPinnedTop, SettingsAction::ToggleIslandPin, m_hitCount);
        cy += static_cast<int>(54 * s);

        SelectObject(mem, m_fSec); SetTextColor(mem, kTextMuted);
        RECT rst = { pad, cy, W - pad - 120, cy + static_cast<int>(16 * s) };
        DrawTextW(mem, L"СТИЛЬ ОСТРОВА (12: СТЕКЛО + ПЛОТНЫЕ СЕЗОННЫЕ РАМКИ)", -1, &rst, DT_LEFT | DT_SINGLELINE);
        DrawPill(mem, pad + cw - static_cast<int>(126 * s), cy - static_cast<int>(4 * s), pad + cw, cy + static_cast<int>(18 * s),
                 L"🎲 Случайный", false, m_hoverIdx == m_hitCount, static_cast<int>(7 * s), kAccent);
        AddHit(pad + cw - static_cast<int>(126 * s), cy - static_cast<int>(4 * s), pad + cw, cy + static_cast<int>(18 * s), SettingsAction::RandomTheme);
        cy += static_cast<int>(21 * s);

        int gCol = 4, gGap = static_cast<int>(6 * s);
        int gW = (cw - gGap * (gCol - 1)) / gCol;
        int gH = static_cast<int>(49 * s);
        for (int ti = 0; ti < kThemeCount; ++ti) {
            int r = ti / 4, c = ti % 4;
            int x0 = pad + c * (gW + gGap), y0 = cy + r * (gH + gGap);
            auto th = static_cast<IslandTheme>(ti);
            DrawStylePreview(mem, x0, y0, x0 + gW, y0 + gH, th, m_state.theme == th, m_hoverIdx == m_hitCount);
            AddHit(x0, y0, x0 + gW, y0 + gH, SettingsAction::SetTheme, ti);
        }
        cy += gH * 3 + gGap * 2 + static_cast<int>(12 * s);

        SelectObject(mem, m_fSec); SetTextColor(mem, kTextMuted);
        RECT rop = { pad, cy, pad + static_cast<int>(120 * s), cy + static_cast<int>(26 * s) };
        DrawTextW(mem, L"ПРОЗРАЧНОСТЬ", -1, &rop, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        const int ops[4] = { 15, 28, 45, 78 };
        const wchar_t* opL[4] = { L"15% Хрусталь", L"28% Стекло", L"45% Матовый", L"78% Плотный" };
        int ox0 = pad + static_cast<int>(124 * s);
        int ow = (cw - static_cast<int>(124 * s) - gap * 3) / 4;
        int oh = static_cast<int>(26 * s);
        for (int i = 0; i < 4; ++i) {
            int x = ox0 + i * (ow + gap);
            bool act = (i == 0 && m_state.islandOpacity <= 18) ||
                       (i == 1 && m_state.islandOpacity > 18 && m_state.islandOpacity <= 35) ||
                       (i == 2 && m_state.islandOpacity > 35 && m_state.islandOpacity <= 60) ||
                       (i == 3 && m_state.islandOpacity > 60);
            DrawPill(mem, x, cy, x + ow, cy + oh, opL[i], act, m_hoverIdx == m_hitCount, static_cast<int>(8 * s), kAccent);
            AddHit(x, cy, x + ow, cy + oh, SettingsAction::SetOpacity, ops[i]);
        }
        cy += oh + static_cast<int>(10 * s);

        int th = static_cast<int>(29 * s);
        int qW = (cw - gap * 3) / 4;
        DrawPill(mem, pad, cy, pad + qW, cy + th, m_state.showLyricsOnPill ? L"✓ Караоке" : L"Караоке",
                 m_state.showLyricsOnPill, m_hoverIdx == m_hitCount, static_cast<int>(8 * s), kAccent);
        AddHit(pad, cy, pad + qW, cy + th, SettingsAction::ToggleLyrics);
        DrawPill(mem, pad + (qW + gap), cy, pad + qW * 2 + gap, cy + th, m_state.musicVisualizerEnabled ? L"✓ Визуализатор" : L"Визуализатор",
                 m_state.musicVisualizerEnabled, m_hoverIdx == m_hitCount, static_cast<int>(8 * s), kAccent);
        AddHit(pad + (qW + gap), cy, pad + qW * 2 + gap, cy + th, SettingsAction::ToggleMusicViz);
        DrawPill(mem, pad + (qW + gap) * 2, cy, pad + qW * 3 + gap * 2, cy + th, m_state.extendedEqEnabled ? L"✓ 16-EQ" : L"16-EQ",
                 m_state.extendedEqEnabled, m_hoverIdx == m_hitCount, static_cast<int>(8 * s), kAccent);
        AddHit(pad + (qW + gap) * 2, cy, pad + qW * 3 + gap * 2, cy + th, SettingsAction::ToggleExtendedEq);
        DrawPill(mem, pad + (qW + gap) * 3, cy, pad + cw, cy + th, m_state.nightTintEnabled ? L"✓ Ночь 22–07" : L"Ночь 22–07",
                 m_state.nightTintEnabled, m_hoverIdx == m_hitCount, static_cast<int>(8 * s), kAccent);
        AddHit(pad + (qW + gap) * 3, cy, pad + cw, cy + th, SettingsAction::ToggleNightTint);
        cy += th + static_cast<int>(7 * s);

        DrawPill(mem, pad, cy, pad + qW, cy + th, m_state.showMiniEqEdge ? L"✓ Мини-EQ" : L"Мини-EQ",
                 m_state.showMiniEqEdge, m_hoverIdx == m_hitCount, static_cast<int>(8 * s), kAccent);
        AddHit(pad, cy, pad + qW, cy + th, SettingsAction::ToggleMiniEq);
        DrawPill(mem, pad + (qW + gap), cy, pad + qW * 2 + gap, cy + th, m_state.showLayoutCapsInd ? L"✓ RU/EN/CAPS" : L"RU/EN/CAPS",
                 m_state.showLayoutCapsInd, m_hoverIdx == m_hitCount, static_cast<int>(8 * s), kAccent);
        AddHit(pad + (qW + gap), cy, pad + qW * 2 + gap, cy + th, SettingsAction::ToggleLayoutInd);
        DrawPill(mem, pad + (qW + gap) * 2, cy, pad + qW * 3 + gap * 2, cy + th, m_state.chibiSpeechBubbles ? L"✓ Реплики чиби" : L"Реплики чиби",
                 m_state.chibiSpeechBubbles, m_hoverIdx == m_hitCount, static_cast<int>(8 * s), kAccent);
        AddHit(pad + (qW + gap) * 2, cy, pad + qW * 3 + gap * 2, cy + th, SettingsAction::ToggleSpeechBubbles);
        DrawPill(mem, pad + (qW + gap) * 3, cy, pad + cw, cy + th, m_state.holidayEasterEggs ? L"✓ Праздники" : L"Праздники",
                 m_state.holidayEasterEggs, m_hoverIdx == m_hitCount, static_cast<int>(8 * s), kAccent);
        AddHit(pad + (qW + gap) * 3, cy, pad + cw, cy + th, SettingsAction::ToggleHolidays);
    } else if (m_tab == 2) {
        // === ПЕРСОНАЖИ (25 чиби, включая 6 из Dota 2!) ===
        int fLvl = ChibiEngine::FriendshipLevelFromXp(m_state.chibiFriendshipXp);
        wchar_t fBuf[128] = {};
        swprintf_s(fBuf, L"Дружба: Ур. %d · %d XP · %s",
                   fLvl, m_state.chibiFriendshipXp, ChibiEngine::GetAccessoryName(fLvl));
        HBRUSH fb = CreateSolidBrush(kCardBg);
        HPEN fp = CreatePen(PS_SOLID, 1, RGB(78, 128, 178));
        HGDIOBJ ob = SelectObject(mem, fb), op = SelectObject(mem, fp);
        RoundRect(mem, pad, cy, pad + cw - static_cast<int>(136 * s), cy + static_cast<int>(32 * s), static_cast<int>(9 * s), static_cast<int>(9 * s));
        SelectObject(mem, ob); SelectObject(mem, op);
        DeleteObject(fb); DeleteObject(fp);
        SelectObject(mem, m_fBtn); SetTextColor(mem, RGB(255, 222, 118));
        RECT rf = { pad + 12, cy, pad + cw - static_cast<int>(142 * s), cy + static_cast<int>(32 * s) };
        DrawTextW(mem, fBuf, -1, &rf, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawPill(mem, pad + cw - static_cast<int>(128 * s), cy, pad + cw, cy + static_cast<int>(32 * s),
                 L"🎲 Случайный", false, m_hoverIdx == m_hitCount, static_cast<int>(9 * s), kAccent);
        AddHit(pad + cw - static_cast<int>(128 * s), cy, pad + cw, cy + static_cast<int>(32 * s), SettingsAction::RandomChibi);
        cy += static_cast<int>(42 * s);

        int cols = 5, cg = static_cast<int>(6 * s);
        int bW = (cw - cg * (cols - 1)) / cols;
        int bH = static_cast<int>(36 * s);
        for (int ci = 0; ci < kChibiCount; ++ci) {
            int r = ci / cols, c = ci % cols;
            int x0 = pad + c * (bW + cg), y0 = cy + r * (bH + cg);
            auto ct = static_cast<ChibiType>(ci);
            bool act = (m_state.chibi == ct);
            COLORREF ac = (ci >= 19) ? RGB(118, 242, 168) : ((ci >= 16) ? RGB(255, 198, 92) : kAccent);
            DrawPill(mem, x0, y0, x0 + bW, y0 + bH, ChibiEngine::GetChibiDisplayName(ct),
                     act, m_hoverIdx == m_hitCount, static_cast<int>(8 * s), ac, ci >= 16);
            AddHit(x0, y0, x0 + bW, y0 + bH, SettingsAction::SetChibi, ci);
        }
        cy += ((kChibiCount + cols - 1) / cols) * (bH + cg) + static_cast<int>(16 * s);

        int ah = static_cast<int>(36 * s);
        DrawPill(mem, pad, cy, pad + halfW, cy + ah,
                 m_isPerched ? L"↩ Вернуть на остров" : L"🪟 Посадить на окно",
                 m_isPerched, m_hoverIdx == m_hitCount, static_cast<int>(10 * s), kAccent);
        AddHit(pad, cy, pad + halfW, cy + ah, SettingsAction::TogglePerch);
        DrawPill(mem, pad + halfW + gap, cy, pad + cw, cy + ah,
                 L"⚡ Позвать напарника (дуэт)", false, m_hoverIdx == m_hitCount, static_cast<int>(10 * s), kAccent);
        AddHit(pad + halfW + gap, cy, pad + cw, cy + ah, SettingsAction::TriggerGuest);
    } else if (m_tab == 3) {
        // === Т9 И СЛОВАРЬ ===
        DrawToggleRow(mem, pad, cy, cw,
                      L"Т9 везде (автоисправление + автопунктуация)",
                      L"Telegram, Discord, браузер, Блокнот · запятые, ?/., раскладка RU↔EN, « — », CapsLock",
                      m_state.t9Enabled, SettingsAction::ToggleT9, m_hitCount);
        cy += static_cast<int>(58 * s);

        SelectObject(mem, m_fSec); SetTextColor(mem, kTextMuted);
        wchar_t hd[96] = {};
        int uwCount = m_t9 ? m_t9->UserWordCount() : 0;
        int scCount = m_t9 ? m_t9->ShortcutCount() : 0;
        swprintf_s(hd, L"ВЫУЧЕННЫЕ СЛОВА (%d) И СВОИ СОКРАЩЕНИЯ (%d)", uwCount, scCount);
        RECT rh = { pad, cy, W - pad, cy + static_cast<int>(16 * s) };
        DrawTextW(mem, hd, -1, &rh, DT_LEFT | DT_SINGLELINE);
        cy += static_cast<int>(22 * s);

        // Display up to 16 recent learned words as removable chips
        int wCols = 4, wH = static_cast<int>(28 * s);
        int wW = (cw - gap * (wCols - 1)) / wCols;
        int showW = uwCount > 16 ? 16 : uwCount;
        if (showW == 0) {
            HBRUSH eb = CreateSolidBrush(kCardBg);
            HPEN ep = CreatePen(PS_SOLID, 1, kBorder);
            HGDIOBJ ob = SelectObject(mem, eb), op = SelectObject(mem, ep);
            RoundRect(mem, pad, cy, pad + cw, cy + static_cast<int>(58 * s), static_cast<int>(10 * s), static_cast<int>(10 * s));
            SelectObject(mem, ob); SelectObject(mem, op);
            DeleteObject(eb); DeleteObject(ep);
            SelectObject(mem, m_fSmall); SetTextColor(mem, kTextMuted);
            RECT re = { pad + 14, cy, pad + cw - 14, cy + static_cast<int>(58 * s) };
            DrawTextW(mem, L"Словарь пока пуст — печатайте с включённым Т9, и программа запомнит ваши слова автоматически.", -1, &re, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            cy += static_cast<int>(68 * s);
        } else {
            for (int i = 0; i < showW; ++i) {
                int r = i / wCols, c = i % wCols;
                int x0 = pad + c * (wW + gap), y0 = cy + r * (wH + gap);
                wchar_t lbl[40] = {};
                swprintf_s(lbl, L"%s  ×", m_t9->UserWordAt(i));
                DrawPill(mem, x0, y0, x0 + wW, y0 + wH, lbl, false, m_hoverIdx == m_hitCount, static_cast<int>(8 * s), kAccent);
                AddHit(x0, y0, x0 + wW, y0 + wH, SettingsAction::T9RemoveWord, i);
            }
            cy += ((showW + wCols - 1) / wCols) * (wH + gap) + static_cast<int>(12 * s);
        }

        int bh = static_cast<int>(34 * s);
        DrawPill(mem, pad, cy, pad + halfW, cy + bh, L"➕ Добавить сокращение (пример: дп → добро пожаловать)", false, m_hoverIdx == m_hitCount, static_cast<int>(9 * s), kAccent);
        AddHit(pad, cy, pad + halfW, cy + bh, SettingsAction::T9AddSampleShortcut);
        DrawPill(mem, pad + halfW + gap, cy, pad + cw, cy + bh, L"🗑 Сбросить выученный словарь", false, m_hoverIdx == m_hitCount, static_cast<int>(9 * s), kDangerBd);
        AddHit(pad + halfW + gap, cy, pad + cw, cy + bh, SettingsAction::T9ResetDict);
        cy += bh + static_cast<int>(14 * s);

        // Info box
        int ih = static_cast<int>(82 * s);
        HBRUSH ib = CreateSolidBrush(kCardBg);
        HPEN ip = CreatePen(PS_SOLID, 1, kBorder);
        HGDIOBJ ob = SelectObject(mem, ib), op = SelectObject(mem, ip);
        RoundRect(mem, pad, cy, pad + cw, cy + ih, static_cast<int>(10 * s), static_cast<int>(10 * s));
        SelectObject(mem, ob); SelectObject(mem, op);
        DeleteObject(ib); DeleteObject(ip);
        SelectObject(mem, m_fSmall); SetTextColor(mem, kTextMuted);
        RECT ri = { pad + 14, cy + 10, pad + cw - 14, cy + ih - 8 };
        DrawTextW(mem,
                  L"• Клик по слову выше удаляет его из словаря. Файл: %LOCALAPPDATA%\\DesktopSnow\\t9_words.txt\n"
                  L"• Сокращения хранятся в формате: слово[TAB]замена (можно редактировать вручную в Блокноте).\n"
                  L"• Пробел: чинит опечатки, жи/ши, ча/ща, ghbdtn→привет, CapsLock, ставит запятые и « — ».",
                  -1, &ri, DT_LEFT | DT_WORDBREAK);
    } else {
        // === СИСТЕМА, ПРОФИЛИ, БЭКАП, ОБНОВЛЕНИЯ ===
        SelectObject(mem, m_fSec); SetTextColor(mem, kTextMuted);
        RECT rp = { pad, cy, W - pad, cy + static_cast<int>(16 * s) };
        DrawTextW(mem, L"ПРОФИЛЬ РАБОТЫ", -1, &rp, DT_LEFT | DT_SINGLELINE);
        cy += static_cast<int>(20 * s);
        const wchar_t* pLbl[4] = { L"Свой", L"💼 Работа", L"🎮 Игра", L"☕ Отдых" };
        int pw = (cw - gap * 3) / 4;
        for (int i = 0; i < 4; ++i) {
            int x0 = pad + i * (pw + gap);
            DrawPill(mem, x0, cy, x0 + pw, cy + static_cast<int>(32 * s), pLbl[i],
                     static_cast<int>(m_state.profile) == i, m_hoverIdx == m_hitCount, static_cast<int>(9 * s), kAccent);
            AddHit(x0, cy, x0 + pw, cy + static_cast<int>(32 * s), SettingsAction::SetProfile, i);
        }
        cy += static_cast<int>(44 * s);

        DrawToggleRow(mem, pad, cy, halfW, L"Низкий заряд (<20%)", L"Сигнал для беспроводных", m_state.lowBatteryAlert, SettingsAction::ToggleLowBatAlert, m_hitCount);
        DrawToggleRow(mem, pad + halfW + gap, cy, halfW, L"Напоминание о перерыве", L"Размяться и попить воды", m_state.breakReminderEnabled, SettingsAction::ToggleBreakReminder, m_hitCount);
        cy += static_cast<int>(54 * s);
        DrawToggleRow(mem, pad, cy, halfW, L"Аптайм и курс USD/RUB", L"Вкладка «Сист.» в острове", m_state.showUptimeCurrency, SettingsAction::ToggleUptimeCurrency, m_hitCount);
        DrawToggleRow(mem, pad + halfW + gap, cy, halfW, L"Горячие клавиши", L"Ctrl+Alt+S/W/D/P/C", m_state.hotkeysEnabled, SettingsAction::ToggleHotkeys, m_hitCount);
        cy += static_cast<int>(54 * s);
        DrawToggleRow(mem, pad, cy, halfW, L"Автозапуск с Windows", L"Запуск в трее при входе", m_isAutostart, SettingsAction::ToggleAutostart, m_hitCount);
        wchar_t brLbl[40] = {};
        swprintf_s(brLbl, L"⏱ Интервал перерыва: %d мин", m_state.breakReminderMin);
        DrawPill(mem, pad + halfW + gap, cy + static_cast<int>(6 * s), pad + cw, cy + static_cast<int>(42 * s), brLbl, false, m_hoverIdx == m_hitCount, static_cast<int>(9 * s), kAccent);
        AddHit(pad + halfW + gap, cy + static_cast<int>(6 * s), pad + cw, cy + static_cast<int>(42 * s), SettingsAction::CycleBreakMin);
        cy += static_cast<int>(60 * s);

        int bh = static_cast<int>(34 * s);
        int tW = (cw - gap * 2) / 3;
        DrawPill(mem, pad, cy, pad + tW, cy + bh, L"💾 Экспорт (.dsnow)", false, m_hoverIdx == m_hitCount, static_cast<int>(9 * s), kAccent);
        AddHit(pad, cy, pad + tW, cy + bh, SettingsAction::ExportData);
        DrawPill(mem, pad + tW + gap, cy, pad + tW * 2 + gap, cy + bh, L"📂 Импорт (.dsnow)", false, m_hoverIdx == m_hitCount, static_cast<int>(9 * s), kAccent);
        AddHit(pad + tW + gap, cy, pad + tW * 2 + gap, cy + bh, SettingsAction::ImportData);
        DrawPill(mem, pad + (tW + gap) * 2, cy, pad + cw, cy + bh, L"🔄 Проверить обновление", false, m_hoverIdx == m_hitCount, static_cast<int>(9 * s), kAccent);
        AddHit(pad + (tW + gap) * 2, cy, pad + cw, cy + bh, SettingsAction::CheckUpdates);
        if (m_updateStatus[0]) {
            SelectObject(mem, m_fSmall); SetTextColor(mem, kAccent);
            RECT ru = { pad, cy + bh + static_cast<int>(8 * s), pad + cw, cy + bh + static_cast<int>(28 * s) };
            DrawTextW(mem, m_updateStatus, -1, &ru, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
    }

    // Footer separator + footer bar
    int divY = H - static_cast<int>(58 * s);
    HPEN divPen = CreatePen(PS_SOLID, 1, kDivider);
    HGDIOBJ oldP = SelectObject(mem, divPen);
    MoveToEx(mem, pad, divY, nullptr);
    LineTo(mem, W - pad, divY);
    SelectObject(mem, oldP);
    DeleteObject(divPen);

    int footH = static_cast<int>(34 * s);
    int footY = divY + static_cast<int>(12 * s);
    int exitW = static_cast<int>(172 * s);
    int exitX = W - pad - exitW;

    SelectObject(mem, m_fSmall); SetTextColor(mem, kTextMuted);
    RECT rhint = { pad, footY, exitX - static_cast<int>(12 * s), footY + footH };
    DrawTextW(mem, L"Сворачивание скрывает окно в трей · ПКМ по иконке — быстрое меню", -1, &rhint, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    HBRUSH db = CreateSolidBrush(m_hoverIdx == m_hitCount ? kDangerHov : kDangerBg);
    HPEN dp = CreatePen(PS_SOLID, 1, kDangerBd);
    HGDIOBJ ob = SelectObject(mem, db), op = SelectObject(mem, dp);
    RoundRect(mem, exitX, footY, exitX + exitW, footY + footH, static_cast<int>(10 * s), static_cast<int>(10 * s));
    SelectObject(mem, ob); SelectObject(mem, op);
    DeleteObject(db); DeleteObject(dp);
    SelectObject(mem, m_fBtn); SetTextColor(mem, RGB(255, 224, 228));
    RECT rex = { exitX, footY, exitX + exitW, footY + footH };
    DrawTextW(mem, L"Выход из программы", -1, &rex, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    AddHit(exitX, footY, exitX + exitW, footY + footH, SettingsAction::ExitApp);

    BitBlt(hdc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMsg(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleMsg(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        m_fTitle = MakeUiFont(static_cast<int>(20 * m_dpi), FW_BOLD);
        m_fSub   = MakeUiFont(static_cast<int>(12.5f * m_dpi), FW_NORMAL);
        m_fTab   = MakeUiFont(static_cast<int>(13 * m_dpi), FW_SEMIBOLD);
        m_fSec   = MakeUiFont(static_cast<int>(10.5f * m_dpi), FW_SEMIBOLD);
        m_fBtn   = MakeUiFont(static_cast<int>(12.5f * m_dpi), FW_NORMAL);
        m_fSmall = MakeUiFont(static_cast<int>(11 * m_dpi), FW_NORMAL);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps = {};
        HDC hdc = BeginPaint(hwnd, &ps);
        Paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_MOUSEMOVE: {
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        int found = -1;
        for (int i = 0; i < m_hitCount; ++i) {
            if (PtInRect(&m_hits[i].rc, pt)) { found = i; break; }
        }
        if (found != m_hoverIdx) {
            m_hoverIdx = found;
            SetCursor(LoadCursorW(nullptr, found >= 0 ? IDC_HAND : IDC_ARROW));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        for (int i = 0; i < m_hitCount; ++i) {
            if (PtInRect(&m_hits[i].rc, pt)) {
                const HitItem hi = m_hits[i];
                if (hi.tabSwitch >= 0) {
                    m_tab = hi.tabSwitch;
                    m_hoverIdx = -1;
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else if (m_cb && hi.act != SettingsAction::None) {
                    m_cb(m_cbCtx, hi.act, hi.val);
                }
                return 0;
            }
        }
        return 0;
    }

    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_MINIMIZE) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        break;

    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        break;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (m_fTitle) { DeleteObject(m_fTitle); m_fTitle = nullptr; }
        if (m_fSub)   { DeleteObject(m_fSub);   m_fSub = nullptr; }
        if (m_fTab)   { DeleteObject(m_fTab);   m_fTab = nullptr; }
        if (m_fSec)   { DeleteObject(m_fSec);   m_fSec = nullptr; }
        if (m_fBtn)   { DeleteObject(m_fBtn);   m_fBtn = nullptr; }
        if (m_fSmall) { DeleteObject(m_fSmall); m_fSmall = nullptr; }
        m_hwnd = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace ds
