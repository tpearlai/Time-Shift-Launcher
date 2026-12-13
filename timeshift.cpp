#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <shellapi.h>

#include <chrono>
#include <cstdint>
#include <ctime>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "comdlg32.lib")

namespace {

namespace fs = std::filesystem;

constexpr int IDC_EXE_EDIT = 101;
constexpr int IDC_BROWSE   = 102;
constexpr int IDC_DAY_EDIT = 103;
constexpr int IDC_MON_EDIT = 104;
constexpr int IDC_YR_EDIT  = 105;
constexpr int IDC_START    = 106;
constexpr int IDC_EXT_EDIT = 107;
constexpr int IDC_SETTINGS = 108;
constexpr int IDC_STATUS   = 109;

constexpr UINT WM_APP_STATUS = WM_APP + 1;
constexpr UINT WM_APP_DONE   = WM_APP + 2;

struct AppConfig {
    std::wstring lang = L"en";
    std::wstring lastExe;
    std::wstring extraProc;
    bool scan2s = true;
};

struct UiStrings {
    const wchar_t* gameFile;
    const wchar_t* browse;
    const wchar_t* targetDate;
    const wchar_t* extraProc;
    const wchar_t* startBtn;
    const wchar_t* ready;
    const wchar_t* needAdmin;
    const wchar_t* shifting;
    const wchar_t* running;
    const wchar_t* restoring;
    const wchar_t* ntpOk;
    const wchar_t* offlineOk;
    const wchar_t* restoreFail;
    const wchar_t* errFile;
    const wchar_t* errDate;
    const wchar_t* errLaunch;
    const wchar_t* cfgTitle;
    const wchar_t* langLbl;
    const wchar_t* modeLbl;
    const wchar_t* mode2s;
    const wchar_t* modeDirect;
    const wchar_t* saveBtn;
};

constexpr UiStrings STR_EN = {
    L"Game File (.exe)", L"Browse", L"Target Date (DD / MM / YYYY)",
    L"Extra Process (e.g. GTA5.exe)", L"Start", L"Ready",
    L"Run as Administrator required", L"Shifting date...", L"Game running...",
    L"Restoring clock...", L"Restored real time (NTP)", L"Restored real time",
    L"Failed to restore time", L"Select a valid .exe file", L"Invalid date",
    L"Failed to launch file", L"Settings", L"Language", L"Watch Mode",
    L"2s process scan", L"No 2s scan (direct app)", L"Save"
};

constexpr UiStrings STR_VI = {
    L"File game (.exe)", L"Chon", L"Ngay / Thang / Nam lui ve",
    L"Tien trinh phu (vd: GTA5.exe)", L"Start", L"San sang",
    L"Can chay bang quyen Administrator", L"Dang doi ngay gio...", L"Dang chay game...",
    L"Dang tra lai gio thuc...", L"Da tra ve gio thuc (NTP)", L"Da tra ve gio thuc",
    L"Khong tra duoc gio", L"Chua chon file .exe hop le", L"Ngay thang nam khong hop le",
    L"Khong mo duoc file", L"Settings", L"Ngon ngu", L"Che do theo doi",
    L"Quet tien trinh 2s", L"Khong quet 2s (app chay thang)", L"Luu"
};

const UiStrings& getStrings(const std::wstring& lang) {
    return (lang == L"vi") ? STR_VI : STR_EN;
}

fs::path getConfigPath() {
    wchar_t buf[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    fs::path p(buf);
    return p.parent_path() / L"timeshift_cfg.ini";
}

std::wstring trimW(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return L"";
    size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}

AppConfig loadConfig() {
    AppConfig cfg;
    std::wifstream in(getConfigPath());
    if (!in.is_open()) return cfg;
    std::wstring line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring k = trimW(line.substr(0, eq));
        std::wstring v = trimW(line.substr(eq + 1));
        if (k == L"lang" && (v == L"en" || v == L"vi")) cfg.lang = v;
        else if (k == L"last_exe") cfg.lastExe = v;
        else if (k == L"extra_proc") cfg.extraProc = v;
        else if (k == L"scan_2s") cfg.scan2s = (v != L"0");
    }
    return cfg;
}

void saveConfig(const AppConfig& cfg) {
    std::wofstream out(getConfigPath(), std::ios::trunc);
    if (!out.is_open()) return;
    out << L"lang=" << cfg.lang << L"\n";
    out << L"last_exe=" << cfg.lastExe << L"\n";
    out << L"extra_proc=" << cfg.extraProc << L"\n";
    out << L"scan_2s=" << (cfg.scan2s ? L"1" : L"0") << L"\n";
}

bool enableSystemTimePrivilege() {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        return false;
    }
    LUID luid{};
    BOOL ok = FALSE;
    if (LookupPrivilegeValueW(nullptr, SE_SYSTEMTIME_NAME, &luid)) {
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        ok = AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(tp), nullptr, nullptr);
        if (ok && GetLastError() == ERROR_NOT_ALL_ASSIGNED) {
            ok = FALSE;
        }
    }
    CloseHandle(hToken);
    return ok != FALSE;
}

bool setUtcSystemTime(const SYSTEMTIME& stUtc) {
    if (!enableSystemTimePrivilege()) {
        return false;
    }
    SYSTEMTIME copy1 = stUtc;
    SYSTEMTIME copy2 = stUtc;
    BOOL ok1 = SetSystemTime(&copy1);
    BOOL ok2 = SetSystemTime(&copy2);
    return (ok1 != FALSE) || (ok2 != FALSE);
}

bool isLeapYear(int y) {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

int daysInMonth(int y, int m) {
    static const int days[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && isLeapYear(y)) return 29;
    return days[m - 1];
}

uint64_t systemTimeTo100ns(const SYSTEMTIME& st) {
    FILETIME ft{};
    SystemTimeToFileTime(&st, &ft);
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return u.QuadPart;
}

SYSTEMTIME ns100ToSystemTime(uint64_t ns) {
    ULARGE_INTEGER u{};
    u.QuadPart = ns;
    FILETIME ft{};
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    SYSTEMTIME st{};
    FileTimeToSystemTime(&ft, &st);
    return st;
}

SYSTEMTIME localToUtcSystemTime(const SYSTEMTIME& stLocal) {
    TIME_ZONE_INFORMATION tzi{};
    DWORD tzId = GetTimeZoneInformation(&tzi);
    LONG biasMin = tzi.Bias;
    if (tzId == TIME_ZONE_ID_DAYLIGHT) {
        biasMin += tzi.DaylightBias;
    } else if (tzId == TIME_ZONE_ID_STANDARD) {
        biasMin += tzi.StandardBias;
    }
    uint64_t local100ns = systemTimeTo100ns(stLocal);
    int64_t utc100ns = static_cast<int64_t>(local100ns) + static_cast<int64_t>(biasMin) * 60LL * 10000000LL;
    if (utc100ns < 0) utc100ns = 0;
    return ns100ToSystemTime(static_cast<uint64_t>(utc100ns));
}

bool queryNtpUtc(SYSTEMTIME& outUtc) {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;

    const char* servers[] = {"time.windows.com", "pool.ntp.org", "time.google.com", "time.cloudflare.com"};
    bool ok = false;

    for (const char* host : servers) {
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        hints.ai_protocol = IPPROTO_UDP;
        if (getaddrinfo(host, "123", &hints, &res) != 0 || !res) continue;

        SOCKET sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (sock != INVALID_SOCKET) {
            DWORD tv = 1500;
            setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
            setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));

            uint8_t pkt[48] = {0};
            pkt[0] = 0x1B;
            if (sendto(sock, reinterpret_cast<const char*>(pkt), sizeof(pkt), 0, res->ai_addr, static_cast<int>(res->ai_addrlen)) == sizeof(pkt)) {
                uint8_t resp[48] = {0};
                int n = recv(sock, reinterpret_cast<char*>(resp), sizeof(resp), 0);
                if (n >= 48) {
                    uint32_t secs = (static_cast<uint32_t>(resp[40]) << 24) |
                                    (static_cast<uint32_t>(resp[41]) << 16) |
                                    (static_cast<uint32_t>(resp[42]) << 8)  |
                                    (static_cast<uint32_t>(resp[43]));
                    constexpr uint32_t NTP_EPOCH = 2208988800U;
                    if (secs > NTP_EPOCH) {
                        time_t unixSec = static_cast<time_t>(secs - NTP_EPOCH);
                        tm gmt{};
                        if (gmtime_s(&gmt, &unixSec) == 0) {
                            outUtc = {};
                            outUtc.wYear = static_cast<WORD>(gmt.tm_year + 1900);
                            outUtc.wMonth = static_cast<WORD>(gmt.tm_mon + 1);
                            outUtc.wDay = static_cast<WORD>(gmt.tm_mday);
                            outUtc.wHour = static_cast<WORD>(gmt.tm_hour);
                            outUtc.wMinute = static_cast<WORD>(gmt.tm_min);
                            outUtc.wSecond = static_cast<WORD>(gmt.tm_sec);
                            ok = true;
                        }
                    }
                }
            }
            closesocket(sock);
        }
        freeaddrinfo(res);
        if (ok) break;
    }

    WSACleanup();
    return ok;
}

bool isProcAliveByName(const std::wstring& procName) {
    std::wstring target = trimW(procName);
    if (target.empty()) return false;
    std::wstring lowerTarget = target;
    for (auto& c : lowerTarget) c = static_cast<wchar_t>(towlower(c));
    if (lowerTarget.size() < 4 || lowerTarget.substr(lowerTarget.size() - 4) != L".exe") {
        lowerTarget += L".exe";
    }

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            std::wstring cur(pe.szExeFile);
            for (auto& c : cur) c = static_cast<wchar_t>(towlower(c));
            if (cur == lowerTarget) {
                found = true;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

struct AppState {
    AppConfig cfg;
    bool busy = false;
    HFONT hFont = nullptr;
    HBRUSH hBgBrush = nullptr;
    HBRUSH hInputBrush = nullptr;

    HWND hLblFile = nullptr;
    HWND hEditFile = nullptr;
    HWND hBtnBrowse = nullptr;
    HWND hLblDate = nullptr;
    HWND hEditDay = nullptr;
    HWND hEditMon = nullptr;
    HWND hEditYr = nullptr;
    HWND hBtnStart = nullptr;
    HWND hLblExtra = nullptr;
    HWND hEditExtra = nullptr;
    HWND hLblStatus = nullptr;
    HWND hBtnSettings = nullptr;
};

void postStatus(HWND hwnd, const wchar_t* msg) {
    wchar_t* copy = _wcsdup(msg);
    PostMessageW(hwnd, WM_APP_STATUS, 0, reinterpret_cast<LPARAM>(copy));
}

void setControlsEnabled(AppState* st, bool enabled) {
    EnableWindow(st->hEditFile, enabled);
    EnableWindow(st->hBtnBrowse, enabled);
    EnableWindow(st->hEditDay, enabled);
    EnableWindow(st->hEditMon, enabled);
    EnableWindow(st->hEditYr, enabled);
    EnableWindow(st->hBtnStart, enabled);
    EnableWindow(st->hEditExtra, enabled);
    EnableWindow(st->hBtnSettings, enabled);
}

void applyLanguageToMain(HWND hwnd, AppState* st) {
    const UiStrings& s = getStrings(st->cfg.lang);
    SetWindowTextW(st->hLblFile, s.gameFile);
    SetWindowTextW(st->hBtnBrowse, s.browse);
    SetWindowTextW(st->hLblDate, s.targetDate);
    SetWindowTextW(st->hBtnStart, s.startBtn);
    SetWindowTextW(st->hLblExtra, s.extraProc);
    SetWindowTextW(st->hLblStatus, s.ready);
    (void)hwnd;
}

struct SettingsCtx {
    AppConfig* cfg;
    int langIdx;
    bool scan2s;
};

INT_PTR CALLBACK SettingsDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ctx = reinterpret_cast<SettingsCtx*>(GetWindowLongPtrW(hDlg, GWLP_USERDATA));
    if (msg == WM_INITDIALOG) {
        ctx = reinterpret_cast<SettingsCtx*>(lParam);
        SetWindowLongPtrW(hDlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));
        const UiStrings& s = getStrings(ctx->cfg->lang);
        SetWindowTextW(hDlg, s.cfgTitle);

        CreateWindowW(L"STATIC", s.langLbl, WS_CHILD | WS_VISIBLE, 14, 16, 110, 20, hDlg, nullptr, nullptr, nullptr);
        HWND hCombo = CreateWindowW(L"COMBOBOX", nullptr, WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
                                    130, 14, 120, 100, hDlg, reinterpret_cast<HMENU>(201), nullptr, nullptr);
        SendMessageW(hCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"en"));
        SendMessageW(hCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"vi"));
        SendMessageW(hCombo, CB_SETCURSEL, (ctx->cfg->lang == L"vi") ? 1 : 0, 0);

        CreateWindowW(L"STATIC", s.modeLbl, WS_CHILD | WS_VISIBLE, 14, 48, 110, 20, hDlg, nullptr, nullptr, nullptr);
        CreateWindowW(L"BUTTON", s.mode2s, WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
                      130, 48, 220, 20, hDlg, reinterpret_cast<HMENU>(202), nullptr, nullptr);
        CreateWindowW(L"BUTTON", s.modeDirect, WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                      130, 72, 220, 20, hDlg, reinterpret_cast<HMENU>(203), nullptr, nullptr);
        CheckRadioButton(hDlg, 202, 203, ctx->scan2s ? 202 : 203);

        CreateWindowW(L"BUTTON", s.saveBtn, WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                      260, 110, 85, 26, hDlg, reinterpret_cast<HMENU>(IDOK), nullptr, nullptr);
        return TRUE;
    }
    if (msg == WM_COMMAND) {
        int id = LOWORD(wParam);
        if (id == IDOK && ctx) {
            HWND hCombo = GetDlgItem(hDlg, 201);
            int sel = static_cast<int>(SendMessageW(hCombo, CB_GETCURSEL, 0, 0));
            ctx->cfg->lang = (sel == 1) ? L"vi" : L"en";
            ctx->cfg->scan2s = (IsDlgButtonChecked(hDlg, 202) == BST_CHECKED);
            saveConfig(*ctx->cfg);
            EndDialog(hDlg, IDOK);
            return TRUE;
        }
        if (id == IDCANCEL) {
            EndDialog(hDlg, IDCANCEL);
            return TRUE;
        }
    }
    return FALSE;
}

void openSimpleSettings(HWND parent, AppState* st) {
    SettingsCtx ctx{&st->cfg, (st->cfg.lang == L"vi") ? 1 : 0, st->cfg.scan2s};
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DLGTEMPLATE) + 32);
    if (!hMem) return;
    auto* pDlg = static_cast<DLGTEMPLATE*>(GlobalLock(hMem));
    pDlg->style = DS_MODALFRAME | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU;
    pDlg->cdit = 0;
    pDlg->x = 0;
    pDlg->y = 0;
    pDlg->cx = 240;
    pDlg->cy = 105;
    GlobalUnlock(hMem);
    INT_PTR res = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), pDlg, parent, SettingsDlgProc, reinterpret_cast<LPARAM>(&ctx));
    GlobalFree(hMem);
    if (res == IDOK) {
        applyLanguageToMain(parent, st);
    }
}

void runSessionThread(HWND hwnd, AppState* st, std::wstring exePath, int day, int month, int year, std::wstring extraProc, bool scan2s) {
    const UiStrings& s = getStrings(st->cfg.lang);

    SYSTEMTIME origUtc{};
    GetSystemTime(&origUtc);
    uint64_t origUtc100ns = systemTimeTo100ns(origUtc);
    auto tStart = std::chrono::steady_clock::now();

    SYSTEMTIME curLocal{};
    GetLocalTime(&curLocal);

    SYSTEMTIME targetLocal = curLocal;
    targetLocal.wYear = static_cast<WORD>(year);
    targetLocal.wMonth = static_cast<WORD>(month);
    targetLocal.wDay = static_cast<WORD>(day);

    SYSTEMTIME targetUtc = localToUtcSystemTime(targetLocal);

    postStatus(hwnd, s.shifting);
    if (!setUtcSystemTime(targetUtc)) {
        postStatus(hwnd, s.needAdmin);
        PostMessageW(hwnd, WM_APP_DONE, 0, 0);
        return;
    }

    postStatus(hwnd, s.running);

    std::wstring workDir;
    size_t slash = exePath.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        workDir = exePath.substr(0, slash);
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmdLine = L"\"" + exePath + L"\"";

    BOOL created = CreateProcessW(
        exePath.c_str(),
        cmdLine.data(),
        nullptr,
        nullptr,
        FALSE,
        0,
        nullptr,
        workDir.empty() ? nullptr : workDir.c_str(),
        &si,
        &pi
    );

    if (!created) {
        postStatus(hwnd, s.errLaunch);
    } else {
        if (scan2s) {
            Sleep(8000);
            while (true) {
                DWORD exitCode = 0;
                bool mainAlive = (GetExitCodeProcess(pi.hProcess, &exitCode) && exitCode == STILL_ACTIVE);
                bool extraAlive = isProcAliveByName(extraProc);
                if (!mainAlive && !extraAlive) break;
                Sleep(2000);
            }
        } else {
            Sleep(1000);
            while (true) {
                DWORD exitCode = 0;
                bool mainAlive = (GetExitCodeProcess(pi.hProcess, &exitCode) && exitCode == STILL_ACTIVE);
                bool extraAlive = isProcAliveByName(extraProc);
                if (!mainAlive && !extraAlive) break;
                Sleep(1500);
            }
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }

    postStatus(hwnd, s.restoring);
    SYSTEMTIME ntpUtc{};
    if (queryNtpUtc(ntpUtc) && setUtcSystemTime(ntpUtc)) {
        postStatus(hwnd, s.ntpOk);
    } else {
        double elapsedSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count();
        if (elapsedSec < 0.0) elapsedSec = 0.0;
        uint64_t restored100ns = origUtc100ns + static_cast<uint64_t>(elapsedSec * 10000000.0);
        SYSTEMTIME fallbackUtc = ns100ToSystemTime(restored100ns);
        if (setUtcSystemTime(fallbackUtc)) {
            postStatus(hwnd, s.offlineOk);
        } else {
            postStatus(hwnd, s.restoreFail);
        }
    }

    PostMessageW(hwnd, WM_APP_DONE, 0, 0);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = static_cast<AppState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));

        st->hBgBrush = CreateSolidBrush(RGB(20, 23, 29));
        st->hInputBrush = CreateSolidBrush(RGB(32, 37, 48));
        st->hFont = CreateFontW(
            -14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI"
        );

        auto addCtl = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, int x, int y, int w, int h, int id) {
            HWND hw = CreateWindowW(cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), cs->hInstance, nullptr);
            SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont), TRUE);
            return hw;
        };

        st->hLblFile = addCtl(L"STATIC", L"", SS_LEFT, 18, 16, 480, 18, 0);
        st->hEditFile = addCtl(L"EDIT", st->cfg.lastExe.c_str(), ES_LEFT | ES_AUTOHSCROLL | WS_BORDER, 18, 36, 405, 24, IDC_EXE_EDIT);
        st->hBtnBrowse = addCtl(L"BUTTON", L"", BS_PUSHBUTTON, 431, 35, 75, 26, IDC_BROWSE);

        st->hLblDate = addCtl(L"STATIC", L"", SS_LEFT, 18, 72, 300, 18, 0);
        st->hEditDay = addCtl(L"EDIT", L"", ES_CENTER | ES_NUMBER | WS_BORDER, 18, 94, 46, 24, IDC_DAY_EDIT);
        addCtl(L"STATIC", L"/", SS_CENTER, 66, 96, 12, 20, 0);
        st->hEditMon = addCtl(L"EDIT", L"", ES_CENTER | ES_NUMBER | WS_BORDER, 80, 94, 46, 24, IDC_MON_EDIT);
        addCtl(L"STATIC", L"/", SS_CENTER, 128, 96, 12, 20, 0);
        st->hEditYr = addCtl(L"EDIT", L"", ES_CENTER | ES_NUMBER | WS_BORDER, 142, 94, 68, 24, IDC_YR_EDIT);
        st->hBtnStart = addCtl(L"BUTTON", L"", BS_PUSHBUTTON, 426, 92, 80, 28, IDC_START);

        st->hLblExtra = addCtl(L"STATIC", L"", SS_LEFT, 18, 134, 488, 18, 0);
        st->hEditExtra = addCtl(L"EDIT", st->cfg.extraProc.c_str(), ES_LEFT | ES_AUTOHSCROLL | WS_BORDER, 18, 154, 488, 24, IDC_EXT_EDIT);

        st->hLblStatus = addCtl(L"STATIC", L"", SS_LEFT, 18, 204, 445, 22, IDC_STATUS);
        st->hBtnSettings = addCtl(L"BUTTON", L"\u2699", BS_PUSHBUTTON, 474, 200, 32, 26, IDC_SETTINGS);

        SYSTEMTIME now{};
        GetLocalTime(&now);
        int d = static_cast<int>(now.wDay);
        int m = static_cast<int>(now.wMonth) - 1;
        int y = static_cast<int>(now.wYear);
        if (m < 1) { m = 12; y -= 1; }
        int maxD = daysInMonth(y, m);
        if (d > maxD) d = maxD;

        SetWindowTextW(st->hEditDay, std::to_wstring(d).c_str());
        SetWindowTextW(st->hEditMon, std::to_wstring(m).c_str());
        SetWindowTextW(st->hEditYr, std::to_wstring(y).c_str());

        applyLanguageToMain(hwnd, st);
        return 0;
    }

    if (msg == WM_CTLCOLORSTATIC && st) {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        HWND hCtl = reinterpret_cast<HWND>(lParam);
        SetBkColor(hdc, RGB(20, 23, 29));
        SetTextColor(hdc, (hCtl == st->hLblStatus) ? RGB(154, 164, 178) : RGB(242, 244, 248));
        return reinterpret_cast<LRESULT>(st->hBgBrush);
    }

    if (msg == WM_CTLCOLOREDIT && st) {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetBkColor(hdc, RGB(32, 37, 48));
        SetTextColor(hdc, RGB(255, 255, 255));
        return reinterpret_cast<LRESULT>(st->hInputBrush);
    }

    if (msg == WM_COMMAND && st) {
        int id = LOWORD(wParam);
        if (id == IDC_BROWSE && !st->busy) {
            wchar_t fileBuf[MAX_PATH] = {0};
            GetWindowTextW(st->hEditFile, fileBuf, MAX_PATH);
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = fileBuf;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrFilter = L"Executable (*.exe)\0*.exe\0All Files (*.*)\0*.*\0";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (GetOpenFileNameW(&ofn)) {
                SetWindowTextW(st->hEditFile, fileBuf);
            }
            return 0;
        }

        if (id == IDC_SETTINGS && !st->busy) {
            openSimpleSettings(hwnd, st);
            return 0;
        }

        if (id == IDC_START && !st->busy) {
            const UiStrings& s = getStrings(st->cfg.lang);
            wchar_t exeBuf[MAX_PATH] = {0};
            wchar_t dBuf[16] = {0}, mBuf[16] = {0}, yBuf[16] = {0}, extBuf[256] = {0};
            GetWindowTextW(st->hEditFile, exeBuf, MAX_PATH);
            GetWindowTextW(st->hEditDay, dBuf, 16);
            GetWindowTextW(st->hEditMon, mBuf, 16);
            GetWindowTextW(st->hEditYr, yBuf, 16);
            GetWindowTextW(st->hEditExtra, extBuf, 256);

            std::wstring exePath = trimW(exeBuf);
            DWORD attr = GetFileAttributesW(exePath.c_str());
            if (exePath.empty() || attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) {
                MessageBoxW(hwnd, s.errFile, L"TimeShiftLauncher", MB_OK | MB_ICONWARNING);
                return 0;
            }

            int d = _wtoi(dBuf);
            int m = _wtoi(mBuf);
            int y = _wtoi(yBuf);
            int maxD = daysInMonth(y, m);
            if (y < 1980 || y > 2099 || m < 1 || m > 12 || d < 1 || d > maxD) {
                MessageBoxW(hwnd, s.errDate, L"TimeShiftLauncher", MB_OK | MB_ICONERROR);
                return 0;
            }

            st->cfg.lastExe = exePath;
            st->cfg.extraProc = trimW(extBuf);
            saveConfig(st->cfg);

            st->busy = true;
            setControlsEnabled(st, false);

            std::wstring extra = st->cfg.extraProc;
            bool scan2s = st->cfg.scan2s;
            std::thread([hwnd, st, exePath, d, m, y, extra, scan2s]() {
                runSessionThread(hwnd, st, exePath, d, m, y, extra, scan2s);
            }).detach();
            return 0;
        }
    }

    if (msg == WM_APP_STATUS && st) {
        wchar_t* txt = reinterpret_cast<wchar_t*>(lParam);
        if (txt) {
            SetWindowTextW(st->hLblStatus, txt);
            free(txt);
        }
        return 0;
    }

    if (msg == WM_APP_DONE && st) {
        st->busy = false;
        setControlsEnabled(st, true);
        return 0;
    }

    if (msg == WM_DESTROY && st) {
        if (st->hFont) DeleteObject(st->hFont);
        if (st->hBgBrush) DeleteObject(st->hBgBrush);
        if (st->hInputBrush) DeleteObject(st->hInputBrush);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    AppState st;
    st.cfg = loadConfig();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"TimeShiftLauncherWnd";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(20, 23, 29));
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);

    RegisterClassExW(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc{0, 0, 524, 244};
    AdjustWindowRectEx(&rc, style, FALSE, 0);

    HWND hwnd = CreateWindowExW(
        0,
        wc.lpszClassName,
        L"TimeShiftLauncher",
        style,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        rc.right - rc.left,
        rc.bottom - rc.top,
        nullptr,
        nullptr,
        hInstance,
        &st
    );

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}
