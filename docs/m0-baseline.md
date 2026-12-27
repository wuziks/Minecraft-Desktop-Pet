# M0 基线记录与验证工具说明

- 基线仓库：`wuziks/Minecraft-Desktop-Pet`，`main` @ `fdffc51`（本仓库已打本地标签 `baseline-fdffc51`）
- M0 只新增默认关闭的调试夹具与脚本，不改变未设置 `PET_*` 环境变量时的运行行为；不包含 M1 及之后的拆分/重构。

## 1. 静态基线（从 `baseline-fdffc51` 统计）

| 指标 | 值 |
| --- | --- |
| 自有代码（不含 `miniaudio.h`/`miniz.*`/`stb_vorbis*`） | 非空 36,546 行 / 含空行 40,048 行 |
| `src/main.cpp` | 9,829 行 |
| `src/petctl.cpp` | 4,027 行 |
| `src/renderer.cpp` + `renderer.h` | 3,400 + 477 行 |
| `src/uia.cpp` / `src/player.cpp` | 1,645 / 1,352 行 |
| 构建目标 | `pet.exe`、`petctl.exe`、`petchat.exe`（MSVC C++20，单 `CMakeLists.txt`） |
| 测试目标 | 无（M0 新增的夹具见下） |
| 渲染目标/设备（按代码路径） | 最多 7 个 `Renderer`：4 宠物 + `g_wr(world)` + `g_fr(fore)` + `g_vr(view)` |
| 单帧潜在 Draw | 600+（`N_BLOCK_DEF=134`、`MAX_BLOCK_TEX=192`、`N_ITEM_DEF=51`、`N_NEW_ITEM_DEF=38`、`N_GUI_TEX=52`、`N_MOB_TEX=5`） |
| 仓库内 MC 资产 | 0（仅 `third_party/unifont` 子集；注意 `recipe.cpp`/`mining.cpp` 读取 exe 旁 `data\mc`，风险见方案 6.3） |

## 2. M0 调试夹具（全部默认关闭）

| 环境变量 | 作用 | 输出/格式 | 备注 |
| --- | --- | --- | --- |
| `PET_DUMP_FRAMES=<dir>` | 在 `Renderer::EndFrame` 开头记录本帧各桶统计与顶点流哈希 | `<dir>/<tag>.jsonl`，每帧一行 JSON | `<tag>` 按槽位：`pet0`、`pet1`…，以及 `world`；`view` 仅在开启视图窗口（`viewWin=1`）并实际绘制时生成；`fore` 已分配 tag 但基线主循环不调用其 `EndFrame`，不会生成文件；**不含贴图像素**，可提交 |
| `PET_DUMP_FRAMES_MAX=<n>` | 每个 tag 最多写多少帧（默认 120） | | 每次进程启动会截断重写对应 `.jsonl` |
| `PET_CAPTURE_DIR=<dir>` | 启动后定时截取己方窗口屏幕区域为 PNG | `pet<id>.png`（按宠物 id）、`world.png`、可见时的 `view.png`、`capture_meta.txt` | `PET_CAPTURE_AT` 毫秒（默认 3000）；截图含 MC 贴图，**只留本地，不提交** |
| `PET_CAPTURE_AT=<ms>` | 截图延迟（相对主循环首次 tick） | | |
| `PET_REPLAY=<script.txt>` | 固定步长回放脚本；见下 | | 启动时若脚本解析失败/无 MC 资源 → 退出码 2 |
| `PET_REPLAY_OUT=<file>` | 回放输出文件（默认 `%TEMP%\pet_replay.log`） | 文本行 `[replay] step=N label=<l> hash=<16hex>` | `tools/replay_compare.py` 可直接比对 |

`PET_DUMP_FRAMES` 行字段：

```json
{"tag":"pet0","frame":0,"w":160,"h":220,"wvp":0,"fps":0.00,"total":123,"draws":5,
 "hash":"0123456789abcdef","buckets":[{"k":"block:grass_block_side","n":24,"d":1}]}
```

- `total`：本帧所有非空顶点桶顶点数之和（与 `EndFrame` 的 `total` 同口径）。
- `draws`：实际提交的 draw 次数；`buckets[].d` 表示该桶是否实际绘制（SRV 有效），顺序即绘制顺序。
- `hash`：按实际绘制顺序对 10 个 float 顶点字段做 FNV-1a（`x,y,z,u,v,r,g,b,a,w`），不含贴图内容。
- `fps`：主循环最近一次统计的 FPS（信息字段，不参与哈希/回归判定）。

## 3. 回放脚本语法（`PET_REPLAY`）

```text
# 注释行（# 开头）
wait <N>                       # 推进 N 个固定步（每步 dt = 1/120 s）
keydown <key> / keyup <key>    # 当前步开始生效；key 可用 a-z、0-9、space/shift/ctrl/alt/esc/enter/lbutton/rbutton 或 VK 十进制
tap <key> [N]                  # 当前步按下，N 步后松开（默认 1）
cursor <x> <y>                 # 覆盖 GetCursorPos（固定 1920x1080 坐标系）
mouse <left|right> <down|up>   # 等价于 lbutton/rbutton 的按下/抬起
ipc <CMD> [petId] [num:V | str:文本 | wstr:文本]
state <label>                  # 在“已完成 cur 步”时输出一次 hash
quit                           # 在 cur 步结束后退出
```

- `ipc` 的 `CMD` 为 `ipc.h` 中枚举名（如 `IPC_MANUAL`、`IPC_GAMEMODE`、`IPC_SUMMON`、`IPC_SKILL`）或十进制命令号；`IPC_SKILL` 使用 `str:`（UTF-8），`IPC_SAY` 等使用 `wstr:`（UTF-16），其余数值型命令使用 `num:`。
- 自动输出：初始化完成输出 `step=0 label=init`；之后每完成 60 步自动输出 `label=step60`、`step120`…
- 回放固定项（为了可复现，仅回放模式生效）：`dt=1/120`；显示环境 `1920x1080 @96DPI / scale=4.0 / 底部 40px 任务栏`（world/fore 窗口画布同取 1920x1080）；不枚举真实桌面窗口；`TryEnterWindow` 恒 false；不安装鼠标低级钩子；`GetCursorPos`/`GetAsyncKeyState` 走脚本状态；mining 的请求超时与掉落随机种子、抓取/抛掷采样时间改用虚拟毫秒；禁用皮肤抓取、自动 AI tick、启动自动读档与退出自动存档；`GuardDisplayInvariants` 跳过。
- 状态哈希覆盖：`step`、`g_scale/g_worldOx/g_worldGround/g_petCount/g_ctrlSlot/g_manual`、`g_bowCharge/g_trCharge`、前景/背景世界格（按 key 排序）、每只存活宠物的位置/速度/地面/层级/背包（36+合成+result+carried）/生存/挖掘/brain 忙闲与技能名/关系分/UI 开合标记、怪物、箭、掉落物（`ItemEntsSaveLines`）、下落方块与火把挂接（`falling::SaveLines`）、社交事件队列、熔炉（按 key 排序）、粒子与掉落共用随机源（`particles.cpp::g_prng`）后续 4 个输出。
- 回放要求：`%APPDATA%\WinCraft` 下有固定配置且 `mcPath` 指向包含 `versions\26.1\26.1.jar`（至少含 `assets/minecraft/textures/font/ascii.png`）的根目录；用 `tools/make_replay_fixture.py` 生成隔离环境即可（只有合成透明 PNG，无 MC 资产）。
- 回放仍在真实桌面创建窗口并走 D3D11/DComp；若 CI/无头环境无法创建窗口，则该项放参考机执行（CI 中为 `continue-on-error` 观察项）。

## 4. 参考机操作步骤（动态指标采集）

以下命令在 Windows 10 22H2 / Windows 11 24H2 参考机、`Release` 构建下执行。构建环境：**VS2026 / VS2022 均可**（需 “使用 C++ 的桌面开发” 工作负载）；`build.ps1` 自动选择最新已安装版本，并打印实际使用的 CMake generator（VS2026 不硬编码 generator 名，交给 CMake 默认 generator 自适应）。也可手动执行 `cmake -S . -B build -A x64` 后再 `cmake --build build --config Release --parallel`。

```powershell
.\build.ps1

# 基线冒烟（手工，见 tools/smoke_matrix.md）

# 1) 回放确定性（重复 3 次并比对）
foreach ($i in 1..3) {
  powershell -ExecutionPolicy Bypass -File tools\run_replay.ps1 -Exe build\Release\pet.exe `
    -Script tests\replay\01_idle.txt -Out "$env:TEMP\replay_$i.log"
}
python tools\replay_compare.py "$env:TEMP\replay_1.log" "$env:TEMP\replay_2.log"
python tools\replay_compare.py "$env:TEMP\replay_1.log" "$env:TEMP\replay_3.log"

# 2) 渲染 dump 基线（正常模式运行 → 等待 10 秒 → 关闭）
$env:PET_DUMP_FRAMES = "$env:TEMP\pet_frames_baseline"
$env:PET_DUMP_FRAMES_MAX = "120"
# 启动 build\Release\pet.exe，确认窗口出现后 10 秒退出

# 3) 截图基线（本地）
$env:PET_CAPTURE_DIR = "$env:TEMP\pet_capture_baseline"
$env:PET_CAPTURE_AT = "4000"
# 启动 build\Release\pet.exe，等待 capture_meta.txt 出现

# 4) 性能采样（60s；使用正常配置；-DumpDir 可同时采集 draw/顶点）
powershell -ExecutionPolicy Bypass -File tools\perf_sample.ps1 -Exe build\Release\pet.exe `
  -Seconds 60 -OutCsv docs\m0-perf-baseline.csv -DumpDir "$env:TEMP\pet_frames_baseline"
```

## 5. 动态基线（待参考机填写）

> 本任务工作区为 Linux，没有 MSVC/Windows 运行环境；以下动态数值不编造，需在 Windows 参考机执行上节命令后补录，并把 `perf_sample` 的 CSV 一并归档。

| 指标 | 基线值（fdffc51 + M0 夹具） | 采集方法 |
| --- | --- | --- |
| 启动到首帧 | 待填 | `PET_DUMP_FRAMES` 首个 `pet0` 帧或日志时间戳 |
| `g_dbgFps` / 帧耗时 P50/P95 | 待填 | `-console` 的 `debug` / `PET_DUMP_FRAMES` 的 `fps` |
| 进程工作集 / 私有内存（待机 60s / 4 宠物） | 待填 | `tools/perf_sample.ps1` → `m0-perf-baseline.csv` |
| GPU 私有内存（如计数器可用） | 待填 | 同上（`gpu_dedicated_mb`） |
| 句柄数 / 线程数 | 待填 | 同上 |
| CPU% 平均 / 峰值 | 待填 | 同上 |
| 单帧 draw 次数（pet0 / world / view） | 待填 | `PET_DUMP_FRAMES` 的 `draws` |
| 单帧顶点数（pet0 / world / view） | 待填 | `PET_DUMP_FRAMES` 的 `total` |
| D3D11 设备数 | 基线=最多 7（按代码，无运行计数） | 代码审查 / 进程 GPU 句柄 |
| 窗口数（1 宠物） | 基线=宠物窗 + world + fore + view（若可见）+ debug | `petctl` 状态 / Spy++ |
| z-order `SetWindowPos`/秒（稳定态） | 待填 | 需 M5 的 `layerstats`；M0 不计 |

## 6. M0 验收记录

- [ ] `PET_REPLAY` 同二进制重复 3 次状态哈希一致（`replay_compare.py` OK）
- [ ] 5 个 `tests/replay/*.txt` 退出码 0，输出含 `init` 与各自 `state` 行
- [ ] 提供坏脚本/无 MC 资源时退出码 2，并在 `PET_REPLAY_OUT` 写明原因
- [ ] `PET_DUMP_FRAMES` 产出 `pet0`/`world` 的 jsonl（开启视图窗口时含 `view`），字段完整；同场景两次运行 `pet0` 同帧 `hash/total/draws` 一致
- [ ] `PET_CAPTURE_DIR` 产出宠物/世界/视图 PNG 与 `capture_meta.txt`（仅本地）
- [ ] 未设置任何 `PET_*` 时启动与 `baseline-fdffc51` 行为一致
- [ ] `tools/smoke_matrix.md` 的 V01–V08 完成并留证
- [ ] 上表动态基线在参考机补录，CSV 归档

## 7. 已知限制（M0）

- 回放只覆盖 layer 0（任务栏/地面）与固定显示环境；真实窗台/窗口层级场景在 M3/M5 的合成 `HostSnapshot` 与策略测试中补齐。
- 回放状态哈希不包含 UI 状态（气泡/表情/背包开合）与渲染数据；渲染回归看 `PET_DUMP_FRAMES` 哈希/桶统计。
- `fps` 字段和截图时间受机器影响，不作为确定性判据；顶点流哈希以同构建/同架构为口径。
- 回放会跳过皮肤网络抓取、自动 AI、低级鼠标钩子和显示不变量检查；这些路径仍需手工冒烟（S14/S15/S17）。
- 回放脚本不要派发依赖真实桌面的技能（`launch_app`/搜索点击等）或依赖低级鼠标钩子的 UI 点击；M0 脚本覆盖待机、手动行走、召唤/社交、生存跳跃、技能行走。`rand()` 沿用 CRT 默认种子（全仓库无 `srand`），同构建可复现。
- M0 未修改 `recipe.cpp`/`mining.cpp` 的外部 `data\mc` 读取逻辑（资源合规修复归 M1）。
- M0 未做 M1 的数据表收拢、`main.cpp` 拆分或渲染/窗口重构；新增的 `SetDebugTag`、环境变量检查、输入/时钟包装默认全部直通原实现。
- 基线中 `fore` 渲染器虽被初始化并分配 tag，但主循环不调用其 `EndFrame`（世界绘制后直接隐藏 `g_foreHwnd`），因此不会产生 `fore.jsonl`；`view` 渲染器仅在视图窗口可见时出帧。

## 8. M0 变更清单（供复核）

| 文件 | 变更 |
| --- | --- |
| `src/debug_hooks.h/.cpp`（新增） | 环境变量、FNV 哈希、帧 dump 写文件、WIC PNG 编码、回放脚本解析/输入覆盖/IPC 队列/输出、`SimMillis` |
| `src/renderer.h/.cpp` | `SetDebugTag` + `DebugDumpFrame`（`EndFrame` 入口按 `PET_DUMP_FRAMES` 输出），不改绘制逻辑 |
| `src/main.cpp` | 回放初始化/主循环固定步长与脚本执行、`QueryDisplayEnv`/`BuildWinBoxes`/`GuardDisplayInvariants` 回放分支、窗口 tag、`GetCursorPos`/`GetAsyncKeyState` 改走 `dbg::` 包装、截图 tick、状态指纹与 IPC 回放分发、回放时跳过皮肤抓取/自动 AI/自动读档与退出存档 |
| `src/player.cpp` / `src/arrows.cpp` / `src/skills_nav.cpp` / `src/skills_social.cpp` | 输入读取改走 `dbg::CursorPos`/`dbg::AsyncKeyState`（非回放直通）；回放时 `TryEnterWindow` 返回 false、禁用“前台窗口承接”分支 |
| `src/mobs.cpp` / `src/dropitems.cpp` | 屏幕边界读取 `GetSystemMetrics` 改走 `dbg::ScreenW`/`dbg::ScreenH`（回放固定 1920x1080） |
| `src/particles.h/.cpp` | 新增只读 RNG 探针 `PrProbe`（不推进粒子/掉落随机序列）供状态指纹使用 |
| `src/mining.cpp` | `GetTickCount64` 改走 `dbg::SimMillis`（非回放直通；回放为虚拟毫秒） |
| `src/main.cpp`（回放时钟补充） | AI 挖掘超时与抓取/抛掷采样时间同样改用 `dbg::SimMillis`；回放时 world/fore 画布固定 1920x1080 |
| `CMakeLists.txt` | 仅 `pet` 目标新增 `src/debug_hooks.cpp` |
| `tests/replay/*.txt` | 5 个回放脚本（idle / manual walk / summon social / survival jump / skill walk） |
| `tools/make_replay_fixture.py`、`tools/run_replay.ps1`、`tools/replay_compare.py` | 隔离夹具、回放执行、哈希比对 |
| `tools/smoke_matrix.md`、`tools/perf_sample.ps1` | 手工冒烟矩阵、性能采样 |
| `.github/workflows/m0-baseline.yml` | Windows Release 构建 + `petctl`/`petchat` 启动冒烟 + 非阻塞回放冒烟 |
