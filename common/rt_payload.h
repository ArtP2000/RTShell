// rts shared hook plumbing for every feature
#pragma once

#include <windows.h>
#include "sig/sig.h"
#include "sig/patterns.h"

// x86 calling convention crap, no-op on x64 (who uses what: tools/rvamap_targets-x86.tsv)
#define RT_THISCALL __fastcall
#define RT_STDCALL __stdcall
#define RT_FASTCALL __fastcall
// struct offsets differ between x64 and x86: RT_OFF(x64, x86)
#ifdef RTSHELL_X86
#define RT_OFF(x64, x86) (x86)
#else
#define RT_OFF(x64, x86) (x64)
#endif
#ifdef RTSHELL_X86
#define RT_EDX , void*
#define RT_EDX_ARG , nullptr
#else
#define RT_EDX
#define RT_EDX_ARG
#endif

namespace rt
{
bool HookInit();
void HookShutdown();

// false if minhook said no
bool Hook(void* target, void* detour, void** original);
bool HookTarget(HMODULE module, const rt::sig::Target& target, void* detour, void** original);
void* Resolve(HMODULE module, const rt::sig::Target& target);

bool HookEnableAll();
bool HookDisableAll();

const rt::sig::RvaMap& Map();

bool Feature_StartMenu_Init();  // menu + pearl/search wiring
void Feature_Search_EarlyHooks();  // com/winrt activation hooks, must go first
bool Feature_Search_Init();  // 9785, native Windows 8.1 menu pane, or Search charm
bool Feature_UserTile_Init();  // round avatars
bool Feature_Notify_Init();  // start is back toast
bool Feature_ColorSync_Init();  // aero color -> start bg
bool Feature_DefaultLayout_Init();  // rt left column after install
bool DefaultLayout_Pending();
bool Feature_MenuStore_Init(HMODULE self, bool resetToDefault);  // menu's own tile store like rt
bool Feature_TaskbarTab_Init();  // start menu tab in taskbar props
bool Feature_TileInput_Init();  // rt press and hold on tiles
bool Feature_TileDrop_Init();
bool Feature_MenuVerbs_Init();  // pin to start/taskbar + shield in item menus
void Feature_MenuVerbs_Remove();
bool Feature_StartPin_Init();
bool StartMenu_DragDropEnabled();

// rebuild start button/menu if the taskbar was already up before we got in
void StartMenu_RefreshIfTaskbarUp();
void StartMenu_Rebuild();

void Feature_StartMenu_Uninit();
void Feature_Search_Uninit();
void Feature_UserTile_Uninit();
void Feature_Notify_Uninit();
void Feature_ColorSync_Uninit();
void Feature_TaskbarTab_Uninit();

// called from the loadlibrary hook so late modules (usercpl, authui, comctl32) get hooked too
void OnModuleLoaded(HMODULE module, const wchar_t* path);

void UserTile_OnModule(HMODULE module, const wchar_t* leafName);
void TaskbarTab_OnModule(HMODULE module, const wchar_t* leafName);

// customize start menu strings from rts shell32 mui
int RtShell32String(HINSTANCE inst, UINT id, LPWSTR buf, int cch);
}
