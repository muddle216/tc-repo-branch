// wdxprobe -- minimal host that loads a WDX (Total Commander content plugin)
// and prints the values it returns, so the plugin can be verified without TC.
//
// Usage: wdxprobe <plugin.wdx64> <path> [path...]

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#include <string>

typedef int(__stdcall* PFN_GetSupportedField)(int FieldIndex, char* FieldName, char* Units, int maxlen);
typedef int(__stdcall* PFN_GetValueW)(WCHAR* FileName, int FieldIndex, int UnitIndex, void* FieldValue, int maxlen, int flags);

static void PrintResult(const char* fieldName, int code, const wchar_t* value)
{
    const char* meaning = "?";
    switch (code) {
    case 11: meaning = "ft_stringw"; break;
    case 8: meaning = "ft_string"; break;
    case 0: meaning = "ft_delayed"; break;
    case -1: meaning = "ft_nosuchfield"; break;
    case -2: meaning = "ft_fileerror"; break;
    case -3: meaning = "ft_fieldempty"; break;
    default: meaning = "other"; break;
    }
    if (code == 11 || code == 8) {
        wprintf(L"    %-9hs -> %-13hs %ls\n", fieldName, meaning, value);
    } else {
        wprintf(L"    %-9hs -> %-13hs\n", fieldName, meaning);
    }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 3) {
        wprintf(L"usage: wdxprobe <plugin.wdx64> <path> [path...]\n");
        return 2;
    }

    HMODULE mod = LoadLibraryW(argv[1]);
    if (!mod) {
        wprintf(L"LoadLibrary failed: %lu\n", GetLastError());
        return 1;
    }

    PFN_GetSupportedField getField =
        (PFN_GetSupportedField)GetProcAddress(mod, "ContentGetSupportedField");
    PFN_GetValueW getValueW = (PFN_GetValueW)GetProcAddress(mod, "ContentGetValueW");
    PFN_GetValueW getValueA = (PFN_GetValueW)GetProcAddress(mod, "ContentGetValue");

    if (!getField) {
        wprintf(L"ContentGetSupportedField not exported\n");
        return 1;
    }

    wprintf(L"Plugin loaded. Fields:\n");
    char name[256];
    char units[256];
    for (int i = 0; i < 8; ++i) {
        name[0] = 0;
        units[0] = 0;
        int type = getField(i, name, units, (int)sizeof(name));
        if (type == 0) break;   // ft_nomorefields
        wprintf(L"    [%d] %-10hs type=%d\n", i, name, type);
    }

    const int fieldCount = 3;
    const char* fieldNames[fieldCount] = { "Branch", "RepoType", "RepoRoot" };

    for (int a = 2; a < argc; ++a) {
        wprintf(L"\nPath: %ls\n", argv[a]);
        for (int f = 0; f < fieldCount; ++f) {
            for (int pass = 0; pass < 2; ++pass) {
                const int flags = (pass == 0) ? 1 /*CONTENT_DELAYIFSLOW*/ : 0;
                wchar_t buffer[1024];
                ZeroMemory(buffer, sizeof(buffer));
                int code = 0;
                if (getValueW) {
                    code = getValueW(argv[a], f, 0, buffer, (int)sizeof(buffer), flags);
                } else if (getValueA) {
                    code = getValueA((WCHAR*)argv[a], f, 0, buffer, (int)sizeof(buffer), flags);
                } else {
                    wprintf(L"    no ContentGetValue/ContentGetValueW export\n");
                    return 1;
                }
                if (pass == 0) wprintf(L"  foreground (delayed allowed):\n");
                else          wprintf(L"  background (real value):\n");
                PrintResult(fieldNames[f], code, buffer);
            }
        }
    }

    FreeLibrary(mod);
    return 0;
}
