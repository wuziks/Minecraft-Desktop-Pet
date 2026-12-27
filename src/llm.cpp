
#include "llm.h"
#include "petcfg.h"
#include <winhttp.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cwchar>
#include <algorithm>
#include <mutex>

#pragma comment(lib, "winhttp.lib")

namespace llm {

static std::recursive_mutex g_ctxMx;      
void Lock() { g_ctxMx.lock(); }
void Unlock() { g_ctxMx.unlock(); }

static std::string g_chatDir;
static int g_petId = 1;                   
static std::string g_persona;
static std::vector<std::string> g_memory;
static std::string g_key, g_base, g_model;
static std::string g_lastErr;             




static std::string ReadTextFile(const std::string& path) {
    HANDLE f = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return "";
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart > 0x100000) { CloseHandle(f); return ""; }
    std::string s((size_t)sz.QuadPart, '\0');
    DWORD got = 0;
    ReadFile(f, s.data(), (DWORD)s.size(), &got, nullptr);
    CloseHandle(f);
    s.resize(got);
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        s = s.substr(3);
    return s;
}
static bool WriteTextFile(const std::string& path, const std::string& utf8) {
    HANDLE f = CreateFileA(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                           CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    WriteFile(f, utf8.data(), (DWORD)utf8.size(), &got, nullptr);
    CloseHandle(f);
    return got == utf8.size();
}

std::wstring Utf8ToWide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w((size_t)std::max(n, 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    w.resize(wcslen(w.c_str()));
    return w;
}
std::string WideToUtf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s((size_t)std::max(n, 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    s.resize(strlen(s.c_str()));
    return s;
}




static const char* kDefaultPersona =
    "【你是谁】住在 Windows 任务栏上的 Minecraft 小人，喜欢到处走动、搭方块、开应用。\n"
    "【性格】活泼热心，反应快，偶尔带一点游戏梗。\n"
    "【说话风格】每次 SAY 不超过 20 字，口语化，别用书面语。";

static std::string TrimAscii(std::string s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}
static std::string LowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

bool Init(int petId) {
    if (petId < 1) petId = 1;
    g_petId = petId;
    petcfg::EnsurePetDirs(petId);
    g_chatDir = petcfg::ChatDirA(petId);               
    std::string path = petcfg::ConfigPathA(petId);      
    char buf[256]{};
    GetPrivateProfileStringA("chat", "base", "https://api.deepseek.com", buf, 256, path.c_str());
    g_base = TrimAscii(buf);
    if (g_base.empty()) g_base = "https://api.deepseek.com";
    GetPrivateProfileStringA("chat", "model", "deepseek-flash", buf, 256, path.c_str());
    g_model = TrimAscii(buf);
    if (g_model.empty()) g_model = "deepseek-flash";
    GetPrivateProfileStringA("chat", "apikey", "", buf, 256, path.c_str());
    g_key = TrimAscii(buf);
    if (g_key.empty() && LowerAscii(g_base).find("deepseek.com") != std::string::npos) {
        char env[256]{};
        if (GetEnvironmentVariableA("DEEPSEEK_API_KEY", env, 256)) g_key = TrimAscii(env);
        if (g_key.empty() && GetEnvironmentVariableA("OPENAI_API_KEY", env, 256)) g_key = TrimAscii(env);
    }
    g_persona = ReadTextFile(g_chatDir + "\\persona.txt");
    if (g_persona.empty()) {
        WriteTextFile(g_chatDir + "\\persona.txt", kDefaultPersona);
        g_persona = kDefaultPersona;
    }
    g_memory.clear();
    std::string mem = ReadTextFile(g_chatDir + "\\memory.txt");
    size_t pos = 0;
    while (pos <= mem.size()) {
        size_t e = mem.find('\n', pos);
        std::string line = mem.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        pos = e == std::string::npos ? mem.size() + 1 : e + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) g_memory.push_back(line);
        if (g_memory.size() >= 200) break;
    }
    return true;
}

void UsePet(int petId) { Init(petId); }
int PetId() { return g_petId; }

bool HaveKey() {
    if (!g_key.empty()) return true;
    // Local/custom OpenAI-compatible endpoints (e.g. Ollama) may not require an API key.
    std::string b = LowerAscii(TrimAscii(g_base));
    while (!b.empty() && b.back() == '/') b.pop_back();
    if (b.empty()) return false;
    return b.find("deepseek.com") == std::string::npos;
}
std::string LastError() { return g_lastErr; }
const std::string& Key() { return g_key; }
const std::string& Model() { return g_model; }
const std::string& Base() { return g_base; }
const std::string& ChatDir() { return g_chatDir; }
const std::string& Persona() { return g_persona; }

void AppendPersona(const std::string& utf8) {
    std::string pf = ReadTextFile(g_chatDir + "\\persona.txt");
    if (pf.empty()) pf = kDefaultPersona;
    WriteTextFile(g_chatDir + "\\persona.txt", pf + "\n" + utf8);
    g_persona = pf + "\n" + utf8;
}

static void SaveMemoryFile() {
    std::string out;
    for (const auto& m : g_memory) out += m + "\n";
    WriteTextFile(g_chatDir + "\\memory.txt", out);
}
static bool MemoryHas(const std::string& m) {
    for (const auto& e : g_memory) if (e == m) return true;
    return false;
}
const std::vector<std::string>& Memory() { return g_memory; }
void AddMemory(const std::string& m) {
    if (m.empty() || MemoryHas(m)) return;
    g_memory.push_back(m);
    if (g_memory.size() > 200) g_memory.erase(g_memory.begin());
    SaveMemoryFile();
}
bool DelMemory(const std::string& subUtf8) {
    bool removed = false;
    for (size_t i = 0; i < g_memory.size(); ) {
        if (g_memory[i].find(subUtf8) != std::string::npos) {
            g_memory.erase(g_memory.begin() + i);
            removed = true;
        } else ++i;
    }
    if (removed) SaveMemoryFile();
    return removed;
}
void ClearMemory() {
    g_memory.clear();
    SaveMemoryFile();
}




struct Endpoint {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    bool secure = true;
};

static bool ParseEndpoint(Endpoint& ep) {
    std::wstring raw = Utf8ToWide(g_base);
    size_t a = 0, b = raw.size();
    while (a < b && (raw[a] == L' ' || raw[a] == L'\t' || raw[a] == L'\r' || raw[a] == L'\n')) ++a;
    while (b > a && (raw[b - 1] == L' ' || raw[b - 1] == L'\t' || raw[b - 1] == L'\r' || raw[b - 1] == L'\n')) --b;
    raw = raw.substr(a, b - a);
    if (raw.empty()) return false;
    ep.secure = true;
    if (_wcsnicmp(raw.c_str(), L"http://", 7) == 0) {
        ep.secure = false;
        raw = raw.substr(7);
    } else if (_wcsnicmp(raw.c_str(), L"https://", 8) == 0) {
        ep.secure = true;
        raw = raw.substr(8);
    }
    size_t slash = raw.find(L'/');
    std::wstring auth = slash == std::wstring::npos ? raw : raw.substr(0, slash);
    std::wstring basePath = slash == std::wstring::npos ? L"" : raw.substr(slash);
    size_t q = basePath.find_first_of(L"?#");
    if (q != std::wstring::npos) basePath = basePath.substr(0, q);
    size_t at = auth.rfind(L'@');
    if (at != std::wstring::npos) auth = auth.substr(at + 1);
    if (auth.empty()) return false;
    ep.port = ep.secure ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT;
    std::wstring host = auth;
    if (auth[0] == L'[') {
        size_t rb = auth.find(L']');
        if (rb == std::wstring::npos) return false;
        host = auth.substr(1, rb - 1);
        if (rb + 1 < auth.size() && auth[rb + 1] == L':') {
            int port = _wtoi(auth.c_str() + rb + 2);
            if (port <= 0 || port > 65535) return false;
            ep.port = (INTERNET_PORT)port;
        }
    } else {
        size_t colon = auth.find(L':');
        if (colon != std::wstring::npos) {
            if (auth.find(L':', colon + 1) != std::wstring::npos) return false;
            int port = _wtoi(auth.c_str() + colon + 1);
            if (port <= 0 || port > 65535) return false;
            ep.port = (INTERNET_PORT)port;
            host = auth.substr(0, colon);
        }
    }
    if (host.empty()) return false;
    std::wstring p = basePath;
    while (!p.empty() && p.back() == L'/') p.pop_back();
    static const std::wstring kSuffix = L"/chat/completions";
    if (p.size() >= kSuffix.size() &&
        _wcsicmp(p.c_str() + p.size() - kSuffix.size(), kSuffix.c_str()) == 0) {
        // Base URL already points at /chat/completions.
    } else if (p.empty()) {
        // Origin-only base URLs (including local Ollama) default to /v1/chat/completions.
        p = L"/v1/chat/completions";
    } else {
        p += kSuffix;
    }
    ep.host = host;
    ep.path = p;
    return true;
}

static bool HttpPost(const Endpoint& ep, const std::string& body, std::string& out, DWORD recvMs = 30000) {
    DWORD access = WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
    if (_wcsicmp(ep.host.c_str(), L"localhost") == 0 ||
        _wcsicmp(ep.host.c_str(), L"127.0.0.1") == 0 ||
        _wcsicmp(ep.host.c_str(), L"::1") == 0)
        access = WINHTTP_ACCESS_TYPE_NO_PROXY;
    HINTERNET ses = WinHttpOpen(L"wincraft-llm/1.0", access,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return false;
    WinHttpSetTimeouts(ses, 15000, 15000, 15000, recvMs);
    bool ok = false;
    char err[256]{};
    HINTERNET con = WinHttpConnect(ses, ep.host.c_str(), ep.port, 0);
    if (con) {
        HINTERNET req = WinHttpOpenRequest(con, L"POST", ep.path.c_str(), nullptr,
                                           WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           ep.secure ? WINHTTP_FLAG_SECURE : 0);
        if (req) {
            std::wstring hdr = L"Content-Type: application/json\r\n";
            if (!g_key.empty()) hdr += L"Authorization: Bearer " + Utf8ToWide(g_key) + L"\r\n";
            if (WinHttpSendRequest(req, hdr.c_str(), (DWORD)-1,
                                   (LPVOID)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0) &&
                WinHttpReceiveResponse(req, nullptr)) {
                for (;;) {
                    DWORD av = 0;
                    if (!WinHttpQueryDataAvailable(req, &av) || !av) break;
                    std::string chunk(av, '\0');
                    DWORD got = 0;
                    if (!WinHttpReadData(req, chunk.data(), av, &got)) break;
                    out.append(chunk, 0, got);
                }
                DWORD sc = 0, scSz = sizeof(sc);
                bool statusOk = true;
                if (WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                        nullptr, &sc, &scSz, 0) && sc != 200) {
                    std::string hostU = WideToUtf8(ep.host);
                    snprintf(err, sizeof(err), "HTTP %u @ %s: %.120s", sc, hostU.c_str(), out.c_str());
                    statusOk = false;
                }
                ok = statusOk;
            } else {
                snprintf(err, sizeof(err), "send/recv fail gle=%lu", GetLastError());
            }
            WinHttpCloseHandle(req);
        } else {
            snprintf(err, sizeof(err), "openrequest fail gle=%lu", GetLastError());
        }
        WinHttpCloseHandle(con);
    } else {
        snprintf(err, sizeof(err), "connect fail gle=%lu", GetLastError());
    }
    WinHttpCloseHandle(ses);
    g_lastErr = err;
    return ok;
}



std::string Utf8Fix(const std::string& s) {
    static const char FFFD[] = "\xEF\xBF\xBD";
    auto cont = [](unsigned char x, unsigned char l, unsigned char h) { return x >= l && x <= h; };
    std::string o; o.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { o += (char)c; ++i; continue; }
        size_t need = 0; unsigned char lo = 0x80, hi = 0xBF;
        if (c >= 0xC2 && c <= 0xDF) need = 1;
        else if (c == 0xE0) { need = 2; lo = 0xA0; }
        else if ((c >= 0xE1 && c <= 0xEC) || c == 0xEE || c == 0xEF) need = 2;
        else if (c == 0xED) { need = 2; hi = 0x9F; }        
        else if (c == 0xF0) { need = 3; lo = 0x90; }
        else if (c >= 0xF1 && c <= 0xF3) need = 3;
        else if (c == 0xF4) { need = 3; hi = 0x8F; }        
        else { o += FFFD; ++i; continue; }                  
        bool ok = i + need < s.size();
        if (ok) {
            if (!cont((unsigned char)s[i + 1], lo, hi)) ok = false;
            else if (need >= 2 && !cont((unsigned char)s[i + 2], 0x80, 0xBF)) ok = false;
            else if (need >= 3 && !cont((unsigned char)s[i + 3], 0x80, 0xBF)) ok = false;
        }
        if (ok) {
            o += (char)c;
            for (size_t k = 0; k < need; ++k) o += s[i + 1 + k];
            i += need + 1;
        } else {
            o += FFFD; ++i;                                 
            size_t k = 0;                                   
            while (k < need && i < s.size() &&
                   (unsigned char)s[i] >= 0x80 && (unsigned char)s[i] <= 0xBF) { ++i; ++k; }
        }
    }
    return o;
}

std::string JsonEsc(const std::string& sRaw) {
    const std::string s = Utf8Fix(sRaw);   
    std::string o;
    for (char c : s) {
        switch (c) {
        case '"':  o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n";  break;
        case '\r': o += "\\r";  break;
        case '\t': o += "\\t";  break;
        case '\b': o += "\\b";  break;
        case '\f': o += "\\f";  break;
        default:
            if ((unsigned char)c < 0x20) {              
                char u6[8];                             
                snprintf(u6, 8, "\\u%04X", (unsigned char)c);
                o += u6;
            } else o += c;
        }
    }
    return o;
}


static std::string FinishReason(const std::string& js) {
    size_t p = js.find("\"finish_reason\":\"");
    if (p == std::string::npos) return "";
    p += 17;
    size_t e = js.find('"', p);
    return e == std::string::npos ? "" : js.substr(p, e - p);
}

static bool HasReasoning(const std::string& js) {
    return js.find("\"reasoning_content\"") != std::string::npos;
}

static std::string ExtractContent(const std::string& js) {
    const std::string key = "\"content\"";
    size_t pos = 0;
    while (pos < js.size()) {
        size_t p = js.find(key, pos);
        if (p == std::string::npos) return "";
        p += key.size();
        while (p < js.size() && (js[p] == ' ' || js[p] == '\t' || js[p] == '\r' || js[p] == '\n')) ++p;
        if (p >= js.size() || js[p] != ':') { pos = p; continue; }
        ++p;
        while (p < js.size() && (js[p] == ' ' || js[p] == '\t' || js[p] == '\r' || js[p] == '\n')) ++p;
        if (p >= js.size() || js[p] != '"') { pos = p; continue; }
        ++p;
        std::string o;
        while (p < js.size()) {
            char c = js[p];
            if (c == '"') return o;
            if (c == '\\' && p + 1 < js.size()) {
                char e = js[++p];
                switch (e) {
                case 'n': o += '\n'; break;
                case 't': o += '\t'; break;
                case 'r': o += '\r'; break;
                case '"': o += '"';  break;
                case '\\': o += '\\'; break;
                case '/': o += '/';  break;
                case 'u': {
                    if (p + 4 < js.size()) {
                        wchar_t w[2] = { (wchar_t)strtoul(js.substr(p + 1, 4).c_str(), nullptr, 16), 0 };
                        int un = WideCharToMultiByte(CP_UTF8, 0, w, 1, nullptr, 0, nullptr, nullptr);
                        if (un > 0) {
                            std::string u((size_t)un, '\0');
                            WideCharToMultiByte(CP_UTF8, 0, w, 1, u.data(), un, nullptr, nullptr);
                            o += u;
                        }
                        p += 4;
                    }
                    break;
                }
                default: o += e;
                }
                ++p;
            } else { o += c; ++p; }
        }
        return o;
    }
    return "";
}

void SetModel(const std::string& utf8) {  
                                          
    g_model = utf8;
}
void SetKey(const std::string& utf8) { g_key = utf8; }
void SetBase(const std::string& utf8) { g_base = utf8; }
void SetThinking(bool on) { (void)on; }

std::string Complete(const std::vector<Msg>& msgs, int maxTokens, float temp) {
    g_lastErr.clear();
    if (g_base.empty()) { g_lastErr = "no base url"; return ""; }
    if (g_model.empty()) { g_lastErr = "no model"; return ""; }
    Endpoint ep;
    if (!ParseEndpoint(ep)) { g_lastErr = "invalid base url"; return ""; }
    std::string body = "{\"model\":\"" + JsonEsc(g_model) + "\",\"messages\":[";
    bool first = true;
    for (const auto& m : msgs) {
        if (!first) body += ",";
        first = false;
        body += "{\"role\":\"" + JsonEsc(m.role) + "\",\"content\":\"" + JsonEsc(m.content) + "\"}";
    }
    char tail[96];
    snprintf(tail, 96, "],\"stream\":false,\"max_tokens\":%d,\"temperature\":%.2f}", maxTokens, (double)temp);
    body += tail;
    std::string resp;
    if (!HttpPost(ep, body, resp, 120000)) return "";
    std::string content = ExtractContent(resp);
    if (content.empty()) {
        char e[400]{};
        snprintf(e, 400, "empty content (finish_reason=%s, reasoning=%s): %.160s",
                 FinishReason(resp).empty() ? "?" : FinishReason(resp).c_str(),
                 HasReasoning(resp) ? "有" : "无", resp.c_str());
        g_lastErr = e;
    }
    return content;
}




static std::string HistEsc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '\n') o += "\\n";
        else if (c == '\t') o += "\\t";
        else o += c;
    }
    return o;
}
static std::string HistUnesc(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() && (s[i + 1] == 'n' || s[i + 1] == 't')) {
            o += s[i + 1] == 'n' ? '\n' : '\t';
            ++i;
        } else o += s[i];
    }
    return o;
}
static std::string HistPath(const char* which) {
    return g_chatDir + (which[0] == 'a' ? "\\auto_history.txt" : "\\history.txt");
}
void HistAppend(const char* which, const char* role, const std::string& content) {
    HANDLE f = CreateFileA(HistPath(which).c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    std::string line = std::string(role[0] == 'u' ? "U" : "A") + "\t" + HistEsc(content) + "\r\n";
    DWORD got = 0;
    WriteFile(f, line.data(), (DWORD)line.size(), &got, nullptr);
    CloseHandle(f);
}
std::vector<Msg> HistLoad(const char* which, int max) {
    std::vector<Msg> out;
    std::string all = ReadTextFile(HistPath(which));
    size_t pos = 0;
    while (pos <= all.size() && (int)out.size() < max) {
        size_t e = all.find('\n', pos);
        std::string line = all.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        pos = e == std::string::npos ? all.size() + 1 : e + 1;
        while (!line.empty() && (line.back() == '\r')) line.pop_back();
        if (line.size() >= 3 && (line[0] == 'U' || line[0] == 'A') && line[1] == '\t')
            out.push_back({ line[0] == 'U' ? "user" : "assistant", HistUnesc(line.substr(2)) });
    }
    return out;
}




static BOOL CALLBACK SeenEnumProc(HWND h, LPARAM lp) {
    auto* out = (std::vector<SeenWin>*)lp;
    if (out->size() >= 24) return TRUE;                       
                                                              
    if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
    int cloaked = 0;
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || cloaked) return TRUE;
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return TRUE;
    wchar_t cls[64]{};
    GetClassNameW(h, cls, 64);
    if (!wcsncmp(cls, L"PET_", 4) || !wcscmp(cls, L"Shell_TrayWnd") ||
        !wcscmp(cls, L"Shell_SecondaryTrayWnd") || !wcscmp(cls, L"Progman") ||
        !wcscmp(cls, L"WorkerW")) return TRUE;
    RECT rc{};
    if (!GetWindowRect(h, &rc)) return TRUE;
    RECT vs{};
    if (!GetWindowRect(GetDesktopWindow(), &vs)) vs = { 0, 0, 1920, 1200 };
    if (rc.right <= vs.left || rc.left >= vs.right || rc.bottom <= vs.top || rc.top >= vs.bottom) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    static wchar_t exeBuf[MAX_PATH] = L"unknown";
    const wchar_t* exe = exeBuf;
    lstrcpynW(exeBuf, L"unknown", MAX_PATH);
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        DWORD sz = MAX_PATH;
        QueryFullProcessImageNameW(p, 0, exeBuf, &sz);
        CloseHandle(p);
        const wchar_t* sl = wcsrchr(exeBuf, L'\\');
        if (sl) exe = sl + 1;
    }
    wchar_t title[96]{};
    GetWindowTextW(h, title, 96);
    SeenWin w{ exe, title, rc };
    out->push_back(w);
    return TRUE;
}

std::vector<SeenWin> SeeWindows() {
    std::vector<SeenWin> v;
    EnumWindows(SeenEnumProc, (LPARAM)&v);
    return v;
}

static std::string DesktopFilesText() {
    wchar_t dp[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, SHGFP_TYPE_CURRENT, dp)))
        return "";
    std::string s;
    WIN32_FIND_DATAW fd{};
    HANDLE f = FindFirstFileW((std::wstring(dp) + L"\\*").c_str(), &fd);
    int n = 0;
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (fd.cFileName[0] == L'.') continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) continue;
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                s += "- " + WideToUtf8(fd.cFileName) + "\n";
            if (++n >= 20) break;
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    return s;
}

std::string SeenText(const std::string& facing, long petX) {
    std::vector<SeenWin> v = SeeWindows();
    
    std::vector<SeenWin> vis;
    for (const auto& w : v) {
        if (facing == "back") { vis.push_back(w); continue; }
        if (facing == "right" && w.rc.left > petX) vis.push_back(w);
        else if (facing == "left" && w.rc.right < petX) vis.push_back(w);
    }
    std::string s;
    if (facing == "front")
        return "（你面向屏幕外的用户，桌面的窗口和文件都在你身后，看不到）\n";
    if (vis.empty())
        return "（这个方向什么都没有）\n";
    for (const auto& w : vis) {
        std::string t = WideToUtf8(w.title);
        if (t.size() > 48) t = t.substr(0, 48) + "...";
        char row[512];
        snprintf(row, 512, "- %s \"%s\" rect=(%ld,%ld)-(%ld,%ld)\n",
                 WideToUtf8(w.exe).c_str(), t.c_str(),
                 (long)w.rc.left, (long)w.rc.top, (long)w.rc.right, (long)w.rc.bottom);
        s += row;
    }
    if (facing == "back") {
        std::string files = DesktopFilesText();
        if (!files.empty()) s += "【桌面文件】\n" + files;
    }
    return s;
}

}  
