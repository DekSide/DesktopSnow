#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <stdio.h>
#include <stdint.h>
#include "../src/version.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "dwmapi.lib")

namespace {

constexpr UINT kResAppExe = 201;
constexpr wchar_t kAppName[] = L"DesktopSnow";
constexpr wchar_t kAppExeName[] = L"DesktopSnow.exe";
constexpr wchar_t kAppVersion[] = DS_VERSION_W;
constexpr wchar_t kAppPublisher[] = L"DekSide";
constexpr wchar_t kUninstallRegPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DesktopSnow";
constexpr wchar_t kRunRegPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"DesktopSnow";

// Official Total Black / macOS installer palette
constexpr COLORREF kBgColor   = RGB(0, 0, 0);
constexpr COLORREF kCardBg    = RGB(17, 17, 20);
constexpr COLORREF kCardHover = RGB(26, 26, 31);
constexpr COLORREF kBorder    = RGB(42, 42, 48);
constexpr COLORREF kDivider   = RGB(30, 30, 35);
constexpr COLORREF kTextMain  = RGB(245, 245, 247);
constexpr COLORREF kTextMuted = RGB(142, 142, 150);
constexpr COLORREF kAccent    = RGB(48, 209, 88);
constexpr COLORREF kAccentBg  = RGB(36, 156, 68);
constexpr COLORREF kAccentHov = RGB(48, 186, 84);
constexpr COLORREF kSuccess   = RGB(48, 209, 88);

static const wchar_t kLicenseText[] =
    L"ЛИЦЕНЗИОННОЕ СОГЛАШЕНИЕ DESKTOPSNOW (MIT LICENSE)\r\n"
    L"Copyright (c) 2026 DekSide\r\n"
    L"\r\n"
    L"Настоящим предоставляется бесплатная неисключительная лицензия любому лицу, "
    L"получившему копию программного обеспечения DesktopSnow и сопутствующей документации.\r\n"
    L"\r\n"
    L"1. Разрешается использовать, копировать, изменять, объединять, публиковать и распространять "
    L"копии программы с сохранением уведомления об авторских правах DekSide.\r\n"
    L"2. Приложение работает локально в пространстве пользователя и не требует прав администратора.\r\n"
    L"3. Сетевые запросы выполняются только к открытым API (Open-Meteo / wttr.in для погоды, "
    L"lrclib.net для текста песен, api.github.com для проверки обновлений, ЦБ РФ для курса USD/RUB).\r\n"
    L"4. Программа предоставляется «КАК ЕСТЬ» (AS IS), без каких-либо явных или подразумеваемых гарантий. "
    L"Правообладатель не несёт ответственности за любой прямой или косвенный ущерб.\r\n"
    L"\r\n"
    L"Устанавливая галочку ниже и продолжая установку, вы принимаете условия соглашения.";

enum HitId : int {
    HIT_NONE = 0,
    HIT_BROWSE,
    HIT_CHK_ACCEPT,
    HIT_CHK_DESKTOP,
    HIT_CHK_STARTMENU,
    HIT_CHK_AUTOSTART,
    HIT_CHK_LAUNCH,
    HIT_BACK,
    HIT_INSTALL,
    HIT_CANCEL
};

struct HitBox {
    RECT rc = {};
    HitId id = HIT_NONE;
};

struct SetupState {
    HWND hwnd = nullptr;
    HWND editPath = nullptr;
    HWND editLicense = nullptr;
    HINSTANCE hInst = nullptr;
    int step = 0; // 0 = Welcome & License, 1 = Path & Options, 2 = Done
    bool licenseAccepted = false;
    bool mkDesktop = true;
    bool mkStart = true;
    bool autostart = false;
    bool launchAfter = true;
    bool installing = false;
    bool installedOk = false;
    float progress = 0.0f;
    wchar_t status[160] = L"Издатель: DekSide · Установка не требует прав администратора";
    wchar_t installedExe[MAX_PATH] = {};
    int hoverId = HIT_NONE;
    int hitCount = 0;
    HitBox hits[16] = {};
    HFONT fTitle = nullptr;
    HFONT fSub = nullptr;
    HFONT fSec = nullptr;
    HFONT fUi = nullptr;
    HFONT fBtn = nullptr;
    HFONT fSmall = nullptr;
    HBRUSH editBg = nullptr;
} g_ui;

void WriteStdoutUtf8(const wchar_t* msg) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!h || h == INVALID_HANDLE_VALUE) return;
    char buf[1024] = {};
    int n = WideCharToMultiByte(CP_UTF8, 0, msg, -1, buf, sizeof(buf), nullptr, nullptr);
    if (n > 1) {
        DWORD wr = 0;
        WriteFile(h, buf, static_cast<DWORD>(n - 1), &wr, nullptr);
    }
}

void GetDefaultInstallDir(wchar_t* out, DWORD cap) {
    wchar_t la[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", la, MAX_PATH) > 0) {
        swprintf_s(out, cap, L"%s\\Programs\\DesktopSnow", la);
        return;
    }
    wchar_t up[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"USERPROFILE", up, MAX_PATH) > 0) {
        swprintf_s(out, cap, L"%s\\AppData\\Local\\Programs\\DesktopSnow", up);
        return;
    }
    lstrcpynW(out, L"C:\\DesktopSnow", static_cast<int>(cap));
}

bool GetDesktopDir(wchar_t* out, DWORD cap) {
    PWSTR pKnown = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_CREATE, nullptr, &pKnown)) && pKnown && pKnown[0]) {
        lstrcpynW(out, pKnown, static_cast<int>(cap));
        CoTaskMemFree(pKnown);
        return true;
    }
    if (pKnown) CoTaskMemFree(pKnown);
    return SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, out) == S_OK && out[0];
}

bool GetStartMenuDir(wchar_t* out, DWORD cap) {
    wchar_t base[MAX_PATH] = {};
    if (SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, base) != S_OK || !base[0]) return false;
    swprintf_s(out, cap, L"%s\\DesktopSnow", base);
    return true;
}

void EnsureDirRecursive(const wchar_t* path) {
    wchar_t tmp[MAX_PATH] = {};
    lstrcpynW(tmp, path, MAX_PATH);
    size_t len = lstrlenW(tmp);
    for (size_t i = 3; i < len; ++i) {
        if (tmp[i] == L'\\' || tmp[i] == L'/') {
            wchar_t saved = tmp[i];
            tmp[i] = 0;
            CreateDirectoryW(tmp, nullptr);
            tmp[i] = saved;
        }
    }
    CreateDirectoryW(tmp, nullptr);
}

bool LoadEmbeddedExe(const void** outPtr, DWORD* outSize) {
    HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(kResAppExe), RT_RCDATA);
    if (!hRes) return false;
    DWORD sz = SizeofResource(nullptr, hRes);
    HGLOBAL hGlob = LoadResource(nullptr, hRes);
    if (!hGlob || sz == 0) return false;
    void* p = LockResource(hGlob);
    if (!p) return false;
    *outPtr = p;
    *outSize = sz;
    return true;
}

bool WriteBytesToFile(const wchar_t* path, const void* data, DWORD size) {
    HANDLE hFile = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    DWORD total = 0;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    while (total < size) {
        DWORD wr = 0;
        if (!WriteFile(hFile, p + total, size - total, &wr, nullptr) || wr == 0) {
            CloseHandle(hFile);
            return false;
        }
        total += wr;
    }
    CloseHandle(hFile);
    return true;
}

bool CreateShortcut(const wchar_t* lnkPath, const wchar_t* targetExe, const wchar_t* workDir,
                    const wchar_t* desc, bool notifyDesktop) {
    wchar_t parent[MAX_PATH] = {};
    lstrcpynW(parent, lnkPath, MAX_PATH);
    for (int i = lstrlenW(parent) - 1; i >= 0; --i) {
        if (parent[i] == L'\\' || parent[i] == L'/') { parent[i] = 0; break; }
    }
    EnsureDirRecursive(parent);

    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellLinkW* psl = nullptr;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IShellLinkW, reinterpret_cast<void**>(&psl))) && psl) {
        psl->SetPath(targetExe);
        psl->SetWorkingDirectory(workDir);
        psl->SetDescription(desc);
        psl->SetIconLocation(targetExe, 0);
        IPersistFile* ppf = nullptr;
        if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&ppf))) && ppf) {
            ok = SUCCEEDED(ppf->Save(lnkPath, TRUE));
            ppf->Release();
        }
        psl->Release();
    }
    if (SUCCEEDED(hrInit)) CoUninitialize();
    if (ok && notifyDesktop) {
        // Tell Explorer immediately so the new Desktop shortcut icon shows up without pressing F5
        SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSH, lnkPath, nullptr);
        SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW | SHCNF_FLUSH, parent, nullptr);
    }
    return ok;
}

void RegSetSz(const wchar_t* subkey, const wchar_t* name, const wchar_t* val) {
    HKEY hk = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(hk, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(val),
                       static_cast<DWORD>((lstrlenW(val) + 1) * sizeof(wchar_t)));
        RegCloseKey(hk);
    }
}

void RegSetDw(const wchar_t* subkey, const wchar_t* name, DWORD val) {
    HKEY hk = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(hk, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
        RegCloseKey(hk);
    }
}

void SetAutostart(const wchar_t* exePath) {
    if (exePath && exePath[0]) {
        wchar_t q[MAX_PATH + 4] = {};
        swprintf_s(q, L"\"%s\"", exePath);
        RegSetSz(kRunRegPath, kRunValueName, q);
    } else {
        HKEY hk = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_SET_VALUE, &hk) == ERROR_SUCCESS) {
            RegDeleteValueW(hk, kRunValueName);
            RegCloseKey(hk);
        }
    }
}

bool PerformInstall(const wchar_t* installDir, bool mkDesktop, bool mkStart, bool autostart,
                    bool regWindows, const wchar_t* customDesktopDir,
                    wchar_t* outExe, DWORD outExeCap, wchar_t* outLnk, DWORD outLnkCap,
                    wchar_t* outErr, DWORD outErrCap) {
    if (outLnk && outLnkCap > 0) outLnk[0] = 0;
    const void* exeData = nullptr;
    DWORD exeSize = 0;
    if (!LoadEmbeddedExe(&exeData, &exeSize)) {
        swprintf_s(outErr, outErrCap, L"Не найден встроенный %s.", kAppExeName);
        return false;
    }

    EnsureDirRecursive(installDir);
    wchar_t exePath[MAX_PATH] = {};
    swprintf_s(exePath, L"%s\\%s", installDir, kAppExeName);
    if (!WriteBytesToFile(exePath, exeData, exeSize)) {
        swprintf_s(outErr, outErrCap,
                   L"Не удалось записать %s.\nЕсли программа уже запущена, закройте её в трее и повторите.",
                   kAppExeName);
        return false;
    }

    wchar_t uninstPath[MAX_PATH] = {};
    swprintf_s(uninstPath, L"%s\\Uninstall.exe", installDir);
    wchar_t selfPath[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, selfPath, MAX_PATH) > 0 && lstrcmpiW(selfPath, uninstPath) != 0) {
        CopyFileW(selfPath, uninstPath, FALSE);
    }

    const wchar_t* desc = L"DesktopSnow — сезонные осадки, Dynamic Island, чиби-персонажи и Т9";
    if (mkDesktop) {
        wchar_t dDir[MAX_PATH] = {};
        bool gotDir = false;
        if (customDesktopDir && customDesktopDir[0]) {
            lstrcpynW(dDir, customDesktopDir, MAX_PATH);
            gotDir = true;
        } else {
            gotDir = GetDesktopDir(dDir, MAX_PATH);
        }
        if (gotDir) {
            wchar_t lnk[MAX_PATH] = {};
            swprintf_s(lnk, L"%s\\DesktopSnow.lnk", dDir);
            if (CreateShortcut(lnk, exePath, installDir, desc, !customDesktopDir)) {
                if (outLnk && outLnkCap > 0) lstrcpynW(outLnk, lnk, static_cast<int>(outLnkCap));
            }
        }
    }
    if (mkStart) {
        wchar_t smDir[MAX_PATH] = {};
        if (GetStartMenuDir(smDir, MAX_PATH)) {
            wchar_t lnk[MAX_PATH] = {};
            swprintf_s(lnk, L"%s\\DesktopSnow.lnk", smDir);
            CreateShortcut(lnk, exePath, installDir, desc, false);
            wchar_t lnkU[MAX_PATH] = {};
            swprintf_s(lnkU, L"%s\\Удалить DesktopSnow.lnk", smDir);
            CreateShortcut(lnkU, uninstPath, installDir, L"Удалить DesktopSnow", false);
        }
    }
    if (autostart) {
        SetAutostart(exePath);
    }
    if (regWindows) {
        wchar_t uninstCmd[MAX_PATH + 24] = {};
        swprintf_s(uninstCmd, L"\"%s\" --uninstall", uninstPath);
        RegSetSz(kUninstallRegPath, L"DisplayName", kAppName);
        RegSetSz(kUninstallRegPath, L"DisplayVersion", kAppVersion);
        RegSetSz(kUninstallRegPath, L"Publisher", kAppPublisher);
        RegSetSz(kUninstallRegPath, L"InstallLocation", installDir);
        RegSetSz(kUninstallRegPath, L"DisplayIcon", exePath);
        RegSetSz(kUninstallRegPath, L"UninstallString", uninstCmd);
        RegSetDw(kUninstallRegPath, L"EstimatedSize", exeSize / 1024);
        RegSetDw(kUninstallRegPath, L"NoModify", 1);
        RegSetDw(kUninstallRegPath, L"NoRepair", 1);
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    lstrcpynW(outExe, exePath, static_cast<int>(outExeCap));
    return true;
}

void PerformUninstall(bool silent) {
    if (!silent) {
        int ans = MessageBoxW(nullptr,
            L"Удалить DesktopSnow, ярлыки и автозапуск с этого компьютера?",
            L"Удаление DesktopSnow",
            MB_YESNO | MB_ICONINFORMATION);
        if (ans != IDYES) return;
    }
    SetAutostart(nullptr);
    wchar_t dDir[MAX_PATH] = {};
    if (GetDesktopDir(dDir, MAX_PATH)) {
        wchar_t lnk[MAX_PATH] = {};
        swprintf_s(lnk, L"%s\\DesktopSnow.lnk", dDir);
        DeleteFileW(lnk);
        SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW | SHCNF_FLUSH, lnk, nullptr);
    }
    wchar_t smDir[MAX_PATH] = {};
    if (GetStartMenuDir(smDir, MAX_PATH)) {
        wchar_t lnk[MAX_PATH] = {};
        swprintf_s(lnk, L"%s\\DesktopSnow.lnk", smDir);
        DeleteFileW(lnk);
        swprintf_s(lnk, L"%s\\Удалить DesktopSnow.lnk", smDir);
        DeleteFileW(lnk);
        RemoveDirectoryW(smDir);
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallRegPath);
    wchar_t dir[MAX_PATH] = {};
    GetDefaultInstallDir(dir, MAX_PATH);
    wchar_t exePath[MAX_PATH] = {};
    swprintf_s(exePath, L"%s\\%s", dir, kAppExeName);
    DeleteFileW(exePath);
    if (!silent) {
        MessageBoxW(nullptr,
            L"DesktopSnow удалён. Файл Uninstall.exe можно удалить вручную.",
            L"Удаление завершено",
            MB_OK | MB_ICONINFORMATION);
    }
}

bool BrowseFolder(HWND owner, wchar_t* outDir, DWORD cap) {
    BROWSEINFOW bi = {};
    bi.hwndOwner = owner;
    bi.lpszTitle = L"Выберите папку для установки DesktopSnow";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return false;
    wchar_t base[MAX_PATH] = {};
    bool ok = SHGetPathFromIDListW(pidl, base) != FALSE;
    CoTaskMemFree(pidl);
    if (ok && base[0]) {
        swprintf_s(outDir, cap, L"%s\\DesktopSnow", base);
        return true;
    }
    return false;
}

HFONT MakeFont(int height, int weight) {
    return CreateFontW(height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

void AddHit(int x0, int y0, int x1, int y1, HitId id) {
    if (g_ui.hitCount >= 16) return;
    g_ui.hits[g_ui.hitCount++] = { { x0, y0, x1, y1 }, id };
}

void DrawCheckRow(HDC hdc, int x, int y, int w, int h, const wchar_t* label, const wchar_t* sub,
                  bool checked, HitId id) {
    bool hov = (g_ui.hoverId == id);
    HBRUSH br = CreateSolidBrush(hov ? kCardHover : kCardBg);
    HPEN pen = CreatePen(PS_SOLID, 1, checked ? RGB(66, 134, 188) : kBorder);
    HGDIOBJ ob = SelectObject(hdc, br), op = SelectObject(hdc, pen);
    RoundRect(hdc, x, y, x + w, y + h, 10, 10);
    SelectObject(hdc, ob); SelectObject(hdc, op);
    DeleteObject(br); DeleteObject(pen);

    int bx = x + 12, by = y + (h - 20) / 2;
    HBRUSH cb = CreateSolidBrush(checked ? kAccentBg : RGB(36, 44, 62));
    HPEN cp = CreatePen(PS_SOLID, 1, checked ? kAccent : RGB(84, 98, 124));
    ob = SelectObject(hdc, cb); op = SelectObject(hdc, cp);
    RoundRect(hdc, bx, by, bx + 20, by + 20, 6, 6);
    SelectObject(hdc, ob); SelectObject(hdc, op);
    DeleteObject(cb); DeleteObject(cp);

    if (checked) {
        HPEN ck = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
        op = SelectObject(hdc, ck);
        MoveToEx(hdc, bx + 5, by + 10, nullptr);
        LineTo(hdc, bx + 9, by + 14);
        LineTo(hdc, bx + 15, by + 6);
        SelectObject(hdc, op);
        DeleteObject(ck);
    }

    SetBkMode(hdc, TRANSPARENT);
    SelectObject(hdc, g_ui.fUi);
    SetTextColor(hdc, kTextMain);
    RECT rt = { bx + 30, y + 4, x + w - 12, y + 23 };
    DrawTextW(hdc, label, -1, &rt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, g_ui.fSmall);
    SetTextColor(hdc, kTextMuted);
    RECT rs = { bx + 30, y + 21, x + w - 12, y + h - 4 };
    DrawTextW(hdc, sub, -1, &rs, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    AddHit(x, y, x + w, y + h, id);
}

void PaintSetup(HDC hdc, HWND hwnd) {
    RECT cli = {};
    GetClientRect(hwnd, &cli);
    int W = cli.right, H = cli.bottom;

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    HBRUSH bgBr = CreateSolidBrush(kBgColor);
    FillRect(mem, &cli, bgBr);
    DeleteObject(bgBr);

    g_ui.hitCount = 0;
    const int pad = 24;
    const int cw = W - pad * 2;

    // Header banner with crisp 48x48 macOS squircle app icon + step pills!
    HBRUSH hb = CreateSolidBrush(kCardBg);
    HPEN hp = CreatePen(PS_SOLID, 1, kBorder);
    HGDIOBJ ob = SelectObject(mem, hb), op = SelectObject(mem, hp);
    RoundRect(mem, pad, 16, pad + cw, 82, 14, 14);
    SelectObject(mem, ob); SelectObject(mem, op);
    DeleteObject(hb); DeleteObject(hp);

    HICON hIco = static_cast<HICON>(LoadImageW(g_ui.hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 46, 46, LR_DEFAULTCOLOR));
    if (hIco) {
        DrawIconEx(mem, pad + 13, 26, hIco, 46, 46, 0, nullptr, DI_NORMAL);
        DestroyIcon(hIco);
    }

    SetBkMode(mem, TRANSPARENT);
    SelectObject(mem, g_ui.fTitle);
    SetTextColor(mem, kTextMain);
    RECT rT = { pad + 72, 22, pad + cw - 120, 50 };
    DrawTextW(mem, L"DesktopSnow", -1, &rT, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(mem, g_ui.fSub);
    SetTextColor(mem, kTextMuted);
    RECT rS = { pad + 72, 49, pad + cw - 14, 70 };
    DrawTextW(mem, L"Официальный установщик v" DS_VERSION_W L" · DekSide · Dynamic Island и сезоны", -1, &rS, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Step indicator dots (1: Лицензия · 2: Параметры · 3: Готово)
    const int curStep = g_ui.installedOk ? 2 : g_ui.step;
    SelectObject(mem, g_ui.fSec);
    SetTextColor(mem, kAccent);
    RECT rStep = { pad + cw - 116, 28, pad + cw - 16, 46 };
    const wchar_t* stepLbl = (curStep == 0) ? L"ШАГ 1 ИЗ 3" : (curStep == 1 ? L"ШАГ 2 ИЗ 3" : L"ГОТОВО");
    DrawTextW(mem, stepLbl, -1, &rStep, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    if (g_ui.step == 0 && !g_ui.installedOk) {
        // === STEP 1: OFFICIAL LICENSE AGREEMENT ===
        SelectObject(mem, g_ui.fSec);
        SetTextColor(mem, kTextMuted);
        RECT rL = { pad, 98, pad + cw, 114 };
        DrawTextW(mem, L"ЛИЦЕНЗИОННОЕ СОГЛАШЕНИЕ (MIT LICENSE)", -1, &rL, DT_LEFT | DT_SINGLELINE);

        HBRUSH eb = CreateSolidBrush(kCardBg);
        HPEN ep = CreatePen(PS_SOLID, 1, kBorder);
        ob = SelectObject(mem, eb); op = SelectObject(mem, ep);
        RoundRect(mem, pad, 118, pad + cw, 304, 12, 12);
        SelectObject(mem, ob); SelectObject(mem, op);
        DeleteObject(eb); DeleteObject(ep);

        DrawCheckRow(mem, pad, 314, cw, 40,
                     L"Я принимаю условия лицензионного соглашения",
                     L"Подтвердите согласие с MIT License (DekSide) для продолжения",
                     g_ui.licenseAccepted, HIT_CHK_ACCEPT);
    } else {
        // === STEP 2/3: PATH, OPTIONS & COMPLETE ===
        SelectObject(mem, g_ui.fSec);
        SetTextColor(mem, kTextMuted);
        RECT rL = { pad, 98, pad + cw, 114 };
        DrawTextW(mem, L"ПАПКА УСТАНОВКИ", -1, &rL, DT_LEFT | DT_SINGLELINE);

        HBRUSH eb = CreateSolidBrush(kCardBg);
        HPEN ep = CreatePen(PS_SOLID, 1, kBorder);
        ob = SelectObject(mem, eb); op = SelectObject(mem, ep);
        RoundRect(mem, pad, 118, pad + cw - 104, 150, 8, 8);
        SelectObject(mem, ob); SelectObject(mem, op);
        DeleteObject(eb); DeleteObject(ep);

        int brX = pad + cw - 96;
        bool brHov = (g_ui.hoverId == HIT_BROWSE);
        HBRUSH bb = CreateSolidBrush(brHov ? kCardHover : kCardBg);
        HPEN bp = CreatePen(PS_SOLID, 1, brHov ? RGB(92, 92, 102) : kBorder);
        ob = SelectObject(mem, bb); op = SelectObject(mem, bp);
        RoundRect(mem, brX, 118, pad + cw, 150, 8, 8);
        SelectObject(mem, ob); SelectObject(mem, op);
        DeleteObject(bb); DeleteObject(bp);
        SelectObject(mem, g_ui.fUi); SetTextColor(mem, kTextMain);
        RECT rBr = { brX, 118, pad + cw, 150 };
        DrawTextW(mem, L"Обзор...", -1, &rBr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        AddHit(brX, 118, pad + cw, 150, HIT_BROWSE);

        int oy = 166;
        DrawCheckRow(mem, pad, oy, cw, 40,
                     L"Создать иконку на рабочем столе",
                     L"Отдельный ярлык DesktopSnow с новой иконкой Dynamic Island",
                     g_ui.mkDesktop, HIT_CHK_DESKTOP);
        oy += 46;
        DrawCheckRow(mem, pad, oy, cw, 40,
                     L"Добавить в меню «Пуск»",
                     L"Ярлык приложения и официальное удаление через Windows",
                     g_ui.mkStart, HIT_CHK_STARTMENU);
        oy += 46;
        DrawCheckRow(mem, pad, oy, cw, 40,
                     L"Запускать вместе с Windows",
                     L"Тихий автозапуск в системном трее при входе",
                     g_ui.autostart, HIT_CHK_AUTOSTART);
        oy += 46;
        DrawCheckRow(mem, pad, oy, cw, 40,
                     L"Запустить DesktopSnow после установки",
                     L"Сразу откроет Dynamic Island и сезонные осадки",
                     g_ui.launchAfter, HIT_CHK_LAUNCH);
    }

    // Status + Progress bar
    int sy = 362;
    SelectObject(mem, g_ui.fSmall);
    SetTextColor(mem, g_ui.installedOk ? kSuccess : kTextMuted);
    RECT rSt = { pad, sy, pad + cw, sy + 18 };
    DrawTextW(mem, g_ui.status, -1, &rSt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    int pbY = sy + 22, pbH = 6;
    HBRUSH pbBg = CreateSolidBrush(RGB(30, 38, 56));
    HPEN nullP = CreatePen(PS_NULL, 0, 0);
    ob = SelectObject(mem, pbBg); op = SelectObject(mem, nullP);
    RoundRect(mem, pad, pbY, pad + cw, pbY + pbH, pbH, pbH);
    if (g_ui.progress > 0.01f) {
        int fw = static_cast<int>(cw * (g_ui.progress > 1.0f ? 1.0f : g_ui.progress));
        if (fw < pbH) fw = pbH;
        HBRUSH pbFg = CreateSolidBrush(g_ui.installedOk ? kSuccess : kAccent);
        SelectObject(mem, pbFg);
        RoundRect(mem, pad, pbY, pad + fw, pbY + pbH, pbH, pbH);
        DeleteObject(pbFg);
    }
    SelectObject(mem, ob); SelectObject(mem, op);
    DeleteObject(pbBg); DeleteObject(nullP);

    // Footer divider & buttons
    int divY = H - 62;
    HPEN dp = CreatePen(PS_SOLID, 1, kDivider);
    op = SelectObject(mem, dp);
    MoveToEx(mem, pad, divY, nullptr); LineTo(mem, W - pad, divY);
    SelectObject(mem, op); DeleteObject(dp);

    int fy = divY + 13, fh = 36;
    int canW = 104, insW = 152;
    int canX = pad + cw - canW;
    int insX = canX - 10 - insW;

    // Primary Action button (Далее / Установить / Готово)
    bool primaryEnabled = (g_ui.step == 0 ? g_ui.licenseAccepted : !g_ui.installing);
    bool insHov = (g_ui.hoverId == HIT_INSTALL && primaryEnabled);
    COLORREF pBg = !primaryEnabled ? RGB(34, 34, 40)
                 : g_ui.installedOk ? RGB(36, 156, 68)
                 : (insHov ? kAccentHov : kAccentBg);
    COLORREF pBd = !primaryEnabled ? kBorder : kAccent;
    HBRUSH ib = CreateSolidBrush(pBg);
    HPEN ip = CreatePen(PS_SOLID, 1, pBd);
    ob = SelectObject(mem, ib); op = SelectObject(mem, ip);
    RoundRect(mem, insX, fy, insX + insW, fy + fh, 10, 10);
    SelectObject(mem, ob); SelectObject(mem, op);
    DeleteObject(ib); DeleteObject(ip);
    SelectObject(mem, g_ui.fBtn); SetTextColor(mem, primaryEnabled ? RGB(255, 255, 255) : kTextMuted);
    RECT rIn = { insX, fy, insX + insW, fy + fh };
    const wchar_t* pTxt = g_ui.installedOk ? L"Готово"
                        : g_ui.installing ? L"Установка..."
                        : (g_ui.step == 0 ? L"Далее" : L"Установить");
    DrawTextW(mem, pTxt, -1, &rIn, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (primaryEnabled) AddHit(insX, fy, insX + insW, fy + fh, HIT_INSTALL);

    // Optional Back button on step 1
    if (g_ui.step == 1 && !g_ui.installedOk && !g_ui.installing) {
        int bkW = 92, bkX = insX - 10 - bkW;
        bool bkHov = (g_ui.hoverId == HIT_BACK);
        HBRUSH bb2 = CreateSolidBrush(bkHov ? kCardHover : kCardBg);
        HPEN bp2 = CreatePen(PS_SOLID, 1, kBorder);
        ob = SelectObject(mem, bb2); op = SelectObject(mem, bp2);
        RoundRect(mem, bkX, fy, bkX + bkW, fy + fh, 10, 10);
        SelectObject(mem, ob); SelectObject(mem, op);
        DeleteObject(bb2); DeleteObject(bp2);
        SelectObject(mem, g_ui.fUi); SetTextColor(mem, kTextMain);
        RECT rBk = { bkX, fy, bkX + bkW, fy + fh };
        DrawTextW(mem, L"Назад", -1, &rBk, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        AddHit(bkX, fy, bkX + bkW, fy + fh, HIT_BACK);
    }

    // Cancel / Close button
    bool canHov = (g_ui.hoverId == HIT_CANCEL);
    HBRUSH cb = CreateSolidBrush(canHov ? kCardHover : kCardBg);
    HPEN cp = CreatePen(PS_SOLID, 1, kBorder);
    ob = SelectObject(mem, cb); op = SelectObject(mem, cp);
    RoundRect(mem, canX, fy, canX + canW, fy + fh, 10, 10);
    SelectObject(mem, ob); SelectObject(mem, op);
    DeleteObject(cb); DeleteObject(cp);
    SelectObject(mem, g_ui.fUi); SetTextColor(mem, kTextMain);
    RECT rCa = { canX, fy, canX + canW, fy + fh };
    DrawTextW(mem, g_ui.installedOk ? L"Закрыть" : L"Отмена", -1, &rCa, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    AddHit(canX, fy, canX + canW, fy + fh, HIT_CANCEL);

    BitBlt(hdc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void RunGuiInstall(HWND hwnd) {
    wchar_t dir[MAX_PATH] = {};
    GetWindowTextW(g_ui.editPath, dir, MAX_PATH);
    if (!dir[0]) return;

    g_ui.installing = true;
    g_ui.progress = 0.35f;
    lstrcpynW(g_ui.status, L"Копирование файлов и создание ярлыков...", 160);
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);

    wchar_t outExe[MAX_PATH] = {};
    wchar_t outLnk[MAX_PATH] = {};
    wchar_t err[512] = {};
    if (PerformInstall(dir, g_ui.mkDesktop, g_ui.mkStart, g_ui.autostart, true, nullptr,
                       outExe, MAX_PATH, outLnk, MAX_PATH, err, 512)) {
        g_ui.progress = 1.0f;
        g_ui.installing = false;
        g_ui.installedOk = true;
        lstrcpynW(g_ui.installedExe, outExe, MAX_PATH);
        if (g_ui.mkDesktop && outLnk[0]) {
            lstrcpynW(g_ui.status, L"Готово! Иконка DesktopSnow добавлена на рабочий стол.", 160);
        } else {
            lstrcpynW(g_ui.status, L"Готово! DesktopSnow успешно установлен.", 160);
        }
        EnableWindow(g_ui.editPath, FALSE);
        InvalidateRect(hwnd, nullptr, FALSE);
        if (g_ui.launchAfter) {
            ShellExecuteW(nullptr, L"open", outExe, nullptr, dir, SW_SHOWNORMAL);
        }
    } else {
        g_ui.progress = 0.0f;
        g_ui.installing = false;
        lstrcpynW(g_ui.status, L"Ошибка установки — проверьте, не запущен ли DesktopSnow.", 160);
        InvalidateRect(hwnd, nullptr, FALSE);
        MessageBoxW(hwnd, err, L"Ошибка установки", MB_OK | MB_ICONERROR);
    }
}

LRESULT CALLBACK SetupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_ui.hwnd = hwnd;
        g_ui.editBg = CreateSolidBrush(kCardBg);
        g_ui.fTitle = MakeFont(-21, FW_BOLD);
        g_ui.fSub   = MakeFont(-12, FW_NORMAL);
        g_ui.fSec   = MakeFont(-10, FW_SEMIBOLD);
        g_ui.fUi    = MakeFont(-13, FW_NORMAL);
        g_ui.fBtn   = MakeFont(-13, FW_SEMIBOLD);
        g_ui.fSmall = MakeFont(-11, FW_NORMAL);

        wchar_t defDir[MAX_PATH] = {};
        GetDefaultInstallDir(defDir, MAX_PATH);
        RECT cli = {};
        GetClientRect(hwnd, &cli);
        int editW = cli.right - 24 * 2 - 104 - 16;
        g_ui.editPath = CreateWindowExW(0, L"EDIT", defDir,
            WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
            32, 124, editW, 20, hwnd, nullptr, g_ui.hInst, nullptr);
        SendMessageW(g_ui.editPath, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui.fUi), TRUE);

        g_ui.editLicense = CreateWindowExW(0, L"EDIT", kLicenseText,
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY,
            34, 128, cli.right - 68, 166, hwnd, nullptr, g_ui.hInst, nullptr);
        SendMessageW(g_ui.editLicense, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui.fSmall), TRUE);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, kTextMain);
        SetBkColor(hdc, kCardBg);
        return reinterpret_cast<LRESULT>(g_ui.editBg);
    }

    case WM_PAINT: {
        PAINTSTRUCT ps = {};
        HDC hdc = BeginPaint(hwnd, &ps);
        PaintSetup(hdc, hwnd);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_MOUSEMOVE: {
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        int found = HIT_NONE;
        for (int i = 0; i < g_ui.hitCount; ++i) {
            if (PtInRect(&g_ui.hits[i].rc, pt)) { found = g_ui.hits[i].id; break; }
        }
        if (found != g_ui.hoverId) {
            g_ui.hoverId = found;
            SetCursor(LoadCursorW(nullptr, found != HIT_NONE ? IDC_HAND : IDC_ARROW));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        POINT pt = { static_cast<int>(static_cast<short>(LOWORD(lParam))),
                     static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        for (int i = 0; i < g_ui.hitCount; ++i) {
            if (!PtInRect(&g_ui.hits[i].rc, pt)) continue;
            switch (g_ui.hits[i].id) {
            case HIT_BROWSE:
                if (!g_ui.installedOk && !g_ui.installing) {
                    wchar_t picked[MAX_PATH] = {};
                    if (BrowseFolder(hwnd, picked, MAX_PATH)) SetWindowTextW(g_ui.editPath, picked);
                }
                break;
            case HIT_CHK_ACCEPT:
                g_ui.licenseAccepted = !g_ui.licenseAccepted;
                InvalidateRect(hwnd, nullptr, FALSE);
                break;
            case HIT_CHK_DESKTOP:   if (!g_ui.installedOk) { g_ui.mkDesktop = !g_ui.mkDesktop; InvalidateRect(hwnd, nullptr, FALSE); } break;
            case HIT_CHK_STARTMENU: if (!g_ui.installedOk) { g_ui.mkStart = !g_ui.mkStart; InvalidateRect(hwnd, nullptr, FALSE); } break;
            case HIT_CHK_AUTOSTART: if (!g_ui.installedOk) { g_ui.autostart = !g_ui.autostart; InvalidateRect(hwnd, nullptr, FALSE); } break;
            case HIT_CHK_LAUNCH:    if (!g_ui.installedOk) { g_ui.launchAfter = !g_ui.launchAfter; InvalidateRect(hwnd, nullptr, FALSE); } break;
            case HIT_BACK:
                if (g_ui.step == 1 && !g_ui.installing && !g_ui.installedOk) {
                    g_ui.step = 0;
                    ShowWindow(g_ui.editPath, SW_HIDE);
                    ShowWindow(g_ui.editLicense, SW_SHOW);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                break;
            case HIT_INSTALL:
                if (g_ui.installedOk) DestroyWindow(hwnd);
                else if (g_ui.step == 0 && g_ui.licenseAccepted) {
                    g_ui.step = 1;
                    ShowWindow(g_ui.editLicense, SW_HIDE);
                    ShowWindow(g_ui.editPath, SW_SHOW);
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else if (g_ui.step == 1 && !g_ui.installing) {
                    RunGuiInstall(hwnd);
                }
                break;
            case HIT_CANCEL:
                DestroyWindow(hwnd);
                break;
            default: break;
            }
            return 0;
        }
        return 0;
    }

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (g_ui.fTitle) DeleteObject(g_ui.fTitle);
        if (g_ui.fSub)   DeleteObject(g_ui.fSub);
        if (g_ui.fSec)   DeleteObject(g_ui.fSec);
        if (g_ui.fUi)    DeleteObject(g_ui.fUi);
        if (g_ui.fBtn)   DeleteObject(g_ui.fBtn);
        if (g_ui.fSmall) DeleteObject(g_ui.fSmall);
        if (g_ui.editBg) DeleteObject(g_ui.editBg);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR lpCmdLine, int) {
    g_ui.hInst = hInst;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    bool isUninstall = false;
    bool silent = false;
    wchar_t silentTestDirBuf[MAX_PATH] = {};
    const wchar_t* silentTestDir = nullptr;

    wchar_t selfPath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
    const wchar_t* baseName = wcsrchr(selfPath, L'\\');
    baseName = baseName ? baseName + 1 : selfPath;
    if (lstrcmpiW(baseName, L"Uninstall.exe") == 0) isUninstall = true;

    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (lstrcmpiW(argv[i], L"--uninstall") == 0) {
                isUninstall = true;
            } else if (lstrcmpiW(argv[i], L"--silent") == 0) {
                silent = true;
            } else if (lstrcmpiW(argv[i], L"--silent-test") == 0 && i + 1 < argc) {
                lstrcpynW(silentTestDirBuf, argv[++i], MAX_PATH);
                silentTestDir = silentTestDirBuf;
            }
        }
        LocalFree(argv);
    }
    (void)lpCmdLine;

    if (silentTestDir) {
        wchar_t outExe[MAX_PATH] = {};
        wchar_t outLnk[MAX_PATH] = {};
        wchar_t err[512] = {};
        // Test both EXE extraction and Desktop .lnk creation inside the temp folder (never touches user's real Desktop during automated test!)
        if (!PerformInstall(silentTestDir, true, false, false, false, silentTestDir,
                            outExe, MAX_PATH, outLnk, MAX_PATH, err, 512)) {
            wchar_t msg[640] = {};
            swprintf_s(msg, L"SETUP_TEST FAIL: %s\n", err);
            WriteStdoutUtf8(msg);
            return 1;
        }
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        GetFileAttributesExW(outExe, GetFileExInfoStandard, &fad);
        bool lnkOk = (outLnk[0] && GetFileAttributesW(outLnk) != INVALID_FILE_ATTRIBUTES);
        wchar_t msg[640] = {};
        swprintf_s(msg, L"SETUP_TEST OK: exe=%s bytes=%llu lnk=%d\n", outExe,
                   (static_cast<unsigned long long>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow,
                   lnkOk ? 1 : 0);
        WriteStdoutUtf8(msg);
        return lnkOk ? 0 : 2;
    }

    if (isUninstall) {
        PerformUninstall(silent);
        return 0;
    }

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SetupWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"DesktopSnowSetupClass";
    RegisterClassExW(&wc);

    RECT wr = { 0, 0, 520, 464 };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    int winW = wr.right - wr.left;
    int winH = wr.bottom - wr.top;
    int sx = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Установка DesktopSnow",
        style, sx, sy, winW, winH, nullptr, nullptr, hInst, nullptr);

    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    DWORD corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
