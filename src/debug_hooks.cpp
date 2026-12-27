#include "debug_hooks.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include "log.h"

using Microsoft::WRL::ComPtr;

namespace dbg {
namespace {

std::wstring GetEnvW(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return L"";
    std::wstring s(n, L'\0');
    DWORD got = GetEnvironmentVariableW(name, s.data(), n);
    if (got == 0) return L"";
    s.resize(got);
    return s;
}

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::string Trim(std::string s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::string Lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool SplitFirst(const std::string& in, std::string& first, std::string& rest) {
    size_t i = 0;
    while (i < in.size() && (in[i] == ' ' || in[i] == '\t')) ++i;
    if (i >= in.size()) return false;
    size_t j = i;
    while (j < in.size() && in[j] != ' ' && in[j] != '\t') ++j;
    first = in.substr(i, j - i);
    size_t k = j;
    while (k < in.size() && (in[k] == ' ' || in[k] == '\t')) ++k;
    rest = in.substr(k);
    return true;
}

int KeyFromName(std::string s) {
    s = Lower(Trim(s));
    if (s.empty()) return -1;
    if (s.size() == 1) {
        char c = s[0];
        if (c >= 'a' && c <= 'z') return c - 'a' + 'A';
        if ((c >= '0' && c <= '9') || c == ' ') return (unsigned char)c;
    }
    if (s == "space") return VK_SPACE;
    if (s == "shift") return VK_SHIFT;
    if (s == "ctrl" || s == "control") return VK_CONTROL;
    if (s == "alt") return VK_MENU;
    if (s == "enter" || s == "return") return VK_RETURN;
    if (s == "esc" || s == "escape") return VK_ESCAPE;
    if (s == "tab") return VK_TAB;
    if (s == "lbutton") return VK_LBUTTON;
    if (s == "rbutton") return VK_RBUTTON;
    if (s == "backspace") return VK_BACK;
    bool digits = true;
    for (char c : s) if (!std::isdigit((unsigned char)c)) { digits = false; break; }
    if (digits) {
        long v = strtol(s.c_str(), nullptr, 10);
        if (v > 0 && v < 256) return (int)v;
    }
    return -1;
}

// ---------------- PET_DUMP_FRAMES ----------------

struct FrameDumpState {
    bool inited = false;
    bool enabled = false;
    std::wstring dir;
    int maxFrames = 120;
    std::unordered_map<std::string, FILE*> files;
};

float g_measuredFps = 0.0f;

FrameDumpState& FDS() {
    static FrameDumpState s;
    return s;
}

void InitFrameDump() {
    FrameDumpState& s = FDS();
    if (s.inited) return;
    s.inited = true;
    s.dir = GetEnvW(L"PET_DUMP_FRAMES");
    if (s.dir.empty()) return;
    EnsureDir(s.dir);
    std::wstring m = GetEnvW(L"PET_DUMP_FRAMES_MAX");
    if (!m.empty()) {
        int v = _wtoi(m.c_str());
        if (v > 0) s.maxFrames = v;
    }
    s.enabled = true;
}

// ---------------- PET_CAPTURE_DIR ----------------

struct CaptureState {
    bool inited = false;
    bool enabled = false;
    bool done = false;
    std::wstring dir;
    unsigned long long startTick = 0;
    unsigned long long delayMs = 3000;
};

CaptureState& CAPS() {
    static CaptureState s;
    return s;
}

void InitCapture() {
    CaptureState& s = CAPS();
    if (s.inited) return;
    s.inited = true;
    s.dir = GetEnvW(L"PET_CAPTURE_DIR");
    if (s.dir.empty()) return;
    EnsureDir(s.dir);
    std::wstring at = GetEnvW(L"PET_CAPTURE_AT");
    if (!at.empty()) {
        long long v = _wtoi64(at.c_str());
        if (v < 0) v = 0;
        s.delayMs = (unsigned long long)v;
    }
    s.startTick = GetTickCount64();
    s.enabled = true;
}

// ---------------- PET_REPLAY ----------------

struct ReplayCmd {
    enum Kind { KeyDown, KeyUp, Cursor, Ipc, State } kind = KeyDown;
    int step = 0;
    int a = 0, b = 0;
    ReplayIpc ipc;
    std::string label;
};

struct ReplayStore {
    bool active = false;
    bool failed = false;
    int completed = 0;
    int endStep = 0;
    int lastAutoStep = -1;
    std::vector<ReplayCmd> inputs;
    std::vector<ReplayCmd> states;
    size_t inputPos = 0;
    size_t statePos = 0;
    std::vector<ReplayIpc> pendingIpc;
    std::unordered_set<int> keysDown;
    int cursorX = 960;
    int cursorY = 540;
    std::wstring outPath;
};

ReplayStore& RPS() {
    static ReplayStore s;
    return s;
}

bool ParseScript(const std::string& content, ReplayStore& s, std::string& err) {
    int cur = 0;
    int endStep = 0;
    size_t pos = 0;
    int lineNo = 0;
    while (pos <= content.size()) {
        size_t nl = content.find('\n', pos);
        std::string raw = (nl == std::string::npos) ? content.substr(pos) : content.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? content.size() + 1 : nl + 1;
        ++lineNo;
        std::string line = Trim(raw);
        if (line.empty() || line[0] == '#') continue;
        std::string dir, rest;
        if (!SplitFirst(line, dir, rest)) continue;
        dir = Lower(dir);
        if (dir == "wait") {
            std::string n = Trim(rest);
            if (n.empty()) { err = "line " + std::to_string(lineNo) + ": wait needs steps"; return false; }
            long v = strtol(n.c_str(), nullptr, 10);
            if (v < 0 || v > 10000000) { err = "line " + std::to_string(lineNo) + ": bad wait"; return false; }
            cur += (int)v;
            if (cur > endStep) endStep = cur;
        } else if (dir == "keydown" || dir == "keyup" || dir == "tap") {
            std::string ktok, tail;
            if (!SplitFirst(rest, ktok, tail)) { err = "line " + std::to_string(lineNo) + ": missing key"; return false; }
            int vk = KeyFromName(ktok);
            if (vk <= 0) { err = "line " + std::to_string(lineNo) + ": unknown key '" + ktok + "'"; return false; }
            ReplayCmd c;
            c.step = cur;
            c.a = vk;
            if (dir == "tap") {
                int n = tail.empty() ? 1 : atoi(tail.c_str());
                if (n < 1) n = 1;
                c.kind = ReplayCmd::KeyDown;
                s.inputs.push_back(c);
                ReplayCmd u = c;
                u.kind = ReplayCmd::KeyUp;
                u.step = cur + n;
                s.inputs.push_back(u);
                if (cur + n + 1 > endStep) endStep = cur + n + 1;
            } else {
                c.kind = (dir == "keydown") ? ReplayCmd::KeyDown : ReplayCmd::KeyUp;
                s.inputs.push_back(c);
                if (cur + 1 > endStep) endStep = cur + 1;
            }
        } else if (dir == "cursor") {
            int x = 0, y = 0;
            if (sscanf(rest.c_str(), "%d %d", &x, &y) != 2) {
                err = "line " + std::to_string(lineNo) + ": cursor needs x y";
                return false;
            }
            ReplayCmd c;
            c.kind = ReplayCmd::Cursor;
            c.step = cur;
            c.a = x;
            c.b = y;
            s.inputs.push_back(c);
            if (cur + 1 > endStep) endStep = cur + 1;
        } else if (dir == "mouse") {
            std::string side, afterSide, act, afterAct;
            if (!SplitFirst(rest, side, afterSide) || !SplitFirst(afterSide, act, afterAct)) {
                err = "line " + std::to_string(lineNo) + ": mouse needs <left|right> <down|up>";
                return false;
            }
            side = Lower(side);
            act = Lower(Trim(act));
            int vk = -1;
            if (side == "left") vk = VK_LBUTTON;
            else if (side == "right") vk = VK_RBUTTON;
            if (vk < 0 || (act != "down" && act != "up")) {
                err = "line " + std::to_string(lineNo) + ": bad mouse args";
                return false;
            }
            ReplayCmd c;
            c.kind = (act == "down") ? ReplayCmd::KeyDown : ReplayCmd::KeyUp;
            c.step = cur;
            c.a = vk;
            s.inputs.push_back(c);
            if (cur + 1 > endStep) endStep = cur + 1;
        } else if (dir == "ipc") {
            std::string cmdTok, tail;
            if (!SplitFirst(rest, cmdTok, tail)) { err = "line " + std::to_string(lineNo) + ": ipc needs command"; return false; }
            int petId = 1;
            std::string arg = Trim(tail);
            if (!arg.empty() && std::isdigit((unsigned char)arg[0])) {
                char* endp = nullptr;
                long v = strtol(arg.c_str(), &endp, 10);
                if (endp && (*endp == '\0' || *endp == ' ' || *endp == '\t')) {
                    petId = (int)v;
                    arg = Trim(std::string(endp));
                }
            }
            ReplayIpc ip;
            ip.cmd = cmdTok;
            ip.petId = petId;
            ip.argKind = 0;
            if (!arg.empty()) {
                if (arg.rfind("num:", 0) == 0) {
                    ip.argKind = 1;
                    ip.num = (uint32_t)strtoul(arg.c_str() + 4, nullptr, 0);
                } else if (arg.rfind("str:", 0) == 0) {
                    ip.argKind = 2;
                    ip.text = arg.substr(4);
                } else if (arg.rfind("wstr:", 0) == 0) {
                    ip.argKind = 3;
                    ip.text = arg.substr(5);
                } else {
                    err = "line " + std::to_string(lineNo) + ": ipc arg must start with num:/str:/wstr:";
                    return false;
                }
            }
            ReplayCmd c;
            c.kind = ReplayCmd::Ipc;
            c.step = cur;
            c.ipc = ip;
            s.inputs.push_back(c);
            if (cur + 1 > endStep) endStep = cur + 1;
        } else if (dir == "state") {
            ReplayCmd c;
            c.kind = ReplayCmd::State;
            c.step = cur;
            c.label = Trim(rest);
            if (c.label.empty()) c.label = "step" + std::to_string(cur);
            s.states.push_back(c);
        } else if (dir == "quit") {
            endStep = cur;
        } else {
            err = "line " + std::to_string(lineNo) + ": unknown directive '" + dir + "'";
            return false;
        }
    }
    std::stable_sort(s.inputs.begin(), s.inputs.end(),
                     [](const ReplayCmd& a, const ReplayCmd& b) { return a.step < b.step; });
    std::stable_sort(s.states.begin(), s.states.end(),
                     [](const ReplayCmd& a, const ReplayCmd& b) { return a.step < b.step; });
    s.endStep = endStep;
    return true;
}

} // namespace

uint64_t Fnv1a64(const void* data, size_t size, uint64_t seed) {
    uint64_t h = seed;
    const uint8_t* p = (const uint8_t*)data;
    for (size_t i = 0; i < size; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

// ---------------- frame dump ----------------

bool FrameDumpEnabled() {
    InitFrameDump();
    return FDS().enabled;
}

int FrameDumpMax() {
    InitFrameDump();
    return FDS().maxFrames;
}

void AppendFrameDump(const std::string& tag, const std::string& jsonLine) {
    FrameDumpState& s = FDS();
    if (!s.enabled) return;
    std::string clean;
    for (char c : tag) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')
            clean.push_back(c);
        else
            clean.push_back('_');
    }
    if (clean.empty()) clean = "unnamed";
    auto it = s.files.find(clean);
    if (it == s.files.end()) {
        std::wstring wclean;
        for (char c : clean) wclean.push_back((wchar_t)(unsigned char)c);
        std::wstring path = s.dir + L"\\" + wclean + L".jsonl";
        FILE* f = nullptr;
        if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return;
        it = s.files.emplace(clean, f).first;
    }
    FILE* f = it->second;
    if (!f) return;
    fprintf(f, "%s\n", jsonLine.c_str());
    fflush(f);
}

void SetMeasuredFps(float fps) {
    g_measuredFps = fps;
}

float MeasuredFps() {
    return g_measuredFps;
}

// ---------------- capture ----------------

bool EnsureDir(const std::wstring& dir) {
    if (dir.empty()) return false;
    if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    size_t pos = dir.find_last_of(L"\\/");
    if (pos != std::wstring::npos && pos > 2) EnsureDir(dir.substr(0, pos));
    CreateDirectoryW(dir.c_str(), nullptr);
    return GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES;
}

const std::wstring& CaptureDir() {
    InitCapture();
    return CAPS().dir;
}

bool CaptureDue() {
    InitCapture();
    CaptureState& s = CAPS();
    if (!s.enabled || s.done) return false;
    if (GetTickCount64() - s.startTick >= s.delayMs) {
        s.done = true;
        return true;
    }
    return false;
}

bool SavePngBGRA(const std::wstring& path, const uint8_t* bgra, int w, int h) {
    if (!bgra || w <= 0 || h <= 0 || path.empty()) return false;
    ComPtr<IWICImagingFactory> f;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&f)))) return false;
    ComPtr<IWICStream> stream;
    if (FAILED(f->CreateStream(&stream))) return false;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> enc;
    if (FAILED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc))) return false;
    if (FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(enc->CreateNewFrame(&frame, nullptr))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize((UINT)w, (UINT)h))) return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt))) return false;
    UINT stride = (UINT)w * 4;
    if (FAILED(frame->WritePixels((UINT)h, stride, stride * (UINT)h, const_cast<BYTE*>(bgra)))) return false;
    if (FAILED(frame->Commit())) return false;
    if (FAILED(enc->Commit())) return false;
    return true;
}

// ---------------- replay ----------------

bool ReplayInit() {
    ReplayStore& s = RPS();
    std::wstring script = GetEnvW(L"PET_REPLAY");
    if (script.empty()) return false;
    s.active = true;
    std::wstring out = GetEnvW(L"PET_REPLAY_OUT");
    if (out.empty()) {
        wchar_t tmp[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tmp);
        out = std::wstring(tmp) + L"pet_replay.log";
    } else {
        size_t slash = out.find_last_of(L"\\/");
        if (slash != std::wstring::npos) EnsureDir(out.substr(0, slash));
    }
    s.outPath = out;
    FILE* of = nullptr;
    if (_wfopen_s(&of, out.c_str(), L"wb") != 0 || !of) {
        s.failed = true;
        Glog("[replay] cannot open output '%s'\n", Narrow(out).c_str());
        return true;
    }
    fclose(of);

    FILE* sf = nullptr;
    if (_wfopen_s(&sf, script.c_str(), L"rb") != 0 || !sf) {
        s.failed = true;
        Glog("[replay] cannot open script '%s'\n", Narrow(script).c_str());
        AppendReplayLine("[replay] failed: cannot open script");
        return true;
    }
    fseek(sf, 0, SEEK_END);
    long sz = ftell(sf);
    fseek(sf, 0, SEEK_SET);
    if (sz <= 0 || sz > 4 * 1024 * 1024) {
        fclose(sf);
        s.failed = true;
        Glog("[replay] bad script size %ld\n", sz);
        AppendReplayLine("[replay] failed: bad script size");
        return true;
    }
    std::string content((size_t)sz, '\0');
    size_t got = fread(content.data(), 1, content.size(), sf);
    fclose(sf);
    content.resize(got);
    if (content.size() >= 3 && (unsigned char)content[0] == 0xEF &&
        (unsigned char)content[1] == 0xBB && (unsigned char)content[2] == 0xBF)
        content.erase(0, 3);
    std::string err;
    if (!ParseScript(content, s, err)) {
        s.failed = true;
        Glog("[replay] parse error: %s\n", err.c_str());
        AppendReplayLine("[replay] parse error: " + err);
        return true;
    }
    AppendReplayLine("[replay] active script=" + Narrow(script) + " steps=" + std::to_string(s.endStep));
    Glog("[replay] active script=%s steps=%d out=%s\n",
         Narrow(script).c_str(), s.endStep, Narrow(out).c_str());
    return true;
}

bool ReplayActive() {
    return RPS().active;
}

bool ReplayFailed() {
    return RPS().failed;
}

void ReplayMarkFailed() {
    RPS().failed = true;
}

int ReplayCompleted() {
    return RPS().completed;
}

void ReplayBeginStep() {
    ReplayStore& s = RPS();
    if (!s.active) return;
    s.pendingIpc.clear();
    int step = s.completed;
    while (s.inputPos < s.inputs.size() && s.inputs[s.inputPos].step <= step) {
        const ReplayCmd& c = s.inputs[s.inputPos++];
        switch (c.kind) {
        case ReplayCmd::KeyDown: s.keysDown.insert(c.a); break;
        case ReplayCmd::KeyUp: s.keysDown.erase(c.a); break;
        case ReplayCmd::Cursor: s.cursorX = c.a; s.cursorY = c.b; break;
        case ReplayCmd::Ipc: s.pendingIpc.push_back(c.ipc); break;
        default: break;
        }
    }
}

bool ReplayNextIpc(ReplayIpc& out) {
    ReplayStore& s = RPS();
    if (s.pendingIpc.empty()) return false;
    out = s.pendingIpc.front();
    s.pendingIpc.erase(s.pendingIpc.begin());
    return true;
}

void ReplayEndStep() {
    ReplayStore& s = RPS();
    if (!s.active) return;
    ++s.completed;
}

void ReplayPopStateLabels(std::vector<std::string>& labels) {
    ReplayStore& s = RPS();
    if (!s.active) return;
    while (s.statePos < s.states.size() && s.states[s.statePos].step == s.completed) {
        labels.push_back(s.states[s.statePos].label);
        ++s.statePos;
    }
    if (s.completed > 0 && s.completed % 60 == 0 && s.lastAutoStep != s.completed) {
        s.lastAutoStep = s.completed;
        labels.push_back("step" + std::to_string(s.completed));
    }
}

bool ReplayDone() {
    ReplayStore& s = RPS();
    if (!s.active) return false;
    return s.completed >= s.endStep;
}

void AppendReplayLine(const std::string& line) {
    ReplayStore& s = RPS();
    if (s.outPath.empty()) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, s.outPath.c_str(), L"ab") != 0 || !f) return;
    fprintf(f, "%s\n", line.c_str());
    fclose(f);
}

const std::wstring& ReplayOutputPath() {
    return RPS().outPath;
}

unsigned long long SimMillis() {
    ReplayStore& s = RPS();
    if (s.active) return (unsigned long long)s.completed * 1000ULL / 120ULL;
    return (unsigned long long)GetTickCount64();
}

BOOL CursorPos(LPPOINT p) {
    ReplayStore& s = RPS();
    if (!s.active) return ::GetCursorPos(p);
    if (p) {
        p->x = s.cursorX;
        p->y = s.cursorY;
    }
    return TRUE;
}

SHORT AsyncKeyState(int vk) {
    ReplayStore& s = RPS();
    if (!s.active) return ::GetAsyncKeyState(vk);
    return s.keysDown.count(vk) ? (SHORT)0x8000 : (SHORT)0;
}

int ScreenW() {
    return RPS().active ? 1920 : GetSystemMetrics(SM_CXSCREEN);
}

int ScreenH() {
    return RPS().active ? 1080 : GetSystemMetrics(SM_CYSCREEN);
}

} // namespace dbg
