# M0 冒烟矩阵（手工回归清单）

每次里程碑合并前至少跑受影响子集；M0 基线、M5、M7 必须全量。
记录格式：`构建号 / 机器 / Windows 版本 / DPI / 任务栏位置 / 参考机分辨率 / 操作人 / 日期`。

## 0. 基线记录头

| 项 | 值 |
| --- | --- |
| 构建 | `Release` @ commit `__________` |
| 机器 / OS | `__________` |
| DPI / 任务栏 | `__________` |
| 其他窗口（用于窗台） | `__________` |
| 操作人 / 日期 | `__________` |

## 1. M0 夹具快速使用

```powershell
# 1) 构建（Windows 参考机）
cmake -S . -B build -A x64
cmake --build build --config Release --parallel

# 2) 确定性回放（自动生成隔离 APPDATA + 假 26.1 根目录，不含任何 MC 资产）
powershell -ExecutionPolicy Bypass -File tools\run_replay.ps1 -Exe build\Release\pet.exe -Script tests\replay\01_idle.txt -Out $env:TEMP\replay_a.log
powershell -ExecutionPolicy Bypass -File tools\run_replay.ps1 -Exe build\Release\pet.exe -Script tests\replay\01_idle.txt -Out $env:TEMP\replay_b.log
python tools\replay_compare.py $env:TEMP\replay_a.log $env:TEMP\replay_b.log   # 期望 OK

# 3) 渲染流 dump（每个窗口一个 <tag>.jsonl；默认最多 120 帧）
$env:PET_DUMP_FRAMES = "$env:TEMP\pet_frames"
$env:PET_DUMP_FRAMES_MAX = "120"

# 4) 截图（正常模式运行，默认启动后 3000 ms 截一次；输出到本地目录，勿提交）
$env:PET_CAPTURE_DIR = "$env:TEMP\pet_capture"
$env:PET_CAPTURE_AT = "4000"
```

说明：

- `PET_REPLAY` 固定 `dt = 1/120`、固定显示环境 `1920x1080 @96DPI / scale=4.0 / 底部 40px 任务栏`，不枚举真实桌面窗口，禁用皮肤抓取/自动 AI/鼠标低级钩子/TryEnterWindow；状态哈希覆盖世界、宠物、背包、生存、挖掘、掉落物、怪物、箭、熔炉与 RNG。
- 回放输出：`PET_REPLAY_OUT`（未设时写 `%TEMP%\pet_replay.log`），每 60 步输出 `step` 行，脚本 `state <label>` 会在对应步数输出同名行；`tools/replay_compare.py` 逐行比对。
- 渲染 dump：`<tag>` 按槽位为 `pet0`、`pet1`…，以及 `world`；开启视图窗口时另有 `view`（基线主循环不绘制 `fore`，不会生成 `fore.jsonl`）。每行 JSON 含 `w/h/total/draws/hash/fps/buckets[{k,n,d}]`。`hash` 仅为顶点流哈希，不含贴图像素，可提交仓库。
- 截图含 Minecraft 版权贴图，**只留在本地参考目录，不提交 Git**。

## 2. 功能冒烟（S01–S18）

| 编号 | 场景 | 步骤要点 | 期望 | 结果（Pass/Fail/NA） | 备注/证据 |
| --- | --- | --- | --- | --- | --- |
| S01 | 首次启动无资源/错误目录 | 空 `APPDATA` 启动；再填一个不存在的 `mcPath` | 明确显示未就绪；不崩、不静默写坏配置；可重新选择/填写目录 | | |
| S02 | 1 只宠物待机 60s | 正常配置启动，观察 60s | 透明窗无黑底/残影；动画、名牌、气泡正常；CPU 在基线范围 | | |
| S03 | 召唤/取消 4 只宠物 | `petctl` 逐个召唤 2–4 再取消 | 每只窗口/皮肤正确；数量回到 1；无句柄/内存突增 | | |
| S04 | 抓取/拖动/抛掷 | 左键拖宠物、甩出、撞墙/落地 | 位置连续、无瞬移；鼠标捕获释放正确；可再次抓取 | | |
| S05 | 窗台跟随 | 开两个普通窗口，跳上窗台，移动/最小化宿主窗口 | 能站上/跟随/离开窗台；不穿模、不永久卡在 layer=1 | | |
| S06 | 前景/背景带 | 切换 `z` 带、穿方块、站在方块顶 | 与基线一致；遮挡关系正确 | | |
| S07 | 挖掘/放置（前/后带） | 空手/镐/斧/铲/剑分别挖不同硬度方块；火把、床、放置与吸附 | 掉落、工具消耗、音效、支持规则正确 | | |
| S08 | 光照/下落方块/熔炉 | 放置光源与受重力方块；放熔炉烧炼 | 亮度传播、沙落、燃烧/进度与基线一致 | | |
| S09 | 创造背包 | 7 个 tab、滚动、取放、丢弃、右键分堆 | 命中区与绘制一致；无重复/消失物品 | | |
| S10 | 生存流程 | 切生存：受伤、坠落、进食、2x2/3x3 合成、熔炉、工具耐久 | 生命/饥饿/消耗/结果与基线一致 | | |
| S11 | 生物/战斗 | 生成 5 种生物、攻击、被击退、苦力怕爆炸、箭/三叉戟 | 战斗数值、掉落、箭回收与爆炸表现正确 | | |
| S12 | 床/交互 | 放置床并睡觉；右键交互、快捷键、手势 | 入夜/醒来与点击语义正确 | | |
| S13 | 会话保存/恢复 | 改世界/背包/炉子后退出保存，重启读取 | 世界、背包、炉子、位置、生存状态完整恢复 | | |
| S14 | 显示变化 | 改分辨率、DPI 125/150、任务栏自动隐藏开关、Explorer 重启 | 自动恢复或明确提示重启；不再静默退出/清场丢档 | | |
| S15 | 皮肤/披风 | 离线默认、已有 `skin.png`、断网/无效名称 | 不阻塞启动；失败回退默认皮肤，不崩 | | |
| S16 | 控制面板 | `petctl` 7 个 tab、向导、聊天、状态刷新 | 与 `pet` 双向同步；面板不卡死 | | |
| S17 | AI 安全 | 未配置 / 仅 SAY / 开启实验开关后执行一个桌面动作 / 注入标题 | 默认关闭；未授权不执行；无 PowerShell 兜底；拒绝越权 | | |
| S18 | 30 分钟 soak | 4 宠物 + 世界 + 交互 30 分钟 | 内存/句柄/线程无持续增长；FPS 稳定；日志无刷屏 | | |

## 3. M0 新增验证项

| 编号 | 项 | 判据 | 结果 | 证据路径 |
| --- | --- | --- | --- | --- |
| V01 | 重复回放 | 同一脚本、同一构建连跑 3 次，`replay_compare.py` 两两 OK | | |
| V02 | 五个脚本 | `01_idle`、`02_manual_walk`、`03_summon_social`、`04_survival_jump`、`05_skill_walk` 退出码 0 | | |
| V03 | 错误脚本 | 含未知指令/坏 key 的脚本 → 退出码 2，`PET_REPLAY_OUT` 有 parse error | | |
| V04 | 无 MC 资源回放 | 不生成 fixture 直接回放 → 退出码 2，日志明确 `MC not ready` | | |
| V05 | 渲染 dump | 固定场景 120 帧内 `pet0.jsonl`、`world.jsonl` 生成（`view.jsonl` 需 `viewWin=1`；`fore` 基线不绘制），字段完整，含 `hash/draws/total/buckets` | | |
| V06 | 渲染 dump 可复现 | 同一构建、同一场景两次运行，`pet0.jsonl` 同帧 `hash`/`total`/`draws` 一致 | | |
| V07 | 截图 | 设置 `PET_CAPTURE_DIR/AT` 后得到 `pet1.png/world.png/capture_meta.txt`，PNG 可打开 | | |
| V08 | 默认无副作用 | 不设置任何 `PET_*` 环境变量启动，行为与基线 fdffc51 一致 | | |

## 4. 失败处理

- 任何 S 项失败先对照 `baseline-fdffc51` 构建复现，确认是否为回归；
- 记录 `%TEMP%\pet_fetch.log` 相关时间段、`PET_REPLAY_OUT`、`PET_DUMP_FRAMES` 目录和 `capture_meta.txt` 作为证据；截图本地保留，不提交仓库。
