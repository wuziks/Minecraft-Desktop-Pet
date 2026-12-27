#pragma once

// M0 基线验证夹具（仅调试/测试用，默认全部关闭，不影响正常运行路径）。
// 详见 refactor-plan.md M0 与 tools/smoke_matrix.md。
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace dbg {

uint64_t Fnv1a64(const void* data, size_t size, uint64_t seed = 1469598103934665603ULL);

// ---- PET_DUMP_FRAMES / PET_DUMP_FRAMES_MAX ----
bool FrameDumpEnabled();
int  FrameDumpMax();
void AppendFrameDump(const std::string& tag, const std::string& jsonLine);
void SetMeasuredFps(float fps);
float MeasuredFps();

// ---- PET_CAPTURE_DIR / PET_CAPTURE_AT ----
bool CaptureDue();                       // 只返回一次 true
const std::wstring& CaptureDir();
bool SavePngBGRA(const std::wstring& path, const uint8_t* bgra, int w, int h);
bool EnsureDir(const std::wstring& dir);

// ---- PET_REPLAY ----
struct ReplayIpc {
    std::string cmd;                     // IPC_* 名称或十进制数
    int petId = 1;
    int argKind = 0;                     // 0=无参, 1=u32(num:), 2=utf8(str:), 3=utf16(wstr:)
    uint32_t num = 0;
    std::string text;                    // UTF-8
};

bool ReplayInit();                       // 读取 PET_REPLAY；只要环境变量存在就返回 true
bool ReplayActive();
bool ReplayFailed();
void ReplayMarkFailed();
int  ReplayCompleted();                  // 已完成的固定步数
void ReplayBeginStep();                  // 应用本步开始前的输入/IPC 指令
bool ReplayNextIpc(ReplayIpc& out);
void ReplayEndStep();                    // completed++
void ReplayPopStateLabels(std::vector<std::string>& labels); // 本步结束后的 state 标签 + 每 60 步自动标签
bool ReplayDone();                       // completed >= 脚本结束步
void AppendReplayLine(const std::string& line);
const std::wstring& ReplayOutputPath();
unsigned long long SimMillis();          // 正常=GetTickCount64；回放=completed * 1000 / 120

// 输入覆盖：replay 未启用时原样转发 Win32，启用时返回脚本状态
BOOL CursorPos(LPPOINT p);
SHORT AsyncKeyState(int vk);

// 屏幕尺寸覆盖：replay 固定 1920x1080，正常模式取 GetSystemMetrics
int ScreenW();
int ScreenH();

} // namespace dbg
