// rt u3 touch/keyboard on tiles with the menu on
// rt twinui checks IsStartMenuEnabled() in a few places so press and hold on a tile gives the
// context menu instead of start screen edit mode (app bar at the bottom + naming groups).
// x64/x86 twinui never got those checks so we put them back with hooks

#include <windows.h>

#include "../common/rt_common.h"
#include "../common/rt_payload.h"
#include "../sig/patterns.h"

namespace
{
bool On() { return rt::IsStartMenuEnabled(); }

// what the current thread is in the middle of
enum : int
{
    kNone = 0,
    kGesture = 1,  // press and hold
    kKeyboard = 2,  // before _ChangeSelection, edit mode event still pending
    kKeyboardSel = 3,  // after it
};
thread_local int t_tileInput = kNone;
thread_local bool t_inSelState = false;
thread_local bool t_inInvokeBar = false;

using SendChangeEditMode_t = void(RT_THISCALL*)(void* self RT_EDX, int change);
using GestureDetected_t = void(RT_STDCALL*)(void* self, int gesture, double x, double y,
                                            unsigned long long pt, bool* handled);
using OnKeyboardEvent_t = void(RT_THISCALL*)(void* self RT_EDX, void* ev);
using ChangeSelection_t = void(RT_THISCALL*)(void* self RT_EDX, int flags, int how);
using FireContextMenuEvent_t = void(RT_THISCALL*)(void* self RT_EDX, int how);
using ChangeSelectionState_t = HRESULT(RT_THISCALL*)(void* self RT_EDX, unsigned long long id,
                                                     int change, int how);
using ShowCommandBar_t = HRESULT(RT_THISCALL*)(void* self RT_EDX, int how, bool b, int flags);
using OnInvokeCommandBar_t = void(RT_THISCALL*)(void* self RT_EDX, int kind, bool b);
using InvokeContextMenuAsync_t = void(RT_THISCALL*)(void* self RT_EDX, int how);
using FireEvent_t = void(RT_THISCALL*)(void* self RT_EDX, void* ev, bool a, bool b);

SendChangeEditMode_t pOrigSendChangeEditMode = nullptr;
GestureDetected_t pOrigGestureDetected = nullptr;
OnKeyboardEvent_t pOrigOnKeyboardEvent = nullptr;
ChangeSelection_t pOrigChangeSelection = nullptr;
FireContextMenuEvent_t pFireContextMenuEvent = nullptr;
ChangeSelectionState_t pOrigChangeSelectionState = nullptr;
ShowCommandBar_t pOrigShowCommandBar = nullptr;
OnInvokeCommandBar_t pOrigOnInvokeCommandBar = nullptr;
InvokeContextMenuAsync_t pOrigInvokeContextMenuAsync = nullptr;
FireEvent_t pOrigFireEvent = nullptr;
void* const* g_editModeEvent = nullptr;  // twinui ChangeEditModeEventType (a dui UID)

const int kGesturePressAndHold = 0xa;
const int kSelectAndShowBar = 2;  // ChangeSelectionFlags bit that drags the app bar in

// hold -> no edit mode (tile wobble + group names)
void RT_THISCALL Hook_SendChangeEditMode(void* self RT_EDX, int change)
{
    if (On())
        return;
    pOrigSendChangeEditMode(self RT_EDX_ARG, change);
}

void RT_STDCALL Hook_GestureDetected(void* self, int gesture, double x, double y, unsigned long long pt,
                                     bool* handled)
{
    if (gesture != kGesturePressAndHold || !On())
        return pOrigGestureDetected(self, gesture, x, y, pt, handled);
    const int prev = t_tileInput;
    t_tileInput = kGesture;
    pOrigGestureDetected(self, gesture, x, y, pt, handled);
    t_tileInput = prev;
}

void RT_THISCALL Hook_OnKeyboardEvent(void* self RT_EDX, void* ev)
{
    if (!On())
        return pOrigOnKeyboardEvent(self RT_EDX_ARG, ev);
    const int prev = t_tileInput;
    t_tileInput = kKeyboard;
    pOrigOnKeyboardEvent(self RT_EDX_ARG, ev);
    t_tileInput = prev;
}

// rt: select without the app bar, then pop the context menu like a right click
void RT_THISCALL Hook_ChangeSelection(void* self RT_EDX, int flags, int how)
{
    const int mode = t_tileInput;
    if (mode == kNone || mode == kKeyboardSel || !(flags & kSelectAndShowBar))
    {
        if (mode == kKeyboard)
            t_tileInput = kKeyboardSel;
        return pOrigChangeSelection(self RT_EDX_ARG, flags, how);
    }
    t_tileInput = mode == kKeyboard ? kKeyboardSel : kNone;
    const int rest = flags & ~kSelectAndShowBar;
    // keyboard on rt skips the selection change when theres nothing left to do, hold always does it
    if (mode == kGesture || rest)
        pOrigChangeSelection(self RT_EDX_ARG, rest, how);
    if (pFireContextMenuEvent)
        pFireContextMenuEvent(self RT_EDX_ARG, how);
}

// keyboard edit mode is inlined on x64, so eat the event itself
void RT_THISCALL Hook_FireEvent(void* self RT_EDX, void* ev, bool a, bool b)
{
    // dui Event: element, then the type uid
    if (t_tileInput == kKeyboard && ev && ((void**)ev)[1] == *g_editModeEvent)
        return;
    pOrigFireEvent(self RT_EDX_ARG, ev, a, b);
}

HRESULT RT_THISCALL Hook_ChangeSelectionState(void* self RT_EDX, unsigned long long id, int change, int how)
{
    if (!On())
        return pOrigChangeSelectionState(self RT_EDX_ARG, id, change, how);
    const bool prev = t_inSelState;
    t_inSelState = true;
    const HRESULT hr = pOrigChangeSelectionState(self RT_EDX_ARG, id, change, how);
    t_inSelState = prev;
    return hr;
}

// thats the bottom panel
HRESULT RT_THISCALL Hook_ShowCommandBar(void* self RT_EDX, int how, bool b, int flags)
{
    if (t_inSelState)
        return S_OK;
    return pOrigShowCommandBar(self RT_EDX_ARG, how, b, flags);
}

void RT_THISCALL Hook_OnInvokeCommandBar(void* self RT_EDX, int kind, bool b)
{
    if (!On() || !(kind & 2))
        return pOrigOnInvokeCommandBar(self RT_EDX_ARG, kind, b);
    const bool prev = t_inInvokeBar;
    t_inInvokeBar = true;
    pOrigOnInvokeCommandBar(self RT_EDX_ARG, kind, b);
    t_inInvokeBar = prev;
}

void RT_THISCALL Hook_InvokeContextMenuAsync(void* self RT_EDX, int how)
{
    if (t_inInvokeBar)
        return;
    pOrigInvokeContextMenuAsync(self RT_EDX_ARG, how);
}
}  // namespace

namespace rt
{
bool Feature_TileInput_Init()
{
    HMODULE twinui = GetModuleHandleW(L"twinui.dll");
    if (!twinui)
        twinui = LoadLibraryExW(L"twinui.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!twinui)
        return false;

    pFireContextMenuEvent = (FireContextMenuEvent_t)Resolve(twinui, patterns::kTileSel_FireContextMenuEvent);
    int n = 0;
    n += HookTarget(twinui, patterns::kPressHold_SendChangeEditMode, (void*)Hook_SendChangeEditMode,
                    (void**)&pOrigSendChangeEditMode);
    // these 3 only make sense together
    if (pFireContextMenuEvent &&
        HookTarget(twinui, patterns::kTileSel_ChangeSelection, (void*)Hook_ChangeSelection,
                   (void**)&pOrigChangeSelection))
    {
        n += HookTarget(twinui, patterns::kTileSel_GestureDetected, (void*)Hook_GestureDetected,
                        (void**)&pOrigGestureDetected);
        n += HookTarget(twinui, patterns::kTileSel_OnKeyboardEvent, (void*)Hook_OnKeyboardEvent,
                        (void**)&pOrigOnKeyboardEvent);
        g_editModeEvent = (void* const*)Resolve(twinui, patterns::kChangeEditModeEventType);
        HMODULE dui = GetModuleHandleW(L"dui70.dll");
#ifdef RTSHELL_X86
        void* fe = dui ? (void*)GetProcAddress(dui, "?FireEvent@Element@DirectUI@@QAEXPAUEvent@2@_N1@Z") : nullptr;
#else
        void* fe = dui ? (void*)GetProcAddress(dui, "?FireEvent@Element@DirectUI@@QEAAXPEAUEvent@2@_N1@Z") : nullptr;
#endif
        if (fe && g_editModeEvent && Hook(fe, (void*)Hook_FireEvent, (void**)&pOrigFireEvent))
            ++n;
        else
            Log(L"Tile input: no FireEvent hook, ctrl+enter can still go into edit mode");
    }
    if (HookTarget(twinui, patterns::kTileView_ShowCommandBar, (void*)Hook_ShowCommandBar,
                   (void**)&pOrigShowCommandBar))
        n += HookTarget(twinui, patterns::kTileView_ChangeSelectionState, (void*)Hook_ChangeSelectionState,
                        (void**)&pOrigChangeSelectionState);
    if (HookTarget(twinui, patterns::kTileView_InvokeContextMenuAsync, (void*)Hook_InvokeContextMenuAsync,
                   (void**)&pOrigInvokeContextMenuAsync))
        n += HookTarget(twinui, patterns::kTileView_OnInvokeCommandBar, (void*)Hook_OnInvokeCommandBar,
                        (void**)&pOrigOnInvokeCommandBar);
    Log(L"Tile input: %d rt hooks (hold = context menu, no edit mode / app bar)", n);
    return n > 0;
}
}  // namespace rt
