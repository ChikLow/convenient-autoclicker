#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr wchar_t title[] = L"Автоклікер";
constexpr wchar_t mainClass[] = L"ConvenientAutoClicker.Main";
constexpr wchar_t markerClass[] = L"ConvenientAutoClicker.Marker";
constexpr int clientWidth = 470;
constexpr int clientHeight = 458;
constexpr int markerSize = 48;
constexpr COLORREF markerTransparent = RGB(255, 0, 255);
constexpr COLORREF background = RGB(240, 244, 248);
constexpr COLORREF ink = RGB(18, 36, 52);
constexpr COLORREF muted = RGB(68, 87, 106);
constexpr COLORREF errorColor = RGB(154, 33, 39);
constexpr COLORREF activeColor = RGB(10, 103, 76);

enum ControlId {
    mouseEnabledId = 100, mouseButtonId, mouseIntervalId, markerButtonId,
    keyEnabledId, keyFieldId, keyIntervalId, startButtonId, mouseHoldId, keyHoldId
};
enum HotkeyId { toggleHotkey = 1, placeHotkey };
enum class State { idle, countdown, running };
constexpr UINT_PTR releaseTimer = 1;

struct MouseButton {
    const wchar_t* label;
    DWORD down;
    DWORD up;
    int virtualKey;
};

constexpr std::array mouseButtons{
    MouseButton{L"Ліва", MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP, VK_LBUTTON},
    MouseButton{L"Права", MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP, VK_RBUTTON},
    MouseButton{L"Середня", MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, VK_MBUTTON},
};

struct Key {
    WORD virtualKey = VK_SPACE;
    WORD scanCode = 0x39;
    bool extended = false;
};

struct Action {
    bool enabled = false;
    bool hold = false;
    bool held = false;
    std::chrono::milliseconds interval = 100ms;
    Clock::time_point next;

    void advance(Clock::time_point now) {
        next += interval * ((now - next) / interval + 1);
    }
};

LONG absoluteCoordinate(LONG value, int origin, int extent) {
    const auto offset = std::clamp<std::int64_t>(static_cast<std::int64_t>(value) - origin,
                                                0, extent - 1);
    return static_cast<LONG>(((2 * offset + 1) * 65536) / (2LL * extent));
}

INPUT mouseMove(POINT point) {
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = absoluteCoordinate(point.x, GetSystemMetrics(SM_XVIRTUALSCREEN),
                                     GetSystemMetrics(SM_CXVIRTUALSCREEN));
    input.mi.dy = absoluteCoordinate(point.y, GetSystemMetrics(SM_YVIRTUALSCREEN),
                                     GetSystemMetrics(SM_CYVIRTUALSCREEN));
    input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    return input;
}

INPUT mouseButtonInput(DWORD flags) {
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = flags;
    return input;
}

bool sendInput(INPUT input) {
    return SendInput(1, &input, sizeof(INPUT)) == 1;
}

bool holdMouse(POINT point, const MouseButton& button) {
    POINT original{};
    if (!GetCursorPos(&original)) return false;
    std::array inputs{mouseMove(point), mouseButtonInput(button.down)};
    const UINT sent = SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    if (sent == 1) sendInput(mouseMove(original));
    return sent == inputs.size();
}

bool sendClick(POINT point, const MouseButton& button) {
    if (GetAsyncKeyState(button.virtualKey) < 0) return true;
    POINT original{};
    if (!GetCursorPos(&original)) return false;

    std::array inputs{mouseMove(point), mouseButtonInput(button.down),
                      mouseButtonInput(button.up), mouseMove(original)};

    const UINT count = original.x == point.x && original.y == point.y ? 3 : 4;
    const UINT sent = SendInput(count, inputs.data(), sizeof(INPUT));
    if (sent == 2) SendInput(1, &inputs[2], sizeof(INPUT));
    if (sent > 0 && sent < count && count == 4) SendInput(1, &inputs[3], sizeof(INPUT));
    return sent == count;
}

INPUT keyInput(Key key, bool release = false) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    if (key.scanCode && key.virtualKey != VK_PAUSE && key.virtualKey != VK_SNAPSHOT) {
        input.ki.wScan = key.scanCode;
        input.ki.dwFlags = KEYEVENTF_SCANCODE;
    } else {
        input.ki.wVk = key.virtualKey;
    }
    if (key.extended) input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    if (release) input.ki.dwFlags |= KEYEVENTF_KEYUP;
    return input;
}

bool sendKey(Key key) {
    if (GetAsyncKeyState(key.virtualKey) < 0) return true;
    std::array inputs{keyInput(key), keyInput(key, true)};
    const UINT sent = SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    if (sent == 1) SendInput(1, &inputs[1], sizeof(INPUT));
    return sent == inputs.size();
}

std::wstring keyName(Key key) {
    wchar_t name[64]{};
    const LONG keyData = (static_cast<LONG>(key.scanCode) << 16) | (key.extended ? 1 << 24 : 0);
    if (GetKeyNameTextW(keyData, name, ARRAYSIZE(name))) return name;
    if (key.virtualKey >= L'A' && key.virtualKey <= L'Z') return std::wstring(1, wchar_t(key.virtualKey));
    return L"Клавіша " + std::to_wstring(key.virtualKey);
}

bool readInterval(HWND edit, std::chrono::milliseconds& interval) {
    wchar_t value[8]{};
    const int length = GetWindowTextLengthW(edit);
    if (length < 1 || length >= static_cast<int>(ARRAYSIZE(value))) return false;
    GetWindowTextW(edit, value, ARRAYSIZE(value));

    int milliseconds = 0;
    for (int i = 0; i < length; ++i) {
        if (value[i] < L'0' || value[i] > L'9') return false;
        milliseconds = milliseconds * 10 + (value[i] - L'0');
    }
    if (milliseconds < 10 || milliseconds > 3600000) return false;
    interval = std::chrono::milliseconds(milliseconds);
    return true;
}

class App {
public:
    explicit App(HINSTANCE instance) : instance_(instance) {}

    ~App() {
        for (HFONT font : {normalFont_, mediumFont_, titleFont_}) if (font) DeleteObject(font);
        if (backgroundBrush_) DeleteObject(backgroundBrush_);
        if (timer_) CloseHandle(timer_);
    }

    bool create() {
        constexpr DWORD highResolution = 0x00000002;
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, highResolution, TIMER_ALL_ACCESS);
        if (!timer_) timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        if (!timer_) return false;

        INITCOMMONCONTROLSEX common{sizeof(common), ICC_STANDARD_CLASSES};
        InitCommonControlsEx(&common);
        backgroundBrush_ = CreateSolidBrush(background);

        WNDCLASSW windowClass{};
        windowClass.hInstance = instance_;
        windowClass.lpfnWndProc = windowProc;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        windowClass.lpszClassName = mainClass;
        if (!RegisterClassW(&windowClass)) return false;
        windowClass.lpfnWndProc = markerProc;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
        windowClass.hIcon = nullptr;
        windowClass.lpszClassName = markerClass;
        if (!RegisterClassW(&windowClass)) return false;

        constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
                                WS_MINIMIZEBOX | WS_CLIPCHILDREN;
        constexpr DWORD exStyle = WS_EX_CONTROLPARENT;
        dpi_ = GetDpiForSystem();
        RECT bounds{0, 0, px(clientWidth), px(clientHeight)};
        AdjustWindowRectExForDpi(&bounds, style, FALSE, exStyle, dpi_);
        window_ = CreateWindowExW(exStyle, mainClass, title, style, CW_USEDEFAULT,
                                  CW_USEDEFAULT, bounds.right - bounds.left,
                                  bounds.bottom - bounds.top, nullptr, nullptr, instance_, this);
        return window_ != nullptr;
    }

    int run(int showCommand) {
        ShowWindow(window_, showCommand);
        SetFocus(startButton_);
        MSG message{};
        for (;;) {
            const DWORD ready = MsgWaitForMultipleObjectsEx(1, &timer_, INFINITE, QS_ALLINPUT,
                                                            MWMO_INPUTAVAILABLE);
            if (ready == WAIT_FAILED) return 1;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) return static_cast<int>(message.wParam);
                if (!IsDialogMessageW(window_, &message)) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
            }
            if (ready == WAIT_OBJECT_0 && state_ != State::idle) onTimer();
        }
    }

private:
    struct Control {
        HWND handle;
        int x, y, width, height;
        HFONT App::*font;
    };

    HINSTANCE instance_;
    HANDLE timer_ = nullptr;
    HWND window_ = nullptr;
    HWND marker_ = nullptr;
    HWND focusBeforeDrag_ = nullptr;
    HWND mouseEnabled_ = nullptr, mouseButton_ = nullptr, mouseInterval_ = nullptr;
    HWND keyEnabled_ = nullptr, keyField_ = nullptr, keyInterval_ = nullptr;
    HWND mouseHold_ = nullptr, keyHold_ = nullptr;
    HWND markerButton_ = nullptr, pointLabel_ = nullptr, startButton_ = nullptr;
    HWND status_ = nullptr, shortcuts_ = nullptr;
    HBRUSH backgroundBrush_ = nullptr;
    HFONT normalFont_ = nullptr, mediumFont_ = nullptr, titleFont_ = nullptr;
    std::vector<Control> controls_;
    UINT dpi_ = 96;
    COLORREF statusColor_ = muted;

    std::array<bool, 2> hotkeys_{};
    bool hasPoint_ = false, markerVisible_ = false, dragging_ = false;
    POINT point_{}, grabOffset_{};
    Key key_{};
    State state_ = State::idle;
    Action mouse_{}, keyboard_{};
    std::size_t selectedMouseButton_ = 0;
    Clock::time_point startAt_{};

    int px(int dip) const { return MulDiv(dip, static_cast<int>(dpi_), 96); }

    HWND control(const wchar_t* type, const wchar_t* caption, DWORD style, int id,
                 int x, int y, int width, int height, HFONT App::*font = &App::normalFont_,
                 DWORD extraStyle = 0) {
        const HWND handle = CreateWindowExW(extraStyle, type, caption, WS_CHILD | WS_VISIBLE | style,
                                             0, 0, 0, 0, window_,
                                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                             instance_, nullptr);
        controls_.push_back({handle, x, y, width, height, font});
        return handle;
    }

    bool buildControls() {
        dpi_ = GetDpiForWindow(window_);
        control(L"STATIC", title, SS_LEFT, 0, 25, 21, 420, 40, &App::titleFont_);
        mouseEnabled_ = control(L"BUTTON", L"Кліки мишею", BS_AUTOCHECKBOX | WS_TABSTOP,
                                mouseEnabledId, 41, 88, 175, 24, &App::mediumFont_);
        mouseHold_ = control(L"BUTTON", L"Утримувати", BS_AUTOCHECKBOX | WS_TABSTOP,
                             mouseHoldId, 237, 88, 192, 24);
        control(L"STATIC", L"Кнопка", SS_LEFT, 0, 41, 122, 170, 19);
        mouseButton_ = control(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                               mouseButtonId, 41, 143, 175, 128);
        control(L"STATIC", L"Інтервал, мс", SS_LEFT, 0, 237, 122, 192, 19);
        mouseInterval_ = control(L"EDIT", L"100", ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                                 mouseIntervalId, 237, 143, 192, 29, &App::normalFont_, WS_EX_CLIENTEDGE);
        markerButton_ = control(L"BUTTON", L"Показати мітку", BS_PUSHBUTTON | WS_TABSTOP,
                                 markerButtonId, 41, 189, 175, 33);
        pointLabel_ = control(L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE, 0, 237, 189, 192, 33);

        keyEnabled_ = control(L"BUTTON", L"Натискання клавіші", BS_AUTOCHECKBOX | WS_TABSTOP,
                               keyEnabledId, 41, 255, 185, 24, &App::mediumFont_);
        keyHold_ = control(L"BUTTON", L"Утримувати", BS_AUTOCHECKBOX | WS_TABSTOP,
                            keyHoldId, 237, 255, 192, 24);
        control(L"STATIC", L"Клавіша", SS_LEFT, 0, 41, 289, 170, 19);
        keyField_ = control(L"EDIT", L"", ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP,
                            keyFieldId, 41, 310, 175, 29, &App::normalFont_, WS_EX_CLIENTEDGE);
        control(L"STATIC", L"Інтервал, мс", SS_LEFT, 0, 237, 289, 192, 19);
        keyInterval_ = control(L"EDIT", L"100", ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                               keyIntervalId, 237, 310, 192, 29, &App::normalFont_, WS_EX_CLIENTEDGE);
        status_ = control(L"STATIC", L"", SS_LEFT, 0, 25, 371, 274, 42, &App::mediumFont_);
        startButton_ = control(L"BUTTON", L"Запустити", BS_DEFPUSHBUTTON | WS_TABSTOP,
                               startButtonId, 315, 367, 130, 39, &App::mediumFont_);
        shortcuts_ = control(L"STATIC", L"", SS_LEFT, 0, 25, 424, 420, 23);

        for (const auto& item : controls_) if (!item.handle) return false;
        for (const auto& button : mouseButtons) {
            SendMessageW(mouseButton_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(button.label));
        }
        SendMessageW(mouseButton_, CB_SETCURSEL, 0, 0);
        SendMessageW(mouseEnabled_, BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(mouseInterval_, EM_SETLIMITTEXT, 7, 0);
        SendMessageW(keyInterval_, EM_SETLIMITTEXT, 7, 0);
        updateKeyLabel();
        if (!SetWindowSubclass(keyField_, keyProc, 1, reinterpret_cast<DWORD_PTR>(this))) return false;

        hotkeys_[0] = RegisterHotKey(window_, toggleHotkey, MOD_NOREPEAT, VK_F6) != FALSE;
        hotkeys_[1] = RegisterHotKey(window_, placeHotkey, MOD_NOREPEAT, VK_F7) != FALSE;
        std::wstring hint = hotkeys_[0] ? L"F6  Старт / стоп" : L"F6  Зайнята";
        hint += hotkeys_[1] ? L"      F7  Мітка під курсором" : L"      F7  Зайнята";
        SetWindowTextW(shortcuts_, hint.c_str());
        applyLayout();
        updateUi();
        setStatus(L"Поставте мітку для кліків мишею.");
        return true;
    }

    void applyLayout() {
        const HFONT previous[] = {normalFont_, mediumFont_, titleFont_};
        normalFont_ = makeFont(14, FW_NORMAL);
        mediumFont_ = makeFont(14, FW_SEMIBOLD);
        titleFont_ = makeFont(30, FW_SEMIBOLD);
        for (const auto& item : controls_) {
            const HFONT font = this->*item.font;
            SendMessageW(item.handle, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            MoveWindow(item.handle, px(item.x), px(item.y), px(item.width), px(item.height), FALSE);
        }
        for (HFONT font : previous) if (font) DeleteObject(font);
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }

    HFONT makeFont(int size, int weight) const {
        return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH, L"Segoe UI");
    }

    void paintMain() const {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window_, &paint);
        RECT client{};
        GetClientRect(window_, &client);
        FillRect(dc, &client, backgroundBrush_);
        const auto oldBrush = SelectObject(dc, GetStockObject(WHITE_BRUSH));
        const HPEN border = CreatePen(PS_SOLID, px(1), RGB(212, 222, 232));
        const auto oldPen = SelectObject(dc, border);
        RoundRect(dc, px(25), px(74), px(445), px(237), px(14), px(14));
        RoundRect(dc, px(25), px(242), px(445), px(353), px(14), px(14));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(border);
        EndPaint(window_, &paint);
    }

    void setStatus(const wchar_t* caption, COLORREF color = muted) {
        statusColor_ = color;
        SetWindowTextW(status_, caption);
        InvalidateRect(status_, nullptr, TRUE);
    }

    static bool checked(HWND button) { return SendMessageW(button, BM_GETCHECK, 0, 0) == BST_CHECKED; }

    void updateUi() {
        const bool idle = state_ == State::idle && !mouse_.held && !keyboard_.held;
        const bool mouseEditable = idle && checked(mouseEnabled_);
        const bool keyEditable = idle && checked(keyEnabled_);
        EnableWindow(mouseEnabled_, idle);
        EnableWindow(keyEnabled_, idle);
        EnableWindow(mouseHold_, mouseEditable);
        EnableWindow(mouseButton_, mouseEditable);
        EnableWindow(mouseInterval_, mouseEditable && !checked(mouseHold_));
        EnableWindow(markerButton_, mouseEditable);
        EnableWindow(keyHold_, keyEditable);
        EnableWindow(keyField_, keyEditable);
        EnableWindow(keyInterval_, keyEditable && !checked(keyHold_));
        SetWindowTextW(startButton_, idle ? L"Запустити" : state_ == State::countdown ? L"Скасувати" : L"Зупинити");
        if (marker_) {
            auto style = GetWindowLongPtrW(marker_, GWL_EXSTYLE);
            if (idle) style &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
            else style |= WS_EX_TRANSPARENT;
            SetWindowLongPtrW(marker_, GWL_EXSTYLE, style);
            SetWindowPos(marker_, nullptr, 0, 0, 0, 0,
                         SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            InvalidateRect(marker_, nullptr, FALSE);
        }
        updateMarkerLabel();
    }

    void updateKeyLabel() const { SetWindowTextW(keyField_, keyName(key_).c_str()); }

    void updateMarkerLabel() const {
        SetWindowTextW(markerButton_, markerVisible_ ? L"Сховати мітку" : L"Показати мітку");
        const std::wstring label = hasPoint_
            ? L"X " + std::to_wstring(point_.x) + L"    Y " + std::to_wstring(point_.y)
            : L"Мітку не встановлено";
        SetWindowTextW(pointLabel_, label.c_str());
    }

    POINT initialPoint() const {
        RECT windowBounds{};
        GetWindowRect(window_, &windowBounds);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &info)) {
            return {windowBounds.right, windowBounds.top};
        }
        const RECT area = info.rcWork;
        const LONG gap = px(60);
        if (windowBounds.right + gap < area.right) return {windowBounds.right + gap, windowBounds.top + gap};
        if (windowBounds.left - gap >= area.left) return {windowBounds.left - gap, windowBounds.top + gap};
        if (windowBounds.bottom + gap < area.bottom) return {windowBounds.left + gap, windowBounds.bottom + gap};
        return {area.right - markerSize, area.top + markerSize};
    }

    void toggleMarker() {
        if (markerVisible_) {
            ShowWindow(marker_, SW_HIDE);
            markerVisible_ = false;
            updateMarkerLabel();
            return;
        }
        placeMarker(hasPoint_ ? point_ : initialPoint());
    }

    void placeMarker(POINT point) {
        if (!marker_) {
            marker_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                      markerClass, L"Мітка автоклікера", WS_POPUP, 0, 0,
                                      markerSize, markerSize, nullptr, nullptr, instance_, this);
            if (!marker_ || !SetLayeredWindowAttributes(marker_, markerTransparent, 255, LWA_COLORKEY)) {
                if (marker_) DestroyWindow(marker_);
                marker_ = nullptr;
                setStatus(L"Не вдалося показати мітку.", errorColor);
                return;
            }
        }
        markerVisible_ = true;
        moveMarker(point);
        setStatus(L"Перетягніть мітку на потрібне місце.");
    }

    void moveMarker(POINT point) {
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST), &info)) return;
        const RECT bounds = info.rcMonitor;
        point_.x = std::clamp(point.x, bounds.left, bounds.right - 1);
        point_.y = std::clamp(point.y, bounds.top, bounds.bottom - 1);
        hasPoint_ = true;
        SetWindowPos(marker_, HWND_TOPMOST, point_.x - markerSize / 2, point_.y - markerSize / 2,
                     0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        updateMarkerLabel();
    }

    void moveDraggedMarker() {
        POINT cursor{};
        if (GetCursorPos(&cursor)) moveMarker({cursor.x - grabOffset_.x, cursor.y - grabOffset_.y});
    }

    void paintMarker() const {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(marker_, &paint);
        const HBRUSH clear = CreateSolidBrush(markerTransparent);
        RECT bounds{0, 0, markerSize, markerSize};
        FillRect(dc, &bounds, clear);

        const bool active = state_ != State::idle;
        const COLORREF accent = active ? RGB(143, 246, 155) : RGB(85, 230, 206);
        const HBRUSH center = CreateSolidBrush(active ? markerTransparent : RGB(21, 40, 55));
        const HPEN rim = CreatePen(PS_SOLID, 4, RGB(18, 36, 52));
        const HPEN ring = CreatePen(PS_SOLID, 2, accent);
        const auto oldBrush = SelectObject(dc, center);
        const auto oldPen = SelectObject(dc, rim);
        Ellipse(dc, 3, 3, markerSize - 2, markerSize - 2);
        SelectObject(dc, ring);
        Ellipse(dc, 6, 6, markerSize - 5, markerSize - 5);
        const int mid = markerSize / 2;
        MoveToEx(dc, mid - 7, mid, nullptr);
        LineTo(dc, mid + 8, mid);
        MoveToEx(dc, mid, mid - 7, nullptr);
        LineTo(dc, mid, mid + 8);

        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(rim);
        DeleteObject(ring);
        DeleteObject(center);
        DeleteObject(clear);
        EndPaint(marker_, &paint);
    }

    void toggleRun(bool waitForFocus) {
        if (state_ != State::idle || mouse_.held || keyboard_.held) {
            stop(L"Зупинено.");
            return;
        }
        mouse_.enabled = checked(mouseEnabled_);
        keyboard_.enabled = checked(keyEnabled_);
        mouse_.hold = checked(mouseHold_);
        keyboard_.hold = checked(keyHold_);
        if (!mouse_.enabled && !keyboard_.enabled) {
            setStatus(L"Увімкніть мишу або клавіатуру.", errorColor);
            return;
        }
        if (mouse_.enabled && !hasPoint_) {
            setStatus(L"Спочатку поставте мітку для кліків.", errorColor);
            return;
        }
        if (!validateInterval(mouse_, mouseInterval_) || !validateInterval(keyboard_, keyInterval_)) return;

        const auto selection = SendMessageW(mouseButton_, CB_GETCURSEL, 0, 0);
        if (selection >= 0 && static_cast<std::size_t>(selection) < mouseButtons.size()) {
            selectedMouseButton_ = static_cast<std::size_t>(selection);
        }
        if (GetCapture() == marker_ && marker_) ReleaseCapture();

        if (waitForFocus) {
            state_ = State::countdown;
            startAt_ = Clock::now() + 3s;
            updateUi();
            onTimer();
        } else {
            start(Clock::now());
            schedule(Clock::now());
        }
    }

    bool validateInterval(Action& action, HWND edit) {
        if (!action.enabled || action.hold || readInterval(edit, action.interval)) return true;
        setStatus(L"Введіть інтервал від 10 до 3 600 000 мс.", errorColor);
        if (GetForegroundWindow() == window_) {
            SetFocus(edit);
            SendMessageW(edit, EM_SETSEL, 0, -1);
        }
        return false;
    }

    void start(Clock::time_point now) {
        state_ = State::running;
        mouse_.next = keyboard_.next = now;
        updateUi();
        setStatus(L"Автоклікер працює.", activeColor);
    }

    void stop(const wchar_t* message, COLORREF color = muted) {
        CancelWaitableTimer(timer_);
        state_ = State::idle;
        if (releaseHolds()) {
            KillTimer(window_, releaseTimer);
            setStatus(message, color);
        } else {
            SetTimer(window_, releaseTimer, 250, nullptr);
            setStatus(L"Очікуємо, поки Windows відпустить ввід.", errorColor);
        }
        updateUi();
    }

    bool releaseHolds() {
        if (mouse_.held) mouse_.held = !sendInput(mouseButtonInput(mouseButtons[selectedMouseButton_].up));
        if (keyboard_.held) keyboard_.held = !sendInput(keyInput(key_, true));
        return !mouse_.held && !keyboard_.held;
    }

    void schedule(Clock::time_point due) {
        const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(due - Clock::now());
        LARGE_INTEGER value{};
        value.QuadPart = -std::max<std::int64_t>(1, left.count() / 100);
        if (!SetWaitableTimer(timer_, &value, 0, nullptr, nullptr, FALSE)) {
            stop(L"Не вдалося запустити таймер.", errorColor);
        }
    }

    void onTimer() {
        const auto now = Clock::now();
        if (state_ == State::countdown) {
            if (now < startAt_) {
                const auto remaining = std::chrono::ceil<std::chrono::seconds>(startAt_ - now);
                const auto message = L"Запуск через " + std::to_wstring(remaining.count()) +
                                     L" с. Перейдіть у потрібне вікно.";
                setStatus(message.c_str(), activeColor);
                schedule(startAt_ - remaining + 1s);
                return;
            }
            start(now);
        }

        if (mouse_.enabled && !mouse_.held && now >= mouse_.next) {
            if (!runMouse()) {
                stop(L"Windows не прийняла ввід мишею.", errorColor);
                return;
            }
            if (mouse_.hold) mouse_.next = now + 30ms;
            else mouse_.advance(now);
        }
        if (keyboard_.enabled && !keyboard_.held && now >= keyboard_.next) {
            if (!runKeyboard()) {
                stop(L"Windows не прийняла натискання клавіші.", errorColor);
                return;
            }
            if (keyboard_.hold) keyboard_.next = now + 30ms;
            else keyboard_.advance(now);
        }
        auto next = Clock::time_point::max();
        if (mouse_.enabled && !mouse_.held) next = mouse_.next;
        if (keyboard_.enabled && !keyboard_.held) next = std::min(next, keyboard_.next);
        if (next != Clock::time_point::max()) schedule(next);
    }

    bool runMouse() {
        if (GetAncestor(WindowFromPoint(point_), GA_ROOT) == window_) return true;
        const auto& button = mouseButtons[selectedMouseButton_];
        if (!mouse_.hold) return sendClick(point_, button);
        if (GetAsyncKeyState(button.virtualKey) < 0) return true;
        mouse_.held = holdMouse(point_, button);
        return mouse_.held;
    }

    bool runKeyboard() {
        if (GetForegroundWindow() == window_) return true;
        if (!keyboard_.hold) return sendKey(key_);
        if (GetAsyncKeyState(key_.virtualKey) < 0) return true;
        keyboard_.held = sendInput(keyInput(key_));
        return keyboard_.held;
    }

    LRESULT onWindowMessage(UINT message, WPARAM wParam, LPARAM lParam) {
        switch (message) {
        case WM_CREATE:
            return buildControls() ? 0 : -1;
        case WM_PAINT:
            paintMain();
            return 0;
        case WM_CTLCOLORSTATIC: {
            const HWND child = reinterpret_cast<HWND>(lParam);
            const HDC dc = reinterpret_cast<HDC>(wParam);
            if (child == status_ || child == shortcuts_ || child == controls_[0].handle) {
                SetTextColor(dc, child == status_ ? statusColor_ : child == shortcuts_ ? muted : ink);
                SetBkColor(dc, background);
                return reinterpret_cast<LRESULT>(backgroundBrush_);
            }
            SetTextColor(dc, IsWindowEnabled(child) ? muted : GetSysColor(COLOR_GRAYTEXT));
            SetBkColor(dc, RGB(255, 255, 255));
            return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
        }
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
            case mouseHoldId:
            case keyHoldId:
                if (HIWORD(wParam) == BN_CLICKED && state_ == State::idle) updateUi();
                return 0;
            case mouseEnabledId:
            case keyEnabledId:
                if (HIWORD(wParam) == BN_CLICKED && state_ == State::idle) {
                    updateUi();
                    setStatus(checked(mouseEnabled_) && !hasPoint_ ? L"Поставте мітку для кліків мишею." :
                              checked(keyEnabled_) ? L"Клацніть поле «Клавіша» й натисніть потрібну." : L"Готово.");
                }
                return 0;
            case markerButtonId:
                if (HIWORD(wParam) == BN_CLICKED && state_ == State::idle) toggleMarker();
                return 0;
            case IDOK:
            case startButtonId:
                if (HIWORD(wParam) == BN_CLICKED) toggleRun(true);
                return 0;
            }
            break;
        case WM_HOTKEY:
            if (wParam == toggleHotkey) toggleRun(GetForegroundWindow() == window_);
            if (wParam == placeHotkey && state_ == State::idle) {
                POINT point{};
                if (GetCursorPos(&point)) placeMarker(point);
            }
            return 0;
        case WM_TIMER:
            if (wParam == releaseTimer) {
                if (releaseHolds()) stop(L"Зупинено.");
                return 0;
            }
            break;
        case WM_DPICHANGED: {
            dpi_ = LOWORD(wParam);
            const auto* bounds = reinterpret_cast<RECT*>(lParam);
            SetWindowPos(window_, nullptr, bounds->left, bounds->top, bounds->right - bounds->left,
                         bounds->bottom - bounds->top, SWP_NOZORDER | SWP_NOACTIVATE);
            applyLayout();
            return 0;
        }
        case WM_DISPLAYCHANGE:
            if (hasPoint_ && !MonitorFromPoint(point_, MONITOR_DEFAULTTONULL)) {
                hasPoint_ = false;
                if (markerVisible_) ShowWindow(marker_, SW_HIDE);
                markerVisible_ = false;
                if (state_ != State::idle && mouse_.enabled) stop(L"Поставте мітку на доступному екрані.", errorColor);
                updateMarkerLabel();
            }
            return 0;
        case WM_DESTROY:
            if (hotkeys_[0]) UnregisterHotKey(window_, toggleHotkey);
            if (hotkeys_[1]) UnregisterHotKey(window_, placeHotkey);
            CancelWaitableTimer(timer_);
            KillTimer(window_, releaseTimer);
            releaseHolds();
            if (marker_) DestroyWindow(marker_);
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    }

    LRESULT onMarkerMessage(HWND marker, UINT message, WPARAM wParam, LPARAM lParam) {
        switch (message) {
        case WM_PAINT:
            paintMarker();
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_NCHITTEST:
            if (state_ != State::idle) return HTTRANSPARENT;
            break;
        case WM_LBUTTONDOWN:
            if (state_ == State::idle && GetCursorPos(&grabOffset_)) {
                grabOffset_.x -= point_.x;
                grabOffset_.y -= point_.y;
                focusBeforeDrag_ = GetForegroundWindow();
                SetForegroundWindow(marker);
                dragging_ = true;
                SetCapture(marker);
            }
            return 0;
        case WM_MOUSEMOVE:
            if (dragging_) moveDraggedMarker();
            return 0;
        case WM_LBUTTONUP:
            if (dragging_) {
                moveDraggedMarker();
                ReleaseCapture();
            }
            return 0;
        case WM_CAPTURECHANGED:
            dragging_ = false;
            if (IsWindow(focusBeforeDrag_) && GetForegroundWindow() == marker) {
                SetForegroundWindow(focusBeforeDrag_);
            }
            focusBeforeDrag_ = nullptr;
            return 0;
        case WM_ERASEBKGND:
            return 1;
        }
        return DefWindowProcW(marker, message, wParam, lParam);
    }

    static LRESULT CALLBACK keyProc(HWND handle, UINT message, WPARAM wParam, LPARAM lParam,
                                    UINT_PTR, DWORD_PTR ref) {
        auto* self = reinterpret_cast<App*>(ref);
        if (message == WM_GETDLGCODE && lParam) {
            const auto* event = reinterpret_cast<const MSG*>(lParam);
            if (event->wParam != VK_TAB && event->wParam != VK_ESCAPE) return DLGC_WANTMESSAGE;
        }
        if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) {
            if (message == WM_SYSKEYDOWN && wParam == VK_F4) {
                return DefSubclassProc(handle, message, wParam, lParam);
            }
            if (wParam == VK_TAB || wParam == VK_ESCAPE || wParam == VK_F6 || wParam == VK_F7) return 0;
            const auto scan = static_cast<WORD>((lParam >> 16) & 0xff);
            const bool extended = (lParam & (1 << 24)) != 0;
            auto virtualKey = static_cast<WORD>(wParam);
            if (wParam == VK_SHIFT || wParam == VK_CONTROL || wParam == VK_MENU) {
                const auto mapped = MapVirtualKeyW(scan | (extended ? 0xe000 : 0), MAPVK_VSC_TO_VK_EX);
                if (mapped) virtualKey = static_cast<WORD>(mapped);
            }
            self->key_ = {virtualKey, scan, extended};
            self->updateKeyLabel();
            self->setStatus(L"Клавішу вибрано.");
            return 0;
        }
        if (message == WM_CHAR || message == WM_SYSCHAR || message == WM_PASTE ||
            message == WM_CUT || message == WM_CLEAR) return 0;
        return DefSubclassProc(handle, message, wParam, lParam);
    }

    static App* appFromWindow(HWND handle, UINT message, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        return reinterpret_cast<App*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    }

    static LRESULT CALLBACK windowProc(HWND handle, UINT message, WPARAM wParam, LPARAM lParam) {
        if (App* self = appFromWindow(handle, message, lParam)) {
            if (message == WM_NCCREATE) self->window_ = handle;
            return self->onWindowMessage(message, wParam, lParam);
        }
        return DefWindowProcW(handle, message, wParam, lParam);
    }

    static LRESULT CALLBACK markerProc(HWND handle, UINT message, WPARAM wParam, LPARAM lParam) {
        if (App* self = appFromWindow(handle, message, lParam)) {
            if (message == WM_NCCREATE) self->marker_ = handle;
            return self->onMarkerMessage(handle, message, wParam, lParam);
        }
        return DefWindowProcW(handle, message, wParam, lParam);
    }
};
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    App app(instance);
    if (!app.create()) {
        MessageBoxW(nullptr, L"Не вдалося відкрити автоклікер.", title, MB_OK | MB_ICONERROR);
        return 1;
    }
    return app.run(showCommand);
}
