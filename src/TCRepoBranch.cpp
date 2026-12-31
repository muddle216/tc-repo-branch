// TCRepoBranch -- Total Commander content plugin (WDX).
//
// Purpose: add custom columns that show which SVN/Git branch a file or folder
// belongs to, by walking up to the repository root and asking SVN / reading
// Git's HEAD file.
//
// Fields:
//   0 Branch    : "trunk" / branch name / relative SVN path if layout unknown
//   1 RepoType  : "SVN" or "Git"
//   2 RepoRoot  : absolute path of the repository working copy root
//
// Design notes:
//   * No ContentGetDetectString is exported on purpose: the SDK's FORCE operand
//     means "user picked Image/Multimedia", not "call for every file", and there
//     is no directory test in a detect string. This plugin must answer for
//     directories, so it is registered as always-called and stays cheap by
//     caching per directory.
//   * Git branch is read straight out of .git\HEAD (works for worktrees and
//     submodules where .git is a file), so no git.exe is spawned.
//   * SVN needs one `svn info --xml` call per distinct directory. The result is
//     cached, and when Total Commander allows delayed extraction the slow path
//     is deferred to its background thread so the file list never blocks.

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
#include <cstring>
#include "contplug.h"

namespace {

// ------------------------------------------------------------------
// tunables
// ------------------------------------------------------------------
const ULONGLONG kSvnTimeoutMs      = 4000;    // hard cap for one svn.exe run
const ULONGLONG kRetryAfterMs      = 300000;  // 5 min: retry entries with no result
const size_t    kMaxCacheEntries   = 5000;
const wchar_t*  kPlaceholder       = L"...";

// ------------------------------------------------------------------
// string / path helpers
// ------------------------------------------------------------------

std::wstring Join(const std::wstring& dir, const wchar_t* name)
{
    std::wstring s = dir;
    while (!s.empty() && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    if (s.empty()) return name;
    // keep drive root form "C:\"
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
        if (s.size() == 3 && s[1] == L':') break;   // "C:\"
        s.pop_back();
    }
    return s;
}

// Length of the un-removable root part: 3 for "C:\", full "\\server\share"
// prefix for UNC, 0 for relative paths.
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

// Parent of a directory; returns the same string when there is nowhere to go.
std::wstring ParentDir(const std::wstring& in)
{
    std::wstring s = StripTrailingSep(in);
    if (s.empty()) return s;
    size_t root = RootLen(s);
    size_t pos = s.find_last_of(L"\\/");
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

// Directory that a panel entry lives in: itself for folders, parent for files.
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
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart <= (LONGLONG)(1 << 20)) {
        out.resize((size_t)size.QuadPart);
        DWORD read = 0;
        if (!ReadFile(h, &out[0], (DWORD)out.size(), &read, NULL)) out.clear();
        else out.resize(read);
    }
    CloseHandle(h);
    return !out.empty();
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
// svn.exe / git.exe discovery
// ------------------------------------------------------------------

std::wstring FindSvnExe()
{
    // 1. explicit override
    wchar_t overridePath[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"TCREPOBRANCH_SVN", overridePath,
                                      (DWORD)(sizeof(overridePath) / sizeof(overridePath[0])));
    if (n > 0 && n < sizeof(overridePath) / sizeof(overridePath[0]) && PathExists(overridePath))
        return overridePath;

    // 2. PATH
    wchar_t found[MAX_PATH * 2];
    wchar_t* filePart = NULL;
    DWORD r = SearchPathW(NULL, L"svn.exe", NULL,
                          (DWORD)(sizeof(found) / sizeof(found[0])), found, &filePart);
    if (r > 0 && r < sizeof(found) / sizeof(found[0])) return found;

    // 3. common install locations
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

// rel: "^/" for repo root, "^/trunk", "^/branches/1.2/x", "^/tags/v1", ...
std::wstring BranchFromRelative(const std::wstring& relIn)
{
    std::wstring rel = relIn;
    if (!rel.empty() && rel[0] == L'^') rel = rel.substr(1);
    std::vector<std::wstring> seg = SplitPath(rel);
    if (seg.empty()) return std::wstring();                 // at repo root: no branch

    if (seg[0] == L"trunk") return L"trunk";
    if ((seg[0] == L"branches" || seg[0] == L"tags") && seg.size() >= 2) return seg[1];

    // non-standard layout: look for the conventional segments anywhere
    for (size_t i = 0; i < seg.size(); ++i) {
        if (seg[i] == L"trunk") return L"trunk";
        if ((seg[i] == L"branches" || seg[i] == L"tags") && i + 1 < seg.size()) return seg[i + 1];
    }
    // still unknown: show the path relative to the repository root instead of lying
    std::wstring r;
    for (size_t i = 0; i < seg.size(); ++i) {
        r += (i == 0) ? L"" : L"/";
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
// per-VCS branch lookup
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

    // worktree / submodule: .git is a file holding "gitdir: <path>"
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

// A ".git" marker alone is not proof of a usable repository (half-copied or
// broken checkouts exist), so Git counts only when its HEAD can be located.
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
    if (h.compare(0, 5, L"ref: ") == 0) return h.substr(5);   // e.g. refs/remotes/...
    if (h.size() >= 7) return L"(" + h.substr(0, 7) + L" detached)";
    return std::wstring();
}

std::wstring SvnBranch(const std::wstring& repoRoot)
{
    std::wstring exe = FindSvnExe();
    if (exe.empty()) return std::wstring();

    std::wstring cmd = L"\"" + exe + L"\" info --xml --non-interactive \"" + repoRoot + L"\"";
    std::string raw;
    DWORD exitCode = (DWORD)-1;
    if (!RunCapture(cmd, repoRoot, raw, kSvnTimeoutMs, &exitCode)) return std::wstring();
    if (raw.empty()) return std::wstring();

    std::wstring xml = ToWide(raw);
    std::wstring relUrl, url, reposRoot;
    bool hasRel = ExtractElement(xml, L"relative-url", relUrl);
    bool hasUrl = ExtractElement(xml, L"url", url);
    ExtractElement(xml, L"root", reposRoot);

    if (hasRel) return BranchFromRelative(relUrl);
    if (hasUrl) return BranchFromUrl(url, reposRoot);
    return std::wstring();
}

// ------------------------------------------------------------------
// repository detection + cache
// ------------------------------------------------------------------

struct RepoInfo {
    int kind;               // 0 none, 1 svn, 2 git
    std::wstring root;
    std::wstring branch;
    ULONGLONG stamp;

    RepoInfo() : kind(0), stamp(0) {}
};

struct Repo {
    int kind;
    std::wstring root;
};

bool DetectRepo(const std::wstring& startDir, Repo& repo)
{
    std::wstring cur = StripTrailingSep(startDir);
    for (;;) {
        std::wstring svnDir = Join(cur, L".svn");
        if (IsDirPath(svnDir)) {
            repo.kind = 1;
            repo.root = cur;
            return true;
        }
        std::wstring headPath;
        if (GitHeadPath(cur, headPath)) {   // directory or worktree/submodule file
            repo.kind = 2;
            repo.root = cur;
            return true;
        }
        std::wstring up = ParentDir(cur);
        if (up.empty() || up == cur) break;
        cur = up;
    }
    return false;
}

RepoInfo ComputeInfo(const std::wstring& dir)
{
    RepoInfo info;
    Repo repo;
    repo.kind = 0;
    if (DetectRepo(dir, repo)) {
        info.kind = repo.kind;
        info.root = repo.root;
        info.branch = (repo.kind == 1) ? SvnBranch(repo.root) : GitBranch(repo.root);
    }
    info.stamp = GetTickCount64();
    return info;
}

std::mutex& CacheMutex()
{
    static std::mutex m;
    return m;
}

std::unordered_map<std::wstring, RepoInfo>& CacheMap()
{
    static std::unordered_map<std::wstring, RepoInfo> c;
    return c;
}

// Returns cached info, computing it when missing or when an earlier attempt
// produced nothing and kRetryAfterMs has elapsed.
RepoInfo GetInfo(const std::wstring& dir, int flags, bool& deferred)
{
    deferred = false;
    const std::wstring key = ToLower(dir);

    {
        std::lock_guard<std::mutex> lk(CacheMutex());
        std::unordered_map<std::wstring, RepoInfo>& cache = CacheMap();
        std::unordered_map<std::wstring, RepoInfo>::iterator it = cache.find(key);
        if (it != cache.end()) {
            const RepoInfo& e = it->second;
            const bool empty = (e.kind == 0 || e.branch.empty());
            if (!empty || (GetTickCount64() - e.stamp) <= kRetryAfterMs) return e;
        } else if (flags & CONTENT_DELAYIFSLOW) {
            // unknown directory and Total Commander allows a background retry
            deferred = true;
            return RepoInfo();
        }
    }

    RepoInfo computed = ComputeInfo(dir);

    std::lock_guard<std::mutex> lk(CacheMutex());
    std::unordered_map<std::wstring, RepoInfo>& cache = CacheMap();
    if (cache.size() >= kMaxCacheEntries) cache.clear();
    cache[key] = computed;
    return computed;
}

// ------------------------------------------------------------------
// value formatting
// ------------------------------------------------------------------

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

std::wstring ValueOfField(const RepoInfo& info, int fieldIndex)
{
    if (info.kind == 0) return std::wstring();
    switch (fieldIndex) {
    case 0: return info.branch;
    case 1: return (info.kind == 1) ? L"SVN" : L"Git";
    case 2: return info.root;
    default: return std::wstring();
    }
}

bool FieldIndexValid(int fieldIndex)
{
    return fieldIndex >= 0 && fieldIndex <= 2;
}

int ResolveValue(const std::wstring& fileName, int fieldIndex, int flags,
                 std::wstring& value, bool& needBackground)
{
    needBackground = false;
    value.clear();

    const std::wstring dir = ContainerDir(fileName);
    if (dir.empty()) return ft_fieldempty;

    bool deferred = false;
    RepoInfo info = GetInfo(dir, flags, deferred);
    if (deferred) {
        needBackground = true;
        value = kPlaceholder;
        return ft_delayed;
    }
    value = ValueOfField(info, fieldIndex);
    return value.empty() ? ft_fieldempty : ft_string;
}

// ------------------------------------------------------------------
// marker so the plugin folder is recognisable in the TC plugin list
// ------------------------------------------------------------------
const char kPluginTag[] = "TCRepoBranch - SVN/Git branch columns for Total Commander";

} // namespace

// ------------------------------------------------------------------
// WDX exports
// ------------------------------------------------------------------

extern "C" {

int __stdcall ContentGetSupportedField(int FieldIndex, char* FieldName, char* Units, int maxlen)
{
    static const char* names[] = { "Branch", "RepoType", "RepoRoot" };
    if (!FieldIndexValid(FieldIndex)) return ft_nomorefields;
    if (!FieldName || maxlen <= 0) return ft_nomorefields;
    strncpy_s(FieldName, (size_t)maxlen, names[FieldIndex], _TRUNCATE);
    if (Units && maxlen > 0) Units[0] = 0;
    return ft_stringw;
}

int __stdcall ContentGetValueW(WCHAR* FileName, int FieldIndex, int UnitIndex,
                               void* FieldValue, int maxlen, int flags)
{
    (void)UnitIndex;
    if (!FieldIndexValid(FieldIndex)) return ft_nosuchfield;
    if (!FileName) return ft_fieldempty;

    std::wstring value;
    bool needBackground = false;
    int status = ResolveValue(FileName, FieldIndex, flags, value, needBackground);
    if (status == ft_delayed) {
        FormatWide(FieldValue, maxlen, value);
        return ft_delayed;
    }
    if (status == ft_fieldempty) return ft_fieldempty;
    return FormatWide(FieldValue, maxlen, value);
}

int __stdcall ContentGetValue(char* FileName, int FieldIndex, int UnitIndex,
                              void* FieldValue, int maxlen, int flags)
{
    (void)UnitIndex;
    if (!FieldIndexValid(FieldIndex)) return ft_nosuchfield;
    if (!FileName) return ft_fieldempty;

    std::wstring wideName = FromAnsi(FileName);
    if (wideName.empty()) return ft_fieldempty;

    std::wstring value;
    bool needBackground = false;
    int status = ResolveValue(wideName, FieldIndex, flags, value, needBackground);
    if (status == ft_delayed) {
        FormatAnsi(FieldValue, maxlen, value);
        return ft_delayed;
    }
    if (status == ft_fieldempty) return ft_fieldempty;
    return FormatAnsi(FieldValue, maxlen, value);
}

void __stdcall ContentSetDefaultParams(ContentDefaultParamStruct* dps)
{
    if (!dps) return;
    // nothing to configure yet; the env var TCREPOBRANCH_SVN covers svn.exe path
    (void)kPluginTag;
}

void __stdcall ContentPluginUnloading(void)
{
    std::lock_guard<std::mutex> lk(CacheMutex());
    CacheMap().clear();
}

} // extern "C"
