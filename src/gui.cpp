// -*- coding: utf-8 -*-
// 自绘 GUI 实现：卡片式布局 + 深色标题栏 + 状态胶囊 + 彩色日志
#include "gui.h"
#include <cstdarg>
#include <cstdio>
#include <sstream>

Gui* g_gui = nullptr;

// ---- 配色 ----
static const COLORREF C_BG       = RGB(240, 243, 247);
static const COLORREF C_CARD     = RGB(255, 255, 255);
static const COLORREF C_BORDER   = RGB(222, 228, 236);
static const COLORREF C_TEXT     = RGB(38, 46, 58);
static const COLORREF C_SUBTLE   = RGB(120, 132, 148);
static const COLORREF C_ACCENT   = RGB(41, 121, 255);
static const COLORREF C_ACCENT_D = RGB(24, 92, 210);
static const COLORREF C_STOP     = RGB(226, 74, 74);
static const COLORREF C_STOP_D   = RGB(190, 50, 50);
static const COLORREF C_TITLEBAR = RGB(28, 34, 46);

static std::string WideToUtf8_(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r((size_t)n, 0);
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &r[0], n, nullptr, nullptr);
    return r;
}
static std::wstring Utf8ToWide_(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring r((size_t)n, 0);
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &r[0], n);
    return r;
}

std::wstring Gui::GetTextW(HWND parent, int id) {
    HWND h = GetDlgItem(parent, id);
    if (!h) return L"";
    int len = GetWindowTextLengthW(h);
    std::wstring buf((size_t)len + 2, 0);
    GetWindowTextW(h, &buf[0], len + 1);
    buf.resize(wcslen(buf.c_str()));
    return buf;
}
void Gui::SetTextW(HWND parent, int id, const std::wstring& s) {
    HWND h = GetDlgItem(parent, id);
    if (h) SetWindowTextW(h, s.c_str());
}

void UiLog(const char* fmt, ...) {
    char buf[4096];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fputs(buf, stdout); fflush(stdout);
    if (g_gui) g_gui->Log(buf);
}
void UiStatus(const char* fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (g_gui) g_gui->SetStatus(buf);
}

void Gui::Log(const std::string& s) {
    std::lock_guard<std::mutex> lk(mtx_);
    pending_.push_back(s);
    if (pending_.size() > 600) pending_.pop_front();
}
void Gui::SetStatus(const std::string& s) {
    status_ = Utf8ToWide_(s);
    if (hwnd_) { InvalidateRect(hStatus_, nullptr, TRUE); UpdateWindow(hStatus_); }
}
void Gui::SetRunning(bool r) {
    running_ = r;
    if (!hwnd_) return;
    EnableWindow(hStart_, r ? FALSE : TRUE);
    EnableWindow(hStop_, r ? TRUE : FALSE);
    InvalidateRect(hStart_, nullptr, TRUE);
    InvalidateRect(hStop_, nullptr, TRUE);
}
bool Gui::StartClicked()  { bool v = startFlag_;  startFlag_ = false;  return v; }
bool Gui::StopClicked()   { bool v = stopFlag_;   stopFlag_ = false;   return v; }
bool Gui::ReloadClicked() { bool v = reloadFlag_; reloadFlag_ = false; return v; }
bool Gui::SaveClicked()   { bool v = saveFlag_;   saveFlag_ = false;   return v; }

GuiFields Gui::GetFields() {
    GuiFields f;
    if (!hwnd_) return f;
    f.ax = GetTextW(hwnd_, ID_AX);      f.ay = GetTextW(hwnd_, ID_AY);
    f.bx = GetTextW(hwnd_, ID_BX);      f.by = GetTextW(hwnd_, ID_BY);
    f.cx = GetTextW(hwnd_, ID_CX);      f.cy = GetTextW(hwnd_, ID_CY);
    f.mapId = GetTextW(hwnd_, ID_MAP);
    f.macroKeys = GetTextW(hwnd_, ID_MACRO);
    f.macroInterval = GetTextW(hwnd_, ID_INTERVAL);
    f.goalText = GetTextW(hwnd_, ID_GOAL);
    f.appearTimeout = GetTextW(hwnd_, ID_APPEAR);
    f.goneTimeout = GetTextW(hwnd_, ID_GONE);
    f.toleranceSec = GetTextW(hwnd_, ID_TOL);
    f.staySec = GetTextW(hwnd_, ID_STAY);
    f.loopCount = GetTextW(hwnd_, ID_LOOP);
    f.followKey = GetTextW(hwnd_, ID_FOLLOW);
    f.goneWaitSec = GetTextW(hwnd_, ID_GONEWAIT);
    HWND cb = GetDlgItem(hwnd_, ID_HOTKEY);
    int sel = (int)SendMessageW(cb, CB_GETCURSEL, 0, 0);
    f.startVk = (int)SendMessageW(cb, CB_GETITEMDATA, sel, 0);
    HWND chk = GetDlgItem(hwnd_, ID_MOVEMACRO);
    f.macroWhileNav = chk && SendMessageW(chk, BM_GETCHECK, 0, 0) == BST_CHECKED;
    return f;
}

void Gui::SetFields(const GuiFields& f) {
    if (!hwnd_) return;
    SetTextW(hwnd_, ID_AX, f.ax);   SetTextW(hwnd_, ID_AY, f.ay);
    SetTextW(hwnd_, ID_BX, f.bx);   SetTextW(hwnd_, ID_BY, f.by);
    SetTextW(hwnd_, ID_CX, f.cx);   SetTextW(hwnd_, ID_CY, f.cy);
    SetTextW(hwnd_, ID_MAP, f.mapId);
    SetTextW(hwnd_, ID_MACRO, f.macroKeys);
    SetTextW(hwnd_, ID_INTERVAL, f.macroInterval);
    SetTextW(hwnd_, ID_GOAL, f.goalText);
    SetTextW(hwnd_, ID_APPEAR, f.appearTimeout);
    SetTextW(hwnd_, ID_GONE, f.goneTimeout);
    SetTextW(hwnd_, ID_TOL, f.toleranceSec);
    SetTextW(hwnd_, ID_STAY, f.staySec);
    SetTextW(hwnd_, ID_LOOP, f.loopCount);
    SetTextW(hwnd_, ID_FOLLOW, f.followKey);
    SetTextW(hwnd_, ID_GONEWAIT, f.goneWaitSec);
    SendMessageW(GetDlgItem(hwnd_, ID_MOVEMACRO), BM_SETCHECK,
                 f.macroWhileNav ? BST_CHECKED : BST_UNCHECKED, 0);
    HWND cb = GetDlgItem(hwnd_, ID_HOTKEY);
    int count = (int)SendMessageW(cb, CB_GETCOUNT, 0, 0);
    for (int i = 0; i < count; ++i)
        if ((int)SendMessageW(cb, CB_GETITEMDATA, i, 0) == f.startVk) {
            SendMessageW(cb, CB_SETCURSEL, i, 0);
            break;
        }
}

static HFONT MakeUiFont(int pt, bool bold) {
    HDC dc = GetDC(nullptr);
    int h = -MulDiv(pt, GetDeviceCaps(dc, LOGPIXELSY), 72);
    ReleaseDC(nullptr, dc);
    return CreateFontW(h, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
}

bool Gui::Create(HINSTANCE hInst) {
    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProcStatic;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(C_BG);
    wc.lpszClassName = L"JX3NavGuiV2";
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(0, L"JX3NavGuiV2", L"剑网3 自动寻址助手  v1.7",
                            WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX,
                            CW_USEDEFAULT, CW_USEDEFAULT, 820, 760,
                            nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;

    fontNormal_ = MakeUiFont(9, false);
    fontBold_ = MakeUiFont(10, true);
    fontSmall_ = MakeUiFont(8, false);
    fontLog_ = CreateFontW(-MulDiv(9, GetDeviceCaps(GetDC(nullptr), LOGPIXELSY), 72), 0, 0, 0,
                           FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE, L"Consolas");

    auto mk = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id, HFONT f) {
        HWND h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10,
                                 hwnd_, (HMENU)(INT_PTR)id, hInst, nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE);
        return h;
    };
    auto mkEdit = [&](const wchar_t* text, int id, DWORD extra = 0) {
        HWND h = mk(L"EDIT", text, WS_BORDER | ES_AUTOHSCROLL | extra, id, fontNormal_);
        SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(6, 6));
        return h;
    };

    mkEdit(L"21956", ID_AX);  mkEdit(L"43217", ID_AY);
    mkEdit(L"20680", ID_BX);  mkEdit(L"40839", ID_BY);
    mkEdit(L"18410", ID_CX);  mkEdit(L"41228", ID_CY);
    mkEdit(L"803", ID_MAP);
    mkEdit(L"C,0", ID_MACRO);
    mkEdit(L"200", ID_INTERVAL);
    mkEdit(L"黑山羊", ID_GOAL);
    mkEdit(L"90", ID_APPEAR);
    mkEdit(L"45", ID_GONE);
    mkEdit(L"0.22", ID_TOL);
    mkEdit(L"0", ID_STAY);
    mkEdit(L"0", ID_LOOP);
    mkEdit(L"0", ID_FOLLOW);
    mkEdit(L"0", ID_GONEWAIT);

    mk(L"BUTTON", L"走位时也连发", BS_AUTOCHECKBOX, ID_MOVEMACRO, fontNormal_);
    SendMessageW(GetDlgItem(hwnd_, ID_MOVEMACRO), BM_SETCHECK, BST_CHECKED, 0);

    HWND cb = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, ID_HOTKEY, fontNormal_);
    struct { const wchar_t* n; int vk; } hks[] = {
        {L"~ / `  （默认）", VK_OEM_3}, {L"F9", VK_F9}, {L"F8", VK_F8}, {L"F7", VK_F7},
        {L"F6", VK_F6}, {L"F5", VK_F5}, {L"HOME", VK_HOME}, {L"INSERT", VK_INSERT},
        {L"SCROLLLOCK", VK_SCROLL}};
    for (auto& h : hks) {
        int i = (int)SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)h.n);
        SendMessageW(cb, CB_SETITEMDATA, i, (LPARAM)h.vk);
    }
    SendMessageW(cb, CB_SETCURSEL, 0, 0);

    // 自绘主按钮
    hStart_ = mk(L"BUTTON", L"▶  开始运行", BS_OWNERDRAW, ID_START, fontBold_);
    hStop_ = mk(L"BUTTON", L"■  停止", BS_OWNERDRAW, ID_STOP, fontBold_);
    EnableWindow(hStop_, FALSE);
    mk(L"BUTTON", L"重新读取配置", BS_PUSHBUTTON, ID_RELOAD, fontNormal_);
    mk(L"BUTTON", L"保存当前设置", BS_PUSHBUTTON, ID_SAVE, fontNormal_);

    hStatus_ = mk(L"STATIC", L"就绪", SS_OWNERDRAW, ID_STATUS, fontBold_);
    hLog_ = mk(L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
               ID_LOG, fontLog_);

    Layout();
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    return true;
}

void Gui::Layout() {
    if (!hwnd_) return;
    RECT rc; GetClientRect(hwnd_, &rc);
    const int W = rc.right, M = 14;
    auto at = [&](int id, int x, int y, int w, int h) {
        HWND c = GetDlgItem(hwnd_, id);
        if (c) MoveWindow(c, x, y, w, h, TRUE);
    };
    // 行 1：目标点卡片（标题 26 + 行 30 + 底 12 = 68）
    int y1 = 44;                  // 顶部留出标题栏
    int cardH = 74;
    int r1 = y1 + 28;
    int x = M + 16;
    at(ID_AX, x + 14, r1, 74, 24);        x += 92;
    at(ID_AY, x, r1, 74, 24);             x += 96;
    at(ID_BX, x + 14, r1, 74, 24);        x += 92;
    at(ID_BY, x, r1, 74, 24);             x += 96;
    at(ID_CX, x + 14, r1, 74, 24);        x += 92;
    at(ID_CY, x, r1, 74, 24);             x += 96;
    at(ID_MAP, x + 50, r1, 56, 24);

    // 行 2：连发卡片
    int y2 = y1 + cardH + 10;
    int r2 = y2 + 28;
    at(ID_MACRO, M + 118, r2, 120, 24);
    at(ID_INTERVAL, M + 300, r2, 52, 24);
    at(ID_MOVEMACRO, M + 366, r2, 140, 24);
    at(ID_FOLLOW, M + 600, r2, 44, 24);

    // 行 3：完成判定卡片
    int y3 = y2 + cardH + 10;
    int r3 = y3 + 28;
    at(ID_GOAL, M + 76, r3, 116, 24);
    at(ID_APPEAR, M + 262, r3, 48, 24);
    at(ID_GONE, M + 388, r3, 48, 24);
    at(ID_TOL, M + 512, r3, 52, 24);
    at(ID_STAY, M + 636, r3, 44, 24);
    at(ID_GONEWAIT, M + 760, r3, 40, 24);

    // 行 4：控制条
    int y4 = y3 + cardH + 12;
    at(ID_HOTKEY, M + 8, y4, 150, 220);
    at(ID_LOOP, M + 236, y4 + 6, 44, 24);
    at(ID_START, M + 300, y4, 130, 34);
    at(ID_STOP, M + 440, y4, 96, 34);
    at(ID_RELOAD, M + 552, y4 + 1, 108, 32);
    at(ID_SAVE, M + 668, y4 + 1, 118, 32);

    int ys = y4 + 44;
    at(ID_STATUS, M + 8, ys + 2, 380, 22);

    int logTop = ys + 30;
    at(ID_LOG, M, logTop, W - 2 * M, std::max<int>(80, (int)rc.bottom - logTop - M));

    InvalidateRect(hwnd_, nullptr, TRUE);
}

void Gui::DrawCard(HDC dc, int x, int y, int w, int h, const wchar_t* title) {
    HBRUSH br = CreateSolidBrush(C_CARD);
    HPEN pen = CreatePen(PS_SOLID, 1, C_BORDER);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    RoundRect(dc, x, y, x + w, y + h, 10, 10);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(br); DeleteObject(pen);

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, C_SUBTLE);
    HGDIOBJ of = SelectObject(dc, fontBold_);
    RECT tr = {x + 14, y + 7, x + w - 10, y + 26};
    DrawTextW(dc, title, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, of);

    // 左侧色条
    RECT bar = {x + 4, y + 9, x + 7, y + 24};
    HBRUSH acc = CreateSolidBrush(C_ACCENT);
    FillRect(dc, &bar, acc);
    DeleteObject(acc);
}

void Gui::OnPaint(HDC dcReal) {
    RECT rc; GetClientRect(hwnd_, &rc);
    HDC dc = CreateCompatibleDC(dcReal);
    HBITMAP bmp = CreateCompatibleBitmap(dcReal, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(dc, bmp);

    // 背景
    HBRUSH bg = CreateSolidBrush(C_BG);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);

    // 顶部标题栏
    RECT tb = {0, 0, rc.right, 36};
    HBRUSH tbBr = CreateSolidBrush(C_TITLEBAR);
    FillRect(dc, &tb, tbBr);
    DeleteObject(tbBr);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    HGDIOBJ of = SelectObject(dc, fontBold_);
    RECT tr = {14, 0, rc.right - 10, 36};
    DrawTextW(dc, L"剑网3 自动寻址助手    v1.7", -1, &tr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, of);
    SetTextColor(dc, RGB(150, 165, 185));
    of = SelectObject(dc, fontSmall_);
    RECT tr2 = {250, 0, rc.right - 10, 36};
    DrawTextW(dc, L"改完参数点【保存当前设置】即写入 config.ini；运行中按 ~ 启停", -1, &tr2,
              DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, of);

    int M = 14, W = rc.right;
    int y1 = 44, cardH = 74;
    DrawCard(dc, M, y1, W - 2 * M, cardH, L"① 目标点（A → B → C → 回 A）");

    SetTextColor(dc, C_TEXT);
    HGDIOBJ ofn = SelectObject(dc, fontNormal_);
    auto label = [&](int x, int y, const wchar_t* t) {
        RECT r = {x, y, x + 100, y + 24};
        DrawTextW(dc, t, -1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    };
    int r1 = y1 + 28;
    SetTextColor(dc, C_ACCENT);
    of = SelectObject(dc, fontBold_);
    label(M + 18, r1, L"A");
    label(M + 18 + 92 + 82, r1, L"B");
    label(M + 18 + 2 * (92 + 82), r1, L"C");
    SelectObject(dc, of);
    SetTextColor(dc, C_SUBTLE);
    label(M + 106, r1, L",");
    label(M + 106 + 188, r1, L",");
    label(M + 106 + 2 * 188, r1, L",");
    label(M + 18 + 6 * 92 - 22, r1, L"地图");
    SelectObject(dc, ofn);

    int y2 = y1 + cardH + 10;
    DrawCard(dc, M, y2, W - 2 * M, cardH, L"② 全程连发（打怪用）");
    int r2 = y2 + 28;
    SetTextColor(dc, C_TEXT);
    label(M + 18, r2, L"连发键位");
    label(M + 242, r2, L"间隔ms");
    label(M + 536, r2, L"跟随键");
    {
        RECT r = {M + 360, r2, M + 430, r2 + 24};
        DrawTextW(dc, L"毫秒", -1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    }
    {
        RECT r = {M + 652, r2, M + 740, r2 + 24};
        SetTextColor(dc, C_SUBTLE);
        DrawTextW(dc, L"(0键)", -1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        SetTextColor(dc, C_TEXT);
    }

    int y3 = y2 + cardH + 10;
    DrawCard(dc, M, y3, W - 2 * M, cardH, L"③ 任务完成判定（等待这行字出现 → 消失）");
    int r3 = y3 + 28;
    label(M + 18, r3, L"完成文字");
    label(M + 198, r3, L"等出现s");
    label(M + 322, r3, L"等消失s");
    label(M + 446, r3, L"容差s");
    label(M + 570, r3, L"停留s");
    label(M + 694, r3, L"消失后再等s");

    int y4 = y3 + cardH + 12;
    SetTextColor(dc, C_TEXT);
    label(M + 8, y4 + 8, L"启停热键");
    label(M + 166, y4 + 8, L"循环次数");
    {
        RECT r = {M + 282, y4 + 8, M + 340, y4 + 32};
        SetTextColor(dc, C_SUBTLE);
        DrawTextW(dc, L"(0=无限)", -1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        SetTextColor(dc, C_TEXT);
    }

    // 状态胶囊
    int ys = y4 + 44;
    RECT pill = {M + 8, ys + 1, M + 396, ys + 26};
    HBRUSH pb = CreateSolidBrush(running_ ? RGB(232, 245, 233) : RGB(238, 241, 245));
    HPEN pp = CreatePen(PS_SOLID, 1, running_ ? RGB(178, 223, 180) : C_BORDER);
    HGDIOBJ ob = SelectObject(dc, pb), op = SelectObject(dc, pp);
    RoundRect(dc, pill.left, pill.top, pill.right, pill.bottom, 24, 24);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(pb); DeleteObject(pp);

    SetTextColor(dc, running_ ? RGB(30, 122, 40) : C_SUBTLE);
    of = SelectObject(dc, fontBold_);
    RECT st = {pill.left + 12, pill.top, pill.right - 8, pill.bottom};
    DrawTextW(dc, running_ ? L"● 运行中" : L"○ 待命", -1, &st, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, of);
    SetTextColor(dc, C_TEXT);
    of = SelectObject(dc, fontNormal_);
    RECT st2 = {pill.left + 82, pill.top, pill.right - 8, pill.bottom};
    DrawTextW(dc, status_.c_str(), -1, &st2, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    SelectObject(dc, of);

    SelectObject(dc, ofn);
    BitBlt(dcReal, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
}

LRESULT CALLBACK Gui::WndProcStatic(HWND h, UINT m, WPARAM w, LPARAM l) {
    Gui* self = nullptr;
    if (m == WM_NCCREATE) {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)l;
        self = (Gui*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        self->hwnd_ = h;
    } else {
        self = (Gui*)GetWindowLongPtrW(h, GWLP_USERDATA);
    }
    if (self) return self->WndProc(h, m, w, l);
    return DefWindowProcW(h, m, w, l);
}

LRESULT Gui::WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            OnPaint(dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            Layout();
            return 0;
        case WM_CTLCOLORSTATIC: {
            HDC dc = (HDC)w;
            SetBkMode(dc, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }
        case WM_CTLCOLORBTN: {
            HDC dc = (HDC)w;
            SetBkMode(dc, TRANSPARENT);
            return (LRESULT)GetStockObject(NULL_BRUSH);
        }
        case WM_DRAWITEM: {
            DRAWITEMSTRUCT* di = (DRAWITEMSTRUCT*)l;
            bool isStart = (di->CtlID == ID_START);
            bool isStop = (di->CtlID == ID_STOP);
            if (!isStart && !isStop) break;
            bool enabled = IsWindowEnabled(di->hwndItem) != FALSE;
            COLORREF base = isStart ? C_ACCENT : C_STOP;
            if (!enabled) base = RGB(200, 206, 214);
            HBRUSH br = CreateSolidBrush(base);
            HPEN pen = CreatePen(PS_SOLID, 1, base);
            HGDIOBJ ob = SelectObject(di->hDC, br), op = SelectObject(di->hDC, pen);
            RoundRect(di->hDC, di->rcItem.left, di->rcItem.top, di->rcItem.right,
                      di->rcItem.bottom, 8, 8);
            SelectObject(di->hDC, ob); SelectObject(di->hDC, op);
            DeleteObject(br); DeleteObject(pen);
            SetBkMode(di->hDC, TRANSPARENT);
            SetTextColor(di->hDC, RGB(255, 255, 255));
            wchar_t text[64] = {0};
            GetWindowTextW(di->hwndItem, text, 63);
            HGDIOBJ of = SelectObject(di->hDC, fontBold_);
            DrawTextW(di->hDC, text, -1, &di->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(di->hDC, of);
            return TRUE;
        }
        case WM_COMMAND: {
            int id = LOWORD(w);
            if (id == ID_START && !running_) startFlag_ = true;
            else if (id == ID_STOP) stopFlag_ = true;
            else if (id == ID_RELOAD) reloadFlag_ = true;
            else if (id == ID_SAVE) saveFlag_ = true;
            return 0;
        }
        case WM_TIMER:
            AppendLogPending();
            return 0;
        case WM_APP + 7:
            SetRunning(false);
            AppendLogPending();
            return 0;
        case WM_CLOSE:
            stopFlag_ = true;
            DestroyWindow(h);
            return 0;
        case WM_DESTROY:
            closed_ = true;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void Gui::AppendLogPending() {
    std::deque<std::string> batch;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (pending_.empty()) return;
        batch.swap(pending_);
    }
    std::string joined;
    for (auto& s : batch) joined += s;
    std::wstring wide = Utf8ToWide_(joined);
    int len = GetWindowTextLengthW(hLog_);
    SendMessageW(hLog_, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageW(hLog_, EM_REPLACESEL, FALSE, (LPARAM)wide.c_str());
    SendMessageW(hLog_, EM_SCROLLCARET, 0, 0);
}
