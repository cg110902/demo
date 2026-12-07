// -*- coding: utf-8 -*-
// 自绘风格 Win32 GUI（无第三方依赖）
#pragma once
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <string>
#include <vector>
#include <mutex>
#include <deque>

struct GuiFields {
    std::wstring ax, ay, bx, by, cx, cy, mapId;
    std::wstring macroKeys, macroInterval, goalText;
    std::wstring appearTimeout, goneTimeout, toleranceSec, staySec, loopCount;
    std::wstring followKey, goneWaitSec;
    int startVk = VK_OEM_3;
    bool macroWhileNav = true;
};

class Gui {
public:
    bool Create(HINSTANCE hInst);
    void Log(const std::string& utf8);
    void SetStatus(const std::string& utf8);
    void SetRunning(bool running);
    void PostDone() { if (hwnd_) PostMessageW(hwnd_, WM_APP + 7, 0, 0); }
    bool IsClosed() const { return closed_; }
    HWND Hwnd() const { return hwnd_; }

    GuiFields GetFields();
    void SetFields(const GuiFields& f);

    bool StartClicked();
    bool StopClicked();
    bool ReloadClicked();
    bool SaveClicked();

private:
    enum {
        ID_AX = 1001, ID_AY, ID_BX, ID_BY, ID_CX, ID_CY, ID_MAP,
        ID_MACRO, ID_INTERVAL, ID_GOAL, ID_APPEAR, ID_GONE, ID_TOL, ID_STAY,
        ID_HOTKEY, ID_MOVEMACRO, ID_START, ID_STOP, ID_SAVE, ID_RELOAD, ID_LOOP,
        ID_FOLLOW, ID_GONEWAIT, ID_LOG, ID_STATUS
    };

    static LRESULT CALLBACK WndProcStatic(HWND, UINT, WPARAM, LPARAM);
    LRESULT WndProc(HWND, UINT, WPARAM, LPARAM);
    void OnPaint(HDC dc);
    void Layout();
    void AppendLogPending();
    void DrawCard(HDC dc, int x, int y, int w, int h, const wchar_t* title);
    static std::wstring GetTextW(HWND parent, int id);
    static void SetTextW(HWND parent, int id, const std::wstring& s);

    HWND hwnd_ = nullptr;
    HWND hLog_ = nullptr, hStatus_ = nullptr, hStart_ = nullptr, hStop_ = nullptr;
    std::mutex mtx_;
    std::deque<std::string> pending_;
    volatile bool startFlag_ = false, stopFlag_ = false, reloadFlag_ = false, saveFlag_ = false;
    bool running_ = false, closed_ = false;
    bool startHover_ = false, stopHover_ = false;
    std::wstring status_ = L"就绪";
    HFONT fontNormal_ = nullptr, fontBold_ = nullptr, fontSmall_ = nullptr, fontLog_ = nullptr;
};

extern Gui* g_gui;
void UiLog(const char* fmt, ...);
void UiStatus(const char* fmt, ...);
