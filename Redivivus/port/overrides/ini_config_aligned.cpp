// The game's start-up settings (D2IniConfigStrc, Source/Game/Main.cpp) on a CPU that
// faults on misaligned words. The struct is pack(1), 0x3CF bytes, with 32-bit fields at
// odd offsets (nGAMMA at 0x10, nFRAMERATE at 0x215...), and the generated code reaches
// them through casts: MISC_GetValueFromD2Ini stores each D2.ini number with
// `*(UINT*)field`, and ApplicationMain reads the first field with `*(int*)`. On x86 and
// in PCSX2 that works; the first console boot stopped on it (an address error on store,
// PORTING_LOG 2026-12-04). Here the reader stores byte by byte, and PreInitApplication,
// which owns the struct, keeps it 8-aligned so the first field's reads are whole words.
// Both follow the generated bodies line for line otherwise.
//
// Still open: MISC_InitD2IniAndIgnorelist's `*(long int*)` store of a numeric
// command-line option (-seed and the like) at an odd offset. Not reached by the
// console's default arguments ("-w"); keep numeric options off a console's command line.
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
struct IniEntry {  // D2IniConfigValuesStrc (globals.h), pack(1), 0x5C bytes
    char szAppName[27];
    char szKeyName[27];
    char szCmdLineArg[27];
    uint8_t nType;
    uint8_t pad[2];
    uint8_t nOffset[4];
    uint8_t nDefaultValue[4];
};
static_assert(sizeof(IniEntry) == 0x5C, "D2IniConfigValuesStrc layout");
constexpr int kEntries = 58;
constexpr size_t kIniSize = 0x3CF;  // sizeof(D2IniConfigStrc)
enum : size_t { kWINDOW = 0x08, k3DFX = 0x0A, kOPENGL = 0x0B, kD3D = 0x0D, kTrueFunction = 0x211 };
int32_t load32(const uint8_t* p) { int32_t v; memcpy(&v, p, 4); return v; }
}  // namespace

extern "C" {
extern IniEntry hs_ini_values[kEntries] __asm__("_ZN4Game4Main17D2IniConfigValuesE");
extern HINSTANCE hs_WinMain_hInstance __asm__("_ZN4Game4Main17WinMain_hInstanceE");
__fastcall int hs_GetExecutableDirectory(char*, DWORD) __asm__("_ZN3Fog6Source5SFile28SFILE_GetExecutableDirectoryEPcm");
__stdcall uint32_t hs_SStrPack(char*, char*, uint32_t) __asm__("_ZN5Storm6Source4SSTR8SStrPackEPcS2_j");
__fastcall void hs_SetLogFilePath(char*) __asm__("_ZN3Fog6Source5SFile48FILETOOLS_SetLogFilePathWithoutDateAndExtension2EPc");
__fastcall void hs_InitErrorManager(char*, char*, int) __asm__("_ZN3Fog3Src12ErrorManager29ERRORMANAGER_InitErrorManagerEPcS2_i");
__fastcall void hs_CheckCommandLine(char**) __asm__("_ZN4Game4Main43D2INIT_CheckCommandLineOrLoadItFromRegistryEPPc");
__stdcall void hs_CreateRegedit(void) __asm__("_ZN4Game4Main13CreateRegeditEv");
__stdcall int hs_CheckAppMode(uint32_t*, char*) __asm__("hs_Game_CLIENT_CheckAppMode");  // a static, globalized
__fastcall void hs_InitD2Ini(uint8_t*, char*) __asm__("_ZN4Game4Main27MISC_InitD2IniAndIgnorelistEP15D2IniConfigStrcPc");
__stdcall BOOL hs_ReturnTrue(void) __asm__("_ZN4Game4Main10ReturnTrueEv");
__fastcall int hs_ApplicationMain(HINSTANCE, uint8_t*, uint32_t) __asm__("_ZN4Game4Main15ApplicationMainEP11HINSTANCE__P15D2IniConfigStrcj");
__stdcall void hs_GetValueFromD2Ini(uint8_t*) __asm__("_ZN4Game4Main22MISC_GetValueFromD2IniEP15D2IniConfigStrc");
__fastcall void hs_PreInitApplication(int32_t, char**) __asm__("_ZN4Game4Main18PreInitApplicationEiPPc");
}

__stdcall void hs_GetValueFromD2Ini(uint8_t* pD2IniData) {
    char szIniPath[260];
    hs_GetExecutableDirectory(szIniPath, 0x104);
    hs_SStrPack(szIniPath, (char*)"D2.ini", 0x104);
    for (int i = 0; i < kEntries; i++) {
        const IniEntry& e = hs_ini_values[i];
        uint8_t* field = pD2IniData + load32(e.nOffset);
        switch (e.nType) {
        case 0: *field = GetPrivateProfileIntA(e.szAppName, e.szKeyName, load32(e.nDefaultValue), szIniPath) != 0; break;
        case 1: {
            UINT v = GetPrivateProfileIntA(e.szAppName, e.szKeyName, load32(e.nDefaultValue), szIniPath);
            memcpy(field, &v, 4);
            break;
        }
        case 2: GetPrivateProfileStringA(e.szAppName, e.szKeyName, "", (char*)field, 0x1b, szIniPath); break;
        }
    }
}

__fastcall void hs_PreInitApplication(int32_t argc, char** argv) {
    alignas(8) uint8_t ini[kIniSize];
    char szVersionString[260];
    char* szRawCommandLine = (char*)"";
    if (argc > 1) szRawCommandLine = argv[argc - 1];
    snprintf(szVersionString, sizeof szVersionString, "v%d.%02d", 1, 0xe);
    hs_SetLogFilePath((char*)"D2");
    hs_InitErrorManager((char*)"Diablo II", szVersionString, 1);
    if (HANDLE ok = OpenEventA(2, 1, "DIABLO_II_OK")) {
        SetEvent(ok);
        CloseHandle(ok);
    }
    hs_CheckCommandLine(&szRawCommandLine);
    hs_CreateRegedit();
    char* szCommandLine = szRawCommandLine;
    uint32_t eAppMode = 4;  // APPMODE_launcher
    hs_CheckAppMode(&eAppMode, szRawCommandLine);
    hs_InitD2Ini(ini, szCommandLine);
    BOOL(__stdcall * pTrue)(void) = hs_ReturnTrue;
    memcpy(ini + kTrueFunction, &pTrue, sizeof pTrue);
    ini[kOPENGL] = 0;
    if (!ini[k3DFX]) ini[kD3D] = !ini[kWINDOW];
    hs_ApplicationMain(hs_WinMain_hInstance, ini, eAppMode);
}
