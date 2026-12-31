/**
 * DigimonVoiceStutterFix.cpp
 * 
 * A DSCSModLoader plugin that reduces requested Sleep durations on the render thread to reduce stutters that occur
 * at the start of voice lines in Digimon Story Cyber Sleuth: Complete Edition (PC).
 * 
 * The plugin hooks SwapBuffers to identify the render thread, and Sleep to shorten the duration of calls from known
 * call sites.
 * 
 * Sleeps from other threads or unknown call sites are passed through unchanged.
 */

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#include <intrin.h>
#include <modloader/plugin.h>

namespace {

// MARK: Initialisation

constexpr int MAX_ACTIVE_SLEEP_SITES = 16;

// Offsets identified as contributing to stutters in testing.
constexpr uintptr_t DEFAULT_SLEEP_SITE_RETURN_OFFSETS[] = {0x40678, 0x408DC, 0x80495};

// Requests in this range at the configured sites are shortened to REPLACEMENT_SLEEP_MS.
constexpr DWORD MIN_REQUESTED_SLEEP_MS = 1;
constexpr DWORD MAX_REQUESTED_SLEEP_MS = 50; // Somewhat arbitrary max

// At ~40 FPS and below, replacing these Sleeps with 1ms lets the game absorb the wait without exceeding its frame
// budget, but 0ms is needed at higher framerates - Sleeps are spammed to the point that the 1ms waits accumulate.
constexpr DWORD REPLACEMENT_SLEEP_MS = 0;
static_assert(REPLACEMENT_SLEEP_MS <= MIN_REQUESTED_SLEEP_MS, "Shortening must never lengthen a sleep");

uintptr_t g_sleepSiteReturnAddresses[MAX_ACTIVE_SLEEP_SITES];
int g_activeSleepSiteCount = 0;

HMODULE g_pluginModuleHandle = nullptr;

// Set by SwapBuffers & used by HookedSleep to ignore calls from other threads.
std::atomic<DWORD> g_renderThreadId{0};

std::atomic<bool> g_startupStarted{false};

// Bounds of the main exe in memory so we can ignore Sleep calls from other modules.
uintptr_t g_exeBaseAddress = 0;
uintptr_t g_exeEndAddress = 0;

// MARK: Hooks

enum HookIndex {
    SLEEP_HOOK,
    SWAP_BUFFERS_HOOK,
    HOOK_COUNT
};

struct Hook {
    const char* importName;  // Function's name in the exe's IAT.
    void* originalFunction;
    void* replacementFunction;
    // True once the import table points at ours.
    bool installed;
};
Hook g_hooks[HOOK_COUNT];

// Function pointer types matching the APIs replaced by the hooks.
using SleepFn = void(WINAPI*)(DWORD);
using SwapBuffersFn = BOOL(WINAPI*)(HDC);

/**
 * Returns true if the return address is one of the known Sleep sites.
 */
inline bool IsKnownSleepSite(const void* returnAddress) {
    const uintptr_t address = reinterpret_cast<uintptr_t>(returnAddress);
    for (int i = 0; i < g_activeSleepSiteCount; ++i) {
        if (g_sleepSiteReturnAddresses[i] == address) return true;
    }
    return false;
}

/**
 * Returns the executable's NT headers, or nullptr if the DOS/NT signatures or 64-bit format check fails.
 */
const IMAGE_NT_HEADERS64* GetExecutableNtHeaders(uint8_t* exeBaseAddress) {
    if (!exeBaseAddress) return nullptr;

    const auto* dosHeader = reinterpret_cast<const IMAGE_DOS_HEADER*>(exeBaseAddress);
    if (dosHeader->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;

    // e_lfanew is the offset from the image base to the NT headers.
    const auto* ntHeaders = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exeBaseAddress + dosHeader->e_lfanew);
    if (ntHeaders->Signature != IMAGE_NT_SIGNATURE ||
        ntHeaders->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return nullptr;
    }
    return ntHeaders;
}

// MARK: Hook functions

/**
 * Replaces Sleep. Shortens the sleep if it's on the render thread, at a known site and within the configured duration
 * range, otherwise passes through to the original.
 */
void WINAPI HookedSleep(DWORD requestedSleepMs) {
    const SleepFn originalSleepFunction = reinterpret_cast<SleepFn>(g_hooks[SLEEP_HOOK].originalFunction);
    // Return site, where execution resumes after this call. Used to identify the caller.
    const uintptr_t sleepReturnAddress = reinterpret_cast<uintptr_t>(_ReturnAddress());

    // If this is not the render thread, or the return address is outside the main exe, just pass through unchanged.
    if (GetCurrentThreadId() != g_renderThreadId.load(std::memory_order_relaxed) ||
        sleepReturnAddress < g_exeBaseAddress ||
        sleepReturnAddress >= g_exeEndAddress) {
        originalSleepFunction(requestedSleepMs);
        return;
    }

    DWORD sleepDurationMs = requestedSleepMs;
    if (requestedSleepMs >= MIN_REQUESTED_SLEEP_MS &&
        requestedSleepMs <= MAX_REQUESTED_SLEEP_MS &&
        IsKnownSleepSite(reinterpret_cast<const void*>(sleepReturnAddress))) {
        sleepDurationMs = REPLACEMENT_SLEEP_MS;
    }

    originalSleepFunction(sleepDurationMs);
}

/**
 * Replaces SwapBuffers. Saves the render thread ID on the first call, then passes through to the original.
 */
BOOL WINAPI HookedSwapBuffers(HDC deviceContext) {
    // If we don't yet know the render thread, save the current thread ID.
    DWORD expectedThreadId = 0;
    if (g_renderThreadId.compare_exchange_strong(expectedThreadId, GetCurrentThreadId(), std::memory_order_relaxed)) {
        // Log to debugger.
        wchar_t message[80] = {};
        swprintf_s(message, L"DigimonVoiceStutterFix: render thread ID %lu\n", GetCurrentThreadId());
        OutputDebugStringW(message);
    }

    // Call the original SwapBuffers and return its result.
    return reinterpret_cast<SwapBuffersFn>(g_hooks[SWAP_BUFFERS_HOOK].originalFunction)(deviceContext);
}

// MARK: Installing hooks

/**
 * Returns true if the DLL is one of the system DLLs we care about. Case-insensitive.
 */
bool IsSystemImportDll(const char* dllName) {
    return _stricmp(dllName, "kernel32.dll") == 0 ||
        _stricmp(dllName, "kernelbase.dll") == 0 ||
        _strnicmp(dllName, "api-ms-win-core-", 16) == 0 ||
        _stricmp(dllName, "gdi32.dll") == 0 ||
        _stricmp(dllName, "gdi32full.dll") == 0;
}

/**
 * Saves the original import target, points the slot at the replacement, and restores the slot's original memory
 * protection.
 */
void InstallHook(Hook& hook, void** importSlot) {
    // If we've already installed this hook, early-exit.
    void* currentImportTarget = *importSlot;
    if (currentImportTarget == hook.replacementFunction) {
        hook.installed = true;
        return;
    }
    if (!currentImportTarget) return; // Can't safely hook a null slot.

    // Make the IAT slot writable, storing its original protection.
    DWORD originalPageProtection = 0;
    if (!VirtualProtect(importSlot, sizeof(void*), PAGE_READWRITE, &originalPageProtection)) {
        return;
    }

    // Save the original function pointer if we haven't already.
    if (!hook.originalFunction) hook.originalFunction = currentImportTarget;

    // Replace the import slot with our hook.
    // InterlockedExchangePointer to avoid a race condition with another thread reading the slot while we write it.
    InterlockedExchangePointer(reinterpret_cast<PVOID volatile*>(importSlot), hook.replacementFunction);

    // Restore the original protection.
    VirtualProtect(importSlot, sizeof(void*), originalPageProtection, &originalPageProtection);
    hook.installed = true;
}

/**
 * Defines each hook's import name and replacement. InstallHook captures the original function from the import table
 * immediately before replacing it.
 */
void SetUpHooks() {
    g_hooks[SLEEP_HOOK] = {"Sleep", nullptr, reinterpret_cast<void*>(&HookedSleep), false};
    g_hooks[SWAP_BUFFERS_HOOK] = {"SwapBuffers", nullptr, reinterpret_cast<void*>(&HookedSwapBuffers), false};
}

/**
 * Scans the executable's import table and patches matching function slots for DLLs accepted by IsSystemImportDll().
 */
void HookExecutableImports(uint8_t* exeBaseAddress, const IMAGE_NT_HEADERS64& ntHeaders) {
    const IMAGE_DATA_DIRECTORY& importDirectory = ntHeaders.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];

    if (!importDirectory.VirtualAddress) return;

    // Snapshot the installed flags so we can patch every matching slot in this call.
    // Future calls copy the new true value & skip re-patching.
    bool installedBeforeThisPass[HOOK_COUNT];
    for (int i = 0; i < HOOK_COUNT; ++i) {
        installedBeforeThisPass[i] = g_hooks[i].installed;
    }

    const auto* importDescriptor = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(
        exeBaseAddress + importDirectory.VirtualAddress);

    // Step through each imported DLL
    for (; importDescriptor->Name; ++importDescriptor) {

        // Skip DLLs missing either the name or the function-pointer list.
        if (!importDescriptor->OriginalFirstThunk ||
            !importDescriptor->FirstThunk) {
            continue;
        }

        if (!IsSystemImportDll(reinterpret_cast<const char*>(exeBaseAddress + importDescriptor->Name))) {
            continue;
        }

        const auto* importNameThunk = reinterpret_cast<const IMAGE_THUNK_DATA64*>(
            exeBaseAddress + importDescriptor->OriginalFirstThunk);
        auto* importAddressThunk = reinterpret_cast<IMAGE_THUNK_DATA64*>(exeBaseAddress + importDescriptor->FirstThunk);

        // Step through each imported function for this DLL by address and name.
        for (; importNameThunk->u1.AddressOfData; ++importNameThunk, ++importAddressThunk) {
            // Skip ordinal imports - only care about named imports for our hooks.
            if (IMAGE_SNAP_BY_ORDINAL64(importNameThunk->u1.Ordinal)) continue;

            const char* functionName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(
                exeBaseAddress + importNameThunk->u1.AddressOfData)->Name;

            // Is this hook one of the ones we're looking for?
            HookIndex hookIndex = HOOK_COUNT;
            if (strcmp(functionName, g_hooks[SLEEP_HOOK].importName) == 0) {
                hookIndex = SLEEP_HOOK;
            } else if (strcmp(functionName, g_hooks[SWAP_BUFFERS_HOOK].importName) == 0) {
                hookIndex = SWAP_BUFFERS_HOOK;
            }

            if (hookIndex == HOOK_COUNT) continue;

            // Use the pre-loop snapshot to patch every matching slot in this call.
            if (!installedBeforeThisPass[hookIndex]) {
                // Pass where the pointer lives in memory (&...) so InstallHook can overwrite it.
                InstallHook(g_hooks[hookIndex], reinterpret_cast<void**>(&importAddressThunk->u1.Function));
            }
        }
    }
}

// MARK: Startup

/**
 * Returns true if the character is a space or tab.
 */
bool IsBlank(wchar_t c) {
    return c == L' ' || c == L'\t';
}

/**
 * Returns true if the character is a separator between Sleep call offsets in the ini.
 */
bool IsSiteSeparator(wchar_t c) {
    return IsBlank(c) || c == L',' || c == L';';
}

/**
 * Adds the default Sleep call offsets to g_sleepSiteReturnAddresses and updates g_activeSleepSiteCount.
 */
void UseDefaultSites() {
    for (uintptr_t siteOffset : DEFAULT_SLEEP_SITE_RETURN_OFFSETS) {
        g_sleepSiteReturnAddresses[g_activeSleepSiteCount++] = g_exeBaseAddress + siteOffset;
    }
}

/**
 * Loads the configured Sleep call offsets from the ini. Requires g_exeBaseAddress and g_exeEndAddress to be set.
 */
void LoadSettings(const wchar_t* iniPath) {
    g_activeSleepSiteCount = 0;

    wchar_t configuredSitesText[256] = {};
    GetPrivateProfileStringW(L"DigimonVoiceStutterFix", L"Sites", L"", configuredSitesText,
        static_cast<DWORD>(_countof(configuredSitesText)), iniPath);

    const uintptr_t executableImageSize = g_exeEndAddress - g_exeBaseAddress;
    const wchar_t* siteOffsetText = configuredSitesText;
    bool afterBlank = true;

    while (g_activeSleepSiteCount < MAX_ACTIVE_SLEEP_SITES) {
        // Skip separators. A semicolon after whitespace starts a comment.
        while (IsSiteSeparator(*siteOffsetText)) {
            if (*siteOffsetText == L';' && afterBlank) break;
            afterBlank = IsBlank(*siteOffsetText);
            ++siteOffsetText;
        }
        if (!*siteOffsetText || *siteOffsetText == L';') break;

        wchar_t* parsedOffsetEnd = nullptr;
        errno = 0;
        const unsigned long long siteOffset = wcstoull(siteOffsetText, &parsedOffsetEnd, 16);

        // Stop at the first invalid or out-of-range offset.
        if (parsedOffsetEnd == siteOffsetText ||
            (*parsedOffsetEnd && !IsSiteSeparator(*parsedOffsetEnd)) ||
            errno == ERANGE ||
            siteOffset >= executableImageSize) {
            OutputDebugStringW(L"DigimonVoiceStutterFix: invalid entry in Sites\n");
            break;
        }

        g_sleepSiteReturnAddresses[g_activeSleepSiteCount++] = g_exeBaseAddress + static_cast<uintptr_t>(siteOffset);
        siteOffsetText = parsedOffsetEnd;
        afterBlank = false;
    }

    // Fall back to defaults if no valid offsets were loaded.
    if (g_activeSleepSiteCount == 0) UseDefaultSites();
}

/**
 * Loads configuration, initializes hooks and retries installation until both hooks are installed or the retry limit is
 * reached.
 */
DWORD WINAPI StartupThread(LPVOID) {
    // Ensure only one thread runs this initialization.
    if (g_startupStarted.exchange(true, std::memory_order_relaxed)) return 0;

    wchar_t iniPath[MAX_PATH * 2] = {};

    const DWORD iniPathBufferSize = static_cast<DWORD>(_countof(iniPath));
    // Get the plugin DLL path
    const DWORD pathLength = GetModuleFileNameW(g_pluginModuleHandle, iniPath, iniPathBufferSize);

    // Abort if the plugin DLL path is empty or truncated.
    if (pathLength == 0 || pathLength >= iniPathBufferSize) return 0;

    // Remove the DLL filename and the plugins directory from the path to reach the resources dir.
    wchar_t* lastPathSeparator = nullptr;
    for (int removedPathComponents = 0; removedPathComponents < 2; ++removedPathComponents) {
        lastPathSeparator = wcsrchr(iniPath, L'\\');
        if (!lastPathSeparator) return 0;
        *lastPathSeparator = 0;
    }

    lastPathSeparator = wcsrchr(iniPath, L'\\');

    // Abort if we're not actually in 'resources' - something went wrong.
    if (!lastPathSeparator || _wcsicmp(lastPathSeparator + 1, L"resources") != 0) {
        return 0;
    }

    wcscat_s(iniPath, _countof(iniPath), L"\\DigimonVoiceStutterFix.ini"); // Append ini filename to the path.

    if (GetPrivateProfileIntW(L"DigimonVoiceStutterFix", L"Enabled", 1, iniPath) == 0) {
        // Early-exit if the plugin is disabled in the ini.
        return 0;
    }

    // Get the main exe's base address and size so we can ignore Sleep calls from other modules.
    auto* exeBaseAddress = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    const auto* ntHeaders = GetExecutableNtHeaders(exeBaseAddress);
    if (!ntHeaders) return 0;

    // Save the exe's base and end addresses for use in HookedSleep.
    g_exeBaseAddress = reinterpret_cast<uintptr_t>(exeBaseAddress);
    g_exeEndAddress = g_exeBaseAddress + ntHeaders->OptionalHeader.SizeOfImage;

    LoadSettings(iniPath);
    SetUpHooks();

    // Retry for up to 2 seconds in case the imports aren't ready yet.
    for (int hookAttempt = 0; hookAttempt < 20; ++hookAttempt) {
        HookExecutableImports(exeBaseAddress, *ntHeaders);
        if (g_hooks[SLEEP_HOOK].installed && g_hooks[SWAP_BUFFERS_HOOK].installed) {
            break;
        }
        if (hookAttempt + 1 < 20) Sleep(100);
    }

    return 0;
}

}  // End of anonymous namespace


// MARK: Loader entrypoints

class DigimonVoiceStutterFixPlugin : public BasePlugin {
public:
    using BasePlugin::BasePlugin;

    void onEnable() override {
        HANDLE thread = CreateThread(nullptr, 0, StartupThread, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
    }

    const PluginInfo getPluginInfo() override {
        return {
            {0, 0, 0},
            {0, 1, 0}, // Plugin version
            "DigimonVoiceStutterFix",
        };
    }
};

// Called by DSCSModLoader to create the plugin instance.
extern "C" __declspec(dllexport)
DigimonVoiceStutterFixPlugin* getPlugin(DSCSModLoader& modLoader) {
    return new DigimonVoiceStutterFixPlugin(modLoader);
}

extern "C" BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_pluginModuleHandle = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}