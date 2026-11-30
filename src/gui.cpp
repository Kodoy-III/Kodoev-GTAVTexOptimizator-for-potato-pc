#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <new>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace {

constexpr wchar_t kWindowClass[] = L"GTA5OptimizerGuiWindow";
constexpr UINT WM_APP_LOG = WM_APP + 10;
constexpr UINT WM_APP_DONE = WM_APP + 11;
constexpr int ID_NAV_HI = 1001;
constexpr int ID_NAV_BATCH = 1002;
constexpr int ID_NAV_YTD = 1003;
constexpr int ID_NAV_RPF = 1004;
constexpr int ID_HI_INPUT = 1101;
constexpr int ID_HI_INPUT_BROWSE = 1102;
constexpr int ID_HI_OUTPUT = 1103;
constexpr int ID_HI_OUTPUT_BROWSE = 1104;
constexpr int ID_HI_INPUT_FILES_BROWSE = 1107;
constexpr int ID_HI_PREVIEW = 1105;
constexpr int ID_HI_RUN = 1106;
constexpr int ID_BATCH_INPUT = 1201;
constexpr int ID_BATCH_INPUT_BROWSE = 1202;
constexpr int ID_BATCH_OUTPUT = 1203;
constexpr int ID_BATCH_OUTPUT_BROWSE = 1204;
constexpr int ID_BATCH_INPUT_FILES_BROWSE = 1207;
constexpr int ID_BATCH_THRESHOLD = 1205;
constexpr int ID_BATCH_RUN = 1206;
constexpr int ID_YTD_INPUT = 1301;
constexpr int ID_YTD_INPUT_BROWSE = 1302;
constexpr int ID_YTD_EXPORT_DIR = 1303;
constexpr int ID_YTD_EXPORT_BROWSE = 1304;
constexpr int ID_YTD_OPT_OUTPUT = 1305;
constexpr int ID_YTD_OPT_BROWSE = 1306;
constexpr int ID_YTD_THRESHOLD = 1307;
constexpr int ID_YTD_INFO = 1308;
constexpr int ID_YTD_EXPORT = 1309;
constexpr int ID_YTD_OPTIMIZE = 1310;
constexpr int ID_RPF_INPUT = 1401;
constexpr int ID_RPF_INPUT_BROWSE = 1402;
constexpr int ID_RPF_ENTRY = 1403;
constexpr int ID_RPF_OUTPUT = 1404;
constexpr int ID_RPF_OUTPUT_BROWSE = 1405;
constexpr int ID_RPF_EXTRACT_DIR = 1406;
constexpr int ID_RPF_EXTRACT_DIR_BROWSE = 1407;
constexpr int ID_RPF_LIST = 1408;
constexpr int ID_RPF_EXTRACT = 1409;
constexpr int ID_RPF_EXTRACT_ALL = 1410;
constexpr int ID_LOG = 1501;
constexpr int ID_CLEAR_LOG = 1502;
constexpr int ID_STOP = 1503;
constexpr int ID_PROGRESS = 1504;
constexpr int ID_STATUS = 1505;

struct AppState {
    HWND window = nullptr;
    HWND brand = nullptr;
    HWND title = nullptr;
    HWND subtitle = nullptr;
    HWND logTitle = nullptr;
    HWND log = nullptr;
    HWND status = nullptr;
    HWND progress = nullptr;
    HWND stop = nullptr;
    HWND clearLog = nullptr;
    HWND nav[4]{};
    HWND controls[4][20]{};
    int controlCounts[4]{};
    int page = 0;
    HFONT font = nullptr;
    HFONT fontBold = nullptr;
    HFONT fontSmall = nullptr;
    bool busy = false;
    std::thread worker;
    std::mutex processMutex;
    HANDLE childProcess = nullptr;
};

AppState g;

struct RunComplete {
    DWORD exitCode = 1;
};

std::wstring GetText(HWND control) {
    const int length = GetWindowTextLengthW(control);
    std::wstring text(static_cast<std::size_t>(std::max(0, length)) + 1, L'\0');
    if (length > 0) GetWindowTextW(control, text.data(), length + 1);
    text.resize(static_cast<std::size_t>(std::max(0, length)));
    return text;
}

void SetStatus(const std::wstring& text) {
    if (g.status) SetWindowTextW(g.status, text.c_str());
}

void AppendLog(const std::wstring& text) {
    if (!g.log || text.empty()) return;
    const int length = GetWindowTextLengthW(g.log);
    SendMessageW(g.log, EM_SETSEL, static_cast<WPARAM>(length), static_cast<LPARAM>(length));
    SendMessageW(g.log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
    SendMessageW(g.log, EM_SCROLLCARET, 0, 0);
}

std::wstring DecodeOutput(const std::string& bytes) {
    if (bytes.empty()) return {};
    int count = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    UINT codePage = CP_UTF8;
    if (count <= 0) {
        codePage = CP_ACP;
        count = MultiByteToWideChar(codePage, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    }
    if (count <= 0) return L"[Output decoding failed]\r\n";
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(codePage, 0, bytes.data(), static_cast<int>(bytes.size()), result.data(), count);
    return result;
}

std::wstring QuoteArgument(const std::wstring& value) {
    if (value.empty()) return L"\"\"";
    if (value.find_first_of(L" \t\n\v\"") == std::wstring::npos) return value;
    std::wstring result = L"\"";
    unsigned backslashes = 0;
    for (wchar_t ch : value) {
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'\"') {
            result.append(backslashes * 2 + 1, L'\\');
            result.push_back(L'\"');
            backslashes = 0;
        } else {
            result.append(backslashes, L'\\');
            backslashes = 0;
            result.push_back(ch);
        }
    }
    result.append(backslashes * 2, L'\\');
    result.push_back(L'\"');
    return result;
}

std::wstring GetExecutableDirectory() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return L".";
    path.resize(length);
    const auto slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L".";
    path.resize(slash);
    return path;
}

void PostLog(HWND window, std::wstring line) {
    auto* payload = new (std::nothrow) std::wstring(std::move(line));
    if (!payload) return;
    if (!PostMessageW(window, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(payload))) delete payload;
}

void RunBackend(HWND window, std::vector<std::wstring> arguments) {
    const std::wstring cliPath = GetExecutableDirectory() + L"\\GTA5Optimizer.exe";
    if (GetFileAttributesW(cliPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        PostLog(window, L"[GUI ERROR] GTA5Optimizer.exe was not found next to the GUI.\r\n"
                         L"Keep both executables in the same folder (normally build\\bin).\r\n");
        auto* result = new (std::nothrow) RunComplete{ERROR_FILE_NOT_FOUND};
        PostMessageW(window, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(result));
        return;
    }

    std::wstring commandLine = QuoteArgument(cliPath);
    for (const auto& arg : arguments) {
        commandLine.push_back(L' ');
        commandLine += QuoteArgument(arg);
    }
    // CreateProcessW accepts a command line of at most 32,767 UTF-16 code units,
    // including the terminating NUL. Refuse oversized multi-file selections clearly.
    if (commandLine.size() >= 32767) {
        PostLog(window, L"[GUI ERROR] Too many files or path characters were selected for one Windows process command. Select fewer RPF files per run.\r\n");
        auto* result = new (std::nothrow) RunComplete{ERROR_FILENAME_EXCED_RANGE};
        if (!PostMessageW(window, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(result))) delete result;
        return;
    }

    std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
    mutableCommand.push_back(L'\0');

    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &security, 0)) {
        PostLog(window, L"[GUI ERROR] Could not create the process output pipe.\r\n");
        auto* result = new (std::nothrow) RunComplete{GetLastError()};
        PostMessageW(window, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(result));
        return;
    }
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    // A GUI application launched from Explorer may not have a valid stdin handle.
    // Give the backend a real NUL handle because STARTF_USESTDHANDLES requires valid handles.
    HANDLE nullInput = CreateFileW(L"NUL", GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (nullInput == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        CloseHandle(readPipe);
        CloseHandle(writePipe);
        PostLog(window, L"[GUI ERROR] Could not open the NUL input handle. Windows error: " + std::to_wstring(error) + L"\r\n");
        auto* result = new (std::nothrow) RunComplete{error};
        if (!PostMessageW(window, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(result))) delete result;
        return;
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = writePipe;
    startup.hStdError = writePipe;
    startup.hStdInput = nullInput;

    PROCESS_INFORMATION process{};
    const std::wstring workingDirectory = GetExecutableDirectory();
    const BOOL created = CreateProcessW(
        cliPath.c_str(), mutableCommand.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, workingDirectory.c_str(), &startup, &process);
    CloseHandle(writePipe);
    CloseHandle(nullInput);

    if (!created) {
        const DWORD error = GetLastError();
        CloseHandle(readPipe);
        PostLog(window, L"[GUI ERROR] Could not start the CLI backend. Windows error: " + std::to_wstring(error) + L"\r\n");
        auto* result = new (std::nothrow) RunComplete{error};
        PostMessageW(window, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(result));
        return;
    }

    {
        std::lock_guard<std::mutex> lock(g.processMutex);
        g.childProcess = process.hProcess;
    }

    PostLog(window, L"[GUI] Process started. Command output will appear below.\r\n\r\n");

    std::string pending;
    char buffer[4096];
    DWORD bytesRead = 0;
    while (ReadFile(readPipe, buffer, sizeof(buffer), &bytesRead, nullptr) && bytesRead > 0) {
        pending.append(buffer, buffer + bytesRead);
        if (pending.size() >= 2048) {
            PostLog(window, DecodeOutput(pending));
            pending.clear();
        }
    }
    if (!pending.empty()) PostLog(window, DecodeOutput(pending));
    CloseHandle(readPipe);

    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    {
        std::lock_guard<std::mutex> lock(g.processMutex);
        g.childProcess = nullptr;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);

    auto* result = new (std::nothrow) RunComplete{exitCode};
    PostMessageW(window, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(result));
}

void SetActionButtonsEnabled(bool enabled) {
    const int ids[] = { ID_HI_PREVIEW, ID_HI_RUN, ID_BATCH_RUN,
        ID_YTD_INFO, ID_YTD_EXPORT, ID_YTD_OPTIMIZE,
        ID_RPF_LIST, ID_RPF_EXTRACT, ID_RPF_EXTRACT_ALL };
    for (int id : ids) {
        if (HWND control = GetDlgItem(g.window, id)) EnableWindow(control, enabled);
    }
    if (g.stop) EnableWindow(g.stop, !enabled);
}

void StartJob(std::vector<std::wstring> arguments, const std::wstring& description) {
    if (g.busy) return;
    if (g.worker.joinable()) g.worker.join();
    g.busy = true;
    SetActionButtonsEnabled(false);
    if (g.progress) SendMessageW(g.progress, PBM_SETMARQUEE, TRUE, 35);
    SetStatus(L"Running...");
    AppendLog(L"\r\n------------------------------------------------------------\r\n");
    AppendLog(L"[GUI] " + description + L"\r\n");
    g.worker = std::thread(RunBackend, g.window, std::move(arguments));
}

HWND CreateControl(const wchar_t* klass, const std::wstring& text, DWORD style,
                   int id, HWND parent, HFONT font, DWORD exStyle = 0) {
    HWND control = CreateWindowExW(exStyle, klass, text.c_str(), WS_CHILD | WS_VISIBLE | style,
        0, 0, 10, 10, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    if (control && font) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return control;
}

HWND AddPageControl(int page, const wchar_t* klass, const std::wstring& text,
                    DWORD style, int id, DWORD exStyle = 0) {
    HWND control = CreateControl(klass, text, style, id, g.window, g.font, exStyle);
    if (page >= 0 && page < 4 && g.controlCounts[page] < 20) {
        g.controls[page][g.controlCounts[page]++] = control;
    }
    return control;
}

HWND AddLabel(int page, const std::wstring& text) {
    return AddPageControl(page, L"STATIC", text, SS_LEFT, 0);
}

HWND AddEdit(int page, int id, const std::wstring& initial = {}) {
    HWND edit = AddPageControl(page, L"EDIT", initial,
        ES_AUTOHSCROLL | WS_TABSTOP | WS_BORDER, id, WS_EX_CLIENTEDGE);
    SendMessageW(edit, EM_SETLIMITTEXT, 32767, 0);
    return edit;
}

HWND AddButton(int page, int id, const std::wstring& text) {
    return AddPageControl(page, L"BUTTON", text, BS_PUSHBUTTON | WS_TABSTOP, id);
}

void LayoutWindow() {
    if (!g.window) return;
    RECT rc{};
    GetClientRect(g.window, &rc);
    const int width = rc.right;
    const int height = rc.bottom;
    const int margin = 18;
    const int contentW = std::max(400, width - margin * 2);
    const int labelW = 170;
    const int browseW = 92;
    const int editX = margin + labelW;
    const int editW = std::max(170, contentW - labelW - browseW - 10);
    const int browseX = editX + editW + 10;

    if (g.brand) MoveWindow(g.brand, margin, 12, contentW, 28, TRUE);
    if (g.title) MoveWindow(g.title, margin, 43, contentW, 27, TRUE);
    if (g.subtitle) MoveWindow(g.subtitle, margin, 69, contentW, 24, TRUE);

    const int navY = 100;
    const int navGap = 8;
    const int navW = (contentW - navGap * 3) / 4;
    for (int i = 0; i < 4; ++i) {
        if (g.nav[i]) MoveWindow(g.nav[i], margin + i * (navW + navGap), navY, navW, 32, TRUE);
    }

    const int formTop = 166;
    const int rowH = 47;
    auto posLabel = [&](int page, int index, int y) {
        if (g.controls[page][index]) MoveWindow(g.controls[page][index], margin, y + 4, labelW - 10, 24, TRUE);
    };
    auto posEdit = [&](int page, int index, int y, int x = -1, int w = -1) {
        if (g.controls[page][index]) MoveWindow(g.controls[page][index], x < 0 ? editX : x, y, w < 0 ? editW : w, 28, TRUE);
    };
    auto posButton = [&](int page, int index, int y, int x = -1, int w = -1) {
        if (g.controls[page][index]) MoveWindow(g.controls[page][index], x < 0 ? browseX : x, y - 1, w < 0 ? browseW : w, 30, TRUE);
    };

    // The first two pages have both folder and multi-file pickers for input.
    const int dualButtonW = 76;
    const int dualButtonGap = 6;
    const int dualEditW = std::max(170, contentW - labelW - dualButtonW * 2 - dualButtonGap - 10);
    const int dualButtonX = editX + dualEditW + 8;

    // HI Cleaner
    posLabel(0, 0, formTop); posEdit(0, 1, formTop, editX, dualEditW);
    posButton(0, 2, formTop, dualButtonX, dualButtonW);
    posButton(0, 3, formTop, dualButtonX + dualButtonW + dualButtonGap, dualButtonW);
    posLabel(0, 4, formTop + rowH); posEdit(0, 5, formTop + rowH); posButton(0, 6, formTop + rowH);
    if (g.controls[0][7]) MoveWindow(g.controls[0][7], margin, formTop + rowH * 2 + 4, contentW, 26, TRUE);
    if (g.controls[0][8]) MoveWindow(g.controls[0][8], editX, formTop + rowH * 2 + 44, 105, 32, TRUE);
    if (g.controls[0][9]) MoveWindow(g.controls[0][9], editX + 115, formTop + rowH * 2 + 44, 130, 32, TRUE);

    // Batch texture optimizer
    posLabel(1, 0, formTop); posEdit(1, 1, formTop, editX, dualEditW);
    posButton(1, 2, formTop, dualButtonX, dualButtonW);
    posButton(1, 3, formTop, dualButtonX + dualButtonW + dualButtonGap, dualButtonW);
    posLabel(1, 4, formTop + rowH); posEdit(1, 5, formTop + rowH); posButton(1, 6, formTop + rowH);
    posLabel(1, 7, formTop + rowH * 2); posEdit(1, 8, formTop + rowH * 2, editX, 100);
    if (g.controls[1][9]) MoveWindow(g.controls[1][9], editX, formTop + rowH * 2 + 43, 125, 32, TRUE);

    // YTD tools
    posLabel(2, 0, formTop - 8); posEdit(2, 1, formTop - 8); posButton(2, 2, formTop - 8);
    posLabel(2, 3, formTop + rowH - 8); posEdit(2, 4, formTop + rowH - 8); posButton(2, 5, formTop + rowH - 8);
    posLabel(2, 6, formTop + rowH * 2 - 8); posEdit(2, 7, formTop + rowH * 2 - 8); posButton(2, 8, formTop + rowH * 2 - 8);
    posLabel(2, 9, formTop + rowH * 3 - 8); posEdit(2, 10, formTop + rowH * 3 - 8, editX, 100);
    if (g.controls[2][11]) MoveWindow(g.controls[2][11], editX, formTop + rowH * 3 + 36, 82, 32, TRUE);
    if (g.controls[2][12]) MoveWindow(g.controls[2][12], editX + 92, formTop + rowH * 3 + 36, 118, 32, TRUE);
    if (g.controls[2][13]) MoveWindow(g.controls[2][13], editX + 220, formTop + rowH * 3 + 36, 105, 32, TRUE);

    // RPF tools
    posLabel(3, 0, formTop - 8); posEdit(3, 1, formTop - 8); posButton(3, 2, formTop - 8);
    posLabel(3, 3, formTop + rowH - 8); posEdit(3, 4, formTop + rowH - 8, editX, editW + browseW + 10);
    posLabel(3, 5, formTop + rowH * 2 - 8); posEdit(3, 6, formTop + rowH * 2 - 8); posButton(3, 7, formTop + rowH * 2 - 8);
    posLabel(3, 8, formTop + rowH * 3 - 8); posEdit(3, 9, formTop + rowH * 3 - 8); posButton(3, 10, formTop + rowH * 3 - 8);
    if (g.controls[3][11]) MoveWindow(g.controls[3][11], editX, formTop + rowH * 3 + 36, 82, 32, TRUE);
    if (g.controls[3][12]) MoveWindow(g.controls[3][12], editX + 92, formTop + rowH * 3 + 36, 112, 32, TRUE);
    if (g.controls[3][13]) MoveWindow(g.controls[3][13], editX + 214, formTop + rowH * 3 + 36, 105, 32, TRUE);

    // Keep the log area inside the usable client height on shorter displays.
    // The form controls end at roughly y=367, so 380 is a safe lower bound.
    const int logTitleY = std::min(414, std::max(380, height - 210));
    const int logTop = logTitleY + 26;
    const int logBottom = std::max(logTop + 90, height - 48);
    if (g.logTitle) MoveWindow(g.logTitle, margin, logTitleY, 180, 22, TRUE);
    if (g.clearLog) MoveWindow(g.clearLog, width - margin - 190, logTitleY - 2, 88, 26, TRUE);
    if (g.stop) MoveWindow(g.stop, width - margin - 94, logTitleY - 2, 94, 26, TRUE);
    if (g.log) MoveWindow(g.log, margin, logTop, contentW, logBottom - logTop, TRUE);
    if (g.progress) MoveWindow(g.progress, margin, height - 29, contentW - 150, 12, TRUE);
    if (g.status) MoveWindow(g.status, width - margin - 140, height - 34, 140, 20, TRUE);
}

void SetPage(int page) {
    g.page = std::clamp(page, 0, 3);
    for (int p = 0; p < 4; ++p) {
        for (int i = 0; i < g.controlCounts[p]; ++i) {
            if (g.controls[p][i]) ShowWindow(g.controls[p][i], p == g.page ? SW_SHOW : SW_HIDE);
        }
        if (g.nav[p]) {
            static const wchar_t* names[] = {L"HI Cleaner", L"Texture Optimizer", L"YTD Tools", L"RPF Tools"};
            const std::wstring caption = (p == g.page ? L"• " : L"") + std::wstring(names[p]);
            SetWindowTextW(g.nav[p], caption.c_str());
        }
    }

    static const wchar_t* titles[] = {
        L"HI Cleaner", L"Texture Optimizer", L"YTD Tools", L"RPF Tools"
    };
    static const wchar_t* subtitles[] = {
        L"Leave Output folder empty to save beside source archives with numbered names. _hi models are kept.",
        L"Leave Output folder empty to save beside source archives with numbered names.",
        L"Inspect, export or optimize a YTD file.",
        L"List archive entries or extract files from an RPF archive."
    };
    SetWindowTextW(g.title, titles[g.page]);
    SetWindowTextW(g.subtitle, subtitles[g.page]);
    LayoutWindow();
}

std::wstring BrowseFolder(HWND owner, const std::wstring& title) {
    BROWSEINFOW info{};
    info.hwndOwner = owner;
    info.lpszTitle = title.c_str();
    info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&info);
    if (!item) return {};
    wchar_t path[MAX_PATH]{};
    const BOOL ok = SHGetPathFromIDListW(item, path);
    CoTaskMemFree(item);
    return ok ? std::wstring(path) : std::wstring();
}

std::wstring BrowseOpenFile(HWND owner, const wchar_t* filter, const wchar_t* title) {
    wchar_t path[32768]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = path;
    ofn.nMaxFile = static_cast<DWORD>(std::size(path));
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameW(&ofn) ? std::wstring(path) : std::wstring();
}

std::vector<std::wstring> BrowseOpenFiles(HWND owner, const wchar_t* filter, const wchar_t* title) {
    // Explorer-style multi-select format: directory\0file1\0file2\0\0.
    std::vector<wchar_t> buffer(1024 * 1024, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buffer.data();
    ofn.nMaxFile = static_cast<DWORD>(buffer.size());
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return {};

    std::vector<std::wstring> result;
    const wchar_t* first = buffer.data();
    const std::wstring first_value(first);
    const wchar_t* next = first + first_value.size() + 1;
    if (*next == L'\0') {
        result.push_back(first_value);
        return result;
    }

    const std::filesystem::path directory(first_value);
    while (*next != L'\0') {
        const std::wstring filename(next);
        result.push_back((directory / filename).wstring());
        next += filename.size() + 1;
    }
    return result;
}

std::wstring JoinInputFiles(const std::vector<std::wstring>& files) {
    std::wstring result;
    for (const std::wstring& file : files) {
        if (!result.empty()) result += L" | ";
        result += file;
    }
    return result;
}

std::vector<std::wstring> SplitInputSelection(const std::wstring& text) {
    std::vector<std::wstring> result;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find(L'|', start);
        if (end == std::wstring::npos) end = text.size();
        std::size_t left = start;
        std::size_t right = end;
        while (left < right && (text[left] == L' ' || text[left] == L'\t')) ++left;
        while (right > left && (text[right - 1] == L' ' || text[right - 1] == L'\t')) --right;
        if (right > left) result.push_back(text.substr(left, right - left));
        if (end == text.size()) break;
        start = end + 1;
    }
    return result;
}

bool IsDirectoryPath(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::wstring BrowseSaveFile(HWND owner, const wchar_t* filter, const wchar_t* title, const wchar_t* extension) {
    wchar_t path[32768]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = path;
    ofn.nMaxFile = static_cast<DWORD>(std::size(path));
    ofn.lpstrTitle = title;
    ofn.lpstrDefExt = extension;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_OVERWRITEPROMPT;
    return GetSaveFileNameW(&ofn) ? std::wstring(path) : std::wstring();
}

void BrowseIntoEdit(int editId, bool folder, bool saveFile, const wchar_t* filter = nullptr,
                    const wchar_t* title = nullptr, const wchar_t* extension = nullptr) {
    HWND edit = GetDlgItem(g.window, editId);
    std::wstring selected;
    if (folder) {
        selected = BrowseFolder(g.window, title ? title : L"Select a folder");
    } else if (saveFile) {
        selected = BrowseSaveFile(g.window, filter, title, extension);
    } else {
        selected = BrowseOpenFile(g.window, filter, title);
    }
    if (!selected.empty()) SetWindowTextW(edit, selected.c_str());
}

void OnButton(int id) {
    if (id == ID_NAV_HI) return SetPage(0);
    if (id == ID_NAV_BATCH) return SetPage(1);
    if (id == ID_NAV_YTD) return SetPage(2);
    if (id == ID_NAV_RPF) return SetPage(3);
    if (id == ID_CLEAR_LOG) {
        SetWindowTextW(g.log, L"");
        SetStatus(L"Ready");
        return;
    }
    if (id == ID_STOP) {
        const int choice = MessageBoxW(g.window,
            L"Stop the current operation immediately?\r\n\r\n"
            L"The destination may contain partial output or temporary files. Source archives are not modified.",
            L"Stop operation", MB_ICONWARNING | MB_YESNO);
        if (choice != IDYES) return;
        std::lock_guard<std::mutex> lock(g.processMutex);
        if (g.childProcess) {
            TerminateProcess(g.childProcess, ERROR_CANCELLED);
            SetStatus(L"Stopping...");
        }
        return;
    }

    if (id == ID_HI_INPUT_BROWSE) return BrowseIntoEdit(ID_HI_INPUT, true, false, nullptr, L"Select the mods folder");
    if (id == ID_HI_OUTPUT_BROWSE) return BrowseIntoEdit(ID_HI_OUTPUT, true, false, nullptr, L"Select the output folder");
    if (id == ID_BATCH_INPUT_BROWSE) return BrowseIntoEdit(ID_BATCH_INPUT, true, false, nullptr, L"Select the input folder");
    if (id == ID_BATCH_OUTPUT_BROWSE) return BrowseIntoEdit(ID_BATCH_OUTPUT, true, false, nullptr, L"Select the output folder");

    static const wchar_t* ytdFilter = L"YTD files (*.ytd)\0*.ytd\0All files (*.*)\0*.*\0\0";
    static const wchar_t* rpfFilter = L"RPF archives (*.rpf)\0*.rpf\0All files (*.*)\0*.*\0\0";
    if (id == ID_HI_INPUT_FILES_BROWSE || id == ID_BATCH_INPUT_FILES_BROWSE) {
        const auto selected = BrowseOpenFiles(g.window, rpfFilter, L"Select one or more RPF archives");
        if (!selected.empty()) {
            const std::wstring joined = JoinInputFiles(selected);
            if (joined.size() > 28000) {
                MessageBoxW(g.window,
                    L"The selected file list is too long for one Windows command. Select fewer RPF files per run.",
                    L"Too many files selected", MB_ICONWARNING | MB_OK);
                return;
            }
            const int editId = id == ID_HI_INPUT_FILES_BROWSE ? ID_HI_INPUT : ID_BATCH_INPUT;
            SetWindowTextW(GetDlgItem(g.window, editId), joined.c_str());
        }
        return;
    }
    static const wchar_t* anyFileFilter = L"All files (*.*)\0*.*\0\0";
    if (id == ID_YTD_INPUT_BROWSE) return BrowseIntoEdit(ID_YTD_INPUT, false, false, ytdFilter, L"Select a YTD file");
    if (id == ID_YTD_EXPORT_BROWSE) return BrowseIntoEdit(ID_YTD_EXPORT_DIR, true, false, nullptr, L"Select an export folder");
    if (id == ID_YTD_OPT_BROWSE) return BrowseIntoEdit(ID_YTD_OPT_OUTPUT, false, true, ytdFilter, L"Save the optimized YTD", L"ytd");
    if (id == ID_RPF_INPUT_BROWSE) return BrowseIntoEdit(ID_RPF_INPUT, false, false, rpfFilter, L"Select an RPF archive");
    if (id == ID_RPF_OUTPUT_BROWSE) return BrowseIntoEdit(ID_RPF_OUTPUT, false, true, anyFileFilter, L"Save the extracted entry", L"bin");
    if (id == ID_RPF_EXTRACT_DIR_BROWSE) return BrowseIntoEdit(ID_RPF_EXTRACT_DIR, true, false, nullptr, L"Select an extraction folder");

    if (id == ID_HI_PREVIEW || id == ID_HI_RUN) {
        const std::wstring input = GetText(GetDlgItem(g.window, ID_HI_INPUT));
        const std::wstring output = GetText(GetDlgItem(g.window, ID_HI_OUTPUT));
        const auto selections = SplitInputSelection(input);
        if (selections.empty()) {
            MessageBoxW(g.window, L"Select an input folder or one or more RPF files first.", L"Missing input", MB_ICONWARNING | MB_OK);
            return;
        }

        const bool folderMode = selections.size() == 1 && IsDirectoryPath(selections.front());
        std::vector<std::wstring> args;
        if (folderMode) {
            args = {L"batch-clean-hi", selections.front(), output};
        } else {
            args = {L"batch-clean-hi-files", output};
            args.insert(args.end(), selections.begin(), selections.end());
        }
        if (id == ID_HI_PREVIEW) {
            if (folderMode) args.push_back(L"--dry-run");
            else args.insert(args.begin() + 2, L"--dry-run");
        } else {
            const std::wstring destination = output.empty()
                ? L"Beside each source archive (automatic names such as archive_2.rpf)"
                : output;
            const std::wstring message =
                L"Create cleaned RPF archives in this output location?\r\n\r\n" + destination +
                L"\r\n\r\nThe source archives will not be modified. Existing names are never overwritten; a numbered filename is chosen when needed. Only archives that contain matching resources will be written.";
            if (MessageBoxW(g.window, message.c_str(), L"Confirm HI Cleaner", MB_ICONWARNING | MB_YESNO) != IDYES) return;
        }
        StartJob(std::move(args), id == ID_HI_PREVIEW ? L"HI Cleaner preview" : L"HI Cleaner");
        return;
    }

    if (id == ID_BATCH_RUN) {
        const std::wstring input = GetText(GetDlgItem(g.window, ID_BATCH_INPUT));
        const std::wstring output = GetText(GetDlgItem(g.window, ID_BATCH_OUTPUT));
        const std::wstring threshold = GetText(GetDlgItem(g.window, ID_BATCH_THRESHOLD));
        const auto selections = SplitInputSelection(input);
        if (selections.empty()) {
            MessageBoxW(g.window, L"Select an input folder or one or more RPF files first.", L"Missing input", MB_ICONWARNING | MB_OK);
            return;
        }
        const bool folderMode = selections.size() == 1 && IsDirectoryPath(selections.front());
        std::vector<std::wstring> args;
        if (folderMode) {
            args = {L"batch-optimize", selections.front(), output, threshold.empty() ? L"128" : threshold};
        } else {
            args = {L"batch-optimize-files", output, threshold.empty() ? L"128" : threshold};
            args.insert(args.end(), selections.begin(), selections.end());
        }
        const std::wstring destination = output.empty()
            ? L"Beside each source archive (automatic names such as archive_2.rpf)"
            : output;
        const std::wstring message =
            L"Optimize eligible YTD textures and write changed archives to this output location?\r\n\r\n" + destination +
            L"\r\n\r\nThe source archives will not be modified. Existing names are never overwritten; a numbered filename is chosen when needed. Review the output in-game before replacing any files.";
        if (MessageBoxW(g.window, message.c_str(), L"Confirm Texture Optimization", MB_ICONWARNING | MB_YESNO) != IDYES) return;
        StartJob(std::move(args), L"Texture optimization");
        return;
    }

    if (id == ID_YTD_INFO || id == ID_YTD_EXPORT || id == ID_YTD_OPTIMIZE) {
        const std::wstring input = GetText(GetDlgItem(g.window, ID_YTD_INPUT));
        if (input.empty()) {
            MessageBoxW(g.window, L"Select an input YTD file first.", L"No input file", MB_ICONWARNING | MB_OK);
            return;
        }
        if (id == ID_YTD_INFO) StartJob({L"ytd-info", input}, L"Inspect YTD");
        if (id == ID_YTD_EXPORT) {
            const std::wstring output = GetText(GetDlgItem(g.window, ID_YTD_EXPORT_DIR));
            if (output.empty()) { MessageBoxW(g.window, L"Select an export folder.", L"Missing folder", MB_ICONWARNING | MB_OK); return; }
            StartJob({L"ytd-export", input, output}, L"Export YTD textures");
        }
        if (id == ID_YTD_OPTIMIZE) {
            const std::wstring output = GetText(GetDlgItem(g.window, ID_YTD_OPT_OUTPUT));
            const std::wstring threshold = GetText(GetDlgItem(g.window, ID_YTD_THRESHOLD));
            if (output.empty()) { MessageBoxW(g.window, L"Select an output path for the optimized YTD.", L"Missing output path", MB_ICONWARNING | MB_OK); return; }
            StartJob({L"ytd-optimize", input, output, threshold.empty() ? L"128" : threshold}, L"Optimize YTD");
        }
        return;
    }

    if (id == ID_RPF_LIST || id == ID_RPF_EXTRACT || id == ID_RPF_EXTRACT_ALL) {
        const std::wstring input = GetText(GetDlgItem(g.window, ID_RPF_INPUT));
        if (input.empty()) { MessageBoxW(g.window, L"Select an RPF archive.", L"No archive selected", MB_ICONWARNING | MB_OK); return; }
        if (id == ID_RPF_LIST) {
            StartJob({L"list", input}, L"List RPF contents");
        } else if (id == ID_RPF_EXTRACT) {
            const std::wstring entry = GetText(GetDlgItem(g.window, ID_RPF_ENTRY));
            const std::wstring output = GetText(GetDlgItem(g.window, ID_RPF_OUTPUT));
            if (entry.empty() || output.empty()) { MessageBoxW(g.window, L"Enter an entry path and an output file path.", L"Missing information", MB_ICONWARNING | MB_OK); return; }
            StartJob({L"extract", input, entry, output}, L"Extract RPF entry");
        } else {
            const std::wstring output = GetText(GetDlgItem(g.window, ID_RPF_EXTRACT_DIR));
            if (output.empty()) { MessageBoxW(g.window, L"Select an extraction folder.", L"Missing folder", MB_ICONWARNING | MB_OK); return; }
            const DWORD attributes = GetFileAttributesW(output.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
                const std::wstring message = L"The extraction folder already exists. Files with matching names may be overwritten.\r\n\r\n" + output + L"\r\n\r\nContinue?";
                if (MessageBoxW(g.window, message.c_str(), L"Confirm extraction", MB_ICONWARNING | MB_YESNO) != IDYES) return;
            }
            StartJob({L"extract-all", input, output, L"--nested"}, L"Extract RPF contents");
        }
    }
}

void CreateUi(HWND window) {
    g.window = window;
    g.font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    g.fontBold = CreateFontW(-19, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    g.fontSmall = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

    g.brand = CreateControl(L"STATIC", L"GTA5 Optimizer", SS_LEFT, 0, window, g.fontBold);
    g.title = CreateControl(L"STATIC", L"HI Cleaner", SS_LEFT, 0, window, g.fontBold);
    g.subtitle = CreateControl(L"STATIC", L"Remove selected high-resolution texture dictionaries.", SS_LEFT, 0, window, g.fontSmall);

    g.nav[0] = CreateControl(L"BUTTON", L"HI Cleaner", BS_PUSHBUTTON | WS_TABSTOP, ID_NAV_HI, window, g.font);
    g.nav[1] = CreateControl(L"BUTTON", L"Texture Optimizer", BS_PUSHBUTTON | WS_TABSTOP, ID_NAV_BATCH, window, g.font);
    g.nav[2] = CreateControl(L"BUTTON", L"YTD Tools", BS_PUSHBUTTON | WS_TABSTOP, ID_NAV_YTD, window, g.font);
    g.nav[3] = CreateControl(L"BUTTON", L"RPF Tools", BS_PUSHBUTTON | WS_TABSTOP, ID_NAV_RPF, window, g.font);

    // HI Cleaner
    AddLabel(0, L"Input folder / RPF files"); AddEdit(0, ID_HI_INPUT);
    AddButton(0, ID_HI_INPUT_BROWSE, L"Folder..."); AddButton(0, ID_HI_INPUT_FILES_BROWSE, L"Files...");
    AddLabel(0, L"Output folder (optional)"); AddEdit(0, ID_HI_OUTPUT); AddButton(0, ID_HI_OUTPUT_BROWSE, L"Browse...");
    AddLabel(0, L"Rule: removes +hi.ytd, +hidr.ytd and +hifr.ytd only. Files ending in _hi are kept.");
    AddButton(0, ID_HI_PREVIEW, L"Preview"); AddButton(0, ID_HI_RUN, L"Clean and save");

    // Batch texture optimizer
    AddLabel(1, L"Input folder / RPF files"); AddEdit(1, ID_BATCH_INPUT);
    AddButton(1, ID_BATCH_INPUT_BROWSE, L"Folder..."); AddButton(1, ID_BATCH_INPUT_FILES_BROWSE, L"Files...");
    AddLabel(1, L"Output folder (optional)"); AddEdit(1, ID_BATCH_OUTPUT); AddButton(1, ID_BATCH_OUTPUT_BROWSE, L"Browse...");
    AddLabel(1, L"Max texture size"); AddEdit(1, ID_BATCH_THRESHOLD, L"128");
    AddButton(1, ID_BATCH_RUN, L"Optimize");

    // YTD tools
    AddLabel(2, L"Input YTD"); AddEdit(2, ID_YTD_INPUT); AddButton(2, ID_YTD_INPUT_BROWSE, L"Browse...");
    AddLabel(2, L"Export folder"); AddEdit(2, ID_YTD_EXPORT_DIR); AddButton(2, ID_YTD_EXPORT_BROWSE, L"Browse...");
    AddLabel(2, L"Optimized YTD output"); AddEdit(2, ID_YTD_OPT_OUTPUT); AddButton(2, ID_YTD_OPT_BROWSE, L"Save as...");
    AddLabel(2, L"Max texture size"); AddEdit(2, ID_YTD_THRESHOLD, L"128");
    AddButton(2, ID_YTD_INFO, L"Inspect"); AddButton(2, ID_YTD_EXPORT, L"Export DDS/PNG"); AddButton(2, ID_YTD_OPTIMIZE, L"Optimize");

    // RPF tools
    AddLabel(3, L"RPF archive"); AddEdit(3, ID_RPF_INPUT); AddButton(3, ID_RPF_INPUT_BROWSE, L"Browse...");
    AddLabel(3, L"Entry path"); AddEdit(3, ID_RPF_ENTRY);
    AddLabel(3, L"Output file"); AddEdit(3, ID_RPF_OUTPUT); AddButton(3, ID_RPF_OUTPUT_BROWSE, L"Save as...");
    AddLabel(3, L"Extract folder"); AddEdit(3, ID_RPF_EXTRACT_DIR); AddButton(3, ID_RPF_EXTRACT_DIR_BROWSE, L"Browse...");
    AddButton(3, ID_RPF_LIST, L"List contents"); AddButton(3, ID_RPF_EXTRACT, L"Extract entry"); AddButton(3, ID_RPF_EXTRACT_ALL, L"Extract all");

    g.logTitle = CreateControl(L"STATIC", L"Output", SS_LEFT, 0, window, g.font);
    g.log = CreateControl(L"EDIT", L"Ready. Select a tool above.\r\n",
        ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_BORDER,
        ID_LOG, window, g.fontSmall, WS_EX_CLIENTEDGE);
    SendMessageW(g.log, EM_SETLIMITTEXT, 8 * 1024 * 1024, 0);
    g.clearLog = CreateControl(L"BUTTON", L"Clear", BS_PUSHBUTTON | WS_TABSTOP, ID_CLEAR_LOG, window, g.fontSmall);
    g.stop = CreateControl(L"BUTTON", L"Stop", BS_PUSHBUTTON | WS_TABSTOP, ID_STOP, window, g.fontSmall);
    EnableWindow(g.stop, FALSE);
    g.progress = CreateControl(PROGRESS_CLASSW, L"", PBS_MARQUEE, ID_PROGRESS, window, nullptr);
    g.status = CreateControl(L"STATIC", L"Ready", SS_RIGHT, ID_STATUS, window, g.fontSmall);

    SetPage(0);
    LayoutWindow();
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        CreateUi(window);
        return 0;
    case WM_SIZE:
        LayoutWindow();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize.x = 900;
        // Leave room for the taskbar on common 768px-tall displays.
        info->ptMinTrackSize.y = 620;
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wParam) == BN_CLICKED) {
            OnButton(LOWORD(wParam));
            return 0;
        }
        break;
    case WM_APP_LOG: {
        auto* text = reinterpret_cast<std::wstring*>(lParam);
        if (text) { AppendLog(*text); delete text; }
        return 0;
    }
    case WM_APP_DONE: {
        auto* result = reinterpret_cast<RunComplete*>(lParam);
        const DWORD exitCode = result ? result->exitCode : 1;
        delete result;
        if (g.worker.joinable()) g.worker.join();
        g.busy = false;
        if (g.progress) SendMessageW(g.progress, PBM_SETMARQUEE, FALSE, 0);
        SetActionButtonsEnabled(true);
        if (exitCode == 0) {
            SetStatus(L"Completed");
            AppendLog(L"\r\n[GUI] Completed successfully (exit code 0).\r\n");
        } else {
            SetStatus(L"Failed");
            AppendLog(L"\r\n[GUI] Process finished with exit code: " + std::to_wstring(exitCode) + L"\r\n");
        }
        return 0;
    }
    case WM_CLOSE:
        if (g.busy) {
            const int choice = MessageBoxW(window,
                L"An operation is still running. Stop it and close the application?",
                L"Operation in progress", MB_ICONWARNING | MB_YESNO);
            if (choice != IDYES) return 0;
            {
                std::lock_guard<std::mutex> lock(g.processMutex);
                if (g.childProcess) TerminateProcess(g.childProcess, ERROR_CANCELLED);
            }
            if (g.worker.joinable()) g.worker.join();
        }
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        if (g.font) DeleteObject(g.font);
        if (g.fontBold) DeleteObject(g.fontBold);
        if (g.fontSmall) DeleteObject(g.fontSmall);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int showCommand) {
    const HRESULT oleResult = OleInitialize(nullptr);
    if (FAILED(oleResult)) return 1;

    INITCOMMONCONTROLSEX common{};
    common.dwSize = sizeof(common);
    common.dwICC = ICC_PROGRESS_CLASS;
    InitCommonControlsEx(&common);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kWindowClass;
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    if (!RegisterClassExW(&wc)) {
        OleUninitialize();
        return 1;
    }

    // Size and center the initial window inside the desktop work area, not the
    // full screen, so it never opens underneath the Windows taskbar.
    RECT workArea{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0)) {
        workArea.left = 0;
        workArea.top = 0;
        workArea.right = GetSystemMetrics(SM_CXSCREEN);
        workArea.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    const int workWidth = workArea.right - workArea.left;
    const int workHeight = workArea.bottom - workArea.top;
    const int windowWidth = std::max(900, std::min(1020, workWidth - 32));
    const int windowHeight = std::max(620, std::min(790, workHeight - 24));
    const int windowX = workArea.left + ((workArea.right - workArea.left) - windowWidth) / 2;
    const int windowY = workArea.top + ((workArea.bottom - workArea.top) - windowHeight) / 2;

    HWND window = CreateWindowExW(
        0, kWindowClass, L"GTA5 Optimizer",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        windowX, windowY, windowWidth, windowHeight,
        nullptr, nullptr, instance, nullptr);
    if (!window) {
        UnregisterClassW(kWindowClass, instance);
        OleUninitialize();
        return 1;
    }
    ShowWindow(window, showCommand);
    UpdateWindow(window);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    const int exitCode = static_cast<int>(message.wParam);
    OleUninitialize();
    return exitCode;
}
