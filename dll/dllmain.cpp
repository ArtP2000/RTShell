// rts main injected payload - entry point

#include "common/rt_common.h"
#include "common/rt_payload.h"

#include <MinHook.h>
#include <new>
#include <shlwapi.h>
#include <credentialprovider.h>

#ifdef RTSHELL_X86
#pragma comment(linker, "/EXPORT:DllGetClassObject=_DllGetClassObject@12,PRIVATE")
#pragma comment(linker, "/EXPORT:DllCanUnloadNow=_DllCanUnloadNow@0,PRIVATE")
#pragma comment(linker, "/EXPORT:RTShellUnload=_RTShellUnload@4")  // rtshell.exe: GetProcAddress("RTShellUnload")
#else
#pragma comment(linker, "/EXPORT:DllGetClassObject,PRIVATE")
#pragma comment(linker, "/EXPORT:DllCanUnloadNow,PRIVATE")
#endif

namespace
{
// late-loaded module hook so usercpl.dll / authui.dll get their rounded usertile shit...
using LoadLibraryExW_t = HMODULE(WINAPI*)(LPCWSTR, HANDLE, DWORD);
LoadLibraryExW_t g_origLoadLibraryExW = nullptr;

HMODULE WINAPI Hook_LoadLibraryExW(LPCWSTR name, HANDLE file, DWORD flags)
{
    HMODULE m = g_origLoadLibraryExW(name, file, flags);
    if (m && name &&
        !(flags & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE |
                   LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE)))
    {
        rt::OnModuleLoaded(m, name);
    }
    return m;
}

void InstallLoadLibraryHook()
{
    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    void* p = kb ? (void*)GetProcAddress(kb, "LoadLibraryExW") : nullptr;
    if (p)
    {
        // Logging=1: is somebody else (secondsystem, other vxkex bullshit) already patching it?
        const BYTE* b = (const BYTE*)p;
        rt::Log(L"kernelbase!LoadLibraryExW %p before our hook: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
                p, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9]);
    }
    if (p)
        rt::Hook(p, (void*)Hook_LoadLibraryExW, (void**)&g_origLoadLibraryExW);
    else
        rt::Log(L"LoadLibraryExW not found - late modules will not be hooked");
}

bool g_featuresUp = false;
HMODULE g_self = nullptr;

void StartExplorerFeatures()
{
    if (g_featuresUp)
        return;

    const bool startOn = rt::IsStartMenuEnabled();
    rt::Log(L"Explorer features; EnableStartMenu=%d", startOn ? 1 : 0);

    if (startOn)
    {
        // we now store tiles in a separate tiles store for menu, just like rt instead of lazy grabbin start screen one
        rt::Feature_MenuStore_Init(g_self, rt::DefaultLayout_Pending());
        rt::Feature_Search_EarlyHooks();
        rt::Feature_MenuVerbs_Init();
        rt::Feature_TileInput_Init();
        rt::Feature_StartMenu_Init();
        rt::Feature_StartPin_Init();
        rt::Feature_Search_Init();
        rt::Feature_TileDrop_Init();
    }
    else
        rt::Feature_MenuVerbs_Remove();
    if (rt::FeatureEnabled(L"RoundedAvatars"))
        rt::Feature_UserTile_Init();
    rt::Feature_TaskbarTab_Init();
    rt::Feature_Notify_Init();
    rt::Feature_ColorSync_Init();
    // only now, with every hook in place, let an existing taskbar rebuild the menu
    if (startOn)
        rt::StartMenu_RefreshIfTaskbarUp();
    // rtshell 2.0 change: after an fresh install, reset this user's left column to rt's default layout (docs, pics, cpl, this pc)
    if (startOn)
        rt::Feature_DefaultLayout_Init();
    g_featuresUp = true;
}

void StartLogonFeatures()
{
    // logonui.exe only needs the circular-tile / border work in authui.dll
    rt::Log(L"LogonUI features");
    if (rt::FeatureEnabled(L"RoundedAvatars"))
        rt::Feature_UserTile_Init();
    else
        rt::Log(L"Circular account pictures were turned off at install");
}

// omg i hate how this logging thing is so unstable sometimes...
INIT_ONCE g_initOnce = INIT_ONCE_STATIC_INIT;
volatile LONG g_initDone = 0;
volatile DWORD g_initTid = 0;

// instruction / stack pointer of a CONTEXT (x64: Rip/Rsp, x86: Eip/Esp)
#ifdef RTSHELL_X86
#define kInstrPtr(c) ((ULONG_PTR)(c).Eip)
#define kStackPtr(c) ((ULONG_PTR)(c).Esp)
#else
#define kInstrPtr(c) ((ULONG_PTR)(c).Rip)
#define kStackPtr(c) ((ULONG_PTR)(c).Rsp)
#endif

void LogCodeAddress(const wchar_t* tag, ULONG_PTR a)
{
    HMODULE mod = nullptr;
    wchar_t path[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)a, &mod) &&        mod)
    {
        GetModuleFileNameW(mod, path, MAX_PATH);
        const wchar_t* leaf = wcsrchr(path, L'\\');
        rt::Log(L"watchdog: %s %p = %s+0x%llX", tag, (void*)a, leaf ? leaf + 1 : path,
                (unsigned long long)(a - (ULONG_PTR)mod));
    }
}

bool IsCodeAddress(ULONG_PTR a)
{
    MEMORY_BASIC_INFORMATION mbi = {};
    if (!a || !VirtualQuery((LPCVOID)a, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
        mbi.Type != MEM_IMAGE)
        return false;
    return (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                           PAGE_EXECUTE_WRITECOPY)) != 0;
}

void DumpStuckInit(DWORD tid, int seconds)
{
    HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                           FALSE, tid);
    if (!th)
        return;
    CONTEXT ctx = {};
    ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    ULONG_PTR stack[96] = {};
    bool ok = false;
    if (SuspendThread(th) != (DWORD)-1)
    {
        ok = GetThreadContext(th, &ctx) != FALSE;
        if (ok)
            ReadProcessMemory(GetCurrentProcess(), (LPCVOID)kStackPtr(ctx), stack, sizeof(stack), nullptr);
        ResumeThread(th);
    }
    CloseHandle(th);
    if (!ok)
        return;
    rt::Log(L"watchdog: init thread %lu still busy after %d s", tid, seconds);
    LogCodeAddress(L"ip", kInstrPtr(ctx));
    int shown = 0;
    for (ULONG_PTR v : stack)
        if (shown < 16 && IsCodeAddress(v))
        {
            LogCodeAddress(L"  stack", v);
            ++shown;
        }
}

DWORD WINAPI InitWatchdog(LPVOID)
{
    for (int s = 2; s <= 40 && !g_initDone; s += 2)
    {
        Sleep(2000);
        if (g_initDone)
            break;
        if (s == 4 || s == 10 || s == 20 || s == 40)
            DumpStuckInit(g_initTid, s);
    }
    return 0;
}

void StartInitWatchdog()
{
    DWORD logging = 0;
    if (!rt::RegReadDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"Logging", &logging) || !logging)
        return;
    g_initTid = GetCurrentThreadId();
    if (HANDLE t = CreateThread(nullptr, 0, InitWatchdog, nullptr, 0, nullptr))
        CloseHandle(t);
}

void DoInit();
BOOL CALLBACK InitOnceCb(PINIT_ONCE, PVOID, PVOID*)
{
    DoInit();
    return TRUE;
}
void EnsureInit()
{
    InitOnceExecuteOnce(&g_initOnce, InitOnceCb, nullptr, nullptr);
}

DWORD WINAPI InitThread(LPVOID)
{
    EnsureInit();
    return 0;
}

void DoInit()
{
    const std::wstring proc = rt::CurrentProcessName();
    rt::LogInit(proc.c_str());
    const bool logon = _wcsicmp(proc.c_str(), L"logonui.exe") == 0;
    StartInitWatchdog();

    // respect `rtshell --disable`
    DWORD disabled = 0;
    if (!logon && rt::RegReadDword(HKEY_CURRENT_USER, rt::kRTShellKey, L"Disabled", &disabled) &&
        disabled)
    {
        rt::Log(L"RTShell is disabled for this user; nothing is hooked");
        return;
    }

    std::wstring ver;
    if (!rt::TwinUiVersionSupported(&ver))
    {
        rt::Log(L"twinui.dll %s is not supported (need 6.3.9600.18xxx+, install required kb-s!); doing nothing",
                ver.empty() ? L"<none>" : ver.c_str());
        return;
    }
    rt::Log(L"twinui.dll %s OK (RTShell build %S %S)", ver.c_str(), __DATE__, __TIME__);

    if (!rt::HookInit())
        return;

    // bisect hook
    DWORD noLoadHook = 0;
    if (rt::RegReadDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"NoLoadLibraryHook", &noLoadHook) &&
        noLoadHook)
        rt::Log(L"NoLoadLibraryHook=1: kernelbase!LoadLibraryExW is left alone");
    else
        InstallLoadLibraryHook();

    if (logon)
        StartLogonFeatures();
    else
        StartExplorerFeatures();

    InterlockedExchange(&g_initDone, 1);
    rt::Log(L"init complete");
    return;
}
}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    switch (reason)
    {
    case DLL_PROCESS_ATTACH:
    {
        DisableThreadLibraryCalls(module);
        g_self = module;
        HANDLE t = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (t)
            CloseHandle(t);
        break;
    }
    case DLL_PROCESS_DETACH:

        break;
    }
    return TRUE;
}

// sign-in screen filter
const CLSID CLSID_RTShellLogonFilter = {
    0x8b3d5c71, 0x2e4a, 0x4f69, {0x9c, 0x1b, 0x7a, 0x6e, 0x2d, 0x4f, 0x3b, 0x10}};

namespace
{
class LogonFilter final : public ICredentialProviderFilter
{
    LONG m_ref = 1;

public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ICredentialProviderFilter))
        {
            *ppv = static_cast<ICredentialProviderFilter*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    IFACEMETHODIMP_(ULONG) Release() override
    {
        const LONG r = InterlockedDecrement(&m_ref);
        if (!r)
            delete this;
        return r;
    }
    // allow everything exactly as it is
    IFACEMETHODIMP Filter(CREDENTIAL_PROVIDER_USAGE_SCENARIO, DWORD, GUID*, BOOL*, DWORD) override
    {
        return S_OK;
    }
    IFACEMETHODIMP UpdateRemoteCredential(const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION*,
                                          CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION*) override
    {
        return E_NOTIMPL;
    }
};

class FilterFactory final : public IClassFactory
{
public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IClassFactory))
        {
            *ppv = static_cast<IClassFactory*>(this);
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return 2; }   
    IFACEMETHODIMP_(ULONG) Release() override { return 1; }
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override
    {
        if (!ppv)
            return E_POINTER;
        *ppv = nullptr;
        if (outer)
            return CLASS_E_NOAGGREGATION;
        LogonFilter* f = new (std::nothrow) LogonFilter();
        if (!f)
            return E_OUTOFMEMORY;
        const HRESULT hr = f->QueryInterface(riid, ppv);
        f->Release();
        return hr;
    }
    IFACEMETHODIMP LockServer(BOOL) override { return S_OK; }
};
FilterFactory g_filterFactory;
}  

extern "C" HRESULT __stdcall DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = nullptr;
    if (clsid != CLSID_RTShellLogonFilter)
        return CLASS_E_CLASSNOTAVAILABLE;
    EnsureInit();  // hook authui now, before logonui builds the account usertiles
    return g_filterFactory.QueryInterface(riid, ppv);
}

// never unload: the hooks live in this DLL.
extern "C" HRESULT __stdcall DllCanUnloadNow()
{
    return S_FALSE;
}

// called by rtshell.exe via CreateRemoteThread(GetProcAddress("RTShellUnload"))
// when the user turns RTShell off without restarting the shell
extern "C" __declspec(dllexport) DWORD WINAPI RTShellUnload(LPVOID)
{
    rt::Log(L"RTShellUnload");
    rt::Feature_ColorSync_Uninit();
    rt::Feature_Notify_Uninit();
    rt::Feature_UserTile_Uninit();
    rt::Feature_Search_Uninit();
    rt::Feature_StartMenu_Uninit();
    rt::Feature_MenuVerbs_Remove();
    rt::Feature_TaskbarTab_Uninit();
    rt::HookShutdown();
    rt::LogShutdown();

    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&RTShellUnload, &self);
    if (self)
        FreeLibraryAndExitThread(self, 0);
    return 0;
}
