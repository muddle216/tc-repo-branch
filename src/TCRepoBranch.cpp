// TCRepoBranch -- Total Commander content plugin (WDX).
//
// Fields:
//   0 Branch    : "trunk" / branch name / relative SVN path when the layout is unknown
//   1 RepoType  : "SVN" or "Git"
//   2 RepoRoot  : absolute path of the working copy root
//   3 RemoteUrl : repository URL (SVN <url>, Git remote "origin" or first remote)
//
// Performance model (this is what keeps a 5000-file directory cheap):
//   * a file list asks for every row and every column, so the only acceptable
//     per-row cost is a hash lookup -- no syscall storms, no child processes;
//   * results are therefore cached twice: directory -> repository root (a few
//     GetFileAttributesW calls, once per directory), and repository root ->
//     branch/url (one svn.exe run, once per working copy, not per directory);
//   * concurrent requests for the same root are de-duplicated through a "busy"
//     marker plus a condition variable, so N parallel column requests produce
//     exactly one svn.exe, not N;
//   * by default the first request for an unknown root is answered synchronously
//     (one short stall) so the whole listing fills in one go instead of every
//     row flashing "..." separately. Set TCREPOBRANCH_DELAY=1 to restore the
//     ft_delayed behaviour where nothing ever blocks the UI;

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <cstring>
#include "contplug.h"

namespace {

// ------------------------------------------------------------------
// tunables
// ------------------------------------------------------------------
const ULONGLONG kSvnTimeoutMs    = 4000;    // hard cap for one svn.exe run
const ULONGLONG kRetryEmptyMs    = 300000;  // retry roots/dirs that yielded nothing
const ULONGLONG kBusyTimeoutMs   = 60000;   // an abandoned "busy" marker expires
const ULONGLONG kWaitForOtherMs  = 8000;    // background callers wait for in-flight work
const size_t    kSoftDirs        = 4000;    // start sweeping idle directories above this
const size_t    kHardDirs        = 20000;   // absolute cap, then hard reset
const ULONGLONG kDirIdleMs       = 1800000; // 30 min untouched -> swept away
const size_t    kMaxRoots        = 4096;
const wchar_t*  kPlaceholder     = L"...";

// ------------------------------------------------------------------
// string / path helpers
// ------------------------------------------------------------------

std::wstring Join(const std::wstring& dir, const wchar_t* name)
{
    std::wstring s = dir;
    while (!s.empty() && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    if (s.empty()) return name;
    if (s.size() == 2 && s[1] == L':') s += L'\\';
    else s += L'\\';
    s += name;
    return s;
}

std::wstring ToLower(std::wstring s)
{
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (c >= L'A' && c <= L'Z') s[i] = (wchar_t)(c - L'A' + L'a');
    }
    return s;
}

std::wstring Trim(const std::wstring& s)
{
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == L' ' || s[b] == L'\t' || s[b] == L'\r' || s[b] == L'\n')) ++b;
    while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'\t' || s[e - 1] == L'\r' || s[e - 1] == L'\n')) --e;
    return s.substr(b, e - b);
}

std::wstring StripTrailingSep(const std::wstring& in)
{
    std::wstring s = in;
    for (;;) {
        if (s.size() <= 1) break;
        if (s.back() != L'\\' && s.back() != L'/') break;
        if (s.size() == 3 && s[1] == L':') break;
        s.pop_back();
    }
    return s;
}

size_t RootLen(const std::wstring& s)
{
    if (s.size() >= 2 && s[0] == L'\\' && s[1] == L'\\') {
        int seps = 0;
        for (size_t i = 2; i < s.size(); ++i) {
            if (s[i] == L'\\' || s[i] == L'/') {
                ++seps;
                if (seps == 2) return i + 1;
            }
        }
        return s.size();
    }
    if (s.size() >= 2 && s[1] == L':') return (s.size() >= 3) ? 3 : s.size();
    return 0;
}

std::wstring ParentDir(const std::wstring& in)
{
    std::wstring s = StripTrailingSep(in);
    if (s.empty()) return s;
    const size_t root = RootLen(s);
    const size_t pos = s.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return s;
    if (pos < root) return s.substr(0, root);
    return s.substr(0, pos);
}

bool IsDirPath(const std::wstring& p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool PathExists(const std::wstring& p)
{
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::wstring ContainerDir(const std::wstring& fileName)
{
    std::wstring p = StripTrailingSep(fileName);
    if (p.empty()) return p;
    if (IsDirPath(p)) return p;
    return ParentDir(p);
}

// ------------------------------------------------------------------
// encoding / file io
// ------------------------------------------------------------------

std::wstring ToWide(const std::string& s)
{
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), NULL, 0);
    UINT cp = CP_UTF8;
    if (n <= 0) {
        cp = CP_ACP;
        n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), NULL, 0);
    }
    if (n <= 0) return std::wstring();
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(cp, (cp == CP_UTF8) ? MB_ERR_INVALID_CHARS : 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

std::wstring FromAnsi(const char* s)
{
    if (!s) return std::wstring();
    int n = MultiByteToWideChar(CP_ACP, 0, s, -1, NULL, 0);
    if (n <= 1) return std::wstring();
    std::wstring w((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_ACP, 0, s, -1, &w[0], n);
    return w;
}

bool ReadFileBytes(const std::wstring& path, std::string& out)
{
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart <= (LONGLONG)(4 << 20)) {
        out.resize((size_t)size.QuadPart);
        DWORD read = 0;
        if (!ReadFile(h, &out[0], (DWORD)out.size(), &read, NULL)) out.clear();
        else out.resize(read);
    }
    CloseHandle(h);
    return !out.empty();
}

// ------------------------------------------------------------------
// optional diagnostics: TCREPOBRANCH_TRACE=<file> logs every svn.exe run
// ------------------------------------------------------------------

void Trace(const std::wstring& line)
{
    wchar_t path[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"TCREPOBRANCH_TRACE", path, (DWORD)(sizeof(path) / sizeof(path[0])));
    if (n == 0 || n >= sizeof(path) / sizeof(path[0])) return;

    HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    std::wstring text = line + L"\r\n";
    std::string utf8;
    int len = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), NULL, 0, NULL, NULL);
    if (len > 0) {
        utf8.resize((size_t)len);
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), &utf8[0], len, NULL, NULL);
        DWORD written = 0;
        WriteFile(h, utf8.data(), (DWORD)utf8.size(), &written, NULL);
    }
    CloseHandle(h);
}

// ------------------------------------------------------------------
// child process helper
// ------------------------------------------------------------------

bool RunCapture(const std::wstring& cmdLine, const std::wstring& cwd,
                std::string& out, DWORD timeoutMs, DWORD* exitCode)
{
    out.clear();
    if (exitCode) *exitCode = (DWORD)-1;

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &sa, OPEN_EXISTING, 0, NULL);

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = (nul != INVALID_HANDLE_VALUE) ? nul : NULL;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));

    std::vector<wchar_t> buf(cmdLine.begin(), cmdLine.end());
    buf.push_back(L'\0');

    BOOL ok = CreateProcessW(NULL, &buf[0], NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL,
                             cwd.empty() ? NULL : cwd.c_str(), &si, &pi);

    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        CloseHandle(rd);
        return false;
    }

    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    bool timedOut = false;
    char tmp[4096];

    for (;;) {
        DWORD avail = 0;
        DWORD n = 0;
        if (PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL) && avail > 0) {
            if (ReadFile(rd, tmp, sizeof(tmp), &n, NULL) && n > 0) {
                out.append(tmp, n);
                continue;
            }
        }
        DWORD w = WaitForSingleObject(pi.hProcess, 15);
        if (w == WAIT_OBJECT_0) {
            while (ReadFile(rd, tmp, sizeof(tmp), &n, NULL) && n > 0) out.append(tmp, n);
            break;
        }
        if (GetTickCount64() > deadline) {
            timedOut = true;
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 500);
            break;
        }
    }

    if (exitCode) {
        DWORD code = (DWORD)-1;
        if (GetExitCodeProcess(pi.hProcess, &code)) *exitCode = code;
    }

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(rd);
    return !timedOut;
}

// ------------------------------------------------------------------
// svn.exe discovery
// ------------------------------------------------------------------

std::wstring FindSvnExe()
{
    wchar_t overridePath[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"TCREPOBRANCH_SVN", overridePath,
                                      (DWORD)(sizeof(overridePath) / sizeof(overridePath[0])));
    if (n > 0 && n < sizeof(overridePath) / sizeof(overridePath[0]) && PathExists(overridePath))
        return overridePath;

    wchar_t found[MAX_PATH * 2];
    wchar_t* filePart = NULL;
    DWORD r = SearchPathW(NULL, L"svn.exe", NULL,
                          (DWORD)(sizeof(found) / sizeof(found[0])), found, &filePart);
    if (r > 0 && r < sizeof(found) / sizeof(found[0])) return found;

    const wchar_t* candidates[] = {
        L"C:\\Program Files\\TortoiseSVN\\bin\\svn.exe",
        L"C:\\Program Files (x86)\\TortoiseSVN\\bin\\svn.exe",
        L"C:\\Program Files\\SlikSvn\\bin\\svn.exe",
        L"C:\\Program Files (x86)\\SlikSvn\\bin\\svn.exe",
        L"C:\\Program Files\\VisualSVN Server\\bin\\svn.exe",
        L"C:\\Program Files (x86)\\VisualSVN Server\\bin\\svn.exe",
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        if (PathExists(candidates[i])) return candidates[i];
    }
    return std::wstring();
}

// ------------------------------------------------------------------
// XML scraps from `svn info --xml`
// ------------------------------------------------------------------

std::wstring XmlUnescape(const std::wstring& s)
{
    std::wstring r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != L'&') { r += s[i]; continue; }
        size_t semi = s.find(L';', i);
        if (semi == std::wstring::npos || semi - i > 10) { r += s[i]; continue; }
        std::wstring ent = s.substr(i + 1, semi - i - 1);
        if (ent == L"amp") r += L'&';
        else if (ent == L"lt") r += L'<';
        else if (ent == L"gt") r += L'>';
        else if (ent == L"quot") r += L'"';
        else if (ent == L"apos") r += L'\'';
        else if (!ent.empty() && ent[0] == L'#') {
            long v = 0;
            bool dec = true;
            size_t k = 1;
            if (ent.size() > 1 && (ent[1] == L'x' || ent[1] == L'X')) { dec = false; k = 2; }
            for (; k < ent.size(); ++k) {
                wchar_t c = ent[k];
                int d;
                if (c >= L'0' && c <= L'9') d = c - L'0';
                else if (!dec && c >= L'a' && c <= L'f') d = c - L'a' + 10;
                else if (!dec && c >= L'A' && c <= L'F') d = c - L'A' + 10;
                else { d = -1; break; }
                v = v * (dec ? 10 : 16) + d;
            }
            if (v > 0 && v < 0x110000) r += (wchar_t)v;
        } else {
            r += L'&';
            r += ent;
            r += L';';
            i = semi;
            continue;
        }
        i = semi;
    }
    return r;
}

bool ExtractElement(const std::wstring& xml, const wchar_t* tag, std::wstring& out)
{
    std::wstring open = std::wstring(L"<") + tag + L">";
    std::wstring close = std::wstring(L"</") + tag + L">";
    size_t s = xml.find(open);
    if (s == std::wstring::npos) return false;
    s += open.size();
    size_t e = xml.find(close, s);
    if (e == std::wstring::npos) return false;
    out = XmlUnescape(xml.substr(s, e - s));
    return true;
}

// ------------------------------------------------------------------
// branch name derivation
// ------------------------------------------------------------------

std::vector<std::wstring> SplitPath(const std::wstring& s)
{
    std::vector<std::wstring> parts;
    std::wstring cur;
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (c == L'/' || c == L'\\') {
            if (!cur.empty()) { parts.push_back(cur); cur.clear(); }
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) parts.push_back(cur);
    return parts;
}

std::wstring BranchFromRelative(const std::wstring& relIn)
{
    std::wstring rel = relIn;
    if (!rel.empty() && rel[0] == L'^') rel = rel.substr(1);
    std::vector<std::wstring> seg = SplitPath(rel);
    if (seg.empty()) return std::wstring();

    if (seg[0] == L"trunk") return L"trunk";
    if ((seg[0] == L"branches" || seg[0] == L"tags") && seg.size() >= 2) return seg[1];

    for (size_t i = 0; i < seg.size(); ++i) {
        if (seg[i] == L"trunk") return L"trunk";
        if ((seg[i] == L"branches" || seg[i] == L"tags") && i + 1 < seg.size()) return seg[i + 1];
    }

    std::wstring r;
    for (size_t i = 0; i < seg.size(); ++i) {
        if (i) r += L"/";
        r += seg[i];
    }
    return r;
}

std::wstring BranchFromUrl(const std::wstring& url, const std::wstring& repoRoot)
{
    if (!repoRoot.empty() && url.size() > repoRoot.size() &&
        url.compare(0, repoRoot.size(), repoRoot) == 0) {
        return BranchFromRelative(url.substr(repoRoot.size()));
    }
    return BranchFromRelative(url);
}

// ------------------------------------------------------------------
// Git: .git may be a directory, or a file pointing at the real git dir
// ------------------------------------------------------------------

bool ResolveGitDir(const std::wstring& repoRoot, std::wstring& gitDir)
{
    gitDir.clear();
    std::wstring dotGit = Join(repoRoot, L".git");
    if (IsDirPath(dotGit)) {
        gitDir = dotGit;
        return true;
    }
    if (!PathExists(dotGit)) return false;

    std::string content;
    if (!ReadFileBytes(dotGit, content)) return false;
    std::wstring line = Trim(ToWide(content));
    size_t colon = line.find(L':');
    if (colon == std::wstring::npos) return false;
    std::wstring dir = Trim(line.substr(colon + 1));
    if (dir.empty()) return false;
    const bool absolute = (dir[0] == L'\\' || dir[0] == L'/') ||
                          (dir.size() > 1 && dir[1] == L':');
    if (!absolute) dir = Join(repoRoot, dir.c_str());
    gitDir = dir;
    return true;
}

// A ".git" marker alone is not proof of a usable repository.
bool GitHeadPath(const std::wstring& repoRoot, std::wstring& headPath)
{
    std::wstring gitDir;
    if (!ResolveGitDir(repoRoot, gitDir)) return false;
    headPath = Join(gitDir, L"HEAD");
    return PathExists(headPath);
}

std::wstring GitBranch(const std::wstring& repoRoot)
{
    std::wstring gitDir;
    if (!ResolveGitDir(repoRoot, gitDir)) return std::wstring();

    std::string head;
    if (!ReadFileBytes(Join(gitDir, L"HEAD"), head)) return std::wstring();
    std::wstring h = Trim(ToWide(head));
    if (h.empty()) return std::wstring();

    const std::wstring kBranches = L"ref: refs/heads/";
    const std::wstring kTags = L"ref: refs/tags/";
    if (h.compare(0, kBranches.size(), kBranches) == 0) return h.substr(kBranches.size());
    if (h.compare(0, kTags.size(), kTags) == 0) return h.substr(kTags.size()) + L" (tag)";
    if (h.compare(0, 5, L"ref: ") == 0) return h.substr(5);
    if (h.size() >= 7) return L"(" + h.substr(0, 7) + L" detached)";
    return std::wstring();
}

// git config lives in the git dir, or in the shared "commondir" for worktrees
bool ReadGitConfig(const std::wstring& repoRoot, std::wstring& text)
{
    text.clear();
    std::wstring gitDir;
    if (!ResolveGitDir(repoRoot, gitDir)) return false;

    std::string raw;
    if (ReadFileBytes(Join(gitDir, L"config"), raw)) {
        text = ToWide(raw);
        return !text.empty();
    }

    std::string commonRaw;
    if (!ReadFileBytes(Join(gitDir, L"commondir"), commonRaw)) return false;
    std::wstring common = Trim(ToWide(commonRaw));
    if (common.empty()) return false;
    const bool absolute = (common[0] == L'\\' || common[0] == L'/') ||
                          (common.size() > 1 && common[1] == L':');
    if (!absolute) common = Join(gitDir, common.c_str());
    if (!ReadFileBytes(Join(common, L"config"), raw)) return false;
    text = ToWide(raw);
    return !text.empty();
}

std::wstring GitRemoteUrl(const std::wstring& repoRoot)
{
    std::wstring text;
    if (!ReadGitConfig(repoRoot, text)) return std::wstring();

    std::wstring sectionRemote;
    std::wstring originUrl;
    std::wstring firstUrl;

    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find(L'\n', pos);
        if (e == std::wstring::npos) e = text.size();
        std::wstring line = Trim(text.substr(pos, e - pos));
        pos = e + 1;

        if (line.empty() || line[0] == L'#' || line[0] == L';') continue;

        if (line[0] == L'[') {
            sectionRemote.clear();
            // [remote "origin"]
            if (line.compare(1, 7, L"remote ") == 0) {
                size_t q1 = line.find(L'"');
                size_t q2 = (q1 == std::wstring::npos) ? std::wstring::npos : line.find(L'"', q1 + 1);
                if (q1 != std::wstring::npos && q2 != std::wstring::npos && q2 > q1 + 1)
                    sectionRemote = line.substr(q1 + 1, q2 - q1 - 1);
            }
            continue;
        }

        if (sectionRemote.empty()) continue;
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        if (Trim(line.substr(0, eq)) != L"url") continue;
        std::wstring val = Trim(line.substr(eq + 1));
        if (val.empty()) continue;
        if (firstUrl.empty()) firstUrl = val;
        if (sectionRemote == L"origin") originUrl = val;
    }

    return originUrl.empty() ? firstUrl : originUrl;
}

// ------------------------------------------------------------------
// SVN: one `svn info --xml` per working copy, giving branch + remote url
// ------------------------------------------------------------------

void SvnInfo(const std::wstring& repoRoot, std::wstring& branch, std::wstring& remoteUrl)
{
    branch.clear();
    remoteUrl.clear();

    std::wstring exe = FindSvnExe();
    if (exe.empty()) return;

    const std::wstring cmd = L"\"" + exe + L"\" info --xml --non-interactive \"" + repoRoot + L"\"";
    Trace(L"svn.exe start root=" + repoRoot);

    std::string raw;
    DWORD exitCode = (DWORD)-1;
    const bool ok = RunCapture(cmd, repoRoot, raw, kSvnTimeoutMs, &exitCode);
    Trace(L"svn.exe done  root=" + repoRoot + L" ok=" + (ok ? L"1" : L"0") + L" bytes=" + std::to_wstring(raw.size()));
    if (!ok || raw.empty()) return;

    const std::wstring xml = ToWide(raw);
    std::wstring relUrl, url, reposRoot;
    const bool hasRel = ExtractElement(xml, L"relative-url", relUrl);
    const bool hasUrl = ExtractElement(xml, L"url", url);
    ExtractElement(xml, L"root", reposRoot);

    remoteUrl = hasUrl ? url : std::wstring();
    if (remoteUrl.empty() && !reposRoot.empty()) remoteUrl = reposRoot;
    if (hasRel) branch = BranchFromRelative(relUrl);
    else if (hasUrl) branch = BranchFromUrl(url, reposRoot);
}

// ------------------------------------------------------------------
// cache storage (in-process only, dies with the TC process)
//
//   Dirs()    : directory (normalized, lowercase) -> DirMark { kind, rootId }
//   RootIds() : repository root (lowercase)      -> slot id
//   Slots()   : slot id                          -> root / branch / remoteUrl
//
// A directory only probes its *own* level for .svn / .git and otherwise
// inherits its parent's mark, so resolving a cold tree costs at most two
// syscalls per directory instead of one full walk to the drive root each
// time. DirMark stores an id, not a path copy, which keeps the map small.
// ------------------------------------------------------------------

struct DirMark {
    int kind;           // 0 none, 1 svn, 2 git
    unsigned rootId;    // index into Slots(), meaningful only when kind != 0
    ULONGLONG stamp;    // when it was computed (drives negative caching)
    ULONGLONG used;     // last hit (drives the idle sweep)
    DirMark() : kind(0), rootId(0), stamp(0), used(0) {}
};

struct RootEntry {      // value handed to the field layer
    int kind;
    std::wstring root;
    std::wstring branch;
    std::wstring remoteUrl;
    bool busy;
    ULONGLONG stamp;
    RootEntry() : kind(0), busy(false), stamp(0) {}
};

struct RootSlot {
    int kind;
    std::wstring root;
    std::wstring branch;
    std::wstring remoteUrl;
    bool busy;
    bool valid;         // a compute has finished for this root
    ULONGLONG stamp;
    ULONGLONG used;
    RootSlot() : kind(0), busy(false), valid(false), stamp(0), used(0) {}
};

std::mutex& Mu()
{
    static std::mutex m;
    return m;
}

std::condition_variable& Cv()
{
    static std::condition_variable c;
    return c;
}

std::unordered_map<std::wstring, DirMark>& Dirs()
{
    static std::unordered_map<std::wstring, DirMark> d;
    return d;
}

std::vector<RootSlot>& Slots()
{
    static std::vector<RootSlot> s;
    return s;
}

std::unordered_map<std::wstring, unsigned>& RootIds()
{
    static std::unordered_map<std::wstring, unsigned> r;
    return r;
}

bool DeferFirstHit()
{
    static const bool deferred = [] {
        wchar_t buf[8] = { 0 };
        DWORD n = GetEnvironmentVariableW(L"TCREPOBRANCH_DELAY", buf, 8);
        return n > 0 && buf[0] == L'1';
    }();
    return deferred;
}

// ---- helpers that must be called with Mu() held ---------------------

void ResetCacheLocked()
{
    Dirs().clear();
    RootIds().clear();
    Slots().clear();
}

// get-or-create the slot holding branch/url for one repository root
unsigned RootIdForLocked(const std::wstring& rootOrig, int kind)
{
    const std::wstring key = ToLower(rootOrig);
    std::unordered_map<std::wstring, unsigned>::iterator it = RootIds().find(key);
    if (it != RootIds().end()) return it->second;

    // dir marks hold ids, so shrinking the slot table means dropping both
    if (Slots().size() >= kMaxRoots) ResetCacheLocked();

    RootSlot s;
    s.kind = kind;
    s.root = rootOrig;
    Slots().push_back(s);
    const unsigned id = (unsigned)(Slots().size() - 1);
    RootIds()[key] = id;
    return id;
}

bool DirMarkUsable(const DirMark& m, ULONGLONG now)
{
    // negative marks expire, so a folder that later becomes a working copy is noticed
    return m.kind != 0 || (now - m.stamp) <= kRetryEmptyMs;
}

// Hit accounting for the trace file: proves "one probe per directory".
struct Stats {
    ULONGLONG dirHit, dirMiss, ownProbe, rootCompute, sweepRun;
    Stats() : dirHit(0), dirMiss(0), ownProbe(0), rootCompute(0), sweepRun(0) {}
};

Stats& St()
{
    static Stats s;
    return s;
}

// drop idle directory entries once the map grows past kSoftDirs
void SweepDirsLocked(ULONGLONG now)
{
    if (Dirs().size() < kSoftDirs) return;
    static ULONGLONG lastSweep = 0;
    if (now - lastSweep < 5000) return;      // at most once per 5 s
    lastSweep = now;

    std::unordered_map<std::wstring, DirMark>& d = Dirs();
    for (std::unordered_map<std::wstring, DirMark>::iterator it = d.begin(); it != d.end(); ) {
        const DirMark& m = it->second;
        const bool stale = (m.kind == 0) ? (now - m.stamp > kRetryEmptyMs)
                                         : (now - m.used  > kDirIdleMs);
        if (stale) it = d.erase(it);
        else ++it;
    }
    ++St().sweepRun;      // one sweep happened (counter = number of sweeps)
    if (d.size() >= kHardDirs) ResetCacheLocked();
}

// ---- directory -> repository ----------------------------------------

// Resolve (and cache) which repository a directory belongs to.
bool GetDirMark(const std::wstring& dir, DirMark& out)
{
    std::wstring orig = StripTrailingSep(dir);
    if (orig.empty()) return false;
    const std::wstring key = ToLower(orig);
    const ULONGLONG now = GetTickCount64();

    {   // hot path: one hash lookup, no syscalls
        std::lock_guard<std::mutex> lk(Mu());
        std::unordered_map<std::wstring, DirMark>::iterator it = Dirs().find(key);
        if (it != Dirs().end() && DirMarkUsable(it->second, now)) {
            // touch `used` rarely: writing on every hit turns the hit path into a
            // contended write and makes 8 threads slower than one
            if (now - it->second.used > 60000) it->second.used = now;
            ++St().dirHit;
            out = it->second;
            return true;
        }
        ++St().dirMiss;
    }

    // walk up only until the nearest *cached* ancestor; remember the chain
    std::vector<std::wstring> keys;
    std::vector<std::wstring> origs;
    DirMark base;
    bool haveBase = false;
    std::wstring ck = key, co = orig;
    for (;;) {
        keys.push_back(ck);
        origs.push_back(co);
        const std::wstring pk = ParentDir(ck);
        if (pk.empty() || pk == ck) break;          // reached the drive/UNC root
        {
            std::lock_guard<std::mutex> lk(Mu());
            std::unordered_map<std::wstring, DirMark>::iterator it = Dirs().find(pk);
            if (it != Dirs().end() && DirMarkUsable(it->second, now)) {
                it->second.used = now;
                base = it->second;
                haveBase = true;
                break;
            }
        }
        ck = pk;
        co = ParentDir(co);
    }

    // fill the chain from the top down: each level only probes itself
    DirMark mark = base;
    if (!haveBase) { mark.kind = 0; mark.rootId = 0; }
    for (size_t i = keys.size(); i-- > 0; ) {
        const std::wstring& o = origs[i];
        int kind = 0;
        std::wstring head;
        if (IsDirPath(Join(o, L".svn"))) kind = 1;
        else if (PathExists(Join(o, L".git")) && GitHeadPath(o, head)) kind = 2;

        std::lock_guard<std::mutex> lk(Mu());
        if (kind != 0) {
            mark.kind = kind;
            mark.rootId = RootIdForLocked(o, kind);
        }
        mark.stamp = now;
        mark.used = now;
        ++St().ownProbe;
        SweepDirsLocked(now);
        Dirs()[keys[i]] = mark;
    }

    out = mark;
    return true;
}

void ComputeRoot(const std::wstring& root, int kind, RootEntry& out)
{
    out = RootEntry();
    out.kind = kind;
    out.root = root;
    out.busy = false;
    out.stamp = GetTickCount64();
    if (kind == 1) {
        SvnInfo(root, out.branch, out.remoteUrl);
    } else if (kind == 2) {
        out.branch = GitBranch(root);
        out.remoteUrl = GitRemoteUrl(root);
    }
}

// Returns true when `out` holds a usable entry, false when the caller should
// answer with a placeholder because another thread is already working on it.
bool GetRootEntry(const DirMark& mark, int flags, RootEntry& out)
{
    if (mark.kind == 0) return false;
    const unsigned id = mark.rootId;
    const int kind = mark.kind;

    std::unique_lock<std::mutex> lk(Mu());

    for (int attempt = 0; attempt < 3; ++attempt) {
        if (id >= Slots().size()) return false;

        // Copy the slot: Slots() may reallocate while the lock is released below.
        RootSlot s = Slots()[id];
        const ULONGLONG now = GetTickCount64();

        const bool empty = s.branch.empty() && s.remoteUrl.empty();
        if (s.valid && (!empty || (now - s.stamp) <= kRetryEmptyMs)) {
            Slots()[id].used = now;
            out.kind = s.kind;
            out.root = s.root;
            out.branch = s.branch;
            out.remoteUrl = s.remoteUrl;
            out.stamp = s.stamp;
            return true;
        }

        if (s.busy && (now - s.stamp) <= kBusyTimeoutMs) {
            if (flags & CONTENT_DELAYIFSLOW) return false;    // do not queue up
            // A background call: wait for the owner instead of duplicating the work.
            Cv().wait_for(lk, std::chrono::milliseconds(kWaitForOtherMs));
            if (attempt < 2) continue;
            return false;
        }

        if ((flags & CONTENT_DELAYIFSLOW) && DeferFirstHit()) {
            Slots()[id].busy = true;
            Slots()[id].stamp = now;
            return false;       // placeholder now, real value on the next call
        }

        Slots()[id].busy = true;
        Slots()[id].stamp = now;
        const std::wstring root = s.root;
        ++St().rootCompute;
        lk.unlock();

        RootEntry computed;
        ComputeRoot(root, kind, computed);

        lk.lock();
        RootSlot& w = Slots()[id];
        w.kind = kind;
        w.root = computed.root.empty() ? root : computed.root;
        w.branch = computed.branch;
        w.remoteUrl = computed.remoteUrl;
        w.busy = false;
        w.valid = true;
        w.stamp = GetTickCount64();
        w.used = w.stamp;
        out.kind = w.kind;
        out.root = w.root;
        out.branch = w.branch;
        out.remoteUrl = w.remoteUrl;
        out.stamp = w.stamp;
        lk.unlock();
        Cv().notify_all();
        return true;
    }
    return false;
}

// ------------------------------------------------------------------
// field plumbing
// ------------------------------------------------------------------

const int kFieldCount = 4;

std::wstring ValueOfField(const RootEntry& e, int fieldIndex)
{
    switch (fieldIndex) {
    case 0: return e.branch;
    case 1: return (e.kind == 1) ? L"SVN" : L"Git";
    case 2: return e.root;
    case 3: return e.remoteUrl;
    default: return std::wstring();
    }
}

int FormatWide(void* fieldValue, int maxlen, const std::wstring& s)
{
    if (!fieldValue || maxlen < (int)sizeof(wchar_t)) return ft_fieldempty;
    const size_t maxChars = (size_t)maxlen / sizeof(wchar_t) - 1;
    const size_t n = (s.size() < maxChars) ? s.size() : maxChars;
    if (n) memcpy(fieldValue, s.data(), n * sizeof(wchar_t));
    static_cast<wchar_t*>(fieldValue)[n] = 0;
    return ft_stringw;
}

int FormatAnsi(void* fieldValue, int maxlen, const std::wstring& s)
{
    if (!fieldValue || maxlen <= 1) return ft_fieldempty;
    const int cap = maxlen - 1;
    int written = WideCharToMultiByte(CP_ACP, 0, s.c_str(), (int)s.size(),
                                      static_cast<char*>(fieldValue), cap, NULL, NULL);
    if (written < 0) written = 0;
    static_cast<char*>(fieldValue)[written] = 0;
    return ft_string;
}

enum ResolveStatus { kResolved, kEmpty, kDelayed, kBadField };

ResolveStatus Resolve(const std::wstring& fileName, int fieldIndex, int flags, std::wstring& value)
{
    value.clear();
    if (fieldIndex < 0 || fieldIndex >= kFieldCount) return kBadField;

    const std::wstring dir = ContainerDir(fileName);
    if (dir.empty()) return kEmpty;

    DirMark mark;
    if (!GetDirMark(dir, mark)) return kEmpty;
    if (mark.kind == 0) return kEmpty;

    RootEntry entry;
    if (!GetRootEntry(mark, flags, entry)) {
        value = kPlaceholder;
        return kDelayed;
    }

    value = ValueOfField(entry, fieldIndex);
    return value.empty() ? kEmpty : kResolved;
}

} // namespace

// ------------------------------------------------------------------
// WDX exports
// ------------------------------------------------------------------

extern "C" {

int __stdcall ContentGetSupportedField(int FieldIndex, char* FieldName, char* Units, int maxlen)
{
    static const char* names[kFieldCount] = { "Branch", "RepoType", "RepoRoot", "RemoteUrl" };
    if (FieldIndex < 0 || FieldIndex >= kFieldCount) return ft_nomorefields;
    if (!FieldName || maxlen <= 0) return ft_nomorefields;
    strncpy_s(FieldName, (size_t)maxlen, names[FieldIndex], _TRUNCATE);
    if (Units && maxlen > 0) Units[0] = 0;
    return ft_stringw;
}

int __stdcall ContentGetValueW(WCHAR* FileName, int FieldIndex, int UnitIndex,
                               void* FieldValue, int maxlen, int flags)
{
    (void)UnitIndex;
    if (!FileName) return ft_fieldempty;

    std::wstring value;
    switch (Resolve(FileName, FieldIndex, flags, value)) {
    case kBadField: return ft_nosuchfield;
    case kEmpty:    return ft_fieldempty;
    case kDelayed:  FormatWide(FieldValue, maxlen, value); return ft_delayed;
    default:        return FormatWide(FieldValue, maxlen, value);
    }
}

int __stdcall ContentGetValue(char* FileName, int FieldIndex, int UnitIndex,
                              void* FieldValue, int maxlen, int flags)
{
    (void)UnitIndex;
    if (!FileName) return ft_fieldempty;

    std::wstring wideName = FromAnsi(FileName);
    if (wideName.empty()) return ft_fieldempty;

    std::wstring value;
    switch (Resolve(wideName, FieldIndex, flags, value)) {
    case kBadField: return ft_nosuchfield;
    case kEmpty:    return ft_fieldempty;
    case kDelayed:  FormatAnsi(FieldValue, maxlen, value); return ft_delayed;
    default:        return FormatAnsi(FieldValue, maxlen, value);
    }
}

void __stdcall ContentSetDefaultParams(ContentDefaultParamStruct* dps)
{
    (void)dps;
}

void __stdcall ContentPluginUnloading(void)
{
    std::lock_guard<std::mutex> lk(Mu());
    Trace(L"stats dirHit=" + std::to_wstring(St().dirHit) +
          L" dirMiss=" + std::to_wstring(St().dirMiss) +
          L" ownProbe=" + std::to_wstring(St().ownProbe) +
          L" rootCompute=" + std::to_wstring(St().rootCompute) +
          L" sweeps=" + std::to_wstring(St().sweepRun) +
          L" dirsCached=" + std::to_wstring(Dirs().size()) +
          L" slots=" + std::to_wstring(Slots().size()));
    ResetCacheLocked();
}

} // extern "C"
