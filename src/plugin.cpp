#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <vector>

#include "MinHook.h"
#include "game.h"
#include "imgui.h"
#include "mod_notice_layout.h"
#include "platform.h"
#include "renderer.h"
#include "settings_host/game_host.h"
#include "settings_host/host.h"
#include "settings_page.h"

namespace rivals {
namespace {

struct QueuedHit {
    Hit hit;
    std::uintptr_t session = 0;
    std::uint32_t raceId = 0;
};

enum class LoadState { Starting, Loaded, Failed };

struct LoadStatus {
    LoadState state = LoadState::Starting;
    std::string detail;
};

struct Plugin {
    std::recursive_mutex mutex;
    std::filesystem::path directory, configPath, manualPath;
    Tracker tracker;
#ifdef RACINGRIVALS_TEST_BUILD
    bool test = false;
#else
    static constexpr bool test = false;
#endif
    bool manualReadable = true;
    bool menuOpen = false;
    std::uintptr_t base = 0;
    std::uintptr_t menu = 0;
    double lastMenu = -100;
    double lastUpdate = -100;
    double updateInterval = 1.0 / 60;
    std::vector<QueuedHit> events;
    // Online client hit detection.
    bool clientHooks = false;
    bool clientRace = false;
    ClientHits clientHits;
    std::mutex contactMutex;
    std::vector<Contact> contacts;
    std::atomic<int> contactLocal{-1};
    std::deque<Notice> notices;
    double noticeStart = 0;
    std::string message;
    char nameInput[129]{};
    std::array<bool, 6> keyDown{};
#ifdef RACINGRIVALS_TEST_BUILD
    std::vector<int> testKeys;
    std::map<std::string, std::array<float, 2>> testItems;
    bool testNativeSettings = true;
#endif
    std::uint64_t generation = 0;
    bool loggedRace = false;
    std::uintptr_t skippedSession = 0;
    std::uint32_t skippedRace = 0;
    int skippedMode = -2;
    std::string loggedRivals;
    int loggedDisplay = -1;
    unsigned recordedHits = 0;
    ImVec2 dragOffset{};

    // Screen detection.
    bool screenHooks = false;
    double firstFrame = -1;
    double lastMainMenu = -100;
    double lastPostRace = -100;
    double postRaceInterval = 1.0 / 60;
    game::PostRaceStage postRace = game::PostRaceStage::None;
    double waitingSince = -1;
    double endedSince = -1;
    bool rewardsSeen = false;
    RaceResult results;

    // Startup notice.
    LoadStatus status;
    modnotice::Slot bannerSlot;
    double menuSeen = -1;
    double bannerStart = -1;
    bool bannerDone = false;

    bool nativeSettingsPending = false;
};
Plugin* plugin = nullptr;
std::atomic<const Wf2SettingsPage*> settingsPage{nullptr};

bool NativeSettingsAvailable(const Plugin& p) {
#ifdef RACINGRIVALS_TEST_BUILD
    if (p.test) return p.testNativeSettings;
#else
    (void)p;
#endif
    return ms::GameHostAvailable();
}

using HudFn = std::uintptr_t (*)(void*, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using EventFn = std::uintptr_t (*)(void*, void*, std::uintptr_t, std::uintptr_t);
HudFn originalHud = nullptr;
HudFn originalTags = nullptr;
EventFn originalCollision = nullptr;
EventFn originalScoring = nullptr;
HudFn originalMainMenu = nullptr;
HudFn originalPostRace = nullptr;
using CarFn = std::uintptr_t (*)(void*, void*, float, std::uintptr_t);
CarFn originalCarUpdate = nullptr;
EventFn originalWreckFeed = nullptr;

template <class T> bool Read(std::uintptr_t address, T& out) {
    SIZE_T read = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                                        &out, sizeof(T), &read) && read == sizeof(T);
}

void MeasureInterval(double& interval, double elapsed) {
    if (elapsed > 0.002 && elapsed < 0.5) interval += (elapsed - interval) * 0.25;
}

// How long a game screen may go without updating before it counts as closed.
double Freshness(double interval) { return std::clamp(interval * 5, 0.12, 0.35); }

void CollectNotices(Plugin& p) {
    if (p.generation != p.tracker.Generation()) {
        p.generation = p.tracker.Generation();
        p.notices.clear();
    }
    for (auto& n : p.tracker.TakeNotices()) {
        if (n.title == "RIVAL COMPLETED") {
            Log("Automatic rival completed.");
            const std::string out = n.text + " was wrecked";
            auto stale = std::remove_if(p.notices.begin(), p.notices.end(),
                                        [&](const Notice& x) { return !x.manual && x.text == out; });
            if (stale != p.notices.end()) {
                p.notices.erase(stale, p.notices.end());
                if (p.notices.empty()) p.noticeStart = Now();
            }
        }
        if (n.title == "RIVAL FAILED") Log("Automatic rival failed.");
        if (!p.tracker.Settings().showPopups) continue;
        if (p.notices.size() >= 6) p.notices.pop_front();
        if (p.notices.empty()) p.noticeStart = Now();
        p.notices.push_back(std::move(n));
    }
    if (p.tracker.Race().limited || p.tracker.Race().replay) p.notices.clear();
}

void ProcessEvents(Plugin& p) {
    const auto& race = p.tracker.Race();
    std::vector<Contact> contacts;
    if (p.clientHooks) {
        std::lock_guard lock(p.contactMutex);
        contacts.swap(p.contacts);
    }
    if (race.replay) {
        p.events.clear();
        return;
    }
    auto events = std::move(p.events);
    p.events.clear();
    if (!race.active) return;
    std::vector<Hit> inferred;
    if (p.clientRace) {
        const bool seen = p.clientHits.Seen();
        for (const auto& contact : contacts) p.clientHits.Observe(contact, race.time);
        if (!seen && p.clientHits.Seen())
            Log("First online client contact seen with driver %d.", contacts.front().other);
        inferred = p.clientHits.Update(race);
    }
    if (events.empty() && inferred.empty()) return;
    auto record = [&](const Hit& hit) {
        p.tracker.Record(hit);
        if (hit.count && race.phase >= 1 && race.phase <= 3 &&
            (hit.attacker == race.local || hit.victim == race.local)) {
            ++p.recordedHits;
            if (p.recordedHits == 1)
                Log("First local collision recorded: driver %d hit driver %d.", hit.attacker, hit.victim);
        }
    };
    p.tracker.BeginBatch();
    for (const auto& hit : inferred) record(hit);
    for (auto& e : events)
        if (e.session == race.session && e.raceId == race.raceId) {
            if (p.clientRace && e.hit.damageKind == DamageKind::Credit &&
                !p.clientHits.Scoring(e.hit, race.local, race.time))
                continue;
            record(e.hit);
        }
    p.tracker.EndBatch();
}

void LogState(Plugin& p) {
    const auto& race = p.tracker.Race();
    if (!race.active) return;
    std::string selected;
    for (const auto& r : p.tracker.Rivals()) {
        if (!selected.empty()) selected += ", ";
        selected += std::to_string(r.index) + (r.manual ? " (manual)" : " (automatic)");
    }
    if (selected != p.loggedRivals) {
        p.loggedRivals = selected;
        Log("Selected rivals: %s.", selected.empty() ? "none" : selected.c_str());
    }
    const int display = p.tracker.Displayable() ? 1 : 0;
    if (display != p.loggedDisplay) {
        p.loggedDisplay = display;
        Log("Rival display %s.", display ? "visible" : race.replay ? "hidden during replay" : "hidden by the game HUD");
    }
}

void KeepResults(Plugin& p) {
    const auto& race = p.tracker.Race();
    if (!race.active || race.replay || race.limited || race.phase < 3) return;
    p.results = p.tracker.Results();
}

void ApplySnapshot(Plugin& p, const Snapshot& snapshot) {
    const bool wasActive = p.tracker.Race().active;
    const auto before = p.tracker.Generation();
    if (!snapshot.active && !snapshot.replay) KeepResults(p);
    p.tracker.Update(snapshot);
    if (p.tracker.Race().active && (!wasActive || before != p.tracker.Generation())) {
        p.results = {};
        p.rewardsSeen = false;
        p.waitingSince = -1;
        p.endedSince = -1;
    }
    const double updated = Now();
    MeasureInterval(p.updateInterval, updated - p.lastUpdate);
    p.lastUpdate = updated;
    if (p.tracker.Race().active && (!wasActive || before != p.tracker.Generation())) {
        p.recordedHits = 0;
        p.loggedRivals.clear();
        p.loggedDisplay = -1;
        p.clientHits.Reset();
        p.clientRace = p.clientHooks && snapshot.online && game::IsRemoteClient(p.base);
        if (p.clientHooks) {
            std::lock_guard lock(p.contactMutex);
            p.contacts.clear();
        }
    }
    if (!p.tracker.Race().active) p.clientRace = false;
    p.contactLocal.store(p.clientRace && !p.tracker.Race().replay ? p.tracker.Race().local : -1,
                         std::memory_order_relaxed);
    ProcessEvents(p);
    CollectNotices(p);
    if (p.tracker.Race().active && (!wasActive || before != p.tracker.Generation())) {
        Log("Race started: mode %d, %s.", snapshot.mode,
            p.clientRace ? "online client" : snapshot.online ? "online" : "offline");
        int drivers = 0, visible = 0;
        for (int i = 0; i < kDrivers; ++i) {
            if (!snapshot.drivers[i].present) continue;
            ++drivers;
            if (i != snapshot.local && snapshot.drivers[i].visible) ++visible;
        }
        Log("Participants: %d; local driver %d; visible opponents %d.", drivers, snapshot.local, visible);
    } else if (wasActive && !p.tracker.Race().active) {
        Log("Race ended; automatic rivals cleared. Local collisions recorded: %u.", p.recordedHits);
    }
    LogState(p);
    if (snapshot.active && !p.tracker.Race().active &&
        (p.skippedSession != snapshot.session || p.skippedRace != snapshot.raceId ||
         p.skippedMode != snapshot.mode)) {
        p.skippedSession = snapshot.session;
        p.skippedRace = snapshot.raceId;
        p.skippedMode = snapshot.mode;
        Log("Race skipped: mode %d, %s; this mode or the mod is disabled.", snapshot.mode,
            snapshot.online ? "online" : "offline");
    }
}

// Applies changed settings and stops all mod activity when the mod is switched off.
void ApplyConfig(Plugin& p, const Config& config) {
    const bool wasEnabled = p.tracker.Settings().enabled;
    p.tracker.SetConfig(config);
    const bool enabled = p.tracker.Settings().enabled;
    if (!enabled) {
        p.events.clear();
        p.notices.clear();
        p.results = {};
        p.rewardsSeen = false;
        p.waitingSince = -1;
        p.endedSince = -1;
        if (NativeSettingsAvailable(p)) p.menuOpen = false;
    }
    if (wasEnabled != enabled) Log("Racing Rivals %s.", enabled ? "enabled" : "disabled");
    if (!p.tracker.Race().active) {
        p.clientRace = false;
        p.contactLocal.store(-1, std::memory_order_relaxed);
    }
    if (!p.test) game::minimapContext.mask.store(p.tracker.MinimapMask(), std::memory_order_relaxed);
    CollectNotices(p);
}

void Refresh(Plugin& p) {
    if (p.test || !p.base) return;
    Snapshot snapshot;
    if (game::ReadRace(p.base, p.menu, snapshot)) ApplySnapshot(p, snapshot);
    game::minimapContext.mask.store(p.tracker.MinimapMask(), std::memory_order_relaxed);
    game::minimapContext.menu.store(p.menu, std::memory_order_relaxed);
}

std::uintptr_t HookHud(void* menu, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c) {
    try {
        if (plugin) {
            std::lock_guard lock(plugin->mutex);
            auto& p = *plugin;
            const auto address = reinterpret_cast<std::uintptr_t>(menu);
            unsigned char active = 0, local = 255;
            Read(address + 0x10DF, active);
            Read(address + 0x10DC, local);
            const double now = Now();
            const bool usable = active && local < kDrivers;
            if (!p.menu || p.menu == address || (usable && now - p.lastMenu > 1.0)) {
                p.menu = address;
            }
            if (p.menu == address) {
                if (usable) p.lastMenu = now;
                Refresh(p);
            }
        }
    } catch (...) {
        Log("Error while reading race data.");
    }
    return originalHud(menu, a, b, c);
}

std::uintptr_t HookTags(void* menu, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c) {
    const auto previous = game::markerContext;
    game::markerContext = {};
    try {
        if (plugin) {
            std::lock_guard lock(plugin->mutex);
            auto& p = *plugin;
            if (reinterpret_cast<std::uintptr_t>(menu) == p.menu && p.tracker.Settings().nativeMarkers) {
                const auto mask = p.tracker.Mask();
                if (mask) {
                    game::markerContext.active = true;
                    game::markerContext.mask = mask;
                }
            }
        }
    } catch (...) {
        game::markerContext = {};
    }
    const auto result = originalTags(menu, a, b, c);
    game::markerContext = previous;
    return result;
}

void Queue(Plugin& p, const Hit& hit) {
    if (!p.tracker.Settings().enabled) return;
    std::uintptr_t manager = 0;
    std::uint32_t raceId = 0;
    if (!Read(p.base + game::kParticipants, manager) || !manager ||
        !Read(manager + 0x16C8, raceId) || game::IsReplay(p.base))
        return;
    if (p.events.size() >= 512) p.events.erase(p.events.begin());
    p.events.push_back({hit, manager, raceId});
}

std::uintptr_t HookCollision(void* self, void* event, std::uintptr_t c, std::uintptr_t d) {
    try {
        if (plugin && event) {
            std::lock_guard lock(plugin->mutex);
            auto& p = *plugin;
            if (p.tracker.Settings().enabled && !game::IsRemoteClient(p.base)) {
                for (const auto& hit : game::DecodeCollision(reinterpret_cast<std::uintptr_t>(event)))
                    Queue(p, hit);
                const auto& race = p.tracker.Race();
                if (race.active) {
                    for (const auto& hit : game::DecodeContactDamage(reinterpret_cast<std::uintptr_t>(event)))
                        if (hit.attacker == race.local || hit.victim == race.local) Queue(p, hit);
                }
            }
        }
    } catch (...) {}
    return originalCollision(self, event, c, d);
}

std::uintptr_t HookScoring(void* self, void* event, std::uintptr_t c, std::uintptr_t d) {
    try {
        if (plugin && event) {
            std::uintptr_t manager = 0;
            auto& p = *plugin;
            if (Read(p.base + game::kParticipants, manager) && manager &&
                reinterpret_cast<std::uintptr_t>(self) == manager + 0x108) {
                Hit hit;
                if (game::DecodeScoring(reinterpret_cast<std::uintptr_t>(event), hit)) {
                    std::lock_guard lock(p.mutex);
                    if (!game::IsRemoteClient(p.base)) {
                        // Offline and hosted races use the exact collision damage.
                        hit.count = false;
                        hit.damageKind = DamageKind::None;
                    }
                    if (hit.count || hit.wreck) Queue(p, hit);
                }
            }
        }
    } catch (...) {}
    return originalScoring(self, event, c, d);
}

std::uintptr_t HookCarUpdate(void* car, void* tick, float step, std::uintptr_t d) {
    try {
        if (plugin && car) {
            auto& p = *plugin;
            const int local = p.contactLocal.load(std::memory_order_relaxed);
            if (local >= 0) {
                const auto found = game::ReadContacts(p.base, reinterpret_cast<std::uintptr_t>(car), local);
                if (!found.empty()) {
                    std::lock_guard lock(p.contactMutex);
                    for (const auto& contact : found) {
                        if (p.contacts.size() >= 512) break;
                        p.contacts.push_back(contact);
                    }
                }
            }
        }
    } catch (...) {}
    return originalCarUpdate(car, tick, step, d);
}

std::uintptr_t HookWreckFeed(void* self, void* type, std::uintptr_t attacker, std::uintptr_t victim) {
    try {
        if (plugin) {
            auto& p = *plugin;
            std::uintptr_t manager = 0;
            Hit hit;
            if (Read(p.base + game::kParticipants, manager) && manager &&
                reinterpret_cast<std::uintptr_t>(self) == manager + 0x148 && game::IsRemoteClient(p.base) &&
                game::DecodeWreck(reinterpret_cast<std::uintptr_t>(type), attacker, victim, hit)) {
                std::lock_guard lock(p.mutex);
                Queue(p, hit);
            }
        }
    } catch (...) {}
    return originalWreckFeed(self, type, attacker, victim);
}

std::uintptr_t HookMainMenu(void* view, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c) {
    const auto result = originalMainMenu(view, a, b, c);
    if (plugin) {
        std::lock_guard lock(plugin->mutex);
        std::uintptr_t vtable = 0;
        if (Read(reinterpret_cast<std::uintptr_t>(view), vtable) && vtable == plugin->base + game::kMainMenuVtable)
            plugin->lastMainMenu = Now();
    }
    return result;
}

std::uintptr_t HookPostRace(void* view, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c) {
    const auto result = originalPostRace(view, a, b, c);
    try {
        if (plugin) {
            std::lock_guard lock(plugin->mutex);
            auto& p = *plugin;
            const auto stage = game::ReadPostRace(p.base, reinterpret_cast<std::uintptr_t>(view));
            if (stage != game::PostRaceStage::None) {
                if (stage != p.postRace) {
                    const char* names[] = {"none", "without rewards", "preparing rewards", "showing rewards"};
                    Log("Post-race screen: %s.", names[static_cast<int>(stage)]);
                }
                p.postRace = stage;
                const double now = Now();
                MeasureInterval(p.postRaceInterval, now - p.lastPostRace);
                p.lastPostRace = now;
                if (stage == game::PostRaceStage::Rewards) p.rewardsSeen = true;
            }
        }
    } catch (...) {}
    return result;
}

int ChooseMarker(int current, int previous) { return game::ChooseMarker(current, previous); }
int ChooseMinimapRival(std::uintptr_t menu, int index, int previous) {
    try {
        return game::ChooseMinimapRival(menu, index, previous);
    } catch (...) {
        return previous;
    }
}

void* AllocateNear(std::uintptr_t target) {
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const std::uintptr_t granularity = info.dwAllocationGranularity;
    const std::uintptr_t start = target & ~(granularity - 1);
    for (std::uintptr_t distance = granularity; distance < 0x70000000; distance += granularity) {
        for (int direction = 0; direction < 2; ++direction) {
            const std::uintptr_t address = direction == 0 ? start + distance : start - distance;
            if (direction == 1 && distance >= start) continue;
            MEMORY_BASIC_INFORMATION m{};
            if (!VirtualQuery(reinterpret_cast<void*>(address), &m, sizeof(m))) continue;
            if (m.State != MEM_FREE) continue;
            void* memory = VirtualAlloc(reinterpret_cast<void*>(address), 4096, MEM_RESERVE | MEM_COMMIT,
                                        PAGE_READWRITE);
            if (memory) return memory;
        }
    }
    return nullptr;
}

bool PatchCall(std::uintptr_t base, std::uintptr_t offset = game::kTagCall) {
    const auto site = base + offset;
    auto* memory = static_cast<unsigned char*>(AllocateNear(site));
    if (!memory) return false;
    std::vector<unsigned char> code;
    auto bytes = [&](std::initializer_list<unsigned char> values) { code.insert(code.end(), values); };
    auto pointer = [&](std::uintptr_t value) {
        const auto* p = reinterpret_cast<const unsigned char*>(&value);
        code.insert(code.end(), p, p + sizeof(value));
    };
    // Preserve the participant lookup, then change only the register used to draw rival markers.
    bytes({0x48, 0x83, 0xEC, 0x38});             // sub rsp, 38h
    bytes({0x48, 0xB8}); pointer(base + game::kLookup);
    bytes({0xFF, 0xD0});                         // call rax
    bytes({0x48, 0x89, 0x44, 0x24, 0x20});       // mov [rsp+20h], rax
    if (offset == game::kMinimapCall) {
        bytes({0x48, 0x89, 0xF1});               // mov rcx, rsi (HUD menu)
        bytes({0x44, 0x89, 0xE2});               // mov edx, r12d (car index)
        bytes({0x41, 0x89, 0xF8});               // mov r8d, edi (rival)
        bytes({0x48, 0xB8}); pointer(reinterpret_cast<std::uintptr_t>(&ChooseMinimapRival));
        bytes({0xFF, 0xD0});                     // call rax
        bytes({0x40, 0x88, 0xC7});               // mov dil, al
    } else {
        bytes({0x89, 0xD9});                     // mov ecx, ebx
        bytes({0x89, 0xF2});                     // mov edx, esi
        bytes({0x48, 0xB8}); pointer(reinterpret_cast<std::uintptr_t>(&ChooseMarker));
        bytes({0xFF, 0xD0});                     // call rax
        bytes({0x89, 0xC6});                     // mov esi, eax
    }
    bytes({0x48, 0x8B, 0x44, 0x24, 0x20});       // mov rax, [rsp+20h]
    bytes({0x48, 0x83, 0xC4, 0x38});             // add rsp, 38h
    bytes({0xC3});
    std::memcpy(memory, code.data(), code.size());
    DWORD old = 0;
    if (!VirtualProtect(memory, 4096, PAGE_EXECUTE_READ, &old)) {
        VirtualFree(memory, 0, MEM_RELEASE);
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), memory, code.size());

    const auto relative = static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(memory)) -
                          static_cast<std::int64_t>(site + 5);
    if (relative < INT32_MIN || relative > INT32_MAX) {
        VirtualFree(memory, 0, MEM_RELEASE);
        return false;
    }
    unsigned char patch[5]{0xE8};
    const auto displacement = static_cast<std::int32_t>(relative);
    std::memcpy(patch + 1, &displacement, sizeof(displacement));

    std::vector<HANDLE> threads;
    threads.reserve(1024);
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        VirtualFree(memory, 0, MEM_RELEASE);
        return false;
    }
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    bool complete = true;
    if (Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID == GetCurrentProcessId() &&
                entry.th32ThreadID != GetCurrentThreadId()) {
                HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE,
                                           entry.th32ThreadID);
                if (thread) {
                    if (threads.size() == threads.capacity()) {
                        CloseHandle(thread);
                        complete = false;
                        break;
                    }
                    threads.push_back(thread);
                }
            }
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);

    std::size_t suspended = 0;
    bool safe = complete;
    if (safe) {
        for (HANDLE thread : threads) {
            if (SuspendThread(thread) == static_cast<DWORD>(-1)) {
                DWORD exitCode = 0;
                if (GetExitCodeThread(thread, &exitCode) && exitCode == STILL_ACTIVE) safe = false;
                threads[suspended] = thread;
                // Stop and resume only the suspended prefix.
                break;
            }
            ++suspended;
            CONTEXT context{};
            context.ContextFlags = CONTEXT_CONTROL;
            if (!GetThreadContext(thread, &context) ||
                (context.Rip > site && context.Rip < site + 5)) {
                safe = false;
                break;
            }
        }
    }
    bool patched = false;
    if (safe && VirtualProtect(reinterpret_cast<void*>(site), sizeof(patch), PAGE_EXECUTE_READWRITE, &old)) {
        std::memcpy(reinterpret_cast<void*>(site), patch, sizeof(patch));
        DWORD ignored = 0;
        VirtualProtect(reinterpret_cast<void*>(site), sizeof(patch), old, &ignored);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(site), sizeof(patch));
        patched = true;
    }
    for (std::size_t i = 0; i < suspended; ++i) ResumeThread(threads[i]);
    for (HANDLE thread : threads) CloseHandle(thread);
    if (!patched) VirtualFree(memory, 0, MEM_RELEASE);
    return patched;
}

template <class T> bool AddHook(std::uintptr_t rva, void* detour, T& original, std::vector<void*>& hooks) {
    void* target = reinterpret_cast<void*>(plugin->base + rva);
    if (MH_CreateHook(target, detour, reinterpret_cast<void**>(&original)) != MH_OK) return false;
    hooks.push_back(target);
    return MH_QueueEnableHook(target) == MH_OK;
}

bool InstallGame() {
    auto& p = *plugin;
    p.base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (!game::VerifyCode(p.base)) {
        Log("Unsupported Wreckfest 2 build. Racing Rivals supports Steam build 27480312.");
        return false;
    }
    std::vector<void*> hooks;
    bool ok = AddHook(game::kHudUpdate, reinterpret_cast<void*>(HookHud), originalHud, hooks) &&
              AddHook(game::kTagUpdate, reinterpret_cast<void*>(HookTags), originalTags, hooks) &&
              AddHook(game::kCollision, reinterpret_cast<void*>(HookCollision), originalCollision, hooks) &&
              AddHook(game::kScoring, reinterpret_cast<void*>(HookScoring), originalScoring, hooks);
    if (ok) ok = PatchCall(p.base);
    if (ok) ok = MH_ApplyQueued() == MH_OK;
    if (!ok) {
        for (void* hook : hooks) {
            MH_DisableHook(hook);
            MH_RemoveHook(hook);
        }
        Log("Could not install game hooks.");
        return false;
    }
    Log("Game hooks installed. Native rival markers enabled.");
    const bool minimap = game::VerifyMinimapCode(p.base) && PatchCall(p.base, game::kMinimapCall);
    Log(minimap ? "Minimap rival markers enabled." : "Minimap rival markers unavailable.");

    if (game::VerifyClientCode(p.base)) {
        std::vector<void*> client;
        bool installed = AddHook(game::kCarUpdate, reinterpret_cast<void*>(HookCarUpdate), originalCarUpdate, client) &&
                         AddHook(game::kWreckFeed, reinterpret_cast<void*>(HookWreckFeed), originalWreckFeed, client) &&
                         MH_ApplyQueued() == MH_OK;
        if (!installed) {
            for (void* hook : client) {
                MH_DisableHook(hook);
                MH_RemoveHook(hook);
            }
        }
        p.clientHooks = installed;
    }
    Log(p.clientHooks ? "Online client hit detection enabled." : "Online client hit detection unavailable.");

    if (game::VerifyMenuCode(p.base)) {
        std::vector<void*> screens;
        bool installed = AddHook(game::kMainMenuUpdate, reinterpret_cast<void*>(HookMainMenu), originalMainMenu, screens) &&
                         AddHook(game::kPostRaceUpdate, reinterpret_cast<void*>(HookPostRace), originalPostRace, screens) &&
                         MH_ApplyQueued() == MH_OK;
        if (!installed) {
            for (void* hook : screens) {
                MH_DisableHook(hook);
                MH_RemoveHook(hook);
            }
        }
        p.screenHooks = installed;
    }
    Log(p.screenHooks ? "Main menu and post-race screen detection enabled."
                      : "Screen detection unavailable; using the fallback layout.");
    return true;
}

bool SaveManual(Plugin& p, const std::vector<std::string>& previous) {
    std::string error;
    if (p.manualReadable && SaveManualRivals(p.manualPath, p.tracker.Manual(), error)) {
        CollectNotices(p);
        return true;
    }
    p.tracker.LoadManual(previous);
    p.message = p.manualReadable ? error : "Saved rivals could not be read. Check ManualRivals.txt.";
    p.tracker.TakeNotices();
    p.notices.clear();
    return false;
}

void AddManual(Plugin& p, const std::string& name) {
    const auto previous = p.tracker.Manual();
    std::string error;
    if (!p.tracker.AddManual(name, error)) {
        p.message = error;
        return;
    }
    if (SaveManual(p, previous)) p.message = "Saved " + Trim(name) + " as a manual rival.";
}

void RemoveManual(Plugin& p, const std::string& name) {
    const auto previous = p.tracker.Manual();
    if (p.tracker.RemoveManual(name) && SaveManual(p, previous))
        p.message = "Removed " + name + ".";
}

void SetConfig(Plugin& p, Config config) {
    Normalize(config);
    std::string error;
    if (!SaveConfig(p.configPath, config, error)) {
        p.message = error;
        return;
    }
    ApplyConfig(p, config);
}

std::string Shortcut(int key) { return key ? KeyName(key) : std::string("Unbound"); }

void HandleKeys(Plugin& p, HWND window, bool focused) {
    const auto& c = p.tracker.Settings();
    const std::array<int, 6> keys{c.menuKey, c.panelKey, c.automaticKey, c.aheadKey, c.behindKey, c.summaryKey};
    std::array<bool, 6> pressed{};
#ifdef RACINGRIVALS_TEST_BUILD
    if (p.test) {
        for (int key : p.testKeys)
            for (std::size_t i = 0; i < keys.size(); ++i)
                if (keys[i] && (key == keys[i] || (key <= 0xFF && key == modkeys::Key(keys[i])))) pressed[i] = true;
        p.testKeys.clear();
    } else
#endif
    {
        int modifiers = 0;
        if (focused) {
            if (GetAsyncKeyState(VK_CONTROL) & 0x8000) modifiers |= modkeys::kCtrl;
            if (GetAsyncKeyState(VK_SHIFT) & 0x8000) modifiers |= modkeys::kShift;
            if (GetAsyncKeyState(VK_MENU) & 0x8000) modifiers |= modkeys::kAlt;
        }
        const bool suppressed = ms::GameHostCapturingKey();
        for (std::size_t i = 0; i < keys.size(); ++i) {
            const bool down = focused && keys[i] && (keys[i] & modkeys::kModifiers) == modifiers &&
                              (GetAsyncKeyState(modkeys::Key(keys[i])) & 0x8000);
            pressed[i] = down && !p.keyDown[i] && !suppressed;
            p.keyDown[i] = down;
        }
    }
    (void)window;
    if (!c.enabled) {
        // Without the game's Settings tab, this menu is the only way to turn the mod back on.
        if (NativeSettingsAvailable(p)) return;
        for (std::size_t i = 1; i < pressed.size(); ++i) pressed[i] = false;
    }
    if (p.menuOpen && pressed[0] && !p.test && ImGui::GetIO().WantTextInput &&
        !(keys[0] & (modkeys::kCtrl | modkeys::kAlt)))
        pressed[0] = false;
    if (pressed[0]) {
        p.menuOpen = !p.menuOpen;
        p.message.clear();
        Log("Racing Rivals menu %s.", p.menuOpen ? "opened" : "closed");
    }
    if (p.menuOpen && !p.test && focused && (GetAsyncKeyState(VK_ESCAPE) & 0x8000)) {
        p.menuOpen = false;
        SuppressRendererEscape();
    }
    if (p.menuOpen && ImGui::GetIO().WantTextInput) return;
    if (pressed[1]) {
        Config next = p.tracker.Settings();
        next.showPanel = !next.showPanel;
        SetConfig(p, next);
    }
    if (pressed[2]) {
        Config next = p.tracker.Settings();
        next.enableAutomatic = !next.enableAutomatic;
        SetConfig(p, next);
    }
    if (pressed[5]) {
        Config next = p.tracker.Settings();
        next.showSummary = !next.showSummary;
        SetConfig(p, next);
    }
    for (int direction : {-1, 1}) {
        if (!pressed[direction < 0 ? 3 : 4]) continue;
        const int index = p.tracker.Adjacent(direction);
        const auto previous = p.tracker.Manual().size();
        if (index < 0) p.message = direction < 0 ? "No driver ahead is available." : "No driver behind is available.";
        else AddManual(p, p.tracker.Race().drivers[index].name);
        const bool added = p.tracker.Manual().size() > previous;
        Log("Manual rival shortcut (%s): %s.", direction < 0 ? "ahead" : "behind", added ? "rival saved" : p.message.c_str());
        if (!added && !p.menuOpen && p.tracker.Displayable() && p.tracker.Settings().showPopups) {
            if (p.notices.size() >= 6) p.notices.pop_front();
            if (p.notices.empty()) p.noticeStart = Now();
            p.notices.push_back({"RACING RIVALS", p.message, true});
        }
    }
}

// Colours taken from Wreckfest 2's HUD settings and menus.
constexpr unsigned kWhite = 0xF3F1EF;
constexpr unsigned kBlack = 0x101010;
constexpr unsigned kRed = 0xD5372E;
constexpr unsigned kOrange = 0xDF6649;
constexpr unsigned kYellow = 0xE8B83C;
constexpr unsigned kAmber = 0xDFB233;
constexpr unsigned kBeige = 0xA8A390;
constexpr unsigned kFeed = 0xF2F2F2;

ImVec4 Rgb(unsigned rgb, float alpha = 1) {
    return ImVec4(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, alpha);
}
ImU32 Col(unsigned rgb, float alpha = 1) { return ImGui::ColorConvertFloat4ToU32(Rgb(rgb, alpha)); }

const ImVec4 kManual = Rgb(kOrange);
const ImVec4 kAutomatic = Rgb(kYellow);

std::string Upper(std::string s) {
    for (char& c : s)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return s;
}

// Draws in the coordinates of a 1080p screen, scaled by s.
struct Canvas {
    ImDrawList* list;
    float x, y, s;
    float alpha = 1;
    Fonts f = RendererFonts();

    ImVec2 P(float px, float py) const { return ImVec2(std::round(x + px * s), std::round(y + py * s)); }
    void Rect(float px, float py, float w, float h, unsigned rgb, float a = 1, float round = 0) const {
        if (w <= 0 || h <= 0) return;
        list->AddRectFilled(P(px, py), P(px + w, py + h), Col(rgb, a * alpha), round * s);
    }
    void Outline(float px, float py, float w, float h, unsigned rgb, float a = 1, float round = 0,
                 float thickness = 1) const {
        list->AddRect(P(px, py), P(px + w, py + h), Col(rgb, a * alpha), round * s, 0,
                      std::max(1.0f, thickness * s));
    }
    float Width(ImFont* font, float size, const std::string& text) const {
        return font->CalcTextSizeA(size * s, FLT_MAX, 0, text.c_str()).x / s;
    }
    float Fit(ImFont* font, float size, const std::string& text, float maxWidth) const {
        if (maxWidth <= 0) return size;
        const float w = Width(font, size, text);
        return w > maxWidth ? std::max(size * 0.6f, size * maxWidth / w) : size;
    }
    void Label(ImFont* font, float size, float px, float py, const std::string& text, unsigned rgb,
               float a = 1, float maxWidth = 0) const {
        const float fitted = Fit(font, size, text, maxWidth);
        const ImVec2 at = P(px, py + (size - fitted) * 0.5f);
        if (maxWidth > 0) {
            list->PushClipRect(ImVec2(at.x, P(0, py).y - 2), P(px + maxWidth, py + size + 2), true);
            list->AddText(font, fitted * s, at, Col(rgb, a * alpha), text.c_str());
            list->PopClipRect();
        } else {
            list->AddText(font, fitted * s, at, Col(rgb, a * alpha), text.c_str());
        }
    }
    void Center(ImFont* font, float size, float cx, float py, const std::string& text, unsigned rgb,
                float a = 1, float maxWidth = 0) const {
        const float w = std::min(Width(font, Fit(font, size, text, maxWidth), text),
                                 maxWidth > 0 ? maxWidth : FLT_MAX);
        Label(font, size, cx - w * 0.5f, py, text, rgb, a, maxWidth);
    }
    void Right(ImFont* font, float size, float rx, float py, const std::string& text, unsigned rgb,
               float a = 1, float maxWidth = 0) const {
        const float w = std::min(Width(font, Fit(font, size, text, maxWidth), text),
                                 maxWidth > 0 ? maxWidth : FLT_MAX);
        Label(font, size, rx - w, py, text, rgb, a, maxWidth);
    }
    void Shadowed(ImFont* font, float size, float px, float py, const std::string& text, unsigned rgb,
                  float maxWidth = 0) const {
        Label(font, size, px + 1, py + 1, text, 0x000000, 0.6f, maxWidth);
        Label(font, size, px, py, text, rgb, 1, maxWidth);
    }
    void Bar(float px, float py, float w, float h, float fill, unsigned rgb) const {
        Rect(px, py, w, h, 0xFFFFFF, 0.14f);
        Rect(px, py, w * std::clamp(fill, 0.0f, 1.0f), h, rgb);
    }
    // Segmented, slanted bar matching the HUD's car health bar.
    void Segmented(float px, float py, float w, float h, float fill, unsigned rgb, int segments = 10) const {
        const float step = w / segments, slant = h * 0.6f, gap = 2.0f;
        for (int i = 0; i < segments; ++i) {
            const float sx = px + i * step, sw = step - gap - slant * 0.5f;
            const bool on = fill * segments > i + 0.01f;
            list->AddQuadFilled(P(sx + slant, py), P(sx + sw + slant, py), P(sx + sw, py + h), P(sx, py + h),
                                Col(on ? rgb : 0x000000, (on ? 1.0f : 0.45f) * alpha));
        }
    }
    // Keyboard hint with a light key cap, as shown at the bottom of the game's menus.
    float Hint(float px, float py, const std::string& key, const std::string& action, float size = 15) const {
        const float kw = Width(f.bold, size - 2, key) + 10;
        const float h = size + 8;
        const float aw = Width(f.bold, size, action);
        Rect(px, py, kw + aw + 22, h, 0x000000, 0.35f, 2);
        Rect(px + 3, py + 3, kw, h - 6, 0xD8D8D8, 1, 2);
        Label(f.bold, size - 2, px + 8, py + 5, key, kBlack);
        Label(f.bold, size, px + kw + 12, py + 4, action, kWhite);
        return kw + aw + 22;
    }
};

unsigned HealthColour(float health) {
    if (health <= 0.0f) return 0x3D3D3D;
    if (health < 0.25f) return 0xE54717;
    if (health < 0.45f) return 0xFA680F;
    if (health < 0.7f) return 0xF2AE1F;
    return kWhite;
}

std::string Percent(float value, bool estimated = false) {
    const long rounded = std::lround(std::max(0.0f, value));
    std::string text = value > 0 && rounded == 0 ? "<1%" : std::to_string(rounded) + "%";
    return estimated && value > 0 ? "~" + text : text;
}

#ifdef RACINGRIVALS_TEST_BUILD
void RecordItem(Plugin& p, const std::string& name) {
    if (!p.test) return;
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    p.testItems[name] = {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
}
#define RecordAt(p, name, x, y) do { if ((p).test) (p).testItems[name] = {(x), (y)}; } while (0)
#define ButtonId(p, label, id) Button(p, label, id)
#else
#define RecordItem(p, name) ((void)0)
#define RecordAt(p, name, x, y) ((void)0)
#define ButtonId(p, label, id) Button(p, label)
#endif

#ifdef RACINGRIVALS_TEST_BUILD
bool Button(Plugin& p, const char* label, const std::string& id = {}) {
    const bool clicked = ImGui::Button(label);
    RecordItem(p, id.empty() ? label : id);
#else
bool Button(Plugin&, const char* label) {
    const bool clicked = ImGui::Button(label);
#endif
    if (ImGui::IsItemHovered()) {
        ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), Col(kAmber), 0, 0, 2);
    }
    return clicked;
}

void Text(const std::string& text) { ImGui::TextUnformatted(text.c_str()); }

std::string Position(int position) { return position > 0 ? "P" + std::to_string(position) : "P-"; }

std::string Ordinal(int position) {
    if (position <= 0) return "-";
    const int tens = position % 100;
    const char* suffix = tens >= 11 && tens <= 13 ? "TH"
                         : position % 10 == 1 ? "ST"
                         : position % 10 == 2 ? "ND"
                         : position % 10 == 3 ? "RD" : "TH";
    return std::to_string(position) + suffix;
}

std::string Comparison(const Snapshot& race, const Driver& d) {
    const auto& me = race.drivers[race.local];
    if (d.status == Status::Wrecked) return "Wrecked";
    if (d.status == Status::Out) return "Out of race";
    if (d.position <= 0 || me.position <= 0) return "";
    const bool finished = me.status == Status::Finished || race.phase == 5;
    if (finished) {
        if (me.status == Status::Finished && d.status != Status::Finished) return "You finished ahead";
        return me.position < d.position ? "You are ahead" : "Rival is ahead";
    }
    return me.position < d.position ? "You are ahead" : me.position > d.position ? "Rival is ahead" : "";
}

ImVec2 PanelOrigin(const Config& c, float width, float height, float w, float h) {
    return ImVec2(std::round(std::clamp(c.panelX * width, 0.0f, std::max(0.0f, width - w))),
                  std::round(std::clamp(c.panelY * height, 0.0f, std::max(0.0f, height - h))));
}

void DrawPanel(Plugin& p, float width, float height, float scale) {
    const bool fresh = p.test || Now() - p.lastUpdate < 1.0;
    const bool live = fresh && p.tracker.Displayable();
    if (!live && !p.menuOpen) return;
    Config c = p.tracker.Settings();
    if (!c.showPanel && !p.menuOpen) return;
    const auto& race = p.tracker.Race();
    const auto rivals = live ? p.tracker.Rivals() : std::vector<RivalView>{};
    if (live && rivals.empty() && !p.menuOpen &&
        (race.phase == 5 || race.drivers[race.local].status != Status::Racing))
        return;

    const auto& rows = rivals;

    constexpr float kW = 340, kHeader = 28;
    auto rowHeight = [&](const RivalView& r) { return !r.manual && c.completionDamage > 0 ? 88.0f : 48.0f; };
    float body = 0;
    for (const auto& r : rows) body += rowHeight(r) + 2;
    if (rows.empty()) body = live ? 62.0f : 40.0f;
    const float footer = p.menuOpen ? 24.0f : 0.0f;
    const float s = std::min(scale, width * 0.5f / kW);
    const float total = kHeader + 2 + body + footer;
    const float fit = std::min(s, std::max(0.5f, height * 0.9f / total));
    const ImVec2 size(kW * fit, total * fit);
    ImVec2 origin = PanelOrigin(c, width, height, size.x, size.y);

    ImGui::SetNextWindowPos(origin, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    if (!p.menuOpen) flags |= ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##RacingRivalsPanel", nullptr, flags)) {
        bool held = false, hovered = false;
        if (p.menuOpen) {
            ImGui::InvisibleButton("##drag", size);
            RecordItem(p, "Panel");
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            if (ImGui::IsItemActivated()) p.dragOffset = ImVec2(mouse.x - origin.x, mouse.y - origin.y);
            hovered = ImGui::IsItemHovered();
            held = ImGui::IsItemActive();
            if (held && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1)) {
                const float nx = std::clamp(mouse.x - p.dragOffset.x, 0.0f, std::max(0.0f, width - size.x));
                const float ny = std::clamp(mouse.y - p.dragOffset.y, 0.0f, std::max(0.0f, height - size.y));
                Config next = c;
                next.panelX = std::round(nx / width * 1000) / 1000;
                next.panelY = std::round(ny / height * 1000) / 1000;
                Normalize(next);
                if (next.panelX != c.panelX || next.panelY != c.panelY) {
                    p.tracker.SetConfig(next);
                    CollectNotices(p);
                    p.loggedRace = true;
                    c = next;
                    origin = PanelOrigin(c, width, height, size.x, size.y);
                }
            }
            if (hovered || held) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        }
        Canvas v{ImGui::GetWindowDrawList(), origin.x, origin.y, fit, c.showPanel ? 1.0f : 0.5f};
        v.Rect(0, 0, kW, kHeader, 0xF0F0F0, 0.9f);
        v.Label(v.f.hud, 20, 10, 4, "RACING RIVALS", kBlack);
        if (live) v.Right(v.f.hud, 20, kW - 10, 4, "YOU " + Position(race.drivers[race.local].position), kBlack);

        float y = kHeader + 2;
        if (rows.empty()) {
            v.Rect(0, y, kW, body, 0x000000, 0.45f);
            if (live) {
                v.Shadowed(v.f.hud, 18, 10, y + 8,
                           c.enableAutomatic && c.automaticLimit > 0
                               ? "COLLISIONS WITH OTHER DRIVERS SELECT RIVALS"
                               : "NO RIVALS SELECTED",
                           kWhite, kW - 20);
                if (c.menuKey)
                    v.Shadowed(v.f.hud, 16, 10, y + 33, Upper(Shortcut(c.menuKey)) + "   CHOOSE RIVALS", kAmber, kW - 20);
            } else {
                v.Shadowed(v.f.hud, 18, 10, y + 10, "RIVAL PANEL PREVIEW", kWhite);
            }
            y += body;
        }
        for (const auto& r : rows) {
            const auto& d = race.drivers[r.index];
            const unsigned accent = r.manual ? kOrange : kYellow;
            const float h = rowHeight(r);
            v.Rect(0, y, kW, h, 0x000000, 0.5f);
            v.Rect(0, y, 4, h, accent);
            v.Shadowed(v.f.hud, 19, 12, y + 4, Ordinal(d.position), kWhite);
            v.Shadowed(v.f.hud, 20, 58, y + 3, d.name, kWhite, 190);
            v.Right(v.f.hud, 15, kW - 10, y + 6, r.manual ? "MANUAL" : "AUTOMATIC", accent);
            std::string detail = Upper(Comparison(race, d));
            if (d.distance >= 0 && d.status == Status::Racing)
                detail += (detail.empty() ? "" : "   ") + std::to_string(static_cast<int>(std::lround(d.distance))) + "M";
            v.Shadowed(v.f.hud, 16, 12, y + 26, detail, 0xD9D6D2, 165);
            if (d.health >= 0 && d.status != Status::Wrecked) {
                v.Right(v.f.hud, 16, kW - 10, y + 26, std::to_string(static_cast<int>(std::lround(d.health * 100))),
                        HealthColour(d.health));
                v.Segmented(188, y + 30, 110, 8, d.health, HealthColour(d.health));
            }
            if (h > 50) {
                const float target = static_cast<float>(c.completionDamage);
                auto progress = [&](float row, const char* label, float amount, unsigned rgb) {
                    v.Shadowed(v.f.hud, 15, 12, y + row, label, kBeige);
                    v.Bar(78, y + row + 5, 180, 6, amount / target, rgb);
                    v.Right(v.f.hud, 15, kW - 10, y + row,
                            std::to_string(static_cast<int>(amount)) + "/" + std::to_string(c.completionDamage) + "%",
                            rgb, 68);
                };
                progress(47, "DEALT", r.progress, kYellow);
                progress(66, "TAKEN", r.taken, kRed);
            }
            y += h + 2;
        }
        if (p.menuOpen) {
            v.Rect(0, y, kW, footer, 0x000000, 0.7f);
            v.Center(v.f.hud, 15, kW / 2, y + 4, c.showPanel ? "DRAG TO MOVE THE PANEL" : "PANEL HIDDEN - DRAG TO MOVE",
                     kAmber);
            v.Outline(0, 0, kW, total, kAmber, held || hovered ? 1.0f : 0.55f, 0, held || hovered ? 2.0f : 1.0f);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void DrawNotice(Plugin& p, float width, float height, float scale) {
    if (p.notices.empty()) return;
    if (p.menuOpen) {
        p.notices.clear();
        return;
    }
    if (!p.tracker.Displayable() || !p.tracker.Settings().showPopups) {
        p.notices.clear();
        return;
    }
    const double elapsed = Now() - p.noticeStart;
    const double duration = p.notices.size() > 1 ? 1.8 : 3.0;
    if (elapsed > duration) {
        p.notices.pop_front();
        p.noticeStart = Now();
        if (p.notices.empty()) return;
    }
    const auto& n = p.notices.front();
    const double age = Now() - p.noticeStart;
    const float alpha = static_cast<float>(std::clamp(std::min(age / 0.15, (duration - age) / 0.4), 0.0, 1.0));

    // Feed-style popups: a solid title block above a light body.
    unsigned titleBg = kFeed, titleFg = kBlack;
    if (n.title == "RIVAL COMPLETED") { titleBg = 0xCE4C4B; titleFg = 0xFFFFFF; }
    else if (n.title == "RIVAL FAILED") { titleBg = 0x1E1D1B; titleFg = 0xE8554A; }
    else if (n.title == "RIVAL WRECKED") { titleBg = 0xCE4C4B; titleFg = 0xFFFFFF; }
    else if (n.title == "RIVAL OUT") { titleBg = 0x2F2D2A; titleFg = 0xF2F2F0; }
    else if (n.title == "RACING RIVALS") { titleBg = 0x41341B; titleFg = 0xF2AE1F; }
    else { titleBg = n.manual ? kOrange : kYellow; titleFg = kBlack; }

    Canvas v{ImGui::GetForegroundDrawList(), 0, height * 0.15f, scale, alpha};
    const float w = std::clamp(std::max(v.Width(v.f.title, 32, n.title), v.Width(v.f.hud, 24, n.text)) + 48,
                               260.0f, std::max(260.0f, width / scale * 0.6f));
    v.x = std::round((width - w * scale) * 0.5f);
    v.y += static_cast<float>((1 - std::min(1.0, age / 0.2)) * -10 * scale);
    v.Rect(0, 0, w, 42, titleBg);
    v.Center(v.f.title, 32, w / 2, 5, n.title, titleFg, 1, w - 20);
    v.Rect(0, 44, w, 34, kFeed, 0.85f);
    v.Center(v.f.hud, 24, w / 2, 49, n.text, kBlack, 1, w - 20);
}

// A card styled after the game's rewards cards.
constexpr float kCardW = 340, kCardH = 132;

void DrawCard(Canvas& v, float x, float y, const RivalResult& r, const RaceResult& race) {
    const unsigned accent = r.failed ? 0xE8554A : r.manual ? kOrange : kYellow;
    v.Rect(x, y, kCardW, kCardH, 0x161510, 0.86f, 6);
    v.Outline(x, y, kCardW, kCardH, 0xA39B82, 0.35f, 6);

    // Circular emblem carrying the rival's position.
    v.list->AddCircle(v.P(x + 28, y + 28), 15 * v.s, Col(kWhite, 0.95f * v.alpha), 32, std::max(1.0f, 2 * v.s));
    v.Center(v.f.bold, 15, x + 28, y + 20, r.position > 0 ? std::to_string(r.position) : "-", kWhite, 1, 24);

    const char* kind = r.completed ? "COMPLETED" : r.failed ? "FAILED" : r.manual ? "MANUAL" : "AUTOMATIC";
    v.Right(v.f.bold, 17, x + kCardW - 14, y + 11, kind, accent);
    const float kindW = v.Width(v.f.bold, 17, kind);
    v.Label(v.f.bold, 20, x + 54, y + 9, Upper(r.name), kWhite, 1, kCardW - 54 - kindW - 24);

    std::string outcome;
    if (r.status == Status::Wrecked) outcome = "WRECKED";
    else if (r.status == Status::Out) outcome = "OUT OF RACE";
    else if (r.position > 0 && race.position > 0)
        outcome = race.position < r.position ? "BEHIND YOU" : race.position > r.position ? "AHEAD OF YOU" : "";
    v.Label(v.f.bold, 13, x + 54, y + 33, outcome, kBeige, 1, kCardW - 70);

    const float barW = kCardW - 28;
    v.Bar(x + 14, y + 60, barW, 8, r.dealtDamage / 100.0f, accent);
    v.Label(v.f.bold, 16, x + 14, y + 73, Percent(r.dealtDamage, r.estimated) + " DEALT", accent);
    v.Right(v.f.bold, 16, x + kCardW - 14, y + 73, Percent(r.receivedDamage, r.estimated) + " RECEIVED", 0xD6D1C2);
    v.Bar(x + 14, y + 95, barW, 3, r.receivedDamage / 100.0f, 0xD6D1C2);

    std::string wrecks = "NO WRECKS";
    unsigned wreckColour = kBeige;
    if (r.wreckedByPlayer && r.wreckedPlayer) { wrecks = "WRECKED EACH OTHER"; wreckColour = kWhite; }
    else if (r.wreckedByPlayer) { wrecks = "YOU WRECKED THEM"; wreckColour = kWhite; }
    else if (r.wreckedPlayer) { wrecks = "THEY WRECKED YOU"; wreckColour = kOrange; }
    v.Label(v.f.bold, 14, x + 14, y + 106, wrecks, wreckColour);
    v.Right(v.f.bold, 14, x + kCardW - 14, y + 106, r.status == Status::Finished ? "FINISHED " + Ordinal(r.position)
                                                                                 : "POSITION " + Ordinal(r.position),
            0xD6D1C2);
}

void DrawResultsHeader(Canvas& v, float y, const RaceResult& race) {
    const std::string title = "RIVAL RESULTS";
    const float w = v.Width(v.f.bold, 15, title) + 32;
    v.Rect(0, y, w, 28, kRed, 1, 2);
    v.Center(v.f.bold, 15, w / 2, y + 6, title, 0xFFFFFF);
    v.Right(v.f.bold, 15, kCardW, y + 6, "YOU " + Ordinal(race.position), kWhite);
}

void DrawResults(Plugin& p, const RaceResult& race, bool rewards, float width, float height, float scale) {
    if (race.rivals.empty()) return;
    const auto& c = p.tracker.Settings();
    const int count = static_cast<int>(race.rivals.size());
    constexpr float kTop = 40, kGap = 10, kBottom = 36;
    const std::string key = Shortcut(c.summaryKey);

    if (rewards) {
        // The game's rewards occupy the middle half of a 16:9 screen, so use the side margins.
        const float content = std::min(width, height * 16.0f / 9.0f) * 0.52f;
        const float margin = (width - content) / 2;
        float s = std::min(scale, (margin - 16) / (kCardW + 20));
        if (s >= 0.5f) {
            const float top = height * 0.12f, bottom = height * 0.84f;
            auto capacity = [&](float scaleUsed) {
                return std::max(1, static_cast<int>(((bottom - top) / scaleUsed - kTop - kBottom + kGap) /
                                                    (kCardH + kGap)));
            };
            while (count > capacity(s) * 2 && s > 0.62f) s -= 0.02f;
            const int perSide = capacity(s);
            const int left = count <= perSide ? count : std::min(perSide, (count + 1) / 2);
            const int right = std::min(perSide, count - left);
            const float inset = margin - (kCardW + 10) * s;
            Canvas v{ImGui::GetBackgroundDrawList(), std::round(std::max(8.0f, inset)), top, s};
            DrawResultsHeader(v, 0, race);
            for (int i = 0; i < left; ++i) DrawCard(v, 0, kTop + i * (kCardH + kGap), race.rivals[i], race);
            const float after = kTop + left * (kCardH + kGap) + 4;
            if (c.summaryKey) v.Hint(0, after, key, "HIDE");
            if (count > left + right)
                v.Right(v.f.bold, 15, kCardW, after + 4, "+" + std::to_string(count - left - right) + " MORE", kBeige);
            if (right > 0) {
                Canvas rv{ImGui::GetBackgroundDrawList(), std::round(width - margin + 10 * s), top, s};
                for (int i = 0; i < right; ++i)
                    DrawCard(rv, 0, kTop + i * (kCardH + kGap), race.rivals[left + i], race);
            }
            RecordAt(p, "Results", v.x, v.y);
            return;
        }
    }

    // Fallback: a block of cards where the rival panel normally sits.
    float s = scale;
    int columns = 1;
    auto rowsFor = [&](int cols) { return (count + cols - 1) / cols; };
    auto blockH = [&](int rows) { return kTop + rows * (kCardH + kGap) + kBottom; };
    const float available = height * 0.9f;
    while (columns < 3 && blockH(rowsFor(columns)) * s > available) ++columns;
    const float blockW = columns * kCardW + (columns - 1) * kGap;
    s = std::min({s, width * 0.95f / blockW, available / blockH(rowsFor(columns))});
    s = std::max(s, 0.4f);
    const int rows = std::max(1, std::min(rowsFor(columns),
                                          static_cast<int>((available / s - kTop - kBottom + kGap) / (kCardH + kGap))));
    const int shown = std::min(count, rows * columns);
    const ImVec2 origin = PanelOrigin(c, width, height, blockW * s, blockH(rows) * s);
    Canvas v{ImGui::GetBackgroundDrawList(), origin.x, origin.y, s};
    DrawResultsHeader(v, 0, race);
    for (int i = 0; i < shown; ++i)
        DrawCard(v, (i / rows) * (kCardW + kGap), kTop + (i % rows) * (kCardH + kGap), race.rivals[i], race);
    const float after = kTop + rows * (kCardH + kGap) + 2;
    if (c.summaryKey) v.Hint(0, after, key, "HIDE");
    if (count > shown)
        v.Right(v.f.bold, 15, kCardW, after + 4, "+" + std::to_string(count - shown) + " MORE", kBeige);
    RecordAt(p, "Results", v.x, v.y);
}

constexpr const char* kLoadedNotice = "Racing Rivals Successfully loaded";
constexpr const char* kFailedNotice = "Racing Rivals Failed to load";

void DrawStartupBanner(Plugin& p, float width, float height) {
    if (p.bannerDone) return;
    const auto setting = p.tracker.Settings().startupNotice;
    const bool failed = p.status.state == LoadState::Failed;
    if (setting == StartupNotice::Off || (!failed && !p.tracker.Settings().enabled)) {
        p.bannerDone = true;
        p.bannerSlot.Release();
        return;
    }
    const double now = Now();
    if (p.bannerStart < 0) {
        bool onMenu;
        if (p.test) onMenu = p.menuSeen >= 0;
        else if (p.screenHooks) onMenu = now - p.lastMainMenu < 0.5 || now - p.firstFrame > 45;
        else onMenu = now - p.firstFrame > 8;
        if (!onMenu) return;
        if (p.menuSeen < 0) p.menuSeen = now;
        if (!p.test && now - p.menuSeen < 1.5) return; // Let the menu settle.
        if (setting == StartupNotice::FailuresOnly && !failed) {
            p.bannerDone = true;
            return;
        }
        if (failed) Log("Showing the failure notice: %s", p.status.detail.c_str());
        else Log("Showing the startup notice.");
        p.bannerSlot.Acquire();
        p.bannerStart = now;
    }
    const double duration = failed ? 15.0 : 9.0;
    const double age = now - p.bannerStart;
    if (age > duration) {
        p.bannerDone = true;
        p.bannerSlot.Release();
        return;
    }
    const float alpha = static_cast<float>(std::clamp(std::min(age / 0.3, (duration - age) / 0.6), 0.0, 1.0));
    const auto at = modnotice::Place(p.bannerSlot.Acquire(), width, height);
    constexpr float kW = modnotice::kWidth;
    Canvas v{ImGui::GetForegroundDrawList(), at.x, at.y, at.scale, alpha};
    const bool detail = failed && !p.status.detail.empty();
    constexpr float h = modnotice::kHeight;
    v.Rect(0, 0, kW, h, 0x161510, 0.88f, 6);
    v.Outline(0, 0, kW, h, failed ? kRed : 0xA39B82, failed ? 0.8f : 0.35f, 6);
    v.Rect(16, 12, 4, h - 24, failed ? kRed : kYellow);
    v.Label(v.f.bold, 20, 32, detail ? 9.0f : 19.0f, failed ? kFailedNotice : kLoadedNotice, kWhite, 1, kW - 48);
    if (detail) v.Label(v.f.regular, 14, 32, 35, p.status.detail, kOrange, 1, kW - 48);
    RecordAt(p, "StartupBanner", v.x, v.y);
    RecordAt(p, "StartupBannerEnd", v.x + kW * v.s, v.y + h * v.s);
}

void DrawMenu(Plugin& p, float width, float height, float scale) {
    if (!p.menuOpen) return;
    const float w = std::min(width - 20, 620 * scale);
    const float h = std::min(height - 20, 680 * scale);
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
    {
        // Open beside the rival panel so the panel can still be dragged.
        const float panelLeft = p.tracker.Settings().panelX * width, panelRight = panelLeft + 340 * scale;
        float left = (width - w) * 0.5f;
        if (panelRight > left && panelLeft < left + w) {
            left = panelLeft > width * 0.5f ? std::max(10.0f, panelLeft - w - 16 * scale)
                                            : std::min(std::max(10.0f, width - w - 10), panelRight + 16 * scale);
        }
        ImGui::SetNextWindowPos(ImVec2(left, (height - h) * 0.5f), ImGuiCond_Appearing);
    }
    bool open = true;
    ImGui::SetNextWindowBgAlpha(0.94f);
    if (ImGui::Begin("Racing Rivals", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::SetWindowFontScale(scale);
        {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float avail = ImGui::GetContentRegionAvail().x / scale;
            Canvas v{ImGui::GetWindowDrawList(), at.x, at.y, scale};
            v.Label(v.f.title, 36, 0, 0, "RACING RIVALS", kWhite);
            ImGui::Dummy(ImVec2((avail - 100) * scale, 40 * scale));
            ImGui::SameLine(0, 0);
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6 * scale);
            if (ImGui::Button("Close", ImVec2(100 * scale, 0))) open = false;
            if (ImGui::IsItemHovered())
                ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), Col(kAmber), 0, 0, 2);
        }
        ImGui::PushStyleColor(ImGuiCol_Text, Rgb(kBeige));
        ImGui::TextWrapped("Local display only. Rivals do not change scores or what other players see.");
        if (NativeSettingsAvailable(p))
            ImGui::TextWrapped("Drag the rival panel to move it. Change settings in the game's Settings > RACING RIVALS.");
        ImGui::PopStyleColor();
        if (!p.message.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, Rgb(kYellow));
            ImGui::TextWrapped("%s", p.message.c_str());
            ImGui::PopStyleColor();
        }

        if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_FittingPolicyResizeDown)) {
            const bool driversTab = ImGui::BeginTabItem("Drivers");
            RecordItem(p, "Drivers");
            if (driversTab) {
                const auto& race = p.tracker.Race();
                const auto& c = p.tracker.Settings();
                ImGui::Text("Saved manual rivals: %d / %d", static_cast<int>(p.tracker.Manual().size()),
                            c.manualLimit);
                if (!race.active) {
                    ImGui::TextWrapped("Start a race to choose from its drivers. Derby modes keep the game's own rivals.");
                } else if (!p.tracker.Displayable()) {
                    ImGui::TextWrapped("Driver information is currently hidden by the game.");
                } else {
                    std::vector<int> order;
                    for (int i = 0; i < kDrivers; ++i)
                        if (i != race.local && race.drivers[i].present)
                            order.push_back(i);
                    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
                        const int x = race.drivers[a].position, y = race.drivers[b].position;
                        return (x > 0 ? x : 100) < (y > 0 ? y : 100);
                    });
                    const auto current = p.tracker.Rivals();
                    if (ImGui::BeginTable("##drivers", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                                                         ImGuiTableFlags_SizingStretchProp,
                                          ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 1.5f))) {
                        ImGui::TableSetupColumn("Driver", ImGuiTableColumnFlags_WidthStretch, 3);
                        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch, 1.5f);
                        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 120 * scale);
                        ImGui::TableSetupScrollFreeze(0, 1);
                        ImGui::PushStyleColor(ImGuiCol_Text, Rgb(kBlack));
                        ImGui::TableHeadersRow();
                        ImGui::PopStyleColor();
                        for (int i : order) {
                            const auto& d = p.tracker.Race().drivers[i];
                            const std::string name = d.name;
                            ImGui::PushID(i);
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            Text(Position(d.position) + "  " + name);
                            ImGui::TableSetColumnIndex(1);
                            const bool manual = p.tracker.IsManual(name);
                            const bool automatic = std::any_of(current.begin(), current.end(),
                                [i](const RivalView& r) { return r.index == i && !r.manual; });
                            if (manual) ImGui::TextColored(kManual, "Manual");
                            else if (automatic) ImGui::TextColored(kAutomatic, "Automatic");
                            else if (p.tracker.Completed(i)) ImGui::TextColored(Rgb(kBeige), "Completed");
                            else if (p.tracker.Failed(i)) ImGui::TextColored(Rgb(0xE8554A), "Failed");
                            ImGui::TableSetColumnIndex(2);
                            if (manual) {
                                if (ButtonId(p, "Remove", "Remove:" + name)) RemoveManual(p, name);
                            } else {
                                ImGui::BeginDisabled(static_cast<int>(p.tracker.Manual().size()) >=
                                                     p.tracker.Settings().manualLimit);
                                if (ButtonId(p, "Add rival", "Add:" + name)) AddManual(p, name);
                                ImGui::EndDisabled();
                            }
                            ImGui::PopID();
                        }
                        ImGui::EndTable();
                    }
                }
                ImGui::TextDisabled("Manual rivals are saved for future races.");
                ImGui::EndTabItem();
            }

            const bool savedTab = ImGui::BeginTabItem("Saved and automatic");
            RecordItem(p, "Saved and automatic");
            if (savedTab) {
                ImGui::SeparatorText("Saved manual rivals");
                const auto saved = p.tracker.Manual();
                if (saved.empty()) ImGui::TextDisabled("No saved rivals.");
                for (std::size_t i = 0; i < saved.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    if (ButtonId(p, "Remove", "SavedRemove:" + saved[i])) RemoveManual(p, saved[i]);
                    ImGui::SameLine();
                    Text(saved[i]);
                    if (static_cast<int>(i) >= p.tracker.Settings().manualLimit) {
                        ImGui::SameLine();
                        ImGui::TextDisabled("(above current limit)");
                    }
                    ImGui::PopID();
                }
                ImGui::SetNextItemWidth(-150 * scale);
                const bool enter = ImGui::InputText("##name", p.nameInput, sizeof(p.nameInput),
                                                    ImGuiInputTextFlags_EnterReturnsTrue);
                RecordItem(p, "Name input");
                ImGui::SameLine();
                if (Button(p, "Add by name") || enter) {
                    const auto before = p.tracker.Manual().size();
                    AddManual(p, p.nameInput);
                    if (p.tracker.Manual().size() > before) p.nameInput[0] = 0;
                }
                if (!p.tracker.Manual().empty() && Button(p, "Clear saved rivals")) {
                    const auto previous = p.tracker.Manual();
                    p.tracker.ClearManual();
                    if (SaveManual(p, previous)) p.message = "Saved rivals cleared.";
                }

                ImGui::Spacing();
                ImGui::SeparatorText("Automatic rivals in this race");
                const auto current = p.tracker.Rivals();
                int automatic = 0;
                for (const auto& r : current) {
                    if (r.manual) continue;
                    ++automatic;
                    if (!p.tracker.Displayable()) continue;
                    const auto& d = p.tracker.Race().drivers[r.index];
                    ImGui::PushID(100 + r.index);
                    if (ButtonId(p, "Dismiss", "Dismiss:" + d.name)) p.tracker.DismissAutomatic(r.index);
                    ImGui::SameLine();
                    Text(d.name);
                    ImGui::SameLine();
                    const int target = p.tracker.Settings().completionDamage;
                    if (target > 0)
                        ImGui::TextDisabled("Damage dealt %d/%d%%, taken %d/%d%%", static_cast<int>(r.progress),
                                            target, static_cast<int>(r.taken), target);
                    else
                        ImGui::TextDisabled("Hits received: %d, dealt: %d", r.received, r.dealt);
                    ImGui::PopID();
                }
                if (!automatic) ImGui::TextDisabled("No automatic rivals yet.");
                if (p.tracker.Displayable()) {
                    std::string done, failed;
                    for (const auto& r : p.tracker.Results().rivals) {
                        if (!r.completed && !r.failed) continue;
                        auto& list = r.completed ? done : failed;
                        if (!list.empty()) list += ", ";
                        list += r.name;
                    }
                    if (!done.empty()) ImGui::TextWrapped("Completed this race: %s", done.c_str());
                    if (!failed.empty()) ImGui::TextWrapped("Failed this race: %s", failed.c_str());
                }
                if (p.tracker.Race().active && Button(p, "Clear automatic rivals")) {
                    p.tracker.ClearAutomatic();
                    p.message = "Automatic rivals cleared. New hits will select new rivals.";
                }
                ImGui::EndTabItem();
            }

            // Settings normally live in the game's RACING RIVALS settings category.
            bool settingsTab = false;
            if (!NativeSettingsAvailable(p)) {
                settingsTab = ImGui::BeginTabItem("Settings");
                RecordItem(p, "Settings");
            }
            if (settingsTab) {
                Config c = p.tracker.Settings();
                bool changed = false;
                changed |= ImGui::Checkbox("Enabled", &c.enabled);
                RecordItem(p, "Enabled");
                changed |= ImGui::SliderInt("Manual rival limit", &c.manualLimit, 0, kMaxRivals);
                RecordItem(p, "Manual rival limit");
                changed |= ImGui::SliderInt("Automatic rival limit", &c.automaticLimit, 0, kMaxRivals);
                RecordItem(p, "Automatic rival limit");
                ImGui::TextWrapped("Set a limit to 0 to disable that type. Saved rivals above a reduced limit are kept and become active again when the limit increases.");
                changed |= ImGui::Checkbox("Automatic rivals", &c.enableAutomatic);
                int source = static_cast<int>(c.autoSource);
                const char* sources[] = {"Drivers who hit me", "Drivers I hit", "Both"};
                if (ImGui::Combo("Choose automatic rivals from", &source, sources, 3)) {
                    c.autoSource = static_cast<AutoSource>(source);
                    changed = true;
                }
                changed |= ImGui::SliderInt("Minimum hits", &c.minimumHits, 1, 20);
                changed |= ImGui::SliderInt("Replacement delay (s)", &c.holdSeconds, 0, 120);
                changed |= ImGui::SliderInt("Completion damage", &c.completionDamage, 0, 100,
                                            c.completionDamage == 0 ? "Off" : "%d%%");
                RecordItem(p, "Completion damage");
                ImGui::TextWrapped("Dealing this much damage to an automatic rival, or wrecking it, completes it for the race. If it does the same to you first, the rival fails. Set to 0 to turn both off.");
                changed |= ImGui::Checkbox("Ignore teammates for automatic rivals", &c.ignoreTeammates);
                changed |= ImGui::Checkbox("Enable online", &c.enableOnline);
                ImGui::Separator();
                changed |= ImGui::Checkbox("Game rival markers", &c.nativeMarkers);
                changed |= ImGui::Checkbox("Minimap rival markers", &c.minimapMarkers);
                changed |= ImGui::Checkbox("Rival panel", &c.showPanel);
                changed |= ImGui::Checkbox("Popups", &c.showPopups);
                changed |= ImGui::Checkbox("Results at the end of a race", &c.showSummary);
                int notice = static_cast<int>(c.startupNotice);
                const char* notices[] = {"Always", "Failures only", "Off"};
                if (ImGui::Combo("Startup mod notice", &notice, notices, 3)) {
                    c.startupNotice = static_cast<StartupNotice>(notice);
                    changed = true;
                }
                changed |= ImGui::SliderFloat("Panel horizontal position", &c.panelX, 0, 0.95f, "%.2f");
                changed |= ImGui::SliderFloat("Panel vertical position", &c.panelY, 0, 0.95f, "%.2f");
                ImGui::TextDisabled("You can also drag the rival panel while this menu is open.");
                if (Button(p, "Reset panel position")) {
                    const Config defaults;
                    c.panelX = defaults.panelX;
                    c.panelY = defaults.panelY;
                    changed = true;
                }
                changed |= ImGui::SliderFloat("Size", &c.scale, 0.6f, 2.0f, "%.2f");
                if (ImGui::CollapsingHeader("Racing modes")) {
                    changed |= ImGui::Checkbox("Banger race", &c.banger);
                    changed |= ImGui::Checkbox("Folk race", &c.folk);
                    changed |= ImGui::Checkbox("Suicide race", &c.suicide);
                    changed |= ImGui::Checkbox("Waypoint race", &c.waypoint);
                    changed |= ImGui::Checkbox("Gauntlet", &c.gauntlet);
                    changed |= ImGui::Checkbox("Time trial", &c.timeTrial);
                }
                if (changed) {
                    // Apply immediately; write to disk after the control is released.
                    Normalize(c);
                    ApplyConfig(p, c);
                    p.loggedRace = true;
                }
                if (p.loggedRace && !ImGui::IsAnyItemActive()) {
                    p.loggedRace = false;
                    std::string error;
                    if (!SaveConfig(p.configPath, p.tracker.Settings(), error)) p.message = error;
                }
                ImGui::SeparatorText("Controls");
                const auto& k = p.tracker.Settings();
                const std::pair<int, const char*> controls[] = {
                    {k.menuKey, "OPEN OR CLOSE THIS MENU"},
                    {k.panelKey, "SHOW OR HIDE THE RIVAL PANEL"},
                    {k.automaticKey, "ENABLE OR DISABLE AUTOMATIC RIVALS"},
                    {k.aheadKey, "ADD THE DRIVER DIRECTLY AHEAD"},
                    {k.behindKey, "ADD THE DRIVER DIRECTLY BEHIND"},
                    {k.summaryKey, "SHOW OR HIDE RIVAL RESULTS"},
                };
                for (const auto& [control, action] : controls) {
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    Canvas v{ImGui::GetWindowDrawList(), at.x, at.y, scale};
                    v.Hint(0, 0, Shortcut(control), action);
                    ImGui::Dummy(ImVec2(10, 24 * scale));
                }
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
    if (!open) p.menuOpen = false;
}

void Draw(HWND window, float width, float height) {
    if (!plugin) return;
    auto& p = *plugin;
    std::lock_guard lock(p.mutex);
    const double now = Now();
    if (p.firstFrame < 0) p.firstFrame = now;
    const float scale = std::clamp(height / 1080.0f, 0.9f, 2.0f) * p.tracker.Settings().scale;
    if (p.status.state != LoadState::Loaded) {
#ifdef RACINGRIVALS_TEST_BUILD
    #ifdef RACINGRIVALS_TEST_BUILD
    if (p.test) p.testItems.clear();
#endif
#endif
        if (p.status.state == LoadState::Failed) DrawStartupBanner(p, width, height);
        SetRendererInput(false, false);
        return;
    }

    int livePhase = 0;
    bool replay = false;
    if (!p.test && p.base) {
        std::uintptr_t manager = 0;
        int phase = 0;
        std::uint32_t raceId = 0;
        replay = game::IsReplay(p.base);
        if (!replay && Read(p.base + game::kParticipants, manager)) {
            const bool known = manager && Read(manager + 0x16C0, phase);
            if (known) livePhase = phase;
            if (!manager || (known && (phase == 0 || phase == 4))) {
                if (p.tracker.Race().active) ApplySnapshot(p, Snapshot{});
            } else if (p.tracker.Race().active && Read(manager + 0x16C8, raceId) &&
                       (manager != p.tracker.Race().session || raceId != p.tracker.Race().raceId)) {
                auto pending = std::move(p.events);
                p.events.clear();
                ApplySnapshot(p, Snapshot{});
                p.events = std::move(pending);
            }
        }
        if (replay && p.tracker.Race().active && !p.tracker.Race().replay) {
            Snapshot snapshot;
            snapshot.replay = true;
            ApplySnapshot(p, snapshot);
        }
    }

    const HWND foreground = GetForegroundWindow();
    const bool focused = p.test || (window && (foreground == window || GetAncestor(foreground, GA_ROOT) == window));
#ifdef RACINGRIVALS_TEST_BUILD
    if (p.test) p.testItems.clear();
#endif
    HandleKeys(p, window, focused);

    struct StyleColor { ImGuiCol index; unsigned rgb; float alpha; };
    const StyleColor colours[] = {
        {ImGuiCol_Text, kWhite, 1}, {ImGuiCol_TextDisabled, kBeige, 0.8f},
        {ImGuiCol_WindowBg, 0x111111, 0.94f}, {ImGuiCol_PopupBg, 0x161616, 0.98f},
        {ImGuiCol_Border, kAmber, 0.45f}, {ImGuiCol_FrameBg, 0x262626, 1},
        {ImGuiCol_FrameBgHovered, 0x333333, 1}, {ImGuiCol_FrameBgActive, 0x3D3D3D, 1},
        {ImGuiCol_Button, 0x222224, 1}, {ImGuiCol_ButtonHovered, 0x000000, 1},
        {ImGuiCol_ButtonActive, 0x3A3020, 1}, {ImGuiCol_CheckMark, kAmber, 1},
        {ImGuiCol_SliderGrab, kAmber, 0.9f}, {ImGuiCol_SliderGrabActive, kYellow, 1},
        {ImGuiCol_Header, 0x222224, 1}, {ImGuiCol_HeaderHovered, 0x333029, 1},
        {ImGuiCol_HeaderActive, 0x4A3D22, 1}, {ImGuiCol_Separator, 0xFFFFFF, 0.15f},
        {ImGuiCol_Tab, 0x1C1C1E, 1}, {ImGuiCol_TabHovered, 0x2E2A20, 1},
        {ImGuiCol_TabSelected, 0x000000, 1}, {ImGuiCol_TabSelectedOverline, kAmber, 1},
        {ImGuiCol_TabDimmed, 0x1C1C1E, 1}, {ImGuiCol_TabDimmedSelected, 0x000000, 1},
        {ImGuiCol_TabDimmedSelectedOverline, kAmber, 1}, {ImGuiCol_TableHeaderBg, 0xD8D6CC, 1},
        {ImGuiCol_TableRowBg, 0x1A1A1A, 0.9f}, {ImGuiCol_TableRowBgAlt, 0x242426, 0.9f},
        {ImGuiCol_ScrollbarBg, 0x000000, 0.2f}, {ImGuiCol_ScrollbarGrab, 0x555555, 1},
        {ImGuiCol_ScrollbarGrabHovered, 0x777777, 1}, {ImGuiCol_ScrollbarGrabActive, kAmber, 1},
        {ImGuiCol_TextSelectedBg, kAmber, 0.35f}, {ImGuiCol_NavCursor, kAmber, 1},
    };
    for (const auto& c : colours) ImGui::PushStyleColor(c.index, Rgb(c.rgb, c.alpha));
    const float base = std::clamp(scale, 0.8f, 2.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_TabRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1);
    ImGui::PushStyleVar(ImGuiStyleVar_TabBarOverlineSize, 2);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16 * base, 12 * base));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8 * base, 4 * base));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * base, 6 * base));
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8 * base, 4 * base));
    constexpr int kStyleVars = 12;

    const bool fresh = p.test || now - p.lastUpdate < 1.0;
    auto stage = p.postRace;
    if (!p.test) {
        if (now - p.lastPostRace > Freshness(p.postRaceInterval)) stage = game::PostRaceStage::None;
        // Leaving the post-race screen ends the race, so hide its cards at once.
        if (stage == game::PostRaceStage::Rewards && livePhase != 5) stage = game::PostRaceStage::None;
        if (stage == game::PostRaceStage::Waiting && livePhase != 5) stage = game::PostRaceStage::None;
    }
    if (stage == game::PostRaceStage::Waiting) {
        if (p.waitingSince < 0) p.waitingSince = now;
        if (now - p.waitingSince > 8) stage = game::PostRaceStage::Other;
    } else {
        p.waitingSince = -1;
    }

    const auto& race = p.tracker.Race();
    const auto& c = p.tracker.Settings();
    const bool over = race.active && (race.drivers[race.local].status == Status::Finished || race.phase == 5 ||
                                      livePhase == 5);
    if (over) KeepResults(p);
    if (livePhase == 5 && p.endedSince < 0) p.endedSince = now;
    if (p.screenHooks && stage == game::PostRaceStage::None && livePhase == 5 && race.active && !race.online &&
        now - p.endedSince < 0.75)
        stage = game::PostRaceStage::Waiting;
    const bool onPostRace = stage != game::PostRaceStage::None;
    bool summary = false;
    if (c.enabled && c.showSummary && !replay && !race.replay && !race.limited && !p.menuOpen) {
        if (stage == game::PostRaceStage::Rewards) {
            if (race.active && !race.limited) p.results = p.tracker.Results();
            if (!p.test) game::RefreshResults(p.base, p.results);
            DrawResults(p, p.results, true, width, height, scale);
            summary = true;
        } else if (stage == game::PostRaceStage::Waiting || p.rewardsSeen) {
            summary = true; // Wait for the rewards, and stay hidden once the rewards screen closes.
        } else if (over && (((p.test || now - p.lastUpdate < Freshness(p.updateInterval)) &&
                             p.tracker.Displayable()) ||
                            (onPostRace && livePhase == 5))) {
            if (!p.test) game::RefreshResults(p.base, p.results);
            if (!p.results.rivals.empty()) {
                DrawResults(p, p.results, false, width, height, scale);
                summary = true;
            }
        }
    }
    const bool resultsGone = over && c.showSummary && !p.results.rivals.empty() && !summary && !p.test &&
                             now - p.lastUpdate >= Freshness(p.updateInterval);
    if (c.enabled && (p.menuOpen ||
        (fresh && !summary && !resultsGone && !(stage == game::PostRaceStage::Rewards) && !p.rewardsSeen)))
        DrawPanel(p, width, height, scale);
    if (c.enabled && fresh && stage != game::PostRaceStage::Rewards && stage != game::PostRaceStage::Waiting && !p.rewardsSeen)
        DrawNotice(p, width, height, scale);
    else p.notices.clear();
    DrawStartupBanner(p, width, height);
    DrawMenu(p, width, height, scale);
    game::minimapContext.mask.store(fresh ? p.tracker.MinimapMask() : 0, std::memory_order_relaxed);
    LogState(p);

    if (p.loggedRace && (!p.menuOpen || !ImGui::IsAnyItemActive())) {
        p.loggedRace = false;
        std::string error;
        if (!SaveConfig(p.configPath, p.tracker.Settings(), error)) {
            if (p.menuOpen) p.message = error;
            Log("%s", error.c_str());
        }
    }
    ImGui::PopStyleColor(static_cast<int>(std::size(colours)));
    ImGui::PopStyleVar(kStyleVars);
    SetRendererInput(p.menuOpen, p.menuOpen && ImGui::GetIO().WantTextInput);
}

void CreateSettingsPage() {
    auto* page = new SettingsPage({
        [] {
            std::lock_guard lock(plugin->mutex);
            return plugin->tracker.Settings();
        },
        [](const Config& config) {
            std::lock_guard lock(plugin->mutex);
            ApplyConfig(*plugin, config);
            plugin->nativeSettingsPending = true;
        },
        [] {
            std::lock_guard lock(plugin->mutex);
            auto& p = *plugin;
            if (!p.nativeSettingsPending) return;
            p.nativeSettingsPending = false;
            std::string error;
            if (!SaveConfig(p.configPath, p.tracker.Settings(), error)) Log("%s", error.c_str());
        },
    });
    settingsPage = page->Page();
}

void StartNativeSettings() {
    ms::SetLogger([](const char* line) { Log("Mod Settings: %s", line); });
    for (int i = 0; i < 100 && !GetModuleHandleW(L"Noesis.dll"); ++i) Sleep(100);
    const bool hosting = ms::StartGameHost();
    if (!hosting && !ms::GameHostAvailable())
        Log("The RACING RIVALS settings tab is unavailable. Settings stay in the Racing Rivals menu.");
}

bool Start(HMODULE module, bool test) {
    if (plugin) return false;
    plugin = new Plugin;
    auto& p = *plugin;
#ifdef RACINGRIVALS_TEST_BUILD
    p.test = test;
#else
    (void)test;
#endif
    wchar_t path[MAX_PATH * 2]{};
    GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
    p.directory = std::filesystem::path(path).parent_path();
    p.configPath = p.directory / L"RacingRivals.ini";
    p.manualPath = p.directory / L"ManualRivals.txt";
    InitLog(p.directory);
    Log("Racing Rivals %s starting.", RACINGRIVALS_VERSION);

    std::error_code ec;
    if (!std::filesystem::exists(p.configPath, ec)) {
        std::string error;
        if (!SaveConfig(p.configPath, Config{}, error)) Log("%s", error.c_str());
    }
    p.tracker.SetConfig(LoadConfig(p.configPath));
    std::vector<std::string> names;
    p.manualReadable = LoadManualRivals(p.manualPath, names);
    if (!p.manualReadable) Log("Could not read ManualRivals.txt; saved rivals will not be overwritten.");
    p.tracker.LoadManual(std::move(names));
    if (!p.tracker.Settings().enabled) Log("Disabled in configuration. Turn it back on in Settings > RACING RIVALS.");
    auto report = [&](LoadState state, const char* detail) {
        std::lock_guard lock(p.mutex);
        p.status.state = state;
        p.status.detail = detail;
    };
#ifdef RACINGRIVALS_TEST_BUILD
    if (test) {
        CreateSettingsPage();
        SetRendererTestInput();
        report(LoadState::Loaded, "");
        return InstallRenderer(Draw);
    }
#endif

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const bool supported = game::VerifyCode(base);
    if (!supported) {
        Log("Unsupported Wreckfest 2 build. Racing Rivals supports Steam build 27480312.");
        report(LoadState::Failed, "Unsupported Wreckfest 2 build. Needs Steam build 27480312.");
        if (p.tracker.Settings().startupNotice == StartupNotice::Off) return false;
    }
    for (int i = 0; i < 300 && !GetModuleHandleW(L"d3d12.dll"); ++i) Sleep(100);
    if (!GetModuleHandleW(L"d3d12.dll")) {
        Log("Direct3D 12 was not loaded. Select Direct3D 12 in the game settings.");
        report(LoadState::Failed, "Direct3D 12 was not loaded.");
        return false;
    }
    if (!InstallRenderer(Draw)) {
        report(LoadState::Failed, "Could not start the overlay renderer.");
        return false;
    }
    if (!supported) return true; // Only the failure notice is shown.
    const bool installed = InstallGame();
    if (installed) {
        try {
            CreateSettingsPage();
            StartNativeSettings();
        } catch (...) {
            Log("Could not start the RACING RIVALS settings tab. Settings stay in the Racing Rivals menu.");
        }
    }
    if (installed) report(LoadState::Loaded, "");
    else report(LoadState::Failed, "Could not install game hooks. See RacingRivals.log.");
    if (!installed && p.tracker.Settings().startupNotice == StartupNotice::Off) {
        ShutdownRenderer();
        return false;
    }
    return true;
}

DWORD WINAPI InitializeThread(void* parameter) {
    try {
        Start(static_cast<HMODULE>(parameter), false);
    } catch (...) {
        Log("Racing Rivals initialization failed.");
    }
    return 0;
}

} // namespace
} // namespace rivals

extern "C" __declspec(dllexport) const Wf2SettingsPage* Wf2ModSettings_GetPage(uint32_t hostVersion) {
    return hostVersion == WF2_MOD_SETTINGS_VERSION ? rivals::settingsPage.load() : nullptr;
}

#ifdef RACINGRIVALS_TEST_BUILD
// Used only by the integration tests.
extern "C" __declspec(dllexport) void __stdcall RacingRivals_TestNativeSettings(BOOL available) {
    using namespace rivals;
    if (!plugin || !plugin->test) return;
    std::lock_guard lock(plugin->mutex);
    plugin->testNativeSettings = available != FALSE;
}

extern "C" __declspec(dllexport) BOOL __stdcall RacingRivals_TestHost(HMODULE exe, HMODULE noesis, BOOL* hosting) {
    using namespace rivals;
    if (!plugin || !plugin->test) return FALSE;
    const bool host = ms::StartGameHostFor(exe, noesis);
    if (hosting) *hosting = host ? TRUE : FALSE;
    return ms::GameHostAvailable() ? TRUE : FALSE;
}

extern "C" __declspec(dllexport) BOOL __stdcall RacingRivals_TestStart() {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&RacingRivals_TestStart), &module);
    return rivals::Start(module, true) ? TRUE : FALSE;
}

extern "C" __declspec(dllexport) void __stdcall RacingRivals_TestSnapshot(const void* snapshot) {
    using namespace rivals;
    if (!plugin || !plugin->test || !snapshot) return;
    std::lock_guard lock(plugin->mutex);
    ApplySnapshot(*plugin, *static_cast<const Snapshot*>(snapshot));
}

extern "C" __declspec(dllexport) void __stdcall RacingRivals_TestHit(int attacker, int victim, float weight) {
    using namespace rivals;
    if (!plugin || !plugin->test) return;
    std::lock_guard lock(plugin->mutex);
    plugin->tracker.Record({attacker, victim, weight, false, true});
    CollectNotices(*plugin);
}

extern "C" __declspec(dllexport) void __stdcall RacingRivals_TestDamage(int attacker, int victim, float damage,
                                                                        BOOL wreck) {
    using namespace rivals;
    if (!plugin || !plugin->test) return;
    std::lock_guard lock(plugin->mutex);
    plugin->tracker.Record({attacker, victim, 0, wreck != FALSE, false, DamageKind::Exact, damage});
    CollectNotices(*plugin);
}

extern "C" __declspec(dllexport) void __stdcall RacingRivals_TestScreen(int stage) {
    using namespace rivals;
    if (!plugin || !plugin->test) return;
    std::lock_guard lock(plugin->mutex);
    if (stage < 0) {
        plugin->menuSeen = Now();
        plugin->bannerSlot.Release();
        plugin->bannerDone = false;
        plugin->bannerStart = -1;
        return;
    }
    plugin->postRace = static_cast<game::PostRaceStage>(std::clamp(stage, 0, 3));
    if (plugin->postRace == game::PostRaceStage::Rewards) plugin->rewardsSeen = true;
}

extern "C" __declspec(dllexport) void __stdcall RacingRivals_TestFail(const char* detail) {
    using namespace rivals;
    if (!plugin || !plugin->test) return;
    std::lock_guard lock(plugin->mutex);
    plugin->status.state = detail ? LoadState::Failed : LoadState::Loaded;
    plugin->status.detail = detail ? detail : "";
    plugin->menuSeen = Now();
    plugin->bannerSlot.Release();
    plugin->bannerDone = false;
    plugin->bannerStart = -1;
}

extern "C" __declspec(dllexport) void __stdcall RacingRivals_TestKey(int key) {
    using namespace rivals;
    if (!plugin || !plugin->test) return;
    std::lock_guard lock(plugin->mutex);
    plugin->testKeys.push_back(key);
}

extern "C" __declspec(dllexport) BOOL __stdcall RacingRivals_TestItem(const char* name, float* x, float* y) {
    using namespace rivals;
    if (!plugin || !plugin->test) return FALSE;
    std::lock_guard lock(plugin->mutex);
    const auto it = plugin->testItems.find(name);
    if (it == plugin->testItems.end()) return FALSE;
    *x = it->second[0];
    *y = it->second[1];
    return TRUE;
}

extern "C" __declspec(dllexport) unsigned __stdcall RacingRivals_TestMask() {
    using namespace rivals;
    if (!plugin || !plugin->test) return 0;
    std::lock_guard lock(plugin->mutex);
    return plugin->tracker.Mask();
}

extern "C" __declspec(dllexport) void __stdcall RacingRivals_TestStop() {
    using namespace rivals;
    if (!plugin || !plugin->test) return;
    ShutdownRenderer();
}

extern "C" __declspec(dllexport) void __stdcall RacingRivals_TestFont(const wchar_t* path) {
    using namespace rivals;
    if (plugin && plugin->test) SetRendererTestFont(path);
}
#endif

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        wchar_t executable[MAX_PATH]{};
        GetModuleFileNameW(nullptr, executable, MAX_PATH);
        const wchar_t* name = wcsrchr(executable, L'\\');
        name = name ? name + 1 : executable;
        if (_wcsicmp(name, L"Wreckfest2.exe") == 0) {
            HMODULE pinned = nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                               reinterpret_cast<LPCWSTR>(&DllMain), &pinned);
            HANDLE thread = CreateThread(nullptr, 0, rivals::InitializeThread, instance, 0, nullptr);
            if (thread) CloseHandle(thread);
        }
    }
    return TRUE;
}
