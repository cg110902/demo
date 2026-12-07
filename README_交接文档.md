# 剑网3 自动寻址助手 —— 交接文档

> 用途：把这个项目完整移交给下一个会话 / 下一个开发者。读完这份文档即可继续开发，无需回溯历史对话。
> 最后更新：v2.0（2026-12-07）

---

## 0. 一句话概述

一个 **Windows x64 原生 C++（无 Python 依赖）** 的《剑网3》自动化工具：

* 用 **PP-OCRv4**（RapidOCR-json 子进程）读屏幕，从游戏顶部信息条解析实时坐标 `[803]X,Y,Z`；
* 用 **Interception 内核键盘驱动** 发键（用户态 `SendInput` 会被剑网3过滤）；
* 依据坐标做 **八方向（45°斜走+直走）闭环导航**，在 A(21956,43217) / B(20680,40839) / C(18410,41228) 三点间无限循环；
* 每个点位通过 **OCR 识别「黑山羊」这行提示 出现→消失** 来判定打怪完成，然后立刻前往下一点；
* 全程每 200ms 循环连发（默认 `C,0`）；GUI 可改全部参数，配置文件改完重启即生效。

---

## 1. 目录结构（交接包内容）

```
JX3AutoNav_交接包/
├── README_交接文档.md          ← 本文件
├── JX3AutoNav.exe              ← 已编译好的 v2.0 主程序（可直接用）
├── config.ini.example          ← 完整注释的配置文件模板（运行时复制成 config.ini）
└── src/
    ├── main.cpp                ← 全部核心逻辑（约 2900 行，单文件）
    ├── gui.cpp / gui.h         ← 自绘 Win32 GUI
    ├── app.rc / app.manifest   ← 资源 + UAC 管理员清单 + DPI PerMonitorV2
    ├── build.sh                ← Linux + mingw-w64 交叉编译脚本
    └── build.bat               ← Windows + MinGW-w64 编译脚本
```

> 运行时需要的**二进制资源不在本交接包里**（体积 32MB，避免重复）：
> * `interception.dll`（x64，KeyboardFilter 的客户端库）
> * `Drivers/install-interception.exe` + 安装/卸载 bat
> * `engine/RapidOCR-json.exe` + `engine/models/*.onnx`（PP-OCRv4 检测/识别/方向模型）
>
> 这些都在历史交付的 `JX3AutoNav_Win64_*.zip` 里；**用户机器上已有一份能跑的完整目录**，
> 下次只需把新编译的 `JX3AutoNav.exe` 覆盖进那个目录即可。

---

## 2. 编译方式

### 2.1 Linux 交叉编译（我这边用的）
```bash
sudo apt install g++-mingw-w64-x86-64        # 若容器重置需重装
cd src && ./build.sh
```
链接库：`-lgdi32 -lgdiplus -lole32 -luser32 -lshlwapi -lwinmm -lcomctl32`
静态链接：`-static -static-libgcc -static-libstdc++`（保证用户机器免装运行库）

### 2.2 Windows 编译
装 MinGW-w64（MSYS2 或 w64devkit），把 `mingw64\bin` 加进 PATH，双击 `build.bat`。

### 2.3 产物
`JX3AutoNav.exe` ≈ 2.8MB，依赖系统 DLL：COMCTL32 / GDI32 / gdiplus / KERNEL32 / msvcrt / ole32 / SHLWAPI / USER32 / WINMM。

---

## 3. 代码结构导航（main.cpp）

| 行号附近 | 模块 | 说明 |
|---|---|---|
| 48–120 | `Waypoint` / `PointCfg` / `AppConfig` | **所有可配置项都在 `AppConfig`**，含点位、连发、判定阈值、跟随参数 |
| 120 | `StopRequested` + `g_stopRequested` | **停止机制**：GUI 按钮 / `~` 热键 / F12 都会置位，代码里靠 `throw StopRequested()` 逐层退出（不再 `exit()`，保证按键被松开） |
| 124 | 工具函数 | UTF-8/宽字符、`NowSec()`（QPC 计时）、`VkName` |
| 205 | `ScreenGrabber` | GDI 抓屏 + GDI+ 缩放/编码成 JPEG/PNG → Base64，**纯内存零磁盘 IO** |
| 312 | `KeyController` | Interception 动态加载（`LoadLibrary` + `GetProcAddress`），设备枚举 1~10，`SendRawVk`/`TapVk`/`MouseClickAt`，`LastInjectTime()` 用于跟随检测 |
| 566 | `MacroEngine` | **连发宏**：键列表循环、间隔/按住时长、走位时放慢"跟随键"、`SetPaused()` 暂停（跟随时用） |
| 721 | `OcrEngine` | 常驻子进程 `RapidOCR-json.exe`，stdin 传 Base64、stdout 读 JSON（自写极简 JSON 解析，含 box 坐标） |
| 907 | 坐标解析 | **抗 OCR 噪声核心**：`NormalizeText`（全角→半角）、`StripBracketsAndSpace`、`BuildDigitStream`、`StructScore`、`ParseCoordScored`（[803] 锚定 + 位数/分隔符/预测位置打分） |
| 1109 | `Locator` | **坐标条自适应**：启动时用 5 组候选带自动找到顶部坐标区域 → 连续 2 帧验证 → 锁定 ROI；之后每帧只截这一小条（~70ms）。含坐标合理性校验（防误读跳变） |
| 1441 | `Calibrate` / `Navigate` | 标定（W 1 秒、D 0.5 秒测速度与镜头朝向）与八方向闭环导航（含 OCR 耗时补偿、速度自校准、卡住脱困按空格） |
| 1782 | `StepEngine` | 到点自定义动作：`Wait/Key/Seq/KeyDown/KeyUp/MouseL/WaitText/Beep` |
| 1993 | `GoalWatcher` | **完成文字监控**：`WaitKillCycle()` = 先清残留 → 等出现 → 等消失 →（可选等待）立刻返回 |
| 2168 | `KillCycleMonitor` | 周期状态机（出现/消失计数），预留给"连打 N 只"等扩展 |
| 2228 | `FollowDetector` | **跟随冲突处理**：静置 0.7 秒看坐标是否自己变化 → 判定"正被自动跟随拖动" → 该段不发移动键、暂停连发 |
| ~2300 | `LoadConfig` / `LoadPoints` / `SaveCfgToIni` | INI 读写，支持 `[PointA]/[PointB]/[PointC]/[PointA2]` 逐点覆盖 |
| ~2500 | `RunOnce` | **主流程**：开局先清 A 点 → 无限循环 4 个点位，每点 = 导航 → 可选停留 → 等文字周期 → 可选动作 |
| 末尾 | `main` | 创建 GUI、后台线程初始化 OCR、主循环处理消息 + `~` 热键启停 + 工作线程 |

GUI 在 `gui.cpp`：全部自绘（`WM_PAINT` 画卡片/标题栏/状态胶囊，`BS_OWNERDRAW` 画主按钮），布局在 `Gui::Layout()`，控件 ID 在 `gui.h`。

---

## 4. 已确认的需求（用户逐条确认过的，不要擅自改）

1. **起点在 A 点**，开局可能正在打怪 → 程序只等 A 点「黑山羊」出现→消失，然后进入循环。
2. **每个点位的判定**：等「黑山羊」出现 → 等它消失 → **立刻出发**（无额外等待）。
   * 开局那一次也只认"出现"，不需要知道打怪花了多久。
3. 「黑山羊」的出现/消失是**不严谨的周期函数**：本次出现 → 下一只怪出现间隔 **10~30 秒**。
4. **走位途中出现的「黑山羊」一律忽略**，不打断走路。
5. **只有 A/B/C 三点，无限循环**：`A(开局) → A → B → C → A → B → C …`
6. **连发 `C,0` 每 200ms 全程不停**（含走位途中）。
7. 目标坐标：**A(21956,43217)  B(20680,40839)  C(18410,41228)**，地图 `[803]`。
8. `0` 键同时是游戏自带的**自动跟随**键；跟随与打怪可同时进行，"怪死了跟随会自动停"。
9. 用户要求：**任何参数都不该需要我重新打包**——所以全部参数都在 `config.ini`。

---

## 5. 关键技术决策与踩过的坑（不要重复踩）

| 坑 | 结论 |
|---|---|
| 用户态 `SendInput` 在剑网3里无效 | 必须用 **Interception 内核键盘驱动**（`interception.dll` + 安装 `keyboard.sys` 后重启）。已集成并动态加载，未装驱动时降级 SendInput 并提示。 |
| 全屏 OCR 一次要 1.3~2.2 秒 | 改为 **只截顶部坐标条小图**（~1276×64），放大到高约 190px 送识别 → **70~120ms/帧**。 |
| OCR 把 `]` 认成 `1`、逗号丢失、数字粘连 | 不要用严格正则！用 **数字流 + [地图号]锚定 + 打分**（`ParseCoordScored`）。实测：`[803122396,44372,10473`、`80322396437210473`、`80212229644272` 都能解出 `22396,44372`。 |
| 坐标条 ROI 高度算错导致识别失败 | 用**候选带直接作为 ROI**（高约屏高 3.2%），不要用检测框回推（会把高度拉大导致整行糊掉）。 |
| 单帧读不到坐标就"松键重读" → 无限卡死 | 改为 **上一帧坐标 + 按键速度 × 时间** 推算，最多容忍 1 秒；连续 12 帧失败才重新定位 ROI。 |
| 临近终点因为 OCR 耗时跑过头 | 距离 >1.2 秒大步跑（≤0.28s/次）、0.5~1.2 秒用 0.15s 点动、<0.5 秒用 0.09s 微动；并用 `ageSec` 补偿 OCR 滞后。仿真 200/200 命中 ±70 单位。 |
| 中文括号识别不稳（`【】〔〕（）` 互相混淆） | 文本比对前 **去掉所有括号与空格** 再比较；不做"逐字都出现"的模糊匹配（会误判 `黑山羊的朋友`）。 |
| `C:\...\Drivers` 里的 `install-interception.exe` 需要管理员 | exe 内嵌 `requireAdministrator` 清单。 |
| 工作区曾超过 128MB 导致打包失败 | 只保留最新 zip；`node_modules/.cache` 等不进快照；pip 缓存要及时清（`~/.cache/pip`）。 |

---

## 6. 当前配置项（config.ini 全表）

```ini
[Settings]
MapId=803                 ; 顶部地图号
ToleranceSec=0.22         ; 到点容差（秒），0.22s ≈ 66~70 坐标单位
MaxHoldSec=0.28           ; 单次最长按键时长
JpegQuality=88
InterceptionDevice=0      ; 0=自动；-1=广播所有键盘；1~10=指定
StartHotkey=~             ; 启停热键（也可 F5/F6/F9/HOME/INSERT/SCROLLLOCK）

MacroKeys=C,0             ; 连发键（逗号分隔，循环）
MacroIntervalMs=200
MacroPressMs=60
MacroWhileNavigating=1    ; 1=走位时也连发

FollowKey=0               ; 跟随键；OFF=不启用跟随联动
FollowDetectSec=0.70      ; 静置检测窗口
FollowMovedRatio=0.28     ; 位移 > 速度×该比例 → 判定被拖动(跟随)
FollowNavIntervalMs=900   ; 走位时跟随键的发键间隔

GoalText=黑山羊            ; 完成文字（括号/空格自动忽略）
GoalAppearTimeout=90      ; 等出现上限
GoalGoneTimeout=45        ; 等消失上限
GoalGoneConfirmMs=350
MinVisibleSec=1.0         ; 文字存在超过该值才认"真打完"（防闪烁误判）
TextGoneWaitSec=0         ; 消失后额外等待（0=立刻走）
ContinueIfNoText=1        ; 等不到也继续（0=停下）
StartAtFirstPoint=1       ; 开局先清 A 点
LoopCount=0               ; 0=无限循环
StaySeconds=0             ; 到点额外停留

[PointA] X= Y= Name= GoalText= AppearTimeout= GoneTimeout= TextGoneWait= MinVisibleSec= PreWait= Steps=
[PointB] / [PointC] / [PointA2]   同上
```

`Steps` 动作语法：`Wait 2.5 | Key F1 | Key F1 150 | Seq F1,F2,F3 | KeyDown SHIFT | MouseL 1880,1040 | WaitText 【某文字】 6 | Beep`

---

## 7. 已知风险 / 未验证项（下一个会话优先处理）

1. **【最高优先】「黑山羊」判定在你机器上的真实表现未验证**。
   需要用户跑一轮并回传日志片段（形如）：
   ```
   ✓ 检测到「黑山羊」出现(命中: 黑山羊【C】) 用时 13s → 该点怪已死
   ✓ 「黑山羊」已消失(存在 4.2s) → 立刻前往下一个点
   ```
   * 若"提前出发"（怪没死就走）→ 调大 `MinVisibleSec`（2~3）；
   * 若"走得太晚"→ 调小 `GoalGoneTimeout`；
   * 若"一直等不到出现"→ 说明该文字可能被 UI 遮挡/过小，需要把 `GoalWatcher::Seen()` 改成**只截屏幕中间条带**识别（更快更准）。
2. **连发 `C,0` 是否真的生效**未拿到用户确认。若无效，优先怀疑：`C` 被游戏当成界面键（改技能栏键）、或 Interception 设备号不对（试 `InterceptionDevice=-1` 广播）。
3. **跟随检测未在真实战斗里验证**：打怪时若被队友拉动，会被误判为"跟随中"而停止走位（设计上可接受，但可能造成该走不走的尴尬）。备选方案：仅在"该点文字已消失"之后才做跟随判定。
4. **窗口模式 / DPI 缩放**：ROI 自动定位按客户区百分比，已兼容 100%~150% 缩放；超宽屏或极窄窗口未测试。
5. `KillCycleMonitor` 目前是**预留未启用**的状态机（原本用于"同一只怪反复刷"的场景），如需求变成"每个点连打 N 只"可直接接上（需在 `RunOnce` 里循环 `WaitKillCycle`）。

---

## 8. 下一步可能的功能（用户提过但尚未实现）

* 每点连打 N 只（`KillsPerPoint`）—— 用户明确说"打一只就走"，暂不需要。
* 死亡/复活检测（识别"复活"等文字 → 停下报警）。
* 每轮耗时统计、截图留证。
* 走位途中检测到「黑山羊」就停下打（用户明确说**不要**）。

---

## 9. 交付历史（版本要点，便于理解演进）

| 版本 | 要点 |
|---|---|
| v1.0 | Python 原型 → 原生 exe，全屏 OCR + SendInput（**按键被游戏拦截，废弃**） |
| v1.1 | 接入 Interception 内核驱动；F9 热键启动 |
| v1.2–v1.3 | 修"动一下就卡死"：改为顶部坐标条小图识别（70ms）+ 数字流抗噪解析 |
| v1.4 | 到站动作脚本框架（`WaitText/Key/MouseL…`） |
| v1.5 | 加 GUI；全程连发宏；「黑山羊」出现→消失判定 |
| v1.6 | 无限循环、`~` 一键启停 |
| v1.7 | GUI 重绘（卡片式自绘）；全部参数进 config.ini；逐点配置 |
| v1.8 | 跟随键（0 键）冲突处理：静置检测 + 走位时放慢跟随键 |
| v1.9 | 联动刷新理解修正：只认第一次"出现→消失"就出发 |
| **v2.0** | 按用户最终描述定稿：开局只认 A 点出现→消失；每点消失后**立刻**出发（去掉 4 秒等待）；走位途中忽略文字 |

---

## 10. 给下一个会话的开场提示（可直接粘贴）

> 这是一个 Windows C++（mingw-w64 交叉编译）的《剑网3》自动寻址工具，源码在 `src/main.cpp` + `src/gui.cpp`，
> 交接文档在 `README_交接文档.md`。请先读文档第 4 节（已确认需求）与第 7 节（已知风险）。
> 当前待办：等用户回传「黑山羊」判定日志，据此微调 `MinVisibleSec / GoalGoneTimeout`，
> 或把 `GoalWatcher::Seen()` 改为只截屏幕中段条带以提高识别率。
> 编译命令：`cd src && ./build.sh`（Linux+mingw-w64）。
