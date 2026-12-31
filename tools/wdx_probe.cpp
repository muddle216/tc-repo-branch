// wdxprobe -- host that loads a WDX (Total Commander content plugin) and prints
// the values it returns, so the plugin can be checked without running TC.
//
// Modes:
//   wdxprobe <plugin.wdx64> <path> [path...]
//        prints every field for every path, first as TC's foreground call
//        (CONTENT_DELAYIFSLOW) and then as the background call.
//
//   wdxprobe --stress <plugin.wdx64> <dir> <threads>
//        emulates a file panel: one foreground pass over every file of <dir>,
//        then <threads> concurrent background passes. Used to verify that N
//        rows and N threads still cause only one svn.exe run.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <chrono>

typedef int(__stdcall* PFN_GetSupportedField)(int FieldIndex, char* FieldName, char* Units, int maxlen);
typedef int(__stdcall* PFN_GetValueW)(WCHAR* FileName, int FieldIndex, int UnitIndex, void* FieldValue, int maxlen, int flags);
typedef void(__stdcall* PFN_Unloading)(void);

static void PrintCode(int code)
{
    const char* meaning = "other";
    switch (code) {
    case 11: meaning = "ft_stringw"; break;
    case 8:  meaning = "ft_string"; break;
    case 0:  meaning = "ft_delayed"; break;
    case -1: meaning = "ft_nosuchfield"; break;
    case -2: meaning = "ft_fileerror"; break;
    case -3: meaning = "ft_fieldempty"; break;
    default: break;
    }
    printf("%-13s", meaning);
}

static std::vector<std::string> DiscoverFields(PFN_GetSupportedField getField)
{
    std::vector<std::string> names;
    for (int i = 0; i < 64; ++i) {
        char name[256] = { 0 };
        char units[256] = { 0 };
        int type = getField(i, name, units, (int)sizeof(name));
        if (type == 0) break;   // ft_nomorefields
        names.push_back(name);
    }
    return names;
}

static bool ListFiles(const wchar_t* dir, std::vector<std::wstring>& out)
{
    std::wstring pattern = dir;
    if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/') pattern += L'\\';
    pattern += L"*";

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        out.push_back(std::wstring(dir) + L"\\" + fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return !out.empty();
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 3) {
        wprintf(L"usage: wdxprobe <plugin> <path> [path...]\n");
        wprintf(L"       wdxprobe --stress <plugin> <dir> <threads>\n");
        return 2;
    }

    const bool stress = (wcscmp(argv[1], L"--stress") == 0);
    const wchar_t* pluginPath = stress ? (argc > 2 ? argv[2] : nullptr) : argv[1];
    if (!pluginPath) return 2;

    HMODULE mod = LoadLibraryW(pluginPath);
    if (!mod) {
        wprintf(L"LoadLibrary failed: %lu\n", GetLastError());
        return 1;
    }
    PFN_GetSupportedField getField = (PFN_GetSupportedField)GetProcAddress(mod, "ContentGetSupportedField");
    PFN_GetValueW getValueW = (PFN_GetValueW)GetProcAddress(mod, "ContentGetValueW");
    if (!getField || !getValueW) {
        wprintf(L"missing ContentGetSupportedField / ContentGetValueW\n");
        return 1;
    }
    PFN_Unloading unloading = (PFN_Unloading)GetProcAddress(mod, "ContentPluginUnloading");
    const std::vector<std::string> fields = DiscoverFields(getField);

    if (stress) {
        if (argc < 5) { wprintf(L"usage: wdxprobe --stress <plugin> <dir> <threads>\n"); return 2; }
        const wchar_t* dir = argv[3];
        const int threads = _wtoi(argv[4]);
        std::vector<std::wstring> files;
        if (!ListFiles(dir, files)) { wprintf(L"no files in %ls\n", dir); return 1; }
        wprintf(L"files=%zu fields=%zu threads=%d\n", files.size(), fields.size(), threads);

        const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();

        // foreground pass, exactly like a file panel drawing the list
        for (size_t i = 0; i < files.size(); ++i) {
            for (size_t f = 0; f < fields.size(); ++f) {
                wchar_t buf[1024];
                getValueW(&files[i][0], (int)f, 0, buf, (int)sizeof(buf), 1 /*CONTENT_DELAYIFSLOW*/);
            }
        }
        const std::chrono::steady_clock::time_point t1 = std::chrono::steady_clock::now();

        std::atomic<int> done(0);
        std::vector<std::thread> pool;
        for (int t = 0; t < threads; ++t) {
            pool.push_back(std::thread([&]() {
                for (size_t i = 0; i < files.size(); ++i) {
                    for (size_t f = 0; f < fields.size(); ++f) {
                        wchar_t buf[1024];
                        getValueW(&files[i][0], (int)f, 0, buf, (int)sizeof(buf), 0);
                    }
                }
                ++done;
            }));
        }
        for (size_t i = 0; i < pool.size(); ++i) pool[i].join();
        const std::chrono::steady_clock::time_point t2 = std::chrono::steady_clock::now();

        const long long fg = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
        const long long bg = std::chrono::duration_cast<std::chrono::milliseconds>(t2 - t1).count();
        wprintf(L"foreground pass: %lld ms\n", fg);
        wprintf(L"background pass (%d threads): %lld ms\n", threads, bg);
        if (unloading) unloading();   // lets the plugin dump its cache stats into the trace file
        FreeLibrary(mod);
        return 0;
    }

    wprintf(L"Plugin loaded. Fields:\n");
    for (size_t f = 0; f < fields.size(); ++f) wprintf(L"    [%zu] %hs\n", f, fields[f].c_str());

    for (int a = 2; a < argc; ++a) {
        wprintf(L"\nPath: %ls\n", argv[a]);
        for (size_t f = 0; f < fields.size(); ++f) {
            for (int pass = 0; pass < 2; ++pass) {
                const int flags = (pass == 0) ? 1 : 0;
                wchar_t buffer[1024];
                ZeroMemory(buffer, sizeof(buffer));
                const int code = getValueW(argv[a], (int)f, 0, buffer, (int)sizeof(buffer), flags);
                wprintf(L"  %-8hs [%hs] ", fields[f].c_str(), pass == 0 ? "fg" : "bg");
                PrintCode(code);
                if (code == 11 || code == 8) wprintf(L" %ls\n", buffer);
                else wprintf(L"\n");
            }
        }
    }

    FreeLibrary(mod);
    return 0;
}
