// contplug.h -- subset of the Total Commander WDX (content plugin) SDK header.
// Source of truth: "Writing content plugins (version 2.12) for Total Commander",
// https://ghisler.github.io/WDX-SDK/contplug.h.htm
// Only the declarations this plugin needs are kept; values are copied verbatim.

#ifndef CONTREPOBRANCH_CONT_HEADER_INCLUDED
#define CONTREPOBRANCH_CONT_HEADER_INCLUDED

#include <windows.h>

// field types returned by ContentGetSupportedField / ContentGetValue
#define ft_nomorefields 0
#define ft_numeric_32 1
#define ft_numeric_64 2
#define ft_numeric_floating 3
#define ft_date 4
#define ft_time 5
#define ft_boolean 6
#define ft_multiplechoice 7
#define ft_string 8
#define ft_fulltext 9
#define ft_datetime 10
#define ft_stringw 11
#define ft_fulltextw 12
#define ft_comparecontent 100

// error / status values returned by ContentGetValue
#define ft_nosuchfield -1
#define ft_fileerror -2
#define ft_fieldempty -3
#define ft_ondemand -4
#define ft_notsupported -5
#define ft_setcancel -6
#define ft_delayed 0
#define ft_found 1
#define ft_notfound -8
#define ft_setsuccess 0

// flags passed to ContentGetValue
#define CONTENT_DELAYIFSLOW 1
#define CONTENT_PASSTHROUGH 2

typedef struct {
    int size;
    DWORD PluginInterfaceVersionLow;
    DWORD PluginInterfaceVersionHi;
    char DefaultIniName[MAX_PATH];
} ContentDefaultParamStruct;

#ifdef __cplusplus
extern "C" {
#endif

int __stdcall ContentGetSupportedField(int FieldIndex, char* FieldName, char* Units, int maxlen);
int __stdcall ContentGetValue(char* FileName, int FieldIndex, int UnitIndex, void* FieldValue, int maxlen, int flags);
int __stdcall ContentGetValueW(WCHAR* FileName, int FieldIndex, int UnitIndex, void* FieldValue, int maxlen, int flags);
void __stdcall ContentSetDefaultParams(ContentDefaultParamStruct* dps);
void __stdcall ContentPluginUnloading(void);

#ifdef __cplusplus
}
#endif

#endif // CONTREPOBRANCH_CONT_HEADER_INCLUDED
