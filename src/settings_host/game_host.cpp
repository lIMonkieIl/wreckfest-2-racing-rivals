#include "game_host.h"

#include <windows.h>

#include <atomic>
#include <cstring>
#include <initializer_list>

#include "host.h"

namespace ms {
namespace {

// Wreckfest 2 Steam build 27480312.
constexpr std::uintptr_t kStateVtable = 0x12BEAF0;
constexpr std::uintptr_t kVmVtable = 0x12C66D0;
constexpr std::uintptr_t kPageVtable = 0x12A2A30;
constexpr std::uintptr_t kUpdate = 0x78FE30;
constexpr std::uintptr_t kLeave = 0x786B70;
constexpr std::uintptr_t kInMainMenu = 0x781C20;
constexpr std::uintptr_t kPopupVtable = 0x12C2068;
constexpr std::uintptr_t kPopupCtor = 0x76D340;
constexpr std::uintptr_t kPopupCapture = 0x76DE10;
constexpr std::uintptr_t kPopupPush = 0x6E6860;
constexpr std::uintptr_t kPopupClose = 0x6DEED0;
constexpr std::size_t kPopupSlots = 145;
constexpr std::size_t kPopupCaptureSlot = 144;

// SettingsVM virtual methods. Replacing these table entries avoids patching
// code, which cannot be relocated where the game uses AVX instructions.
constexpr std::size_t kLeaveSlot = 6;
constexpr std::size_t kUpdateSlot = 7;

std::uintptr_t base = 0;
Host* host = nullptr;
Obj currentVm = nullptr;
bool disabled = false;
// Signalled while a version 3 host in this process is working.
std::atomic<HANDLE> health{nullptr};
// Signalled while the host is waiting for a key binding.
std::atomic<HANDLE> capturing{nullptr};
std::uintptr_t popupTable[kPopupSlots + 1];
bool reported = false;

void SetHealthy(bool healthy) {
    if (HANDLE h = health.load()) {
        if (healthy) SetEvent(h);
        else ResetEvent(h);
    }
}

void SetCapturing(bool on) {
    if (HANDLE h = capturing.load()) {
        if (on) SetEvent(h);
        else ResetEvent(h);
    }
}

using Fn = std::uintptr_t (*)(void*, std::uintptr_t, std::uintptr_t, std::uintptr_t);
Fn originalUpdate, originalLeave;

template <class T> T& At(void* p, std::size_t o) { return *reinterpret_cast<T*>(static_cast<char*>(p) + o); }
bool IsVtable(void* p, std::uintptr_t rva) { return p && At<std::uintptr_t>(p, 0) == base + rva; }

bool Matches(std::uintptr_t rva, std::initializer_list<unsigned char> bytes) {
    return std::memcmp(reinterpret_cast<const void*>(base + rva), bytes.begin(), bytes.size()) == 0;
}

bool CheckImage(HMODULE m, DWORD stamp, DWORD size) {
    if (!m) return false;
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(m);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(reinterpret_cast<char*>(m) + dos->e_lfanew);
    return nt->FileHeader.TimeDateStamp == stamp && nt->OptionalHeader.SizeOfImage == size;
}

Obj PageOf(Obj vm) {
    char* ctx = At<char*>(vm, 0x40);
    if (!ctx) return nullptr;
    char* state = ctx - 0x10;
    if (!IsVtable(state, kStateVtable) || At<Obj>(state, 0x60) != vm || !At<bool>(state, 0x70)) return nullptr;
    Obj page = At<Obj>(state, 0x68);
    return IsVtable(page, kPageVtable) ? page : nullptr;
}

template <class F> void Safe(F&& f) {
    if (disabled) return;
    try {
        f();
    } catch (...) {
        disabled = true;
        SetHealthy(false);
        SetCapturing(false);
        Log("Mod Settings stopped after an unexpected error.");
    }
}

std::uintptr_t HookUpdate(void* vm, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c) {
    const auto result = originalUpdate(vm, a, b, c);
    Safe([&] {
        if (!IsVtable(vm, kVmVtable)) return;
        Obj page = PageOf(vm);
        if (!page || !ui.checkAccess(page)) return;
        if (host->Screen() != page) {
            host->Detach();
            currentVm = vm;
            auto pages = DiscoverPages();
            host->SetPages(pages);
            const bool main = reinterpret_cast<bool (*)(void*)>(base + kInMainMenu)(vm);
            Log("Settings opened (%s) with %zu mod page(s).", main ? "main menu" : "in game", pages.size());
            reported = false;
        }
        host->Tick(page);
        if (!reported && host->Tried()) {
            reported = true;
            SetHealthy(host->Tab() != nullptr);
            if (!host->Tab()) Log("The mod settings categories could not be added.");
        }
        SetCapturing(host->Capturing());
    });
    return result;
}

std::uintptr_t HookLeave(void* vm, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c) {
    Safe([&] {
        if (vm == currentVm) {
            Log("Leaving Settings.");
            host->Detach();
            SetCapturing(false);
            currentVm = nullptr;
        }
    });
    return originalLeave(vm, a, b, c);
}

void IgnoreCapture(void*) {}

// Reuses the game's binding popup with its own capture switched off, so it
// cannot read or change the game's bindings.
bool SetUpPopup() {
    auto* table = reinterpret_cast<std::uintptr_t*>(base + kPopupVtable);
    if (table[kPopupCaptureSlot] != base + kPopupCapture ||
        !Matches(kPopupCtor, {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48}) ||
        !Matches(kPopupPush, {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48}) ||
        !Matches(kPopupClose, {0xC6, 0x81, 0x98, 0x02, 0x00, 0x00, 0x01, 0xC3}))
        return false;
    // Keep the type information stored just before the method table.
    std::memcpy(popupTable, table - 1, sizeof(popupTable));
    popupTable[1 + kPopupCaptureSlot] = reinterpret_cast<std::uintptr_t>(&IgnoreCapture);
    NativePopup& p = host->nativePopup;
    p.create = []() -> Ref {
        Obj memory = ui.allocate(0x2F8);
        if (!memory) return {};
        Ref popup = Ref::Adopt(reinterpret_cast<Obj (*)(Obj)>(base + kPopupCtor)(memory));
        if (!IsVtable(popup.get(), kPopupVtable)) return {};
        At<std::uintptr_t*>(popup.get(), 0) = popupTable + 1;
        return popup;
    };
    p.show = [](Obj popup) {
        if (!currentVm || !IsVtable(currentVm, kVmVtable) || !At<void*>(currentVm, 0x40)) return false;
        reinterpret_cast<void (*)(Obj, Obj)>(base + kPopupPush)(currentVm, popup);
        return true;
    };
    p.close = [](Obj popup) { At<std::uint8_t>(popup, 0x298) = 1; };
    p.closed = [](Obj popup) { return At<std::uint8_t>(popup, 0x298) != 0; };
    return true;
}

bool InstallHooks() {
    auto* slots = reinterpret_cast<void**>(base + kVmVtable) + kLeaveSlot;
    DWORD old = 0;
    if (!VirtualProtect(slots, 2 * sizeof(void*), PAGE_READWRITE, &old)) {
        Log("Could not open the Settings method table (error %lu).", GetLastError());
        return false;
    }
    originalLeave = reinterpret_cast<Fn>(base + kLeave);
    originalUpdate = reinterpret_cast<Fn>(base + kUpdate);
    InterlockedExchangePointer(&slots[0], reinterpret_cast<void*>(&HookLeave));
    InterlockedExchangePointer(&slots[1], reinterpret_cast<void*>(&HookUpdate));
    DWORD ignored = 0;
    VirtualProtect(slots, 2 * sizeof(void*), old, &ignored);
    return true;
}

} // namespace

bool StartGameHost() {
    return StartGameHostFor(GetModuleHandleW(nullptr), GetModuleHandleW(L"Noesis.dll"));
}

bool StartGameHostFor(void* exeModule, void* noesisModule) {
    HMODULE exe = static_cast<HMODULE>(exeModule);
    HMODULE noesis = static_cast<HMODULE>(noesisModule);
    if (!CheckImage(exe, 0x6B23FEE6, 0x055BE000) || !CheckImage(noesis, 0x6A53E526, 0x552000)) {
        Log("Unsupported game build. Mod Settings is disabled.");
        return false;
    }
    base = reinterpret_cast<std::uintptr_t>(exe);
    wchar_t lockName[64];
    swprintf_s(lockName, L"Local\\Wf2ModSettingsHost-%lu", GetCurrentProcessId());
    wchar_t healthName[64];
    swprintf_s(healthName, L"Local\\Wf2ModSettingsHostV3-%lu", GetCurrentProcessId());
    wchar_t captureName[64];
    swprintf_s(captureName, L"Local\\Wf2ModSettingsCapture-%lu", GetCurrentProcessId());
    if (!capturing) capturing = CreateEventW(nullptr, TRUE, FALSE, captureName);
    HANDLE lock = CreateMutexW(nullptr, FALSE, lockName);
    if (!lock || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (lock) CloseHandle(lock);
        health = OpenEventW(SYNCHRONIZE, FALSE, healthName);
        if (!health) health = CreateEventW(nullptr, TRUE, FALSE, healthName);
        Log("Another mod is hosting Mod Settings. This mod only provides its page.");
        return false;
    }
    auto* table = reinterpret_cast<std::uintptr_t*>(base + kVmVtable);
    if (table[kUpdateSlot] != base + kUpdate || table[kLeaveSlot] != base + kLeave ||
        !Matches(kUpdate, {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24}) ||
        !Matches(kLeave, {0x40, 0x53, 0x48, 0x81, 0xEC, 0x90, 0x00, 0x00, 0x00, 0xC5, 0xF8, 0x29, 0xB4, 0x24}) ||
        !Matches(kInMainMenu, {0x48, 0x8B, 0x05})) {
        Log("Settings functions did not match. Mod Settings is disabled.");
        CloseHandle(lock);
        return false;
    }
    std::string missing;
    if (!ui.Load(noesis, missing)) {
        Log("Missing UI function %s.", missing.c_str());
        CloseHandle(lock);
        return false;
    }
    host = new Host;
    if (!SetUpPopup()) Log("The game's binding popup did not match. A plain popup is used instead.");
    health = CreateEventW(nullptr, TRUE, FALSE, healthName);
    SetHealthy(true);
    if (!InstallHooks()) {
        Log("Could not hook the Settings screen.");
        SetHealthy(false);
        CloseHandle(lock);
        return false;
    }
    Log("Mod Settings host is ready. Open the game's Settings screen and choose a mod's category.");
    return true;
}

bool GameHostCapturingKey() {
    HANDLE h = capturing.load();
    return h && WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
}

bool GameHostAvailable() {
    HANDLE h = health.load();
    return h && WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
}

} // namespace ms
