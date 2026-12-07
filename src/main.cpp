// -*- coding: utf-8 -*-
// 《剑网3》自动寻址 v1.3  —— 坐标条自适应定位 + 数字流智能解析 + 高频闭环
//
// v1.1 卡死的真实原因（已用您的截图在本地实测复现）：
//   1) 全屏识别后拿到的文字常常是 "[803122396,44372,10473" 这种（']' 被识别成 '1'、
//      逗号丢失、或 8 位数字粘成一串），旧版的正则  \[(\d+)\](\d+),(\d+)  直接匹配失败；
//   2) 旧版一旦单帧匹配失败就 "松键重读"，于是无限循环 —— 表现就是"人物动一下然后卡死"。
//
// v1.3 的核心改动：
//   A. 启动时自动定位屏幕顶部的【坐标文字条】ROI（用检测框自动标定，不同分辨率/窗口大小自适应）；
//   B. 每帧只截这一小条（约 120~200ms，远快于全屏 1.3~2.2s），放大 3~4 倍后识别，数字更清晰；
//   C. 全新【数字流智能解析】：先把所有数字抽出来，再结合 "[地图号]"、逗号位置、数字位数、
//      以及"上一帧位置+当前按键速度"的预测值，用打分方式挑出最合理的 (X,Y)，彻底免疫
//      ']'→'1'、逗号丢失、数字粘连等 OCR 噪声；
//   D. 单帧读不到坐标时不再松键，而是用"上一帧坐标 + 按键速度 × 时间"继续推算（最多容忍 1 秒），
//      跑动不会中断；持续失败才短暂停一下并重新标定 ROI；
//   E. 高频闭环（约 5~8Hz），临近终点自动切换成 0.1 秒级"点动"模式，逐步逼近，绝不跑过头；
//   F. 巡航中持续用实测位移自校准速度与方向，越走越准。

#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>
#include <mmsystem.h>
#include <commctrl.h>
#include <deque>
#include <mutex>
#include <thread>

#include "gui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace Gdiplus;

// ==================== 配置 ====================
struct Waypoint {
    std::string name;
    int x;
    int y;
};

// 每个点位的独立配置（不填就用全局默认）
struct PointCfg {
    std::string name;
    int x = 0, y = 0;
    std::string goal_text;          // 空 = 用全局 GoalText
    double appear_timeout = -1;     // <0 = 用全局
    double gone_timeout = -1;       // <0 = 用全局
    double extra_stay = -1;         // <0 = 用全局
    double pre_wait = -1;           // <0 = 用全局 StaySeconds
    double gone_wait = -1;          // <0 = 用全局 TextGoneWaitSec（消失后再等几秒）
    double min_visible = -1;        // <0 = 用全局 MinVisibleSec
    std::vector<std::string> steps; // 文字消失后执行的动作
};

struct AppConfig {
    // ---- 目标点 ----
    int ax = 21956, ay = 43217;
    int bx = 20680, by = 40839;
    int cx = 18410, cy = 41228;
    int map_id = 803;

    // ---- 导航参数 ----
    double tolerance_sec = 0.22;
    double stop_margin_sec = 0.20;
    double max_hold_sec = 0.28;
    int jpeg_quality = 88;
    int interception_device = 0;

    // ---- 热键 ----
    int start_vk = VK_OEM_3;      // 默认 "`/～" 键，一键开始/停止

    // ---- 全程连发（宏） ----
    std::string macro_keys = "C,0";   // 逗号分隔，按顺序循环连发
    int macro_interval_ms = 200;      // 每 200ms 发一次
    int macro_press_ms = 60;          // 每次按下保持时长
    bool macro_while_navigating = true;

    // ---- 到点后的目标文字监控 ----
    std::string goal_text = "黑山羊";   // 打完怪屏幕上出现的那行字（括号会被忽略）
    double goal_appear_timeout = 40.0; // 等它出现的最长秒数
    double goal_gone_timeout = 45.0;   // 等它消失的最长秒数
    int goal_gone_confirm_ms = 350;    // 消失需要连续几次看不到才确认
    double goal_extra_stay = 0.5;      // 消失后再等一小会儿再走
    bool continue_if_no_text = true;   // 超时没等到文字也继续（否则停下报警）
    int loop_count = 0;               // 0 = 无限循环（跑完 A→B→C→A 再来一遍）

    // ---- 可选脚本（v1.4 已支持，保留） ----
    std::vector<std::string> actA, actB, actC, actA2;
    int clickX = 1880, clickY = 1040;
    double waitTextSec = 8.0;
    double stay_seconds = 0.0;

    // ---- 跟随键（游戏自带的"自动跟随"，默认 0 键）----
    std::string follow_key = "0";       // OFF/空 = 不启用跟随联动
    double follow_detect_sec = 0.70;    // 静置检测窗口(秒)
    double follow_moved_ratio = 0.28;   // 静置期间位移 > 速度*该比例 判定为"被带跑=跟随中"
    int follow_nav_interval_ms = 900;   // 走位时跟随键的发送间隔(比打怪键慢，避免互相打断)
    int macro_resume_delay_ms = 600;    // 发 W/A/S/D 前先给跟随键留出的静默时间
    double text_gone_wait_sec = 0.0;    // 文字消失后额外再等的秒数（0=立刻出发）
    double min_visible_sec = 1.0;
    bool start_at_first_point = true;   // 开局先处理"当前所在点"(A)的怪       // 文字存在时长超过这个值，消失才算"打完"（防 UI 抖动）

    std::vector<PointCfg> points;     // A / B / C / 回A
};

// ==================== 停止控制（GUI 按钮 / 热键 / F12 都走这里） ====================
struct StopRequested {};
volatile bool g_stopRequested = false;

// ==================== 基础工具 ====================
std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring r(n, 0);
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &r[0], n);
    return r;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r(n, 0);
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &r[0], n, nullptr, nullptr);
    return r;
}

std::wstring GetExeDir() {
    wchar_t buf[MAX_PATH * 2] = {0};
    GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    PathRemoveFileSpecW(buf);
    return std::wstring(buf);
}

std::string FgTitleUtf8() {
    HWND h = GetForegroundWindow();
    if (!h) return "(无)";
    wchar_t t[256] = {0};
    GetWindowTextW(h, t, 255);
    return WideToUtf8(t);
}

double NowSec() {
    static LARGE_INTEGER f = {0};
    if (f.QuadPart == 0) QueryPerformanceFrequency(&f);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

int ParseHotkey(const std::wstring& s, int def) {
    if (s.empty()) return def;
    std::wstring u = s;
    for (auto& c : u) c = towupper(c);
    if (u.size() >= 2 && u[0] == L'F') {
        int n = _wtoi(u.c_str() + 1);
        if (n >= 1 && n <= 12) return VK_F1 + (n - 1);
    }
    if (u == L"HOME") return VK_HOME;
    if (u == L"INSERT" || u == L"INS") return VK_INSERT;
    if (u == L"DELETE" || u == L"DEL") return VK_DELETE;
    if (u == L"SCROLL" || u == L"SCROLLLOCK") return VK_SCROLL;
    return def;
}

std::string VkName(int vk) {
    if (vk >= VK_F1 && vk <= VK_F12) return "F" + std::to_string(vk - VK_F1 + 1);
    if (vk == VK_HOME) return "HOME";
    if (vk == VK_INSERT) return "INSERT";
    if (vk == VK_DELETE) return "DELETE";
    if (vk == VK_SCROLL) return "SCROLLLOCK";
    return "VK" + std::to_string(vk);
}

// ==================== Base64 ====================
static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string Base64Encode(const BYTE* d, size_t len) {
    std::string o;
    o.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        unsigned int v = d[i] << 16;
        if (i + 1 < len) v |= d[i + 1] << 8;
        if (i + 2 < len) v |= d[i + 2];
        o.push_back(kB64[(v >> 18) & 0x3F]);
        o.push_back(kB64[(v >> 12) & 0x3F]);
        o.push_back((i + 1 < len) ? kB64[(v >> 6) & 0x3F] : '=');
        o.push_back((i + 2 < len) ? kB64[v & 0x3F] : '=');
    }
    return o;
}

// ==================== 纯内存抓屏（区域 + 缩放） ====================
int GetEncoderClsid(const WCHAR* mime, CLSID* clsid) {
    UINT num = 0, size = 0;
    GetImageEncodersSize(&num, &size);
    if (size == 0) return -1;
    std::vector<BYTE> buf(size);
    ImageCodecInfo* info = reinterpret_cast<ImageCodecInfo*>(buf.data());
    GetImageEncoders(num, size, info);
    for (UINT i = 0; i < num; ++i) {
        if (wcscmp(info[i].MimeType, mime) == 0) {
            *clsid = info[i].Clsid;
            return (int)i;
        }
    }
    return -1;
}

class ScreenGrabber {
public:
    ScreenGrabber() {
        GdiplusStartupInput in;
        GdiplusStartup(&token_, &in, nullptr);
        GetEncoderClsid(L"image/jpeg", &jpegClsid_);
        GetEncoderClsid(L"image/png", &pngClsid_);
    }
    ~ScreenGrabber() {
        if (token_) GdiplusShutdown(token_);
    }

    // scale>0 时按比例缩放；outW/outH 返回实际像素
    bool Capture(RECT r, double scale, bool png, int quality, std::string& b64, int& outW, int& outH) {
        int w = r.right - r.left, h = r.bottom - r.top;
        if (w < 8 || h < 8) return false;

        HDC sdc = GetDC(nullptr);
        if (!sdc) return false;
        HDC mdc = CreateCompatibleDC(sdc);
        HBITMAP bmp = CreateCompatibleBitmap(sdc, w, h);
        HGDIOBJ old = SelectObject(mdc, bmp);
        BOOL ok = BitBlt(mdc, 0, 0, w, h, sdc, r.left, r.top, SRCCOPY);
        SelectObject(mdc, old);
        DeleteDC(mdc);
        ReleaseDC(nullptr, sdc);
        if (!ok) {
            DeleteObject(bmp);
            return false;
        }

        int dw = w, dh = h;
        if (scale > 0.0 && std::abs(scale - 1.0) > 0.02) {
            dw = std::max(8, (int)std::lround(w * scale));
            dh = std::max(8, (int)std::lround(h * scale));
        }
        outW = dw;
        outH = dh;

        bool encoded = false;
        {
            Bitmap src(bmp, nullptr);
            Bitmap scaled(dw, dh, PixelFormat32bppRGB);
            Bitmap* use = &src;
            if (dw != w || dh != h) {
                Graphics g(&scaled);
                g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
                g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
                g.SetSmoothingMode(SmoothingModeHighQuality);
                g.DrawImage(&src, 0, 0, dw, dh);
                use = &scaled;
            }
            IStream* st = nullptr;
            if (CreateStreamOnHGlobal(nullptr, TRUE, &st) == S_OK) {
                EncoderParameters ep;
                ep.Count = 1;
                ep.Parameter[0].Guid = EncoderQuality;
                ep.Parameter[0].Type = EncoderParameterValueTypeLong;
                ep.Parameter[0].NumberOfValues = 1;
                ULONG q = (ULONG)quality;
                ep.Parameter[0].Value = &q;
                CLSID clsid = png ? pngClsid_ : jpegClsid_;
                if (use->Save(st, &clsid, png ? nullptr : &ep) == Ok) {
                    HGLOBAL hmem = nullptr;
                    if (GetHGlobalFromStream(st, &hmem) == S_OK && hmem) {
                        SIZE_T sz = GlobalSize(hmem);
                        LARGE_INTEGER zero = {0};
                        ULARGE_INTEGER pos = {0};
                        if (st->Seek(zero, STREAM_SEEK_CUR, &pos) == S_OK && pos.QuadPart > 0) sz = (SIZE_T)pos.QuadPart;
                        BYTE* p = (BYTE*)GlobalLock(hmem);
                        if (p && sz > 0) {
                            b64 = Base64Encode(p, sz);
                            encoded = true;
                            GlobalUnlock(hmem);
                        }
                    }
                }
                st->Release();
            }
        }
        DeleteObject(bmp);
        return encoded;
    }

private:
    ULONG_PTR token_ = 0;
    CLSID jpegClsid_ = {0};
    CLSID pngClsid_ = {0};
};

// ==================== Interception 键盘控制器 ====================
struct IStroke {
    unsigned short code;
    unsigned short state;
    unsigned int information;
};
typedef void* (*FnCreate)(void);
typedef void (*FnDestroy)(void*);
typedef unsigned int (*FnHwId)(void*, int, void*, unsigned int);
typedef int (*FnSend)(void*, int, const void*, unsigned int);

WORD KeyToVk(char k) {
    switch (toupper((unsigned char)k)) {
        case 'W': return 'W';
        case 'A': return 'A';
        case 'S': return 'S';
        case 'D': return 'D';
        case ' ': return VK_SPACE;
        default: return 0;
    }
}

// 支持 "F1".."F12"、"1".."9"、"0"、"SPACE"、"TAB"、"ENTER"、"ESC" 等写法
WORD VkFromToken(const std::string& raw) {
    if (raw.empty()) return 0;
    std::string t = raw;
    for (auto& c : t) c = (char)toupper((unsigned char)c);
    if (t.size() >= 2 && t[0] == 'F') {
        int n = atoi(t.c_str() + 1);
        if (n >= 1 && n <= 12) return (WORD)(VK_F1 + n - 1);
    }
    if (t.size() == 1) {
        char c = t[0];
        if (c >= 'A' && c <= 'Z') return (WORD)c;
        if (c >= '0' && c <= '9') return (WORD)c;
        if (c == ' ') return VK_SPACE;
    }
    if (t == "SPACE" || t == "空格") return VK_SPACE;
    if (t == "TAB") return VK_TAB;
    if (t == "ENTER" || t == "RETURN" || t == "回车") return VK_RETURN;
    if (t == "ESC" || t == "ESCAPE") return VK_ESCAPE;
    if (t == "SHIFT") return VK_SHIFT;
    if (t == "CTRL" || t == "CONTROL") return VK_CONTROL;
    if (t == "ALT") return VK_MENU;
    if (t == "UP") return VK_UP;
    if (t == "DOWN") return VK_DOWN;
    if (t == "LEFT") return VK_LEFT;
    if (t == "RIGHT") return VK_RIGHT;
    if (t == "HOME") return VK_HOME;
    if (t == "END") return VK_END;
    if (t == "INSERT") return VK_INSERT;
    if (t == "DELETE") return VK_DELETE;
    return 0;
}

bool EmergencyPressed() {
    return ((GetAsyncKeyState(VK_F12) & 0x8000) != 0) ||
           ((GetAsyncKeyState(VK_END) & 0x8000) != 0) ||
           ((GetAsyncKeyState(VK_PAUSE) & 0x8000) != 0);
}

class KeyController {
public:
    bool Init(const std::wstring& exeDir, int cfgDevice) {
        cfgDevice_ = cfgDevice;
        hDll_ = LoadLibraryW((exeDir + L"\\interception.dll").c_str());
        if (!hDll_) hDll_ = LoadLibraryW(L"interception.dll");
        if (hDll_) {
            fnCreate_ = (FnCreate)GetProcAddress(hDll_, "interception_create_context");
            fnDestroy_ = (FnDestroy)GetProcAddress(hDll_, "interception_destroy_context");
            fnHwId_ = (FnHwId)GetProcAddress(hDll_, "interception_get_hardware_id");
            fnSend_ = (FnSend)GetProcAddress(hDll_, "interception_send");
            if (fnCreate_ && fnDestroy_ && fnHwId_ && fnSend_) {
                ctx_ = fnCreate_();
                if (ctx_) {
                    wchar_t buf[1024] = {0};
                    for (int dev = 1; dev <= 10; ++dev) {
                        ZeroMemory(buf, sizeof(buf));
                        if (fnHwId_(ctx_, dev, buf, sizeof(buf) - sizeof(wchar_t)) > 0) {
                            devices_.push_back(dev);
                            names_.push_back(WideToUtf8(buf));
                        }
                    }
                    ready_ = !devices_.empty();
                }
            }
        }
        if (ready_) {
            if (cfgDevice_ >= 1 && cfgDevice_ <= 10) chosen_ = cfgDevice_;
            else if (cfgDevice_ < 0) chosen_ = 0;
            else chosen_ = devices_.front();
        }
        return ready_;
    }
    ~KeyController() {
        ReleaseAll();
        if (ctx_ && fnDestroy_) fnDestroy_(ctx_);
        if (hDll_) FreeLibrary(hDll_);
    }
    bool Ready() const { return ready_; }
    int Chosen() const { return chosen_; }
    size_t DeviceCount() const { return devices_.size(); }

    void Send(char k, bool up) {
        WORD vk = KeyToVk(k);
        if (!vk) return;
        UINT sc = MapVirtualKeyW(vk, 4);
        if (sc == 0) sc = MapVirtualKeyW(vk, 0);
        bool ext = ((sc & 0xFF00) == 0xE000);
        if (ready_ && ctx_ && fnSend_) {
            IStroke s;
            s.code = (unsigned short)(sc & 0xFF);
            s.state = (unsigned short)((up ? 1 : 0) | (ext ? 2 : 0));
            s.information = 0;
            if (chosen_ >= 1)
                fnSend_(ctx_, chosen_, &s, 1);
            else
                for (int d : devices_) fnSend_(ctx_, d, &s, 1);
        } else {
            INPUT in = {0};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = vk;
            in.ki.wScan = (WORD)(sc & 0xFF);
            in.ki.dwFlags = (ext ? KEYEVENTF_EXTENDEDKEY : 0) | (up ? KEYEVENTF_KEYUP : 0);
            SendInput(1, &in, sizeof(INPUT));
        }
    }

    void SetKeys(const std::set<char>& want) {
        for (auto it = held_.begin(); it != held_.end();) {
            if (!want.count(*it)) {
                Send(*it, true);
                it = held_.erase(it);
            } else {
                ++it;
            }
        }
        for (char k : want)
            if (!held_.count(k)) {
                Send(k, false);
                held_.insert(k);
            }
    }

    void Refresh() {
        for (char k : held_) Send(k, false);
    }

    // 最后一次向系统注入按键的时间（用于静置检测时排除"自己按键"带来的干扰）
    double LastInjectTime() const { return lastInject_; }
    void MarkInject() { lastInject_ = NowSec(); }

    // 供宏使用：只发 down / up，不阻塞
    void SendRawVk(WORD vk, bool up) {
        UINT sc = MapVirtualKeyW(vk, 4);
        if (!sc) sc = MapVirtualKeyW(vk, 0);
        bool ext = ((sc & 0xFF00) == 0xE000);
        lastInject_ = NowSec();
        if (ready_ && ctx_ && fnSend_) {
            IStroke st;
            st.code = (unsigned short)(sc & 0xFF);
            st.state = (unsigned short)((up ? 1 : 0) | (ext ? 2 : 0));
            st.information = 0;
            if (chosen_ >= 1) fnSend_(ctx_, chosen_, &st, 1);
            else for (int d : devices_) fnSend_(ctx_, d, &st, 1);
        } else {
            INPUT in = {0};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = vk;
            in.ki.wScan = (WORD)(sc & 0xFF);
            in.ki.dwFlags = (ext ? KEYEVENTF_EXTENDEDKEY : 0) | (up ? KEYEVENTF_KEYUP : 0);
            SendInput(1, &in, sizeof(INPUT));
        }
    }

    // 发送任意虚拟键（同样走 Interception，游戏认可）
    void TapVk(WORD vk, int holdMs = 60) {
        if (!vk) return;
        UINT sc = MapVirtualKeyW(vk, 4);
        if (sc == 0) sc = MapVirtualKeyW(vk, 0);
        bool ext = ((sc & 0xFF00) == 0xE000);
        if (ready_ && ctx_ && fnSend_) {
            IStroke s1, s0;
            s1.code = (unsigned short)(sc & 0xFF);
            s1.state = (unsigned short)(0 | (ext ? 2 : 0));
            s1.information = 0;
            s0.code = s1.code;
            s0.state = (unsigned short)(1 | (ext ? 2 : 0));
            s0.information = 0;
            if (chosen_ >= 1) {
                fnSend_(ctx_, chosen_, &s1, 1);
                Sleep(holdMs);
                fnSend_(ctx_, chosen_, &s0, 1);
            } else {
                for (int d : devices_) fnSend_(ctx_, d, &s1, 1);
                Sleep(holdMs);
                for (int d : devices_) fnSend_(ctx_, d, &s0, 1);
            }
        } else {
            INPUT in = {0};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = vk;
            in.ki.wScan = (WORD)(sc & 0xFF);
            in.ki.dwFlags = ext ? KEYEVENTF_EXTENDEDKEY : 0;
            SendInput(1, &in, sizeof(INPUT));
            Sleep(holdMs);
            in.ki.dwFlags |= KEYEVENTF_KEYUP;
            SendInput(1, &in, sizeof(INPUT));
        }
    }

    // 鼠标点击（游戏内的 UI 按钮、拾取物品等）。注意：鼠标用的是系统级 SendInput，
    // 少数游戏会过滤，若无效请改用热键方式（Hotkey=F1）。
    void MouseClickAt(int x, int y, bool rightClick = false) {
        SetCursorPos(x, y);
        Sleep(30);
        INPUT in = {0};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = rightClick ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
        SendInput(1, &in, sizeof(INPUT));
        Sleep(55);
        in.mi.dwFlags = rightClick ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
        SendInput(1, &in, sizeof(INPUT));
    }

    void TapSpace() {
        Send(' ', false);
        Sleep(70);
        Send(' ', true);
    }

    void ReleaseAll() {
        const char all[] = {'W', 'A', 'S', 'D', ' '};
        for (char k : all) Send(k, true);
        held_.clear();
    }

    const std::set<char>& Held() const { return held_; }

private:
    HMODULE hDll_ = nullptr;
    void* ctx_ = nullptr;
    FnCreate fnCreate_ = nullptr;
    FnDestroy fnDestroy_ = nullptr;
    FnHwId fnHwId_ = nullptr;
    FnSend fnSend_ = nullptr;
    bool ready_ = false;
    int cfgDevice_ = 0, chosen_ = 0;
    std::vector<int> devices_;
    std::vector<std::string> names_;
    std::set<char> held_;
    double lastInject_ = 0.0;
};

// ==================== 全程连发宏引擎（每 N 毫秒循环按键） ====================
class MacroEngine {
public:
    void Setup(KeyController* kc, const std::string& keysCsv, int intervalMs, int pressMs, bool whileNav) {
        kc_ = kc;
        keys_.clear();
        std::stringstream ss(keysCsv);
        std::string item;
        while (std::getline(ss, item, ',')) {
            while (!item.empty() && (item.front() == ' ' || item.front() == '\t')) item.erase(0, 1);
            while (!item.empty() && (item.back() == ' ' || item.back() == '\t' || item.back() == '\r')) item.pop_back();
            if (item.empty()) continue;
            WORD vk = VkFromToken(item);
            if (vk) keys_.push_back(vk);
        }
        intervalMs_ = std::max(30, intervalMs);
        pressMs_ = std::max(15, std::min(pressMs, intervalMs_ - 10));
        whileNav_ = whileNav;
        followVk_ = 0;
        if (followToken_ == "0" || !followToken_.empty()) {
            std::string t = followToken_;
            for (auto& c : t) c = (char)toupper((unsigned char)c);
            if (t != "OFF" && t != "NONE" && t != "无" && t != "0X")
                followVk_ = VkFromToken(followToken_);
        }
        if (followVk_ == 0) followVk_ = 0;
        Reset();
    }

    void SetFollowKey(const std::string& token) { followToken_ = token; }
    void SetNavInterval(int ms) { navIntervalMs_ = std::max(100, ms); }

    // 暂停期间完全不发键（用于"正在被自动跟随拖动"时避免误按跟随键取消跟随）
    void SetPaused(bool p) {
        paused_ = p;
        if (p) ReleaseLast();
    }
    bool Paused() const { return paused_; }

    bool Enabled() const { return !keys_.empty(); }
    const std::vector<WORD>& Keys() const { return keys_; }
    int IntervalMs() const { return intervalMs_; }

    void BeginRun() { Reset(); lastTick_ = 0; disabled_ = false; }

    // 标记当前是否"正在移动"（移动期间是否连发由配置决定）
    void SetNavigating(bool v) { navigating_ = v; }

    // 在主循环里高频调用；由它决定此刻要不要发键（非阻塞）
    void Tick(bool allow) {
        if (keys_.empty() || disabled_ || paused_ || !kc_) return;
        if (!allow || (navigating_ && !whileNav_)) return;
        double now = NowSec();
        WORD nextKey = keys_[cursor_];
        // 跟随键在"走位期间"放慢节奏，避免刚按下就跟跑、把导航带偏
        bool isFollow = (followVk_ != 0 && nextKey == followVk_);
        double need = intervalMs_ / 1000.0;
        if (isFollow && navigating_) need = std::max(need, navIntervalMs_ / 1000.0);
        if (now - lastTick_ < need) return;
        lastTick_ = now;
        SendToken(nextKey);
        cursor_ = (cursor_ + 1) % keys_.size();
    }

    // 阻塞版：在一次按键的保持时长内等待（同时检查急停）
    void FlushHold() {
        if (keys_.empty() || disabled_ || !lastVk_) return;
        double end = NowSec() + pressMs_ / 1000.0;
        while (NowSec() < end) {
            if (g_stopRequested) { ReleaseLast(); throw StopRequested(); }
            Sleep(5);
        }
        ReleaseLast();
    }

    void ReleaseLast() {
        if (lastVk_) {
            SendVkUp(lastVk_);
            lastVk_ = 0;
        }
    }

    void Reset() { cursor_ = 0; lastVk_ = 0; }

    void SetDisabled(bool d) {
        disabled_ = d;
        if (d) ReleaseLast();
    }
    bool Disabled() const { return disabled_; }

    std::string Desc() const {
        std::string s;
        for (WORD vk : keys_) {
            if (!s.empty()) s += ",";
            s += VkTokenName(vk);
        }
        return s;
    }

private:
    static std::string VkTokenName(WORD vk) {
        if (vk >= VK_F1 && vk <= VK_F12) return "F" + std::to_string(vk - VK_F1 + 1);
        if (vk >= 'A' && vk <= 'Z') return std::string(1, (char)vk);
        if (vk >= '0' && vk <= '9') return std::string(1, (char)vk);
        if (vk == VK_SPACE) return "SPACE";
        return "VK" + std::to_string(vk);
    }

    void SendToken(WORD vk) {
        UINT sc = MapVirtualKeyW(vk, 4);
        if (!sc) sc = MapVirtualKeyW(vk, 0);
        bool ext = ((sc & 0xFF00) == 0xE000);
        if (kc_->Ready()) {
            kc_->SendRawVk(vk, false);
            lastVk_ = vk;
        } else {
            INPUT in = {0};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = vk;
            in.ki.wScan = (WORD)(sc & 0xFF);
            in.ki.dwFlags = ext ? KEYEVENTF_EXTENDEDKEY : 0;
            SendInput(1, &in, sizeof(INPUT));
            lastVk_ = vk;
        }
    }

    void SendVkUp(WORD vk) {
        if (kc_->Ready()) kc_->SendRawVk(vk, true);
        else {
            INPUT in = {0};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = vk;
            UINT sc = MapVirtualKeyW(vk, 4);
            if (!sc) sc = MapVirtualKeyW(vk, 0);
            in.ki.wScan = (WORD)(sc & 0xFF);
            in.ki.dwFlags = KEYEVENTF_KEYUP | (((sc & 0xFF00) == 0xE000) ? KEYEVENTF_EXTENDEDKEY : 0);
            SendInput(1, &in, sizeof(INPUT));
        }
    }

    KeyController* kc_ = nullptr;
    std::vector<WORD> keys_;
    int intervalMs_ = 200, pressMs_ = 60;
    int navIntervalMs_ = 900;
    bool whileNav_ = true;
    bool navigating_ = false;
    bool disabled_ = false;
    bool paused_ = false;
    std::string followToken_;
    WORD followVk_ = 0;
    size_t cursor_ = 0;
    WORD lastVk_ = 0;
    double lastTick_ = 0;
};

// ==================== OCR 引擎（常驻内存管道） ====================
struct OcrItem {
    std::string text;
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    double score = 0;
};

struct OcrResult {
    std::vector<OcrItem> items;
    double ms = 0;
};

bool ParseJsonItems(const std::string& json, std::vector<OcrItem>& out) {
    size_t pos = 0;
    const std::string boxKey = "\"box\":";
    const std::string txtKey = "\"text\":\"";
    while ((pos = json.find(boxKey, pos)) != std::string::npos) {
        size_t p = json.find(':', pos + boxKey.size() - 1);
        if (p == std::string::npos) break;
        p++;
        // 解析 8 个数字（4 个点）
        std::vector<double> nums;
        while (p < json.size() && nums.size() < 8) {
            while (p < json.size() && !isdigit((unsigned char)json[p]) && json[p] != '-') ++p;
            if (p >= json.size()) break;
            char* end = nullptr;
            double v = strtod(json.c_str() + p, &end);
            if (end == json.c_str() + p) break;
            nums.push_back(v);
            p = (size_t)(end - json.c_str());
        }
        OcrItem it;
        if (nums.size() >= 8) {
            it.x0 = std::min(std::min(nums[0], nums[2]), std::min(nums[4], nums[6]));
            it.x1 = std::max(std::max(nums[0], nums[2]), std::max(nums[4], nums[6]));
            it.y0 = std::min(std::min(nums[1], nums[3]), std::min(nums[5], nums[7]));
            it.y1 = std::max(std::max(nums[1], nums[3]), std::max(nums[5], nums[7]));
        }
        // 找紧随其后的 text
        size_t tp = json.find(txtKey, p);
        if (tp == std::string::npos || tp - p > 400) {
            pos = p;
            continue;
        }
        tp += txtKey.size();
        std::string val;
        while (tp < json.size()) {
            char c = json[tp++];
            if (c == '\\' && tp < json.size()) {
                char e = json[tp++];
                if (e == '"' || e == '\\' || e == '/') val.push_back(e);
                else if (e == 'n') val.push_back('\n');
                else if (e == 't') val.push_back('\t');
                else if (e == 'u') {
                    for (int i = 0; i < 4 && tp < json.size(); ++i) ++tp;
                }
            } else if (c == '"') {
                break;
            } else {
                val.push_back(c);
            }
        }
        it.text = val;
        // score
        size_t sp = json.find("\"score\":", p);
        if (sp != std::string::npos && sp - p < 400) {
            char* end = nullptr;
            it.score = strtod(json.c_str() + sp + 8, &end);
        }
        if (!it.text.empty()) out.push_back(it);
        pos = tp;
    }
    return !out.empty();
}

class OcrEngine {
public:
    ~OcrEngine() { Stop(); }

    bool Start(const std::wstring& exeDir) {
        std::wstring dir = exeDir + L"\\engine";
        std::wstring exe = dir + L"\\RapidOCR-json.exe";
        if (!PathFileExistsW(exe.c_str())) {
            std::cerr << "[错误] 找不到 OCR 引擎: " << WideToUtf8(exe)
                      << "\n请完整解压压缩包，不要单独把 exe 拖出来运行。\n";
            return false;
        }
        SECURITY_ATTRIBUTES sa = {sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE inR = nullptr, outW = nullptr;
        if (!CreatePipe(&inR, &hIn_, &sa, 8 * 1024 * 1024)) return false;
        SetHandleInformation(hIn_, HANDLE_FLAG_INHERIT, 0);
        if (!CreatePipe(&hOut_, &outW, &sa, 4 * 1024 * 1024)) return false;
        SetHandleInformation(hOut_, HANDLE_FLAG_INHERIT, 0);

        SYSTEM_INFO si;
        GetSystemInfo(&si);
        int th = (int)si.dwNumberOfProcessors;
        if (th < 2) th = 2;
        if (th > 6) th = 6;

        std::wstringstream cmd;
        cmd << L"\"" << exe << L"\""
            << L" --models=models"
            << L" --det=ch_PP-OCRv4_det_infer.onnx"
            << L" --cls=ch_ppocr_mobile_v2.0_cls_infer.onnx"
            << L" --rec=rec_ch_PP-OCRv4_infer.onnx"
            << L" --keys=dict_chinese.txt"
            << L" --ensureAscii=0 --doAngle=0 --mostAngle=0"
            << L" --padding=20 --maxSideLen=4000 --numThread=" << th
            << L" --boxScoreThresh=0.35 --boxThresh=0.20 --unClipRatio=1.7";

        std::wstring cl = cmd.str();
        std::vector<wchar_t> buf(cl.begin(), cl.end());
        buf.push_back(0);

        STARTUPINFOW sif = {0};
        sif.cb = sizeof(sif);
        sif.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        sif.wShowWindow = SW_HIDE;
        sif.hStdInput = inR;
        sif.hStdOutput = outW;
        sif.hStdError = outW;

        BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW, nullptr, dir.c_str(), &sif, &pi_);
        CloseHandle(inR);
        CloseHandle(outW);
        if (!ok) {
            std::cerr << "[错误] 启动 OCR 引擎失败，错误码 " << GetLastError() << "\n";
            return false;
        }
        std::string line;
        while (ReadLine(line)) {
            if (line.find("OCR init completed.") != std::string::npos) return true;
        }
        return false;
    }

    bool Scan(const std::string& b64, OcrResult& res) {
        double t0 = NowSec();
        std::string req = "{\"image_base64\":\"" + b64 + "\"}\n";
        const char* p = req.data();
        size_t rem = req.size();
        while (rem > 0) {
            DWORD w = 0, chunk = (DWORD)std::min<size_t>(rem, 65536);
            if (!WriteFile(hIn_, p, chunk, &w, nullptr) || w == 0) return false;
            p += w;
            rem -= w;
        }
        std::string line;
        if (!ReadLine(line)) return false;
        res.ms = (NowSec() - t0) * 1000.0;
        res.items.clear();
        ParseJsonItems(line, res.items);
        return true;
    }

    void Stop() {
        if (hIn_) { CloseHandle(hIn_); hIn_ = nullptr; }
        if (hOut_) { CloseHandle(hOut_); hOut_ = nullptr; }
        if (pi_.hProcess) { TerminateProcess(pi_.hProcess, 0); CloseHandle(pi_.hProcess); pi_.hProcess = nullptr; }
        if (pi_.hThread) { CloseHandle(pi_.hThread); pi_.hThread = nullptr; }
    }

private:
    bool ReadLine(std::string& out) {
        out.clear();
        while (true) {
            size_t nl = buf_.find('\n');
            if (nl != std::string::npos) {
                out = buf_.substr(0, nl);
                if (!out.empty() && out.back() == '\r') out.pop_back();
                buf_.erase(0, nl + 1);
                return true;
            }
            char tmp[8192];
            DWORD n = 0;
            if (!ReadFile(hOut_, tmp, sizeof(tmp), &n, nullptr) || n == 0) return false;
            buf_.append(tmp, n);
        }
    }
    HANDLE hIn_ = nullptr, hOut_ = nullptr;
    PROCESS_INFORMATION pi_ = {0};
    std::string buf_;
};

// ==================== 坐标数字流解析（抗 OCR 噪声） ====================
// 全角 ASCII（EF BC 80 ~ EF BD 9F / EF BC A0 ~ EF BD 9F）转半角
static bool TryFullWidthAscii(const std::string& in, size_t i, char& out, size_t& advance) {
    if ((unsigned char)in[i] != 0xEF) return false;
    if (i + 2 >= in.size()) return false;
    unsigned char b = (unsigned char)in[i + 1];
    unsigned char c = (unsigned char)in[i + 2];
    unsigned char code = 0;
    if (b == 0xBC && c >= 0x80 && c <= 0x9F) code = (unsigned char)(c - 0x80 + 0x20);       // ！-～ 与数字
    else if (b == 0xBD && c >= 0xA0 && c <= 0xBF) code = (unsigned char)(c - 0xA0 + 0x40);  // ｀-｟
    else if (b == 0xBD && c >= 0x80 && c <= 0x9F) code = (unsigned char)(c - 0x80 + 0x60);  // ｠-｟
    if (!code) return false;
    out = (char)code;
    advance = 3;
    return true;
}

std::string NormalizeText(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (size_t i = 0; i < in.size();) {
        unsigned char c = (unsigned char)in[i];
        // 全角数字/标点 -> 半角
        {
            char hw = 0;
            size_t adv = 0;
            if (TryFullWidthAscii(in, i, hw, adv)) {
                out.push_back(hw);
                i += adv;
                continue;
            }
        }
        // 全角 。 -> .
        if (c == 0xE3 && i + 2 < in.size() && (unsigned char)in[i + 1] == 0x80 && (unsigned char)in[i + 2] == 0x82) {
            out.push_back('.');
            i += 3;
            continue;
        }
        out.push_back((char)c);
        ++i;
    }
    return out;
}

// 判断一段 UTF-8 文本里是否含有"括号/书名号"类符号（含中英文两套写法）
bool ContainsBracket(const std::string& t) {
    static const char* kPats[] = {
        "【", "】", "〔", "〕", "「", "」", "《", "》", "〖", "〗", "（", "）", "〈", "〉", "［", "］",
        "[", "]", "(", ")", "{", "}", "<", ">", "|"
    };
    for (const char* p : kPats)
        if (t.find(p) != std::string::npos) return true;
    return false;
}

// 去掉所有括号类符号与空白，得到"纯汉字内容"（用于【万灵山庄】这类玩法匹配）
std::string StripBracketsAndSpace(const std::string& t) {
    static const std::vector<std::string> kPats = {
        "【", "】", "〔", "〕", "「", "」", "《", "》", "〖", "〗", "（", "）", "〈", "〉", "［", "］",
        "[", "]", "(", ")", "{", "}", "<", ">", "|", " ", "　", "：", ":", "，", ",", "、", "。", "."
    };
    std::string out = t;
    for (const auto& p : kPats) {
        size_t pos = 0;
        while ((pos = out.find(p, pos)) != std::string::npos) out.erase(pos, p.size());
    }
    return out;
}

struct DigitStream {
    std::string digits;
    std::vector<char> nextChar;   // 每个数字后紧跟的原始字符
};

DigitStream BuildDigitStream(const std::string& s) {
    DigitStream d;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            d.digits.push_back(c);
            d.nextChar.push_back(i + 1 < s.size() ? s[i + 1] : '\0');
        }
    }
    return d;
}

struct CoordGuess {
    bool ok = false;
    int map = 0, x = 0, y = 0;
    double score = -1e18;
    std::string matched;
};

// 结构打分：给定数字流中的起点与 X/Y 位数，评估"这像不像一对坐标"
static bool StructScore(const DigitStream& ds, size_t base, int lx, int ly,
                        double& outScore, int& outX, int& outY) {
    const std::string& D = ds.digits;
    if (base + lx + ly > D.size()) return false;
    long long x = 0, y = 0;
    for (int i = 0; i < lx; ++i) x = x * 10 + (D[base + i] - '0');
    for (int i = 0; i < ly; ++i) y = y * 10 + (D[base + lx + i] - '0');
    if (x < 500 || x > 400000 || y < 500 || y > 400000) return false;

    double sc = 0;
    char c = (base + lx - 1 < ds.nextChar.size()) ? ds.nextChar[base + lx - 1] : '\0';
    if (c == ',' || c == '.') sc += 40;         // 标准分隔符
    else if (c == ' ') sc += 14;                // 被识别成空格
    else if (c == '\0') sc += 4;
    else sc -= 12;                              // 直接粘连了下一个数字（多半位数切错了）
    if (lx == 5 && ly == 5) sc += 26;           // 剑网3坐标基本固定 5 位
    else if (lx == ly) sc += 12;
    else if (std::abs(lx - ly) >= 2) sc -= 20;
    if (x < 10000) sc -= 14;
    if (y < 10000) sc -= 14;
    outScore = sc;
    outX = (int)x;
    outY = (int)y;
    return true;
}

// 打分式解析：优先用 [地图号] 锚定；若地图号被误读，则退化到"最接近预测位置"的候选。
// 能免疫以下常见 OCR 噪声：']'→'1'、逗号丢失、"22396,44372" 粘成 "2239644372"、中文标点等。
CoordGuess ParseCoordScored(const std::vector<OcrItem>& items, int expectMap,
                            bool hasPred, double predX, double predY) {
    std::string joined;
    for (const auto& it : items) {
        joined += NormalizeText(it.text);
        joined += " ";
    }
    DigitStream ds = BuildDigitStream(joined);
    const std::string& D = ds.digits;
    CoordGuess best;
    const double predMax = 3200.0;
    std::string mapStr = std::to_string(expectMap);

    // ---- 阶段 1：地图号锚定 ----
    if (expectMap > 0) {
        std::vector<std::pair<size_t, size_t>> anchors;  // (地图号起始位置, -)
        size_t p = 0;
        while ((p = D.find(mapStr, p)) != std::string::npos) {
            anchors.push_back({p, 0});
            ++p;
        }
        for (auto& an : anchors) {
            size_t afterMap = an.first + mapStr.size();
            for (int skip = 0; skip <= 1; ++skip) {   // skip=1 处理 ']' 被识别成 '1'
                size_t base = afterMap + skip;
                for (int lx = 3; lx <= 6; ++lx) {
                    for (int ly = 3; ly <= 6; ++ly) {
                        double sc = 0;
                        int x = 0, y = 0;
                        if (!StructScore(ds, base, lx, ly, sc, x, y)) continue;
                        sc += (skip == 0) ? 8 : 6;
                        if (hasPred) {
                            double dist = std::hypot(x - predX, y - predY);
                            sc -= dist * 0.05;
                            if (dist > predMax) sc -= 80;
                        }
                        if (sc > best.score) {
                            best.ok = true;
                            best.score = sc;
                            best.map = expectMap;
                            best.x = x;
                            best.y = y;
                            best.matched = D.substr(an.first, 26);
                        }
                    }
                }
            }
        }
        // 能匹配到 [出生地图号 + 一串>6位数字] 本身就极不可能偶然出现，故锚定成功即采信；
        // 结构分只用于在多个候选里排序，不再用作硬门槛。
        if (best.ok && best.score >= -60.0) return best;
        best = CoordGuess();
    }

    // ---- 阶段 2：无地图号，只用"预测位置"约束 ----
    if (hasPred) {
        for (size_t base = 0; base < D.size(); ++base) {
            for (int lx = 3; lx <= 6; ++lx) {
                for (int ly = 3; ly <= 6; ++ly) {
                    double sc = 0;
                    int x = 0, y = 0;
                    if (!StructScore(ds, base, lx, ly, sc, x, y)) continue;
                    double dist = std::hypot(x - predX, y - predY);
                    if (dist > predMax) continue;
                    sc -= dist * 0.05;
                    if (sc > best.score) {
                        best.ok = true;
                        best.score = sc;
                        best.map = expectMap;
                        best.x = x;
                        best.y = y;
                        best.matched = D.substr(base, 26);
                    }
                }
            }
        }
    }
    return best;
}

// ==================== 游戏窗口 + 坐标条 ROI ====================
struct WndFind {
    HWND best = nullptr;
    LONG area = 0;
};

BOOL CALLBACK EnumProc(HWND h, LPARAM lp) {
    if (!IsWindowVisible(h)) return TRUE;
    if (GetWindow(h, GW_OWNER)) return TRUE;
    wchar_t t[256] = {0}, c[256] = {0};
    GetWindowTextW(h, t, 255);
    GetClassNameW(h, c, 255);
    std::wstring ts(t), cs(c);
    bool hit = ts.find(L"剑网3") != std::wstring::npos ||
               ts.find(L"剑侠情缘") != std::wstring::npos ||
               ts.find(L"JX3") != std::wstring::npos ||
               cs.find(L"JX3") != std::wstring::npos;
    if (!hit) return TRUE;
    RECT rc;
    if (!GetClientRect(h, &rc)) return TRUE;
    LONG area = (rc.right - rc.left) * (rc.bottom - rc.top);
    WndFind* f = (WndFind*)lp;
    if (area > f->area) {
        f->area = area;
        f->best = h;
    }
    return TRUE;
}

struct LocSample {
    bool valid = false;
    bool fresh = false;
    int map = 0, x = 0, y = 0;
    double ageSec = 0.0;
    double ocrMs = 0.0;
    size_t items = 0;
    std::string raw;
};

class Locator {
public:
    void Init(OcrEngine* e, ScreenGrabber* g, const AppConfig& cfg) {
        ocr_ = e;
        grab_ = g;
        cfg_ = cfg;
        RefreshWindow();
    }
    void Reset() { have_ = false; fails_ = 0; suspCount_ = 0; roiValid_ = false; }

    bool WindowFound() const { return hwnd_ != nullptr; }
    RECT Client() const { return client_; }
    bool Have() const { return have_; }

    void RefreshWindow() {
        WndFind f;
        EnumWindows(EnumProc, (LPARAM)&f);
        hwnd_ = f.best;
        if (hwnd_) {
            RECT rc;
            if (GetClientRect(hwnd_, &rc)) {
                POINT a = {rc.left, rc.top}, b = {rc.right, rc.bottom};
                ClientToScreen(hwnd_, &a);
                ClientToScreen(hwnd_, &b);
                RECT s = {a.x, a.y, b.x, b.y};
                if (s.right - s.left > 200 && s.bottom - s.top > 200) {
                    client_ = s;
                    return;
                }
            }
            hwnd_ = nullptr;
        }
        int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
        client_ = {0, 0, w, h};
    }

    // 自动定位顶部坐标条 ROI（用若干候选裁剪 + 检测框回推）
    bool AutoLocateRoi(bool verbose) {
        RefreshWindow();
        int W = client_.right - client_.left;
        int H = client_.bottom - client_.top;

        struct Cand { double fx0, fx1, fy0, fy1; };
        // 依次尝试：常用中间带 / 更宽 / 更窄 / 整条顶栏
        Cand cands[] = {
            {0.20, 0.68, 0.008, 0.040},
            {0.10, 0.80, 0.006, 0.042},
            {0.30, 0.62, 0.010, 0.038},
            {0.02, 0.95, 0.004, 0.045},
            {0.55, 0.95, 0.008, 0.045},
        };

        for (int ci = 0; ci < 5; ++ci) {
            RECT r;
            r.left = client_.left + (LONG)std::lround(W * cands[ci].fx0);
            r.right = client_.left + (LONG)std::lround(W * cands[ci].fx1);
            r.top = client_.top + (LONG)std::lround(H * cands[ci].fy0);
            r.bottom = client_.top + (LONG)std::lround(H * cands[ci].fy1);
            int cw = r.right - r.left, ch = r.bottom - r.top;
            if (cw < 200 || ch < 16) continue;

            double scale = 190.0 / (double)ch;
            scale = std::max(1.0, std::min(scale, 6.0));
            if (cw * scale > 2600) scale = 2600.0 / (double)cw;
            if (scale < 1.0) scale = 1.0;

            std::string b64;
            int ow = 0, oh = 0;
            if (!grab_->Capture(r, scale, false, cfg_.jpeg_quality, b64, ow, oh)) continue;

            OcrResult res;
            if (!ocr_->Scan(b64, res)) continue;

            CoordGuess g = ParseCoordScored(res.items, cfg_.map_id, false, 0, 0);
            if (!g.ok) {
                if (verbose) {
                    std::string dbg;
                    for (auto& it : res.items) dbg += "[" + it.text + "] ";
                    std::printf("    候选#%d %dx%d 缩放%.2f 未解析 -> %s\n", ci + 1, cw, ch, scale, dbg.c_str());
                }
                continue;
            }

            // 实测：直接用该候选带作为 ROI 最稳（检测框回推会把高度拉大，反而识别不出来）
            RECT roi = r;
            // 左右留 2% 余量、上下补 20% 余量，防止笔画被切
            LONG padX = std::max<LONG>(2, (LONG)std::lround((roi.right - roi.left) * 0.02));
            LONG padY = std::max<LONG>(2, (LONG)std::lround((roi.bottom - roi.top) * 0.20));
            roi.left = std::max(roi.left - padX, client_.left);
            roi.right = std::min(roi.right + padX, client_.right);
            roi.top = std::max(roi.top - padY, client_.top);
            roi.bottom = std::min(roi.bottom + padY, client_.bottom);

            // 连续验证 2 帧，确认这个 ROI 稳定可读
            {
                RECT saved = roi_;
                roi_ = roi;
                bool ok = true;
                double ms = 0;
                size_t n = 0;
                CoordGuess gv;
                for (int vf = 0; vf < 2; ++vf) {
                    if (!ProbeRoi(roi_, false, 0, 0, gv, ms, n)) { ok = false; break; }
                }
                roi_ = saved;
                if (!ok) {
                    if (verbose)
                        std::printf("    候选#%d 首帧可读但复读失败(%zu处文字)，换下一个候选\n", ci + 1, n);
                    continue;
                }
            }

            roi_ = roi;
            roiValid_ = true;
            if (verbose) {
                std::printf("    ✅ 坐标条已锁定: 屏幕区域 (%ld,%ld)-(%ld,%ld) 大小 %ldx%ld\n",
                            roi.left, roi.top, roi.right, roi.bottom,
                            roi.right - roi.left, roi.bottom - roi.top);
                std::printf("       首帧读数 (%d, %d) 命中串: %s (候选#%d)\n", g.x, g.y, g.matched.c_str(), ci + 1);
            }
            // 固化首帧坐标
            have_ = true;
            lastX_ = g.x;
            lastY_ = g.y;
            lastMap_ = g.map;
            lastT_ = NowSec();
            return true;
        }
        roiValid_ = false;
        return false;
    }

    // 对指定 ROI 做一次识别（含 1.6 倍外扩兜底），成功则返回解析结果
    bool ProbeRoi(const RECT& roi, bool hasPred, double px, double py,
                  CoordGuess& out, double& ocrMs, size_t& items) {
        for (int attempt = 0; attempt < 2; ++attempt) {
            RECT r = roi;
            if (attempt == 1) {
                LONG ex = (r.right - r.left) / 3, ey = std::max<LONG>(4, (r.bottom - r.top) / 2);
                r.left = std::max(client_.left, r.left - ex);
                r.right = std::min(client_.right, r.right + ex);
                r.top = std::max(client_.top, r.top - ey);
                r.bottom = std::min(client_.bottom, r.bottom + ey);
            }
            int cw = r.right - r.left, ch = r.bottom - r.top;
            if (cw < 40 || ch < 8) continue;
            double scale = 190.0 / (double)ch;
            scale = std::max(1.0, std::min(scale, 8.0));
            if (cw * scale > 2600) scale = 2600.0 / (double)cw;
            if (scale < 1.0) scale = 1.0;

            std::string b64;
            int ow = 0, oh = 0;
            if (!grab_->Capture(r, scale, false, cfg_.jpeg_quality, b64, ow, oh)) continue;
            OcrResult res;
            if (!ocr_->Scan(b64, res)) continue;
            ocrMs = res.ms;
            items = res.items.size();
            CoordGuess g = ParseCoordScored(res.items, cfg_.map_id, hasPred, px, py);
            if (g.ok) {
                out = g;
                return true;
            }
        }
        return false;
    }

    LocSample Read(double vx, double vy, double jumpTol, bool allowFull, bool verbose,
                   bool* outFresh = nullptr, double* outMs = nullptr) {
        LocSample s;
        double t0 = NowSec();

        if (!roiValid_) {
            if (!AutoLocateRoi(verbose)) {
                ++fails_;
                Fallback(s, verbose);
                return s;
            }
        }

        bool got = false;
        CoordGuess g;
        bool hasPred = have_;
        double dtPred = hasPred ? std::max(0.0, NowSec() - lastT_) : 0.0;
        double px = lastX_ + vx * dtPred, py = lastY_ + vy * dtPred;

        double ms = 0;
        size_t n = 0;
        if (ProbeRoi(roi_, hasPred, px, py, g, ms, n)) {
            s.ocrMs = ms;
            s.items = n;
            if (Plausible(g.x, g.y, vx, vy, jumpTol, g.map)) got = true;
        }

        if (!got && allowFull) {
            // 全屏兜底（缩小到 900px 宽再识别，含顶部坐标条）
            std::string b64;
            int ow = 0, oh = 0;
            int W = client_.right - client_.left, H = client_.bottom - client_.top;
            int longSide = std::max(W, H);
            double scale = longSide > 900 ? 900.0 / (double)longSide : 1.0;
            if (grab_->Capture(client_, scale, false, cfg_.jpeg_quality, b64, ow, oh)) {
                OcrResult r2;
                if (ocr_->Scan(b64, r2)) {
                    s.ocrMs = r2.ms;
                    s.items = r2.items.size();
                    bool hasPred = have_;
                    double dtPred = hasPred ? std::max(0.0, NowSec() - lastT_) : 0.0;
                    CoordGuess g2 = ParseCoordScored(r2.items, cfg_.map_id, hasPred,
                                                     lastX_ + vx * dtPred, lastY_ + vy * dtPred);
                    if (g2.ok && Plausible(g2.x, g2.y, vx, vy, jumpTol, g2.map)) {
                        g = g2;
                        got = true;
                    }
                }
            }
        }

        if (outFresh) *outFresh = got;
        if (outMs) *outMs = s.ocrMs;
        if (got) {
            have_ = true;
            lastX_ = g.x;
            lastY_ = g.y;
            lastMap_ = g.map;
            lastT_ = NowSec();
            fails_ = 0;
            s.valid = true;
            s.fresh = true;
            s.map = g.map;
            s.x = g.x;
            s.y = g.y;
            s.ageSec = s.ocrMs / 1000.0;   // 坐标对应截屏瞬间，补上识别耗时
            s.raw = g.matched;
            return s;
        }
        ++fails_;
        Fallback(s, verbose);
        return s;
    }

private:
    void Fallback(LocSample& s, bool verbose) {
        if (have_) {
            s.valid = true;
            s.fresh = false;
            s.map = lastMap_;
            s.x = lastX_;
            s.y = lastY_;
            s.ageSec = NowSec() - lastT_;
        }
        if (verbose && fails_ % 5 == 1) {
            std::printf("  [坐标暂缺] 本帧未解析出坐标(已连续%d帧)，用推算位置(上帧%.1fs前)\n", fails_, s.ageSec);
        }
        // 连续失败太多 -> 重新标定坐标条
        if (fails_ >= 12 && roiValid_) {
            if (verbose) std::cout << "  [重新定位] 连续多帧读不到坐标，重新搜索顶部坐标条...\n";
            roiValid_ = false;
            fails_ = 0;
        }
    }

    bool Plausible(int x, int y, double vx, double vy, double jumpTol, int map) {
        if (x < 500 || x > 400000 || y < 500 || y > 400000) return false;
        if (!have_) return true;
        double dt = std::max(0.0, NowSec() - lastT_);
        double px = lastX_ + vx * dt, py = lastY_ + vy * dt;
        double dist = std::hypot(x - px, y - py);
        if (dist <= jumpTol) return true;
        if (suspCount_ > 0 && std::hypot(x - suspX_, y - suspY_) <= 500) {
            suspCount_ = 0;
            return true;
        }
        suspX_ = x;
        suspY_ = y;
        suspCount_ = 1;
        return false;
    }

    OcrEngine* ocr_ = nullptr;
    ScreenGrabber* grab_ = nullptr;
    AppConfig cfg_;
    HWND hwnd_ = nullptr;
    RECT client_ = {0, 0, 0, 0};
    RECT roi_ = {0, 0, 0, 0};
    bool roiValid_ = false;
    bool have_ = false;
    int lastMap_ = 0, lastX_ = 0, lastY_ = 0;
    double lastT_ = 0.0;
    int fails_ = 0;
    int suspCount_ = 0, suspX_ = 0, suspY_ = 0;
};

// ==================== 导航 ====================
struct Calibration {
    double fx = 0, fy = 0;
    double rx = 0, ry = 0;
    double speed_v = 0;
};

struct Plan {
    double tF = 0, tR = 0;
    std::set<char> diag;
    double diagSec = 0;
    std::set<char> straight;
    double straightSec = 0;
    double Total() const { return diagSec + straightSec; }
};

void CheckAbort(KeyController& kc) {
    if (g_stopRequested || EmergencyPressed()) {
        g_stopRequested = true;
        kc.ReleaseAll();
        throw StopRequested();
    }
}

// 前置声明：Wait/Tick 里要驱动连发宏
class MacroEngine;
MacroEngine* g_macro = nullptr;
void MacroTick(bool allow = true);

void Wait(double sec, KeyController& kc, bool refresh = false) {
    double end = NowSec() + std::max(0.0, sec);
    double next = NowSec() + 0.05;
    while (true) {
        CheckAbort(kc);
        MacroTick();
        double now = NowSec();
        double rem = end - now;
        if (rem <= 0.0) break;
        if (refresh && !kc.Held().empty() && now >= next) {
            kc.Refresh();
            next = now + 0.05;
        }
        Sleep((DWORD)std::min(15.0, std::max(1.0, rem * 1000.0)));
    }
}

Plan BuildPlan(const Calibration& cal, double cx, double cy, int tx, int ty) {
    double dx = tx - cx, dy = ty - cy;
    double v2 = cal.speed_v * cal.speed_v;
    Plan p;
    p.tF = (dx * cal.fx + dy * cal.fy) / v2;
    p.tR = (dx * cal.rx + dy * cal.ry) / v2;

    char fb = p.tF >= 0 ? 'W' : 'S';
    char lr = p.tR >= 0 ? 'D' : 'A';
    double aF = std::abs(p.tF), aR = std::abs(p.tR);
    double tMin = std::min(aF, aR);
    p.diagSec = tMin * 1.41421356237;
    if (tMin > 0.03) p.diag = {fb, lr};
    p.straightSec = std::abs(aF - aR);
    if (p.straightSec > 0.03) p.straight = {(aF >= aR) ? fb : lr};
    return p;
}

std::string KeysStr(const std::set<char>& k) {
    if (k.empty()) return "停";
    std::string s;
    for (char c : k) {
        if (!s.empty()) s += "+";
        s.push_back(c);
    }
    return s;
}

Calibration Calibrate(OcrEngine& ocr, ScreenGrabber& grab, KeyController& kc,
                      AppConfig& cfg, Locator& loc) {
    std::cout << "\n================ [步骤 1：定位屏幕坐标条 / 标定镜头与移速] ================\n";
    std::cout << "  前台窗口: 【" << FgTitleUtf8() << "】\n";

    loc.Reset();
    if (!loc.AutoLocateRoi(true)) {
        kc.ReleaseAll();
        std::cerr << "\n[失败] 无法在屏幕顶部识别到 [地图号]X,Y 坐标文字。\n"
                  << "  请检查：1) 游戏窗口没有被遮挡；2) 顶部信息条（含 [803]坐标）处于显示状态；\n"
                  << "           3) 分辨率缩放不要过大（Windows 显示设置 100%~150% 最佳）。\n";
        kc.ReleaseAll();
        throw StopRequested();
    }
    LocSample s0;
    for (int i = 0; i < 15; ++i) {
        CheckAbort(kc);
        s0 = loc.Read(0, 0, 1e9, true, false);
        if (s0.valid && s0.fresh) break;
        Wait(0.12, kc);
    }
    std::printf("  起始坐标: (%d, %d) [地图 %d | 识别 %dms]\n", s0.x, s0.y, s0.map, (int)s0.ocrMs);

    // ---- W 标定 ----
    const double pw = 1.0;
    std::cout << "  -> 长按 [W] 1 秒，测量镜头前进方向与移速...\n";
    kc.SetKeys({'W'});
    double t0 = NowSec();
    Wait(pw, kc, true);
    kc.ReleaseAll();
    double holdW = NowSec() - t0;
    Wait(0.15, kc);

    LocSample s1;
    for (int i = 0; i < 15; ++i) {
        CheckAbort(kc);
        s1 = loc.Read(0, 0, 1e9, true, false);
        if (s1.valid && s1.fresh) break;
        Wait(0.12, kc);
    }
    double fx = (s1.x - s0.x) / holdW;
    double fy = (s1.y - s0.y) / holdW;
    double V = std::hypot(fx, fy);

    if (!s1.fresh || V < 20.0) {
        kc.ReleaseAll();
        Beep(350, 320);
        std::cerr << "\n[错误] 按 W 后坐标没有明显变化: (" << s0.x << "," << s0.y << ") -> ("
                  << s1.x << "," << s1.y << ")\n";
        if (!kc.Ready()) {
            std::cerr << "  ❌ 未启用 Interception 驱动，游戏会屏蔽虚拟按键。请运行 Drivers 里的安装脚本并重启。\n";
        } else {
            std::cerr << "  Interception 驱动已就绪，请检查：\n"
                      << "   1. 角色前方是否顶住障碍（换个开阔位置再启动）；\n"
                      << "   2. 是否打开了聊天输入框（按 Esc 关闭）；\n"
                      << "   3. 游戏是否处于最前台。\n";
        }
        kc.ReleaseAll();
        throw StopRequested();
    }
    std::printf("  W 键实测: (%+.0f, %+.0f) 单位/秒 | 速度 %.1f 单位/秒\n", fx, fy, V);

    // ---- D 标定 ----
    std::cout << "  -> 轻按 [D] 0.5 秒，校验左右平移方向...\n";
    kc.SetKeys({'D'});
    double t1 = NowSec();
    Wait(0.5, kc, true);
    kc.ReleaseAll();
    double holdD = NowSec() - t1;
    Wait(0.15, kc);

    LocSample s2;
    for (int i = 0; i < 15; ++i) {
        CheckAbort(kc);
        s2 = loc.Read(0, 0, 1e9, true, false);
        if (s2.valid && s2.fresh) break;
        Wait(0.12, kc);
    }
    double dxm = (s2.x - s1.x) / holdD, dym = (s2.y - s1.y) / holdD;
    double magD = std::hypot(dxm, dym);

    Calibration cal;
    cal.fx = fx;
    cal.fy = fy;
    cal.speed_v = V;
    if (magD < V * 0.5) {
        cal.rx = fy;
        cal.ry = -fx;
        std::cout << "  ⚠️ D 键位移偏小(可能贴墙)，按几何正交关系推定右方向。\n";
    } else if (dxm * fy + dym * (-fx) >= 0) {
        cal.rx = fy;
        cal.ry = -fx;
    } else {
        cal.rx = -fy;
        cal.ry = fx;
    }
    double rl = std::hypot(cal.rx, cal.ry);
    if (rl > 1e-6) {
        cal.rx = cal.rx / rl * V;
        cal.ry = cal.ry / rl * V;
    }
    std::printf("  ✅ 标定完成 | V=%.1f | W:(%+.1f,%+.1f) D:(%+.1f,%+.1f)\n",
                V, cal.fx, cal.fy, cal.rx, cal.ry);
    std::cout << "=======================================================================\n\n";
    return cal;
}

void Navigate(const Waypoint& wp, Calibration& cal, AppConfig& cfg, OcrEngine& ocr,
              ScreenGrabber& grab, KeyController& kc, Locator& loc) {
    const double tolSec = cfg.tolerance_sec;
    const int tolUnits = (int)std::lround(tolSec * cal.speed_v);
    std::cout << "---> 前往 [" << wp.name << "] (" << wp.x << ", " << wp.y
              << ") 到达容差 ±" << tolUnits << " 单位\n";

    kc.ReleaseAll();
    Wait(0.10, kc);

    double jumpTol = std::max(600.0, cal.speed_v * 1.2);
    int staleFrames = 0;
    int stuckCount = 0;
    double stuckAccum = 0.0;
    double lastFreshT = 0.0;
    int lastFx = 0, lastFy = 0;
    double lastPrint = 0.0;

    while (true) {
        CheckAbort(kc);
        MacroTick();

        const std::set<char>& held = kc.Held();
        double vf = (held.count('W') ? 1.0 : 0.0) - (held.count('S') ? 1.0 : 0.0);
        double vr = (held.count('D') ? 1.0 : 0.0) - (held.count('A') ? 1.0 : 0.0);
        double mag = std::hypot(vf, vr);
        double vx = 0, vy = 0;
        if (mag > 0) {
            vf /= mag;
            vr /= mag;
            vx = vf * cal.fx + vr * cal.rx;
            vy = vf * cal.fy + vr * cal.ry;
        }

        LocSample s = loc.Read(vx, vy, jumpTol, true, true);

        if (!s.valid) {
            kc.ReleaseAll();
            if (++staleFrames > 50) {
                std::cerr << "[放弃] 长时间读不到坐标，结束本段。\n";
                return;
            }
            Wait(0.15, kc);
            continue;
        }
        if (!s.fresh) {
            staleFrames++;
            if (s.ageSec > 0.9 && !held.empty()) {
                kc.ReleaseAll();   // 推算也过期了，先停下等一帧
            }
            Wait(0.05, kc);
            continue;
        }
        staleFrames = 0;

        double estX = s.x + vx * s.ageSec;
        double estY = s.y + vy * s.ageSec;

        Plan plan = BuildPlan(cal, estX, estY, wp.x, wp.y);

        // ---- 速度自校准（用连续实测位移修正 V） ----
        double now = NowSec();
        if (!held.empty() && lastFreshT > 0) {
            double dt = now - lastFreshT;
            if (dt > 0.10 && dt < 1.2) {
                double mxv = (s.x - lastFx) / dt, myv = (s.y - lastFy) / dt;
                double expX = vx, expY = vy;
                double expLen = std::hypot(expX, expY);
                if (expLen > 1e-6) {
                    double measLen = std::hypot(mxv, myv);
                    double ratio = measLen / cal.speed_v;
                    // 方向一致性检查
                    double dotp = (mxv * expX + myv * expY) / (std::max(1e-6, measLen) * expLen);
                    if (dotp > 0.85 && ratio > 0.65 && ratio < 1.5 && std::abs(ratio - 1.0) > 0.05) {
                        double k = 1.0 + 0.25 * (ratio - 1.0);
                        cal.speed_v *= k;
                        cal.fx *= k; cal.fy *= k;
                        cal.rx *= k; cal.ry *= k;
                    }
                    // 卡住检测
                    if (measLen < cal.speed_v * 0.35) stuckAccum += dt;
                    else stuckAccum = 0.0;
                }
            }
        }
        if (!held.empty() || lastFreshT == 0.0) {
            lastFreshT = now;
            lastFx = s.x;
            lastFy = s.y;
        }

        if (stuckAccum > 0.9) {
            if (++stuckCount <= 4) {
                std::cout << "  [脱困] 坐标停滞，空格跳跃一次...\n";
                kc.TapSpace();
            } else {
                std::cout << "  [绕行] 多次被挡，先侧移 0.7 秒换条道...\n";
                kc.SetKeys({'D'});
                Wait(0.7, kc, true);
                kc.ReleaseAll();
                stuckCount = 0;
            }
            stuckAccum = 0.0;
            continue;
        }

        double rem = plan.Total();

        // ---- 到达 ----
        if (rem <= cfg.stop_margin_sec) {
            kc.ReleaseAll();
            Wait(0.12, kc);
            LocSample f = loc.Read(0, 0, std::max(400.0, cal.speed_v * 0.8), true, false);
            if (f.valid && f.fresh) {
                Plan p2 = BuildPlan(cal, f.x, f.y, wp.x, wp.y);
                if (p2.Total() <= tolSec) {
                    std::printf("  ✅ [到达 %s] 实测(%d, %d) 目标(%d, %d) 误差(%+d, %+d) | V=%.0f\n",
                                wp.name.c_str(), f.x, f.y, wp.x, wp.y, f.x - wp.x, f.y - wp.y,
                                cal.speed_v);
                    return;
                }
            }
            continue;
        }

        // ---- 步长控制：远处大步，近处点动 ----
        double budget;
        if (rem > 1.2) budget = std::min(rem - cfg.stop_margin_sec, cfg.max_hold_sec);
        else if (rem > 0.5) budget = std::min(rem - cfg.stop_margin_sec, 0.15);
        else budget = std::min(rem - cfg.stop_margin_sec, 0.09);
        if (budget < 0.04) budget = 0.04;

        if (now - lastPrint > 0.6) {
            lastPrint = now;
            std::printf("  [巡航] 实测(%d,%d) 推算(%.0f,%.0f) 斜[%s]%.2f+直[%s]%.2f 剩%.2fs | OCR %dms\n",
                        s.x, s.y, estX, estY,
                        KeysStr(plan.diag).c_str(), plan.diagSec,
                        KeysStr(plan.straight).c_str(), plan.straightSec, rem, (int)s.ocrMs);
        }

        if (!plan.diag.empty() && plan.diagSec > 0.02) {
            kc.SetKeys(plan.diag);
            double d = std::min(plan.diagSec, budget);
            budget -= d;
            Wait(d, kc, true);
        }
        if (budget > 0.02) {
            if (!plan.straight.empty()) {
                kc.SetKeys(plan.straight);
                Wait(budget, kc, true);
            } else {
                kc.ReleaseAll();
            }
        } else if (plan.diag.empty() && !plan.straight.empty()) {
            kc.SetKeys(plan.straight);
            Wait(budget, kc, true);
        }
    }
}

// ==================== 到站后动作步骤引擎 ====================
// 支持的步骤（写在 config.ini 的 [OnArrive] 段，用 | 分隔，可写多条）：
//   Wait 2.5              等待 2.5 秒
//   Key F1                按一下 F1（或 1..9 / SPACE / TAB / ENTER / ESC / A..Z ...）
//   Key F1 120            按住 F1 共 120 毫秒
//   KeyDown F1 / KeyUp F1 按下 / 抬起（组合键用：KeyDown SHIFT | Key 1 | KeyUp SHIFT）
//   Seq F1,F2,F3          依次按一串键，每个间隔 0.25 秒
//   MouseL 1880,1040      在屏幕坐标左键点一下（MouseR 为右键；MouseM 把鼠标移过去不点击）
//   WaitText 【万灵山庄】 6   等屏幕上出现该文字，最多等 6 秒（读到立刻继续）
//   Text 【万灵山庄】      纯日志/占位判断（不动作，仅在找到时打印），一般用 WaitText 即可
//   Beep                  响一声，便于你在外面时知道到站了

struct StepEngine {
    OcrEngine* ocr = nullptr;
    ScreenGrabber* grab = nullptr;
    KeyController* kc = nullptr;
    AppConfig* cfg = nullptr;
    Locator* loc = nullptr;

    // 全屏扫描一次，返回所有识别文本（缩放约 1000px 长边，约 0.3~0.6 秒）
    std::vector<std::string> ScanTexts(double* ocrMs = nullptr) {
        std::vector<std::string> texts;
        if (!ocr || !grab || !cfg) return texts;
        RECT r = loc ? loc->Client() : RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        int W = r.right - r.left, H = r.bottom - r.top;
        int longSide = std::max(W, H);
        double scale = longSide > 1000 ? 1000.0 / (double)longSide : 1.0;
        std::string b64;
        int ow = 0, oh = 0;
        if (!grab->Capture(r, scale, false, cfg->jpeg_quality, b64, ow, oh)) return texts;
        OcrResult res;
        if (!ocr->Scan(b64, res)) return texts;
        if (ocrMs) *ocrMs = res.ms;
        for (auto& it : res.items) texts.push_back(it.text);
        return texts;
    }

    // 文本匹配：去掉空格/括号后比较。两种写法都算命中：
    //   a) 屏幕文字里包含目标    b) 目标里包含屏幕文字（屏幕只显示了一部分）
    // 注意：不再做"逐字都出现即可"的模糊匹配，避免把无关文字认成目标。
    bool FindText(const std::vector<std::string>& texts, const std::string& target, std::string& hit) {
        std::string t = StripBracketsAndSpace(target);
        if (t.size() < 2) return false;
        for (auto& raw : texts) {
            std::string n = StripBracketsAndSpace(raw);
            if (n.empty()) continue;
            if (n.find(t) != std::string::npos) { hit = raw; return true; }
        }
        for (auto& raw : texts) {
            std::string n = StripBracketsAndSpace(raw);
            if (n.size() >= 2 && t.find(n) != std::string::npos) { hit = raw; return true; }
        }
        return false;
    }

    // 等待屏幕上出现指定文字（最多 maxSec 秒）
    bool WaitForText(const std::string& target, double maxSec, bool verbose) {
        double end = NowSec() + maxSec;
        int round = 0;
        while (NowSec() < end) {
            double ms = 0;
            auto texts = ScanTexts(&ms);
            std::string hit;
            if (FindText(texts, target, hit)) {
                if (verbose)
                    std::printf("      ✓ 屏幕已出现「%s」(命中: %s, 第%d次扫描 %dms)\n",
                                target.c_str(), hit.c_str(), round + 1, (int)ms);
                return true;
            }
            if (verbose && round == 0)
                std::printf("      … 等待屏幕出现「%s」\n", target.c_str());
            ++round;
            Sleep(120);
        }
        if (verbose) std::printf("      ✗ 等待「%s」超时(%.1fs)，继续下一步\n", target.c_str(), maxSec);
        return false;
    }

    void RunSteps(const std::vector<std::string>& steps, const std::string& where) {
        if (steps.empty()) return;
        std::printf("  ▸ 执行到站动作 (%s)，共 %zu 步\n", where.c_str(), steps.size());
        for (size_t i = 0; i < steps.size(); ++i) {
            CheckAbort(*kc);
            std::string line = steps[i];
            // 去掉行尾注释
            size_t hash = line.find('#');
            if (hash != std::string::npos) line = line.substr(0, hash);
            // 解析 "命令 参数"
            while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.erase(0, 1);
            while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) line.pop_back();
            if (line.empty()) continue;
            std::string cmd = line, arg;
            size_t sp = line.find_first_of(" \t");
            if (sp != std::string::npos) {
                cmd = line.substr(0, sp);
                arg = line.substr(sp + 1);
                while (!arg.empty() && (arg.front() == ' ' || arg.front() == '\t')) arg.erase(0, 1);
            }
            std::string lc = cmd;
            for (auto& c : lc) c = (char)tolower((unsigned char)c);

            std::printf("    [%zu/%zu] %s\n", i + 1, steps.size(), line.c_str());

            if (lc == "wait" || lc == "sleep" || lc == "delay") {
                double sec = arg.empty() ? 1.0 : atof(arg.c_str());
                Wait(std::max(0.0, sec), *kc);
            } else if (lc == "key" || lc == "tap" || lc == "press") {
                std::string k = arg;
                int hold = 60;
                size_t sp2 = arg.find_first_of(" \t");
                if (sp2 != std::string::npos) {
                    k = arg.substr(0, sp2);
                    hold = atoi(arg.c_str() + sp2 + 1);
                    if (hold < 20) hold = 20;
                }
                WORD vk = VkFromToken(k);
                if (!vk) {
                    std::printf("      ⚠ 无法识别的按键: %s\n", k.c_str());
                } else {
                    kc->TapVk(vk, hold);
                }
                Wait(0.10, *kc);
            } else if (lc == "keydown") {
                WORD vk = VkFromToken(arg);
                if (vk) {
                    UINT sc = MapVirtualKeyW(vk, 4);
                    if (!sc) sc = MapVirtualKeyW(vk, 0);
                    INPUT in = {0};
                    in.type = INPUT_KEYBOARD;
                    in.ki.wVk = vk;
                    in.ki.wScan = (WORD)(sc & 0xFF);
                    SendInput(1, &in, sizeof(INPUT));
                }
            } else if (lc == "keyup") {
                WORD vk = VkFromToken(arg);
                if (vk) {
                    UINT sc = MapVirtualKeyW(vk, 4);
                    if (!sc) sc = MapVirtualKeyW(vk, 0);
                    INPUT in = {0};
                    in.type = INPUT_KEYBOARD;
                    in.ki.wVk = vk;
                    in.ki.wScan = (WORD)(sc & 0xFF);
                    in.ki.dwFlags = KEYEVENTF_KEYUP;
                    SendInput(1, &in, sizeof(INPUT));
                }
            } else if (lc == "seq") {
                std::stringstream ss(arg);
                std::string item;
                while (std::getline(ss, item, ',')) {
                    while (!item.empty() && item.front() == ' ') item.erase(0, 1);
                    while (!item.empty() && item.back() == ' ') item.pop_back();
                    if (item.empty()) continue;
                    WORD vk = VkFromToken(item);
                    if (vk) kc->TapVk(vk, 60);
                    Wait(0.25, *kc);
                }
            } else if (lc == "mouse" || lc == "mouseleft" || lc == "mousel") {
                int x = cfg->clickX, y = cfg->clickY;
                if (arg.find(',') != std::string::npos)
                    sscanf(arg.c_str(), "%d,%d", &x, &y);
                kc->MouseClickAt(x, y, false);
                Wait(0.15, *kc);
            } else if (lc == "mouser" || lc == "mouseright") {
                int x = cfg->clickX, y = cfg->clickY;
                if (arg.find(',') != std::string::npos)
                    sscanf(arg.c_str(), "%d,%d", &x, &y);
                kc->MouseClickAt(x, y, true);
                Wait(0.15, *kc);
            } else if (lc == "mousem" || lc == "mousemove") {
                int x = cfg->clickX, y = cfg->clickY;
                if (arg.find(',') != std::string::npos)
                    sscanf(arg.c_str(), "%d,%d", &x, &y);
                SetCursorPos(x, y);
            } else if (lc == "waittext" || lc == "findtext" || lc == "text") {
                // "WaitText 文字 秒数"
                std::string target = arg;
                double sec = cfg->waitTextSec;
                size_t cut = std::string::npos;
                for (size_t k = arg.size(); k > 0; --k) {
                    char c = arg[k - 1];
                    if (c == ' ') {
                        std::string maybe = arg.substr(k);
                        bool num = !maybe.empty();
                        for (char cc : maybe)
                            if (!isdigit((unsigned char)cc) && cc != '.') num = false;
                        if (num) {
                            sec = atof(maybe.c_str());
                            target = arg.substr(0, k - 1);
                            cut = k;
                            break;
                        }
                    }
                }
                (void)cut;
                while (!target.empty() && target.back() == ' ') target.pop_back();
                WaitForText(target, sec, true);
            } else if (lc == "beep") {
                Beep(1000, 120);
            } else {
                std::printf("      ⚠ 未知步骤命令: %s\n", cmd.c_str());
            }
        }
    }
};

void MacroTick(bool allow) {
    if (!g_macro || !g_macro->Enabled()) return;
    g_macro->Tick(allow);
    g_macro->FlushHold();
}

// ==================== 目标文字监控（打怪结束后屏幕上的 "黑山羊【C】"） ====================
// 思路：到点后反复全屏识别（约 0.3~0.6s 一次），
//   ① 先等目标文字"出现"（说明怪已打完/任务已结算）
//   ② 再等它"消失"（消失后才出发去下一个点，避免还在战斗中就被拖走）
// 若一直不出现，则用超时兜底，保证流程不会卡死。
class GoalWatcher {
public:
    void Init(OcrEngine* e, ScreenGrabber* g, Locator* l, AppConfig* c) {
        ocr = e;
        grab = g;
        loc = l;
        cfg = c;
    }

    void SetProgress(const std::string& s) { progress_ = s; }
    const std::string& Progress() const { return progress_; }

    // 全屏扫描一次，返回是否看到了目标文字
    bool Seen(const std::string& goalText, bool& ok, double& ms, std::string& hit,
              std::vector<std::string>* allOut = nullptr) {
        ok = false;
        hit.clear();
        if (!ocr || !grab || !cfg) return false;
        RECT r = loc ? loc->Client() : RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        int W = r.right - r.left, H = r.bottom - r.top;
        int longSide = std::max(W, H);
        double scale = longSide > 1000 ? 1000.0 / (double)longSide : 1.0;
        std::string b64;
        int ow = 0, oh = 0;
        if (!grab->Capture(r, scale, false, cfg->jpeg_quality, b64, ow, oh)) return false;
        OcrResult res;
        if (!ocr->Scan(b64, res)) return false;
        ok = true;
        ms = res.ms;
        std::vector<std::string> all;
        for (auto& it : res.items) {
            all.push_back(it.text);
            if (allOut) allOut->push_back(it.text);
        }
        if (goalText.empty()) return false;
        std::string t = StripBracketsAndSpace(goalText);
        for (auto& raw : all) {
            std::string n = StripBracketsAndSpace(raw);
            if (n.size() >= 2 && (n.find(t) != std::string::npos || t.find(n) != std::string::npos)) {
                hit = raw;
                return true;
            }
        }
        return false;
    }

    // 返回 true = 正常走完（文字出现过并已消失）；false = 超时兜底
    // goneWaitSec: 检测到文字消失后，再等多少秒就出发（用这个代替"必须确认消失"）
    // 单点判定（周期性）：
    //   ⓪ 若此刻屏幕上已经有「黑山羊」（上一个点残留），先等它消失（最多 clearSec 秒）
    //   ① 等「黑山羊」出现        —— 出现 = 这个点的怪被打死了
    //   ② 等「黑山羊」消失        —— 消失 = 拾取/提示结束
    //   ③ 立刻返回（不再额外等待），调用方直接出发去下一个点
    // 文字存在时长 <= minVisibleSec 的瞬间闪动会被忽略（继续等下一次）。
    bool WaitKillCycle(const std::string& where, const std::string& goalText,
                       double appearSec, double clearSec, double goneSec,
                       double minVisibleSec, bool verbose = true) {
        double lastMs = 0;
        std::string hit;
        auto poll = [&](bool& ok) { bool v = Seen(goalText, ok, lastMs, hit); return v; };

        // ⓪ 清除残留：等到屏幕上看不到这行字
        {
            double t0 = NowSec();
            while (true) {
                if (g_stopRequested) throw StopRequested();
                MacroTick();
                bool ok = false;
                bool vis = poll(ok);
                if (ok && !vis) break;
                if (NowSec() - t0 > clearSec) {
                    if (verbose && ok && vis)
                        std::printf("      · 屏幕上仍有「%s」，等超时(%.0fs)，继续往下走\n",
                                    goalText.c_str(), clearSec);
                    break;
                }
                progress_ = "等待残留文字消失";
                Sleep(110);
            }
        }

        // ① 等出现
        double t1 = NowSec();
        while (true) {
            if (g_stopRequested) throw StopRequested();
            MacroTick();
            bool ok = false;
            bool vis = poll(ok);
            if (ok && vis) {
                if (verbose)
                    std::printf("      ✓ 检测到「%s」出现(命中: %s) 用时 %.0fs → 该点怪已死\n",
                                goalText.c_str(), hit.c_str(), NowSec() - t1);
                break;
            }
            double el = NowSec() - t1;
            progress_ = "等待「" + goalText + "」出现 " + std::to_string((int)el) + "s";
            if (verbose && el > 8 && el < 9)
                std::printf("      … 还没看到「%s」，继续等（当前 %dms/次扫描）\n",
                            goalText.c_str(), (int)lastMs);
            if (el > appearSec) {
                if (verbose)
                    std::printf("      ✗ %.0fs 没等到「%s」，按配置继续下一个点\n",
                                el, goalText.c_str());
                progress_.clear();
                return false;
            }
            Sleep(110);
        }

        // ② 等消失
        double t2 = NowSec();
        double appearMoment = t2;
        while (true) {
            if (g_stopRequested) throw StopRequested();
            MacroTick();
            bool ok = false;
            bool vis = poll(ok);
            double held = NowSec() - appearMoment;
            if (ok && !vis) {
                if (held >= minVisibleSec) {
                    if (verbose)
                        std::printf("      ✓ 「%s」已消失(存在 %.1fs)%s\n", goalText.c_str(), held,
                                    (cfg && cfg->text_gone_wait_sec > 0.05)
                                        ? " → 稍等片刻再走"
                                        : " → 立刻前往下一个点");
                    if (cfg && cfg->text_gone_wait_sec > 0.05) {
                        progress_ = "收尾等待";
                        Wait(cfg->text_gone_wait_sec, *nullptr_kc());
                    }
                    progress_.clear();
                    return true;
                }
                // 太短，视为闪烁，重新等下一次出现
                if (verbose)
                    std::printf("      · 只闪了 %.1fs(<%.1fs)，忽略，继续等下一次\n",
                                held, minVisibleSec);
                double t3 = NowSec();
                while (NowSec() - t3 < 30.0) {
                    if (g_stopRequested) throw StopRequested();
                    MacroTick();
                    bool ok2 = false;
                    bool vis2 = poll(ok2);
                    if (ok2 && vis2) { appearMoment = NowSec(); break; }
                    Sleep(110);
                }
                if (NowSec() - t3 >= 30.0) { progress_.clear(); return false; }
            }
            progress_ = "等待「" + goalText + "」消失 " + std::to_string((int)held) + "s";
            if (held > goneSec) {
                if (verbose)
                    std::printf("      ✗ 文字出现后 %.0fs 仍未消失，按配置继续\n", held);
                progress_.clear();
                return false;
            }
            Sleep(110);
        }
    }

    void SetKeyController(KeyController* k) { kc = k; }

private:
    KeyController* nullptr_kc() { return kc; }
    OcrEngine* ocr = nullptr;
    ScreenGrabber* grab = nullptr;
    Locator* loc = nullptr;
    AppConfig* cfg = nullptr;
    KeyController* kc = nullptr;
    std::string progress_;
};

// ==================== 刷怪循环监控器（联动刷新） ====================
// 用于识别"文字 出现→消失→约 20 秒→再出现→再消失"这种循环：
//   · 记录每一次"文字从无到有"和"从有到无"的时间戳
//   · 由调用方判断：本次消失是否构成"一次真正的击杀完成"
// 用法：到点后先等到第一次"出现"，之后就监控它的消失，
//       消失且满足最短存活时间 = 这一轮打完了 → 马上出发去下一个点（不等它再刷新）
class KillCycleMonitor {
public:
    void Reset() {
        state = Unknown;
        appearedAt = 0;
        disappearedAt = 0;
        lastSeen = 0;
        appearCount = 0;
        goneCount = 0;
    }

    enum State { Unknown, Visible, Gone };

    // 单次采样；返回状态是否发生了变化
    bool Update(bool visible, double nowSec) {
        State prev = state;
        if (state == Unknown) {
            state = visible ? Visible : Gone;
            if (visible) {
                appearedAt = nowSec;
                ++appearCount;
            } else {
                disappearedAt = nowSec;
                ++goneCount;
            }
            return true;
        }
        if (visible) {
            lastSeen = nowSec;
            if (state == Gone) {
                state = Visible;
                appearedAt = nowSec;
                ++appearCount;
                return true;
            }
        } else {
            if (state == Visible) {
                state = Gone;
                disappearedAt = nowSec;
                ++goneCount;
                return true;
            }
        }
        return false;
    }

    State state = Unknown;
    double appearedAt = 0;
    double disappearedAt = 0;
    double lastSeen = 0;
    int appearCount = 0;
    int goneCount = 0;
};

// ==================== 跟随状态检测 ====================
// 原理：完全不按任何移动键，静置 ~0.7 秒看坐标是否自己在变。
//   自己在动  -> 角色正被游戏的"自动跟随"拖着走（跟随中）
//   坐标不动  -> 未跟随，可以安全地自己控制移动
// 期间会暂停连发宏，避免手滑把跟随键再按一次导致跟随被取消。
class FollowDetector {
public:
    void Init(Locator* l, MacroEngine* m, AppConfig* c, KeyController* k) {
        loc = l; macro = m; cfg = c; kc = k;
    }

    // 进入"不该由我们再按跟随键"的状态
    void EnterFollowing() {
        following = true;
        if (macro) macro->SetPaused(true);
        followSince = NowSec();
        UiLog("      [跟随] 检测到角色正被自动跟随拖动 → 暂停连发，抵达后静置再判定\n");
        UiStatus("跟随中（被带跑）");
    }
    void LeaveFollowing() {
        if (!following) return;
        following = false;
        if (macro) macro->SetPaused(false);
        UiLog("      [跟随] 已确认不再被拖动 → 恢复连发，可以自行走位\n");
    }

    bool IsFollowing() const { return following; }

    // 核心：静置检测（probeSec 内不按任何键，观察坐标变化）
    bool Detect(double probeSec) {
        bool ok = false;
        double ms = 0;
        LocSample s0 = loc->Read(0, 0, 1e9, true, false, &ok, &ms);
        if (!ok || !s0.valid) return following;   // 读不到就保持原状态
        double t0 = NowSec();
        // 静置期间暂停宏，并且绝不按键
        if (macro) macro->SetPaused(true);
        while (NowSec() - t0 < probeSec) {
            if (g_stopRequested) throw StopRequested();
            Sleep(25);
        }
        bool ok2 = false;
        double ms2 = 0;
        LocSample s1 = loc->Read(0, 0, 1e9, true, false, &ok2, &ms2);
        if (!ok2 || !s1.valid) return following;

        double dt = NowSec() - t0;
        double moved = std::hypot((double)(s1.x - s0.x), (double)(s1.y - s0.y));
        double thr = std::max(20.0, followSpeed() * cfg->follow_moved_ratio * dt);
        bool nowFollowing = (moved > thr);
        UiLog("      [跟随判定] 静置 %.1fs 位移 %.0f 单位(阈值 %.0f) → %s\n",
              dt, moved, thr, nowFollowing ? "被拖动中(跟随)" : "未跟随，可自行移动");
        if (nowFollowing && !following) EnterFollowing();
        else if (!nowFollowing) LeaveFollowing();
        if (macro) macro->SetPaused(false);
        return following;
    }

    void SetSpeedHint(double v) { speedHint = v; }
    double followSpeed() const { return speedHint > 10 ? speedHint : 300.0; }

    // 在走位循环里调用：跟随中就直接返回 true（不要控制移动），否则做一次静置判定
    bool CheckBeforeMove(bool verbose = true) {
        if (!cfg->follow_key.empty()) {
            std::string t = cfg->follow_key;
            for (auto& c : t) c = (char)toupper((unsigned char)c);
            if (t == "OFF" || t == "NONE") return following;
        }
        if (following) return true;
        return Detect(cfg->follow_detect_sec);
    }

    // 跟随中被带跑时，等它停下来（坐标不再变化）再继续，同时保持暂停连发
    void WaitUntilStill(double maxSec) {
        double end = NowSec() + maxSec;
        int prevX = 0, prevY = 0;
        bool has = false;
        while (NowSec() < end) {
            if (g_stopRequested) throw StopRequested();
            bool ok = false;
            double ms = 0;
            LocSample s = loc->Read(0, 0, 1e9, true, false, &ok, &ms);
            if (!ok || !s.valid) { Sleep(120); continue; }
            if (has) {
                double moved = std::hypot((double)(s.x - prevX), (double)(s.y - prevY));
                if (moved < std::max(20.0, followSpeed() * 0.10)) {
                    UiLog("      [跟随] 已被带到目的地并停稳 (坐标 %d,%d)\n", s.x, s.y);
                    return;
                }
            }
            prevX = s.x;
            prevY = s.y;
            has = true;
            UiStatus("跟随移动中…");
            Sleep(150);
        }
        UiLog("      [跟随] 等待停稳超时(%.0fs)，按未跟随继续\n", maxSec);
        LeaveFollowing();
    }

private:
    Locator* loc = nullptr;
    MacroEngine* macro = nullptr;
    AppConfig* cfg = nullptr;
    KeyController* kc = nullptr;
    bool following = false;
    double followSince = 0;
    double speedHint = 300.0;
};

// ==================== 配置读取 ====================
// 读取某段里的 "Steps" 键，按 | 或换行切分成步骤
static std::vector<std::string> LoadStepList(const std::wstring& ini, const wchar_t* section) {
    std::vector<std::string> out;
    std::vector<wchar_t> buf(8192, 0);
    GetPrivateProfileStringW(section, L"Steps", L"", buf.data(), (DWORD)buf.size(), ini.c_str());
    std::string all = WideToUtf8(std::wstring(buf.data()));
    if (all.empty()) return out;
    std::string cur;
    for (size_t i = 0; i < all.size(); ++i) {
        char c = all[i];
        if (c == '|' || c == '\n') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else if (c != '\r') {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    for (auto& t : out) {
        while (!t.empty() && (t.front() == ' ' || t.front() == '\t')) t.erase(0, 1);
        while (!t.empty() && (t.back() == ' ' || t.back() == '\t')) t.pop_back();
    }
    out.erase(std::remove(out.begin(), out.end(), std::string()), out.end());
    return out;
}

static double ReadDouble(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, double def) {
    wchar_t b[64] = {0};
    GetPrivateProfileStringW(sec, key, L"", b, 64, ini.c_str());
    if (b[0] == 0) return def;
    return _wtof(b);
}

// 逐点读取 [PointA]/[PointB]/[PointC]/[PointA2]
static void LoadPoints(const std::wstring& ini, AppConfig& cfg) {
    cfg.points.clear();
    struct Def { const wchar_t* sec; const char* name; int dx, dy; const std::vector<std::string>* legacy; };
    Def defs[4] = {
        {L"PointA", "A", cfg.ax, cfg.ay, &cfg.actA},
        {L"PointB", "B", cfg.bx, cfg.by, &cfg.actB},
        {L"PointC", "C", cfg.cx, cfg.cy, &cfg.actC},
        {L"PointA2", "回A", cfg.ax, cfg.ay, &cfg.actA2},
    };
    for (auto& d : defs) {
        PointCfg p;
        p.x = GetPrivateProfileIntW(d.sec, L"X", d.dx, ini.c_str());
        p.y = GetPrivateProfileIntW(d.sec, L"Y", d.dy, ini.c_str());
        // 名字支持中文（Name=）
        {
            std::vector<wchar_t> nb(256, 0);
            GetPrivateProfileStringW(d.sec, L"Name", Utf8ToWide(d.name).c_str(), nb.data(),
                                     (DWORD)nb.size(), ini.c_str());
            p.name = WideToUtf8(std::wstring(nb.data()));
            if (p.name.empty()) p.name = d.name;
        }
        {
            std::vector<wchar_t> gb(256, 0);
            GetPrivateProfileStringW(d.sec, L"GoalText", L"", gb.data(), (DWORD)gb.size(), ini.c_str());
            p.goal_text = WideToUtf8(std::wstring(gb.data()));
        }
        p.appear_timeout = ReadDouble(ini, d.sec, L"AppearTimeout", -1);
        p.gone_timeout = ReadDouble(ini, d.sec, L"GoneTimeout", -1);
        p.extra_stay = ReadDouble(ini, d.sec, L"ExtraStay", -1);
        p.pre_wait = ReadDouble(ini, d.sec, L"PreWait", -1);
        p.gone_wait = ReadDouble(ini, d.sec, L"TextGoneWait", -1);
        p.min_visible = ReadDouble(ini, d.sec, L"MinVisibleSec", -1);
        p.steps = LoadStepList(ini, d.sec);
        if (p.steps.empty() && d.legacy) p.steps = *d.legacy;
        cfg.points.push_back(p);
    }
}

void LoadConfig(const std::wstring& exeDir, AppConfig& cfg) {
    std::wstring ini = exeDir + L"\\config.ini";
    if (!PathFileExistsW(ini.c_str())) return;
    cfg.ax = GetPrivateProfileIntW(L"Route", L"A_X", cfg.ax, ini.c_str());
    cfg.ay = GetPrivateProfileIntW(L"Route", L"A_Y", cfg.ay, ini.c_str());
    cfg.bx = GetPrivateProfileIntW(L"Route", L"B_X", cfg.bx, ini.c_str());
    cfg.by = GetPrivateProfileIntW(L"Route", L"B_Y", cfg.by, ini.c_str());
    cfg.cx = GetPrivateProfileIntW(L"Route", L"C_X", cfg.cx, ini.c_str());
    cfg.cy = GetPrivateProfileIntW(L"Route", L"C_Y", cfg.cy, ini.c_str());

    wchar_t b[128] = {0};
    GetPrivateProfileStringW(L"Settings", L"StaySeconds", L"5.0", b, 128, ini.c_str());
    cfg.stay_seconds = _wtof(b);
    GetPrivateProfileStringW(L"Settings", L"ToleranceSec", L"0.22", b, 128, ini.c_str());
    cfg.tolerance_sec = _wtof(b);
    GetPrivateProfileStringW(L"Settings", L"MaxHoldSec", L"0.28", b, 128, ini.c_str());
    cfg.max_hold_sec = _wtof(b);
    cfg.map_id = GetPrivateProfileIntW(L"Settings", L"MapId", cfg.map_id, ini.c_str());
    cfg.jpeg_quality = GetPrivateProfileIntW(L"Settings", L"JpegQuality", cfg.jpeg_quality, ini.c_str());
    cfg.interception_device = GetPrivateProfileIntW(L"Settings", L"InterceptionDevice", cfg.interception_device, ini.c_str());
    GetPrivateProfileStringW(L"Settings", L"StartHotkey", L"~", b, 128, ini.c_str());
    if (std::wstring(b) == L"~" || std::wstring(b) == L"～" || std::wstring(b) == L"`")
        cfg.start_vk = VK_OEM_3;
    else
        cfg.start_vk = ParseHotkey(b, VK_OEM_3);

    {
        std::vector<wchar_t> mb(512, 0);
        GetPrivateProfileStringW(L"Settings", L"MacroKeys", L"C,0", mb.data(), (DWORD)mb.size(), ini.c_str());
        cfg.macro_keys = WideToUtf8(std::wstring(mb.data()));
        cfg.macro_interval_ms = GetPrivateProfileIntW(L"Settings", L"MacroIntervalMs", 200, ini.c_str());
        cfg.macro_press_ms = GetPrivateProfileIntW(L"Settings", L"MacroPressMs", 60, ini.c_str());
        cfg.macro_while_navigating = GetPrivateProfileIntW(L"Settings", L"MacroWhileNavigating", 1, ini.c_str()) != 0;

        GetPrivateProfileStringW(L"Settings", L"GoalText", L"黑山羊", mb.data(), (DWORD)mb.size(), ini.c_str());
        cfg.goal_text = WideToUtf8(std::wstring(mb.data()));

        GetPrivateProfileStringW(L"Settings", L"GoalAppearTimeout", L"40", b, 128, ini.c_str());
        cfg.goal_appear_timeout = _wtof(b);
        GetPrivateProfileStringW(L"Settings", L"GoalGoneTimeout", L"45", b, 128, ini.c_str());
        cfg.goal_gone_timeout = _wtof(b);
        cfg.goal_gone_confirm_ms = GetPrivateProfileIntW(L"Settings", L"GoalGoneConfirmMs", 350, ini.c_str());
        GetPrivateProfileStringW(L"Settings", L"GoalExtraStay", L"0.5", b, 128, ini.c_str());
        cfg.goal_extra_stay = _wtof(b);
        cfg.continue_if_no_text = GetPrivateProfileIntW(L"Settings", L"ContinueIfNoText", 1, ini.c_str()) != 0;
        cfg.loop_count = GetPrivateProfileIntW(L"Settings", L"LoopCount", 0, ini.c_str());
        {
            std::vector<wchar_t> fb(64, 0);
            GetPrivateProfileStringW(L"Settings", L"FollowKey", L"0", fb.data(), (DWORD)fb.size(), ini.c_str());
            cfg.follow_key = WideToUtf8(std::wstring(fb.data()));
        }
        cfg.follow_detect_sec = ReadDouble(ini, L"Settings", L"FollowDetectSec", 0.70);
        cfg.follow_moved_ratio = ReadDouble(ini, L"Settings", L"FollowMovedRatio", 0.28);
        cfg.follow_nav_interval_ms = GetPrivateProfileIntW(L"Settings", L"FollowNavIntervalMs", 900, ini.c_str());
        cfg.macro_resume_delay_ms = GetPrivateProfileIntW(L"Settings", L"MacroResumeDelayMs", 600, ini.c_str());
        cfg.text_gone_wait_sec = ReadDouble(ini, L"Settings", L"TextGoneWaitSec", 0.0);
        cfg.min_visible_sec = ReadDouble(ini, L"Settings", L"MinVisibleSec", 1.0);
        cfg.start_at_first_point = GetPrivateProfileIntW(L"Settings", L"StartAtFirstPoint", 1, ini.c_str()) != 0;
        if (cfg.loop_count < 0) cfg.loop_count = 0;
    }

    cfg.clickX = GetPrivateProfileIntW(L"Settings", L"ClickX", cfg.clickX, ini.c_str());
    cfg.clickY = GetPrivateProfileIntW(L"Settings", L"ClickY", cfg.clickY, ini.c_str());
    GetPrivateProfileStringW(L"Settings", L"WaitTextSec", L"8.0", b, 128, ini.c_str());
    cfg.waitTextSec = _wtof(b);

    // ---- 到站动作脚本 ----
    auto loadSteps = [&](const wchar_t* key, std::vector<std::string>& out) {
        std::vector<wchar_t> buf(8192, 0);
        GetPrivateProfileStringW(L"Script", key, L"", buf.data(), (DWORD)buf.size(), ini.c_str());
        std::string all = WideToUtf8(std::wstring(buf.data()));
        if (all.empty()) return;
        std::stringstream ss(all);
        std::string item;
        while (std::getline(ss, item, '|')) {
            // 支持在 ini 里换行写（换行会被当作分隔）
            std::stringstream ss2(item);
            std::string one;
            while (std::getline(ss2, one, '\n')) {
                std::string t = one;
                while (!t.empty() && (t.front() == ' ' || t.front() == '\r')) t.erase(0, 1);
                while (!t.empty() && (t.back() == ' ' || t.back() == '\r')) t.pop_back();
                if (!t.empty()) out.push_back(t);
            }
        }
    };
    loadSteps(L"OnArriveA", cfg.actA);
    loadSteps(L"OnArriveB", cfg.actB);
    loadSteps(L"OnArriveC", cfg.actC);
    loadSteps(L"OnArriveA2", cfg.actA2);

    LoadPoints(ini, cfg);
}


// ==================== 主流程 ====================
static std::wstring g_exeDir;
static AppConfig g_cfg;
static OcrEngine* g_ocr = nullptr;
static bool g_ocrReady = false;

// 把 GUI 上的设置写回 config.ini（这样下次开也一样）
void SaveCfgToIni(const AppConfig& c) {
    std::wstring ini = g_exeDir + L"\\config.ini";
    auto w = [&](const wchar_t* sec, const wchar_t* key, const std::wstring& val) {
        WritePrivateProfileStringW(sec, key, val.c_str(), ini.c_str());
    };
    auto wi = [&](const wchar_t* sec, const wchar_t* key, int v) {
        WritePrivateProfileStringW(sec, key, std::to_wstring(v).c_str(), ini.c_str());
    };
    auto wd = [&](const wchar_t* sec, const wchar_t* key, double v) {
        wchar_t b[64];
        swprintf(b, 64, L"%.2f", v);
        WritePrivateProfileStringW(sec, key, b, ini.c_str());
    };
    wi(L"Route", L"A_X", c.ax);
    wi(L"Route", L"A_Y", c.ay);
    wi(L"Route", L"B_X", c.bx);
    wi(L"Route", L"B_Y", c.by);
    wi(L"Route", L"C_X", c.cx);
    wi(L"Route", L"C_Y", c.cy);
    wi(L"Settings", L"MapId", c.map_id);
    wd(L"Settings", L"ToleranceSec", c.tolerance_sec);
    wd(L"Settings", L"StaySeconds", c.stay_seconds);
    w(L"Settings", L"MacroKeys", Utf8ToWide(c.macro_keys));
    wi(L"Settings", L"MacroIntervalMs", c.macro_interval_ms);
    wi(L"Settings", L"MacroPressMs", c.macro_press_ms);
    wi(L"Settings", L"MacroWhileNavigating", c.macro_while_navigating ? 1 : 0);
    w(L"Settings", L"GoalText", Utf8ToWide(c.goal_text));
    wd(L"Settings", L"GoalAppearTimeout", c.goal_appear_timeout);
    wd(L"Settings", L"GoalGoneTimeout", c.goal_gone_timeout);
    wd(L"Settings", L"GoalExtraStay", c.goal_extra_stay);
    wi(L"Settings", L"ContinueIfNoText", c.continue_if_no_text ? 1 : 0);
    wi(L"Settings", L"LoopCount", c.loop_count);
    w(L"Settings", L"FollowKey", Utf8ToWide(c.follow_key));
    wd(L"Settings", L"TextGoneWaitSec", c.text_gone_wait_sec);
    wd(L"Settings", L"MinVisibleSec", c.min_visible_sec);
    wi(L"Settings", L"StartAtFirstPoint", c.start_at_first_point ? 1 : 0);
    w(L"Settings", L"StartHotkey", Utf8ToWide(VkName(c.start_vk)));
}

// 从 GUI 控件取值覆盖配置
void ApplyGuiToCfg(const GuiFields& f, AppConfig& c) {
    auto toI = [](const std::wstring& s, int def) {
        if (s.empty()) return def;
        return _wtoi(s.c_str());
    };
    auto toD = [](const std::wstring& s, double def) {
        if (s.empty()) return def;
        return _wtof(s.c_str());
    };
    c.ax = toI(f.ax, c.ax);
    c.ay = toI(f.ay, c.ay);
    c.bx = toI(f.bx, c.bx);
    c.by = toI(f.by, c.by);
    c.cx = toI(f.cx, c.cx);
    c.cy = toI(f.cy, c.cy);
    c.map_id = toI(f.mapId, c.map_id);
    c.macro_keys = WideToUtf8(f.macroKeys);
    c.macro_interval_ms = std::max(50, toI(f.macroInterval, c.macro_interval_ms));
    c.goal_text = WideToUtf8(f.goalText);
    c.goal_appear_timeout = toD(f.appearTimeout, c.goal_appear_timeout);
    c.goal_gone_timeout = toD(f.goneTimeout, c.goal_gone_timeout);
    c.tolerance_sec = toD(f.toleranceSec, c.tolerance_sec);
    c.stay_seconds = toD(f.staySec, c.stay_seconds);
    c.loop_count = std::max(0, toI(f.loopCount, c.loop_count));
    c.follow_key = WideToUtf8(f.followKey);
    c.text_gone_wait_sec = toD(f.goneWaitSec, c.text_gone_wait_sec);
    c.start_vk = f.startVk ? f.startVk : c.start_vk;
    c.macro_while_navigating = f.macroWhileNav;
}

GuiFields CfgToGui(const AppConfig& c) {
    GuiFields f;
    f.ax = std::to_wstring(c.ax);
    f.ay = std::to_wstring(c.ay);
    f.bx = std::to_wstring(c.bx);
    f.by = std::to_wstring(c.by);
    f.cx = std::to_wstring(c.cx);
    f.cy = std::to_wstring(c.cy);
    f.mapId = std::to_wstring(c.map_id);
    f.macroKeys = Utf8ToWide(c.macro_keys);
    f.macroInterval = std::to_wstring(c.macro_interval_ms);
    f.goalText = Utf8ToWide(c.goal_text);
    {
        wchar_t b[32];
        swprintf(b, 32, L"%g", c.goal_appear_timeout);
        f.appearTimeout = b;
        swprintf(b, 32, L"%g", c.goal_gone_timeout);
        f.goneTimeout = b;
        swprintf(b, 32, L"%g", c.tolerance_sec);
        f.toleranceSec = b;
        swprintf(b, 32, L"%g", c.stay_seconds);
        f.staySec = b;
    }
    f.loopCount = std::to_wstring(c.loop_count);
    f.followKey = Utf8ToWide(c.follow_key);
    {
        wchar_t b[32];
        swprintf(b, 32, L"%g", c.text_gone_wait_sec);
        f.goneWaitSec = b;
    }
    f.startVk = c.start_vk;
    f.macroWhileNav = c.macro_while_navigating;
    return f;
}

// 单次完整巡航（在工作线程里跑，停止用异常退出）
void RunOnce(KeyController& kc, ScreenGrabber& grab, OcrEngine& ocr, Locator& loc,
             MacroEngine& macro, GoalWatcher& watcher, StepEngine& eng,
             FollowDetector& follow) {
    g_stopRequested = false;
    kc.ReleaseAll();
    macro.BeginRun();

    UiLog("\n==================== 开始任务 ====================\n");
    UiLog("  连发键位: %s  间隔 %dms  %s\n", macro.Desc().c_str(), macro.IntervalMs(),
          g_cfg.macro_while_navigating ? "(走位时也连发)" : "(仅在打怪时连发)");
    UiLog("  本轮点位: ");
    for (auto& pt : g_cfg.points)
        UiLog("%s(%d,%d,%s%zu步) ", pt.name.c_str(), pt.x, pt.y,
              pt.goal_text.empty() ? "" : pt.goal_text.c_str(), pt.steps.size());
    UiLog("\n");
    UiLog("  完成判定文字: 「%s」 等出现上限 %.0fs / 等消失上限 %.0fs\n",
          g_cfg.goal_text.c_str(), g_cfg.goal_appear_timeout, g_cfg.goal_gone_timeout);

    Calibration cal = Calibrate(ocr, grab, kc, g_cfg, loc);

    // ★ 你默认出生/站在 A 点，开局 A 点的怪很可能已经在打
    //   所以先处理"当前所在点"：等你把这只怪打完，再按 A→B→C→A 循环
    if (g_cfg.start_at_first_point) {
        const PointCfg& first = (g_cfg.points.empty() ? PointCfg() : g_cfg.points.front());
        std::string goal = first.goal_text.empty() ? g_cfg.goal_text : first.goal_text;
        if (!goal.empty()) {
            double appear = (first.appear_timeout >= 0) ? first.appear_timeout : g_cfg.goal_appear_timeout;
            double gone = (first.gone_timeout >= 0) ? first.gone_timeout : g_cfg.goal_gone_timeout;
            double goneWait = (first.gone_wait >= 0) ? first.gone_wait : g_cfg.text_gone_wait_sec;
            double minVis = (first.min_visible >= 0) ? first.min_visible : g_cfg.min_visible_sec;
            UiLog("\n[开局] 你默认站在 A 点：只等「%s」出现 → 消失，就进入 A→B→C→A 无限循环\n",
                  goal.c_str());
            watcher.WaitKillCycle("A(开局)", goal, appear, 25.0, gone, minVis, true);
            (void)goneWait;
            Beep(1200, 100);
            UiLog("[开局] 第一个点已清完，开始循环\n");
        }
    }

    std::vector<PointCfg> route = g_cfg.points;
    if (route.empty()) {
        PointCfg a; a.name = "A"; a.x = g_cfg.ax; a.y = g_cfg.ay; a.steps = g_cfg.actA;
        PointCfg b; b.name = "B"; b.x = g_cfg.bx; b.y = g_cfg.by; b.steps = g_cfg.actB;
        PointCfg c; c.name = "C"; c.x = g_cfg.cx; c.y = g_cfg.cy; c.steps = g_cfg.actC;
        PointCfg a2; a2.name = "回A"; a2.x = g_cfg.ax; a2.y = g_cfg.ay; a2.steps = g_cfg.actA2;
        route = {a, b, c, a2};
    }

    int cycle = 0;
    while (true) {
        ++cycle;
        if (g_cfg.loop_count > 0 && cycle > g_cfg.loop_count) break;
        UiLog("\n############ 第 %d 轮 %s ############\n", cycle,
              g_cfg.loop_count > 0 ? ("(共 " + std::to_string(g_cfg.loop_count) + " 轮)").c_str()
                                   : "(无限循环，按 ~ 或 F12 停止)");

        for (size_t i = 0; i < route.size(); ++i) {
            CheckAbort(kc);
            const PointCfg& pt = route[i];
            Waypoint wp{pt.name, pt.x, pt.y};
            UiStatus(("前往 " + pt.name).c_str());
            UiLog("\n---------------- [%zu/%zu] 前往 %s (%d, %d) ----------------\n",
                  i + 1, route.size(), pt.name.c_str(), pt.x, pt.y);

            // ① 跟随状态检查：角色正被游戏自动跟随拖着走时，不要自己控制移动
            follow.SetSpeedHint(cal.speed_v);
            macro.SetNavigating(true);
            if (follow.CheckBeforeMove(true)) {
                UiLog("  ⚠ 角色处于【自动跟随】状态 → 本段不发送任何移动键，只等你打怪完成\n");
                follow.WaitUntilStill(180.0);       // 等跟随把你送过去并停稳
                macro.SetNavigating(false);
            } else {
                Navigate(wp, cal, g_cfg, ocr, grab, kc, loc);
                macro.SetNavigating(false);
            }
            kc.ReleaseAll();
            Beep(660, 90);
            UiLog("=== 已到达 %s ===\n", pt.name.c_str());

            double preWait = (pt.pre_wait >= 0) ? pt.pre_wait : g_cfg.stay_seconds;
            if (preWait > 0) {
                UiStatus(("到达 " + pt.name + "，停留中").c_str());
                Wait(preWait, kc);
            }

            std::string goal = pt.goal_text.empty() ? g_cfg.goal_text : pt.goal_text;
            if (!goal.empty()) {
                double appear = (pt.appear_timeout >= 0) ? pt.appear_timeout : g_cfg.goal_appear_timeout;
                double gone = (pt.gone_timeout >= 0) ? pt.gone_timeout : g_cfg.goal_gone_timeout;
                double extra = (pt.extra_stay >= 0) ? pt.extra_stay : g_cfg.goal_extra_stay;
                UiStatus(("等待任务完成文字：" + goal).c_str());
                UiLog("  等待屏幕出现「%s」→ 再等它消失 → 再前往下一个点\n", goal.c_str());
                double minVis = (pt.min_visible >= 0) ? pt.min_visible : g_cfg.min_visible_sec;
                bool ok = watcher.WaitKillCycle(pt.name, goal, appear, 25.0, gone, minVis, true);
                if (!ok && !g_cfg.continue_if_no_text) {
                    UiLog("  ⚠ 未等到完成文字且配置为“不继续”，任务在此停止。\n");
                    kc.ReleaseAll();
                    return;
                }
                Beep(1000, 90);
            }

            // 点位专属动作（文字消失后执行；配置里写 OnArriveX 才会有）
            if (!pt.steps.empty()) {
                UiStatus(("执行 " + pt.name + " 的动作").c_str());
                eng.RunSteps(pt.steps, pt.name);
            }
        }

        kc.ReleaseAll();
        UiLog("\n========== 第 %d 轮完成，准备下一轮 ==========\n", cycle);
        Beep(1046, 120);
        Beep(880, 120);
        Wait(1.5, kc);
    }

    kc.ReleaseAll();
    macro.ReleaseLast();
    UiStatus("任务结束");
    UiLog("\n==================== 任务结束 ====================\n");
    Beep(880, 100);
    Beep(1174, 160);
}

int main() {
    timeBeginPeriod(1);
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    SetConsoleTitleW(L"剑网3 自动寻址助手 v1.7");
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    g_exeDir = GetExeDir();
    LoadConfig(g_exeDir, g_cfg);

    std::printf("=======================================================================\n");
    std::printf("  剑网3 自动寻址助手 v1.7  (自绘GUI + 全程连发 + 完成文字监控 + 无限循环 + 逐点配置)\n");
    std::printf("=======================================================================\n");
    std::printf("  配置文件: %s\n", WideToUtf8(g_exeDir + L"\\config.ini").c_str());
    std::printf("  启动中...\n");

    Gui gui;
    g_gui = &gui;
    if (!gui.Create(GetModuleHandleW(nullptr))) {
        std::printf("[错误] GUI 创建失败\n");
        return 1;
    }
    gui.SetFields(CfgToGui(g_cfg));
    gui.Log("欢迎使用。参数改好后点【▶ 开始运行】，或直接按 ~ 键一键开始/停止。\n");

    KeyController kc;
    ScreenGrabber grab;
    Locator loc;
    MacroEngine macro;
    GoalWatcher watcher;
    StepEngine eng;
    FollowDetector follow;

    g_ocr = new OcrEngine();
    std::thread initThread([&]() {
        gui.Log("[初始化] 正在加载 PP-OCRv4 中文识别引擎...\n");
        if (g_ocr->Start(g_exeDir)) {
            g_ocrReady = true;
            loc.Init(g_ocr, &grab, g_cfg);
            gui.Log("[就绪] OCR 引擎加载完毕，可以开始了。\n");
            gui.SetStatus("就绪");
        } else {
            gui.Log("[错误] OCR 引擎启动失败，请确认 engine 目录完整。\n");
            gui.SetStatus("OCR 引擎启动失败");
        }
    });

    bool drv = kc.Init(g_exeDir, g_cfg.interception_device);
    if (drv) {
        gui.Log("✅ 键盘后端: Interception 内核驱动就绪（游戏认可硬件级按键）\n");
    } else {
        gui.Log("⚠️  未检测到 Interception 驱动，暂用 SendInput（游戏可能屏蔽）\n"
                "    请运行 Drivers\\一键安装驱动(装完需重启电脑).bat 并重启电脑。\n");
    }

    macro.SetFollowKey(g_cfg.follow_key);
    macro.SetNavInterval(g_cfg.follow_nav_interval_ms);
    macro.Setup(&kc, g_cfg.macro_keys, g_cfg.macro_interval_ms, g_cfg.macro_press_ms,
                g_cfg.macro_while_navigating);
    g_macro = &macro;
    watcher.Init(g_ocr, &grab, &loc, &g_cfg);
    watcher.SetKeyController(&kc);
    eng.ocr = g_ocr;
    eng.grab = &grab;
    eng.kc = &kc;
    eng.cfg = &g_cfg;
    eng.loc = &loc;
    follow.Init(&loc, &macro, &g_cfg, &kc);

    bool running = false;
    std::thread worker;
    SetTimer(gui.Hwnd(), 1, 120, nullptr);
    (void)running;

    MSG msg;
    bool quit = false;
    while (!quit && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);

        // ~ 键启停（按下沿触发）
        static bool tildeDown = false;
        bool nowTilde = (GetAsyncKeyState(VK_OEM_3) & 0x8000) != 0;
        bool tildeEdge = nowTilde && !tildeDown;
        tildeDown = nowTilde;

        // GUI 按钮
        if (gui.StartClicked() || tildeEdge) {
            if (!running) {
                if (!g_ocrReady) {
                    gui.Log("⚠ OCR 引擎还在加载，请稍等 1~2 秒再开始。\n");
                } else {
                    ApplyGuiToCfg(gui.GetFields(), g_cfg);
                    SaveCfgToIni(g_cfg);
                    macro.SetFollowKey(g_cfg.follow_key);
                    macro.SetNavInterval(g_cfg.follow_nav_interval_ms);
                    macro.Setup(&kc, g_cfg.macro_keys, g_cfg.macro_interval_ms,
                                g_cfg.macro_press_ms, g_cfg.macro_while_navigating);
                    g_stopRequested = false;
                    running = true;
                    gui.SetRunning(true);
                    gui.Log("[启动] 开始执行（热键 ~ 可随时停止）\n");
                    worker = std::thread([&]() {
                        try {
                            RunOnce(kc, grab, *g_ocr, loc, macro, watcher, eng, follow);
                        } catch (StopRequested&) {
                            kc.ReleaseAll();
                            macro.ReleaseLast();
                            gui.Log("\n[已停止] 用户停止，所有按键已松开。\n");
                            gui.SetStatus("已停止");
                        } catch (...) {
                            kc.ReleaseAll();
                            macro.ReleaseLast();
                            gui.Log("\n[异常] 任务中断，按键已松开。\n");
                            gui.SetStatus("异常中断");
                        }
                        running = false;
                        gui.SetRunning(false);
                        gui.PostDone();
                    });
                }
            }
        }
        if (gui.StopClicked() || (tildeEdge && running)) {
            if (running) {
                g_stopRequested = true;
                gui.Log("[停止中] 收到停止指令...\n");
            }
        }
        if (gui.ReloadClicked()) {
            if (!running) {
                LoadConfig(g_exeDir, g_cfg);
                gui.SetFields(CfgToGui(g_cfg));
                macro.Setup(&kc, g_cfg.macro_keys, g_cfg.macro_interval_ms,
                            g_cfg.macro_press_ms, g_cfg.macro_while_navigating);
                gui.Log("[配置] 已重新读取 config.ini\n");
            }
        }
        if (gui.SaveClicked()) {
            ApplyGuiToCfg(gui.GetFields(), g_cfg);
            SaveCfgToIni(g_cfg);
            gui.Log("[配置] 已保存到 config.ini\n");
        }
        if (gui.IsClosed()) quit = true;
    }

    g_stopRequested = true;
    if (worker.joinable()) worker.join();
    if (initThread.joinable()) initThread.join();
    kc.ReleaseAll();
    if (g_ocr) g_ocr->Stop();
    timeEndPeriod(1);
    return 0;
}
