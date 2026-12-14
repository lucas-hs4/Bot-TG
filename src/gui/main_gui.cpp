#include <windows.h>
#include <uxtheme.h>
#include <dwmapi.h>
#include <shellapi.h>

#include <deque>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

#include "gui/ProcessRunner.hpp"

namespace {

enum ControlId : int {
    ID_BTN_FULL_RUN = 1001,
    ID_BTN_DAILIES,
    ID_BTN_COMBAT,
    ID_BTN_STOP,
    ID_CHK_DEBUG,
    ID_LBL_STATUS,
    ID_BTN_SCREENSHOT,
    ID_EDIT_SCREENSHOT_NAME,
    ID_BTN_SCREENSHOT_NAMED,
    ID_BTN_OPEN_DEBUG,
    ID_BTN_OPEN_LOG,
    ID_BTN_CLEAR_LOG,
    ID_CHK_AUTOSCROLL,
    ID_EDIT_LOG
};

struct UiState {
    HFONT font = nullptr;
    HFONT logFont = nullptr;
    HBRUSH topBrush = nullptr;
    HBRUSH editBrush = nullptr;
    HICON iconBig = nullptr;
    HICON iconSmall = nullptr;
    bool isRunning = false;

    HWND hBtnFullRun = nullptr;
    HWND hBtnDailies = nullptr;
    HWND hBtnCombat = nullptr;
    HWND hBtnStop = nullptr;
    HWND hEditShotName = nullptr;
    HWND hEditLog = nullptr;
    HWND hChkDebug = nullptr;
    HWND hChkAutoScroll = nullptr;
    HWND hLblStatus = nullptr;

    std::deque<std::pair<std::wstring, std::wstring>> runQueue;
    size_t totalQueueSteps = 0;
    size_t currentQueueStep = 0;
    bool stopRequested = false;

    tgbot::gui::ProcessRunner runner;
};

constexpr COLORREF kTopBgColor = RGB(43, 12, 74);
constexpr COLORREF kEditBgColor = RGB(20, 11, 34);
constexpr COLORREF kTextColor = RGB(238, 232, 250);

void appendLog(HWND hEditLog, const std::wstring& line, bool autoScroll = true) {
    if (!hEditLog) {
        return;
    }
    const int savedPos = GetScrollPos(hEditLog, SB_VERT);
    if (!autoScroll) {
        SendMessageW(hEditLog, WM_SETREDRAW, FALSE, 0);
    }

    const int len = GetWindowTextLengthW(hEditLog);
    SendMessageW(hEditLog, EM_SETSEL, static_cast<WPARAM>(len), static_cast<LPARAM>(len));
    const std::wstring text = line + L"\r\n";
    SendMessageW(hEditLog, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));

    if (!autoScroll) {
        SendMessageW(hEditLog, WM_VSCROLL, MAKEWPARAM(SB_THUMBPOSITION, savedPos), 0);
        SendMessageW(hEditLog, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(hEditLog, nullptr, FALSE);
    }
}

std::wstring getTgBotExePath() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::filesystem::path exeDir = std::filesystem::path(path).parent_path();
    return (exeDir / L"tgbot.exe").wstring();
}

void ensureProjectWorkingDir() {
    if (std::filesystem::exists(L"config/device.json")) {
        return;
    }
    wchar_t path [MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::filesystem::path dir = std::filesystem::path(path).parent_path();
    for (int i = 0; i < 4 && !dir.empty(); ++i) {
        if (std::filesystem::exists(dir / L"config/device.json")) {
            SetCurrentDirectoryW(dir.c_str());
            return;
        }
        dir = dir.parent_path();
    }
}

std::wstring nextIncrementalScreenshotPath() {
    std::filesystem::create_directories(L"debug");
    std::filesystem::path candidate = L"debug/tela.png";
    int idx = 1;
    while (std::filesystem::exists(candidate)) {
        candidate = L"debug/tela(" + std::to_wstring(idx++) + L").png";
    }
    return candidate.wstring();
}

void setStatus(HWND hwnd, UiState& ui, bool running, const std::wstring& text) {
    ui.isRunning = running;
    if (ui.hLblStatus) {
        SetWindowTextW(ui.hLblStatus, text.c_str());
    }
    RECT dotRect{585, 22, 605, 42};
    InvalidateRect(hwnd, &dotRect, FALSE);
}

void setRunButtonsEnabled(UiState& ui, bool running) {
    const BOOL canStart = running ? FALSE : TRUE;
    if (ui.hBtnFullRun) EnableWindow(ui.hBtnFullRun, canStart);
    if (ui.hBtnDailies) EnableWindow(ui.hBtnDailies, canStart);
    if (ui.hBtnCombat) EnableWindow(ui.hBtnCombat, canStart);
    if (ui.hBtnStop) EnableWindow(ui.hBtnStop, running ? TRUE : FALSE);
}

void startBotCommand(HWND hwnd, UiState& ui, const std::wstring& args, const std::wstring& label) {
    if (ui.runner.isRunning()) {
        appendLog(ui.hEditLog, L"[GUI] Ja existe um processo em execucao. Clique em Parar Bot antes.");
        return;
    }
    appendLog(ui.hEditLog, L"[GUI] Iniciando: " + label);
    if (ui.runner.start(hwnd, getTgBotExePath(), args)) {
        setRunButtonsEnabled(ui, true);
        setStatus(hwnd, ui, true, L"Status: Rodando (" + label + L")");
    } else {
        ui.runQueue.clear();
        ui.totalQueueSteps = 0;
        ui.currentQueueStep = 0;
        setRunButtonsEnabled(ui, false);
        setStatus(hwnd, ui, false, L"Status: Parado (Erro)");
    }
}

void startNextQueuedRun(HWND hwnd, UiState& ui) {
    if (ui.runQueue.empty()) {
        ui.totalQueueSteps = 0;
        ui.currentQueueStep = 0;
        setRunButtonsEnabled(ui, false);
        setStatus(hwnd, ui, false, L"Status: Parado");
        return;
    }

    const auto next = ui.runQueue.front();
    ui.runQueue.pop_front();
    ++ui.currentQueueStep;

    std::wstring statusLabel = next.first;
    if (ui.totalQueueSteps > 1) {
        statusLabel = std::to_wstring(ui.currentQueueStep) + L"/" +
                      std::to_wstring(ui.totalQueueSteps) + L" " + next.first;
    }

    appendLog(ui.hEditLog, L"[GUI] Iniciando: " + statusLabel);
    if (ui.runner.start(hwnd, getTgBotExePath(), next.second)) {
        setRunButtonsEnabled(ui, true);
        setStatus(hwnd, ui, true, L"Status: Rodando (" + statusLabel + L")");
    } else {
        ui.runQueue.clear();
        ui.totalQueueSteps = 0;
        ui.currentQueueStep = 0;
        setRunButtonsEnabled(ui, false);
        setStatus(hwnd, ui, false, L"Status: Parado (Erro)");
    }
}

void createControls(HWND hwnd, UiState& ui) {
    ui.font = CreateFontW(
        17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI"
    );

    auto makeCtrl = [&](const wchar_t* cls, const wchar_t* text, DWORD style,
                        int x, int y, int w, int h, int id) -> HWND {
        HWND ctrl = CreateWindowExW(
            0, cls, text, WS_CHILD | WS_VISIBLE | style,
            x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            GetModuleHandleW(nullptr), nullptr
        );
        if (ctrl && ui.font) {
            SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(ui.font), TRUE);
        }
        return ctrl;
    };

    ui.hBtnFullRun = makeCtrl(L"BUTTON", L"Run Completa", BS_OWNERDRAW, 16, 16, 105, 32, ID_BTN_FULL_RUN);
    ui.hBtnDailies = makeCtrl(L"BUTTON", L"Run Dailies", BS_OWNERDRAW, 129, 16, 100, 32, ID_BTN_DAILIES);
    ui.hBtnCombat = makeCtrl(L"BUTTON", L"Run Combate", BS_OWNERDRAW, 237, 16, 105, 32, ID_BTN_COMBAT);
    ui.hBtnStop = makeCtrl(L"BUTTON", L"Parar Bot", BS_OWNERDRAW, 350, 16, 90, 32, ID_BTN_STOP);
    ui.hChkDebug = makeCtrl(L"BUTTON", L"Debug (--debug)", BS_AUTOCHECKBOX, 452, 20, 125, 24, ID_CHK_DEBUG);
    ui.hLblStatus = makeCtrl(L"STATIC", L"Status: Parado", SS_LEFT, 609, 22, 210, 22, ID_LBL_STATUS);
    setRunButtonsEnabled(ui, false);

    makeCtrl(L"BUTTON", L"Tirar Screenshot", BS_OWNERDRAW, 16, 58, 115, 30, ID_BTN_SCREENSHOT);

    ui.hEditShotName = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        140, 61, 143, 24, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_EDIT_SCREENSHOT_NAME)),
        GetModuleHandleW(nullptr), nullptr
    );
    if (ui.hEditShotName && ui.font) {
        SendMessageW(ui.hEditShotName, WM_SETFONT, reinterpret_cast<WPARAM>(ui.font), TRUE);
        SendMessageW(ui.hEditShotName, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"nome_da_tela"));
    }

    makeCtrl(L"BUTTON", L"Screenshot c/ Nome", BS_OWNERDRAW, 292, 58, 135, 30, ID_BTN_SCREENSHOT_NAMED);
    makeCtrl(L"BUTTON", L"Pasta Debug", BS_OWNERDRAW, 435, 58, 95, 30, ID_BTN_OPEN_DEBUG);
    makeCtrl(L"BUTTON", L"Abrir Log", BS_OWNERDRAW, 538, 58, 85, 30, ID_BTN_OPEN_LOG);
    makeCtrl(L"BUTTON", L"Limpar Log", BS_OWNERDRAW, 631, 58, 90, 30, ID_BTN_CLEAR_LOG);
    ui.hChkAutoScroll = makeCtrl(L"BUTTON", L"Auto-scroll", BS_AUTOCHECKBOX, 730, 62, 95, 24, ID_CHK_AUTOSCROLL);
    if (ui.hChkAutoScroll) {
        SendMessageW(ui.hChkAutoScroll, BM_SETCHECK, BST_CHECKED, 0);
    }

    ui.logFont = CreateFontW(
        15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas"
    );

    ui.hEditLog = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
        16, 102, 792, 368, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_EDIT_LOG)),
        GetModuleHandleW(nullptr), nullptr
    );
    SetWindowTheme(ui.hEditLog, L"DarkMode_Explorer", nullptr);
    SendMessageW(ui.hEditLog, EM_SETLIMITTEXT, 0, 0);
    if (ui.hEditLog && ui.logFont) {
        SendMessageW(ui.hEditLog, WM_SETFONT, reinterpret_cast<WPARAM>(ui.logFont), TRUE);
    }
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ui = reinterpret_cast<UiState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCT*>(lParam);
        ui = static_cast<UiState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ui));

        ui->topBrush = CreateSolidBrush(kTopBgColor);
        ui->editBrush = CreateSolidBrush(kEditBgColor);

        ui->iconBig = static_cast<HICON>(LoadImageW(
            nullptr, L"assets/bot_icon.ico", IMAGE_ICON, 32, 32, LR_LOADFROMFILE));
        ui->iconSmall = static_cast<HICON>(LoadImageW(
            nullptr, L"assets/bot_icon.ico", IMAGE_ICON, 16, 16, LR_LOADFROMFILE));
        if (ui->iconBig) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(ui->iconBig));
        if (ui->iconSmall) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(ui->iconSmall));

        constexpr DWORD DWMWA_DARK_MODE = 20;
        const BOOL useDark = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_DARK_MODE, &useDark, sizeof(useDark));

        createControls(hwnd, *ui);
        appendLog(ui->hEditLog, L"[GUI] Interface iniciada. Pronta para conectar os comandos.");
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        if (!ui) break;
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, kTextColor);
        SetBkColor(hdc, kTopBgColor);
        return reinterpret_cast<LRESULT>(ui->topBrush);
    }

    case WM_ERASEBKGND:
        return 1;
    
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int h = (rc.bottom > 0) ? rc.bottom : 1;

        for (int y = 0; y < rc.bottom; y+= 2) {
            const int r = 45 + (14 - 45) * y / h;
            const int g = 12 + (7 - 12) * y / h;
            const int b = 78 + (26 - 78) * y / h;
            HBRUSH rowBrush = CreateSolidBrush(RGB(r, g, b));
            RECT row{0, y, rc.right, y + 2};
            FillRect(hdc, &row, rowBrush);
            DeleteObject(rowBrush);
        }

        const COLORREF dotColor = (ui && ui->isRunning) ? RGB(45, 204, 113) : RGB(231, 76, 60);
        HBRUSH dotBrush = CreateSolidBrush(dotColor);
        HPEN dotPen = CreatePen(PS_SOLID, 1, dotColor);
        HGDIOBJ oldBrush = SelectObject(hdc, dotBrush);
        HGDIOBJ oldPen = SelectObject(hdc, dotPen);
        Ellipse(hdc, 589, 26, 601, 38);
        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);
        DeleteObject(dotBrush);
        DeleteObject(dotPen);

        HPEN boxPen = CreatePen(PS_SOLID, 1, RGB(142, 68, 235));
        HGDIOBJ oldBoxBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        HGDIOBJ oldBoxPen = SelectObject(hdc, boxPen);
        RoundRect(hdc, 138, 58, 285, 88, 6, 6);
        SelectObject(hdc, oldBoxBrush);
        SelectObject(hdc, oldBoxPen);
        DeleteObject(boxPen);

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if (!dis || dis->CtlType != ODT_BUTTON) break;

        const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
        const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
        const COLORREF fillCol = disabled
            ? RGB(30, 18, 48)
            : (pressed ? RGB(82, 36, 138) : RGB(48, 22, 82));
        const COLORREF borderCol = disabled ? RGB(80, 50, 120) : RGB(142, 68, 235);
        const COLORREF txtCol = disabled ? RGB(130, 120, 150) : kTextColor;

        HBRUSH fillBrush = CreateSolidBrush(fillCol);
        HPEN borderPen = CreatePen(PS_SOLID, 1, borderCol);
        HGDIOBJ oldBrush = SelectObject(dis->hDC, fillBrush);
        HGDIOBJ oldPen = SelectObject(dis->hDC, borderPen);

        RoundRect(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom, 6, 6);

        wchar_t text[128]{};
        GetWindowTextW(dis->hwndItem, text, 128);
        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, txtCol);
        DrawTextW(dis->hDC, text, -1, &dis->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(dis->hDC, oldBrush);
        SelectObject(dis->hDC, oldPen);
        DeleteObject(fillBrush);
        DeleteObject(borderPen);
        return TRUE;
    }

    case WM_CTLCOLOREDIT: {
        if (!ui) break;
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, kTextColor);
        SetBkColor(hdc, kEditBgColor);
        return reinterpret_cast<LRESULT>(ui->editBrush);
    }

    case tgbot::gui::WM_APP_LOG_LINE: {
        if (!ui) break;
        std::unique_ptr<std::wstring> msgPtr(reinterpret_cast<std::wstring*>(lParam));
        if (msgPtr) {
            const bool autoScroll = (SendMessageW(ui->hChkAutoScroll, BM_GETCHECK, 0, 0) == BST_CHECKED);
            appendLog(ui->hEditLog, *msgPtr, autoScroll);
        }
        return 0;
    }

    case tgbot::gui::WM_APP_PROCESS_DONE: {
        if (!ui) break;
        const DWORD exitCode = static_cast<DWORD>(wParam);

        if (ui->stopRequested) {
            ui->runQueue.clear();
            ui->totalQueueSteps = 0;
            ui->currentQueueStep = 0;
            ui->stopRequested = false;
            setRunButtonsEnabled(*ui, false);
            setStatus(hwnd, *ui, false, L"Status: Parado");
            appendLog(ui->hEditLog, L"[GUI] Execucao interrompida pelo usuario.");
            return 0;
        }

        if (exitCode == 2) {
            ui->runQueue.clear();
            ui->totalQueueSteps = 0;
            ui->currentQueueStep = 0;
            MessageBeep(MB_ICONWARNING);
            setRunButtonsEnabled(*ui, false);
            setStatus(hwnd, *ui, false, L"Status: Parado (Tela Rara)");
            appendLog(ui->hEditLog, L"[GUI] *** ANOMALY_HALT (codigo 2): Bot parou em tela rara/popup desconhecido! Print salvo em debug/anomalies/ e caixa-preta em debug/crash_dump/. Fila abortada. ***");
            return 0;
        }

        if (exitCode != 0) {
            ui->runQueue.clear();
            ui->totalQueueSteps = 0;
            ui->currentQueueStep = 0;
            setRunButtonsEnabled(*ui, false);
            setStatus(hwnd, *ui, false, L"Status: Parado (Erro)");
            appendLog(ui->hEditLog, L"[GUI] Etapa finalizada com erro (codigo: " + std::to_wstring(exitCode) + L"). Fila abortada.");
            return 0;
        }

        if (!ui->runQueue.empty()) {
            appendLog(ui->hEditLog, L"[GUI] ----------------------------------------");
            startNextQueuedRun(hwnd, *ui);
            return 0;
        }

        ui->totalQueueSteps = 0;
        ui->currentQueueStep = 0;
        setRunButtonsEnabled(*ui, false);
        setStatus(hwnd, *ui, false, L"Status: Parado");
        appendLog(ui->hEditLog, L"[GUI] Finalizado (codigo: 0).");
        return 0;
    }

    case WM_COMMAND: {
        if (!ui) break;
        const bool debugOn = (SendMessageW(ui->hChkDebug, BM_GETCHECK, 0, 0) == BST_CHECKED);
        const std::wstring debugFlag = debugOn ? L" --debug" : L"";

        const int id = LOWORD(wParam);
        switch (id) {
        case ID_BTN_FULL_RUN:
            if (ui->runner.isRunning()) {
                appendLog(ui->hEditLog, L"[GUI] Ja existe um processo em execucao. Clique em Parar Bot antes.");
                break;
            }
            if (!std::filesystem::exists(L"config/routines/full_run.json")) {
                appendLog(ui->hEditLog, L"[GUI] Arquivo config/routines/full_run.json nao encontrado. Rode: python tools/build_full_run.py");
                break;
            }
            ui->runQueue.clear();
            ui->runQueue.emplace_back(L"Completa", L"--routine full_run" + debugFlag);
            ui->totalQueueSteps = 1;
            ui->currentQueueStep = 0;
            ui->stopRequested = false;
            startNextQueuedRun(hwnd, *ui);
            break;
        case ID_BTN_DAILIES:
            if (ui->runner.isRunning()) {
                appendLog(ui->hEditLog, L"[GUI] Ja existe um processo em execucao. Clique em Parar Bot antes.");
                break;
            }
            ui->runQueue.clear();
            ui->runQueue.emplace_back(L"Dailies", L"--routine dailies" + debugFlag);
            ui->totalQueueSteps = 1;
            ui->currentQueueStep = 0;
            ui->stopRequested = false;
            startNextQueuedRun(hwnd, *ui);
            break;
        case ID_BTN_COMBAT:
            if (ui->runner.isRunning()) {
                appendLog(ui->hEditLog, L"[GUI] Ja existe um processo em execucao. Clique em Parar Bot antes.");
                break;
            }
            ui->runQueue.clear();
            ui->runQueue.emplace_back(L"Combate", L"--routine dailies_combat" + debugFlag);
            ui->totalQueueSteps = 1;
            ui->currentQueueStep = 0;
            ui->stopRequested = false;
            startNextQueuedRun(hwnd, *ui);
            break;
        case ID_BTN_STOP:
            ui->runQueue.clear();
            ui->totalQueueSteps = 0;
            ui->currentQueueStep = 0;
            if (ui->runner.isRunning()) {
                ui->stopRequested = true;
                EnableWindow(ui->hBtnStop, FALSE);
                ui->runner.requestGracefulStop(hwnd, 4000);
                appendLog(ui->hEditLog, L"[GUI] Solicitando parada limpa do processo...");
            } else {
                ui->stopRequested = false;
                appendLog(ui->hEditLog, L"[GUI] Nenhum processo em execucao.");
            }
            break;
        case ID_BTN_SCREENSHOT: {
            const std::wstring outPath = nextIncrementalScreenshotPath();
            startBotCommand(hwnd, *ui, L"--screenshot \"" + outPath + L"\"", L"Screenshot (" + outPath + L")");
            break;
        }
        case ID_BTN_SCREENSHOT_NAMED: {
            wchar_t buffer[256]{};
            GetWindowTextW(ui->hEditShotName, buffer, 256);
            std::wstring name(buffer);
            if (name.empty()) {
                appendLog(ui->hEditLog, L"[GUI] Digite um nome na caixa ao lado antes de tirar a screenshot.");
                break;
            }
            if (name.size() < 4 || name.substr(name.size() - 4) != L".png") {
                name += L".png";
            }
            std::filesystem::create_directories(L"debug");
            const std::wstring outPath = L"debug/" + name;
            startBotCommand(hwnd, *ui, L"--screenshot \"" + outPath + L"\"", L"Screenshot (" + outPath + L")");
            break;
        }
        case ID_BTN_OPEN_DEBUG:
            std::filesystem::create_directories(L"debug");
            ShellExecuteW(hwnd, L"open", L"debug", nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case ID_BTN_OPEN_LOG:
            ShellExecuteW(hwnd, L"open", L"logs\\latest.log", nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case ID_BTN_CLEAR_LOG:
            SetWindowTextW(ui->hEditLog, L"");
            break;
        default:
            break;
        }
        return 0;
    }

    case WM_SIZE: {
        if (!ui || !ui->hEditLog) break;
        const int width = LOWORD(lParam);
        const int height = HIWORD(lParam);
        const int logW = (width > 32) ? (width - 32) : 100;
        const int logH = (height > 118) ? (height - 118) : 100;
        MoveWindow(ui->hEditLog, 16, 102, logW, logH, TRUE);
        return 0; 
    }

    case WM_CLOSE:
        if (ui) {
            ui->runQueue.clear();
            ui->totalQueueSteps = 0;
            ui->currentQueueStep = 0;
            ui->stopRequested = true;
            if (ui->runner.isRunning()) {
                ui->runner.stop();
            }
        }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY: {
        if (ui) {
            if (ui->font) DeleteObject(ui->font);
            if (ui->logFont) DeleteObject(ui->logFont);
            if (ui->topBrush) DeleteObject(ui->topBrush);
            if (ui->editBrush) DeleteObject(ui->editBrush);
            if (ui->iconBig) DestroyIcon(ui->iconBig);
            if (ui->iconSmall) DestroyIcon(ui->iconSmall);
        }
        PostQuitMessage(0);
        return 0;
    }
    
    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    ensureProjectWorkingDir();
    UiState ui;

    const wchar_t* kClassName = L"TgBotGuiWindowClass";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kClassName;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(kTopBgColor);

    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        0, kClassName, L"Bot Tokyo Ghoul: Break the Chains",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 840, 520,
        nullptr, nullptr, hInstance, &ui
    );

    if (!hwnd) {
        return 1;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (wc.hbrBackground) {
        DeleteObject(wc.hbrBackground);
    }
    return static_cast<int>(msg.wParam);
}