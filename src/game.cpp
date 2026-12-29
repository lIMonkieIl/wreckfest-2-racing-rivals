#include "game.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>

namespace rivals::game {
namespace {
template <class T> bool Read(std::uintptr_t address, T& out) {
    SIZE_T read = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                                        &out, sizeof(T), &read) && read == sizeof(T);
}
template <class T> T Value(const unsigned char* data, std::size_t offset) {
    T value{};
    std::memcpy(&value, data + offset, sizeof(T));
    return value;
}

bool ReadName(std::uintptr_t address, std::string& out) {
    struct GameString {
        char data[16];
        std::uint64_t size;
        std::uint64_t capacity;
    } s{};
    if (!Read(address, s) || s.size > 128 || s.size > s.capacity) return false;
    if (s.capacity == 15) {
        if (s.size > 15) return false;
        out.assign(s.data, static_cast<std::size_t>(s.size));
    } else {
        if (s.capacity < 16) return false;
        out.resize(static_cast<std::size_t>(s.size));
        if (s.size) {
            std::uintptr_t pointer = 0;
            std::memcpy(&pointer, s.data, sizeof(pointer));
            SIZE_T read = 0;
            if (!pointer || !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(pointer),
                                               out.data(), out.size(), &read) || read != out.size())
                return false;
        }
    }
    for (char& c : out)
        if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    out = Trim(out);
    return true;
}

bool Matches(std::uintptr_t base, std::uintptr_t rva, std::initializer_list<unsigned char> bytes) {
    unsigned char actual[64]{};
    SIZE_T read = 0;
    return bytes.size() <= sizeof(actual) &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(base + rva), actual,
                             bytes.size(), &read) &&
           read == bytes.size() && std::memcmp(actual, bytes.begin(), bytes.size()) == 0;
}

std::uintptr_t Car(std::uintptr_t cars, int index, bool info) {
    if (!cars) return 0;
    const auto slot = cars + 0x208 + static_cast<std::uintptr_t>(index) * 0x48;
    std::uintptr_t holder = 0, car = 0;
    unsigned char removed = 1;
    if (!Read(slot, holder) || !holder || !Read(slot + 0x44, removed) || removed) return 0;
    if (!Read(holder + (info ? 0x28 : 0), car)) return 0;
    return car;
}
} // namespace

bool Supported(std::uintptr_t base) {
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    return Read(base, dos) && dos.e_magic == IMAGE_DOS_SIGNATURE &&
           Read(base + dos.e_lfanew, nt) && nt.Signature == IMAGE_NT_SIGNATURE &&
           nt.FileHeader.TimeDateStamp == kTimestamp && nt.OptionalHeader.SizeOfImage == kImageSize;
}

bool VerifyCode(std::uintptr_t base) {
    return Supported(base) &&
        Matches(base, kHudUpdate, {0x40,0x57,0x48,0x83,0xEC,0x20,0x80,0xB9,0xDF,0x10,0x00,0x00}) &&
        Matches(base, kTagUpdate, {0x48,0x8B,0xC4,0x48,0x89,0x58,0x10,0x48,0x89,0x70,0x18,0x48}) &&
        Matches(base, kTagCall, {0xE8,0x2C,0xAF,0x98,0xFF}) &&
        Matches(base, kLookup, {0x0F,0xB6,0x02,0x3C,0xFF,0x74,0x04,0x3C,0x17,0x76,0x05,0xC6}) &&
        Matches(base, kCollision, {0x40,0x53,0x55,0x56,0x57,0x41,0x54,0x48,0x83,0xEC,0x60,0x8B}) &&
        Matches(base, kScoring, {0x40,0x53,0x57,0x41,0x55,0x41,0x57,0x48,0x83,0xEC,0x28,0xC6}) &&
        Matches(base, 0x75D5F1, {0xE8,0x9A,0xB6,0x98,0xFF,0x0F,0xB6,0xB0,0xC8,0x00,0x00,0x00}) &&
        Matches(base, 0x75DB35, {0x0F,0xBE,0x74,0x24,0x23}) &&
        Matches(base, 0x75DDB0, {0x40,0x80,0xFE,0xFF,0x74,0x0F,0x40,0x80,0xFE,0x17,0x77,0x09,0x3B,0xDE}) &&
        Matches(base, 0x75E0AC, {0x80,0xBB,0xDE,0x10,0x00,0x00,0x00,0x74,0x0D,0x80,0xB8,0xDB,0x02,0x00,0x00,0x00});
}

bool VerifyMenuCode(std::uintptr_t base) {
    return Supported(base) &&
        Matches(base, kMainMenuUpdate, {0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0xE8,0x82,0x34,0x88,0xFF}) &&
        Matches(base, kPostRaceUpdate, {0x48,0x89,0x5C,0x24,0x10,0x57,0x48,0x83,0xEC,0x70,0x48,0x8B,0x05}) &&
        Matches(base, 0x820A83, {0x80,0xBF,0xA8,0x00,0x00,0x00,0x01,0x74,0x16,0xC6,0x87,0xA8}) &&
        Matches(base, 0x81B000, {0x80,0xB9,0x34,0x01,0x00,0x00,0x00,0x75,0x1C,0x80,0xB9,0xC3,0x01,0x00,0x00,0x00}) &&
        Matches(base, 0x81BC80, {0x83,0xB9,0x30,0x01,0x00,0x00,0x04,0x0F,0x9D,0xC0,0xC3});
}

bool VerifyMinimapCode(std::uintptr_t base) {
    return Supported(base) &&
        Matches(base, 0x76631F, {0x0F,0xB6,0xB8,0xC8,0x00,0x00,0x00}) &&
        Matches(base, 0x76647A, {0x45,0x8B,0xE5}) &&
        Matches(base, 0x7664CB, {0x44,0x88,0x64,0x24,0x53,0x48,0x8D,0x54,0x24,0x53,0x48,0x8B,0x0D,0x4C,0xC3,0x43,0x01,
                                 0xE8,0xAF,0x27,0x98,0xFF}) &&
        Matches(base, 0x7666C3, {0x40,0x80,0xFF,0xFF,0x74,0x1F,0x40,0x80,0xFF,0x17,0x77,0x19,0x44,0x3A,0xE7,0x75,0x14}) &&
        Matches(base, 0x766A14, {0x41,0xFF,0xC4,0x41,0x83,0xFC,0x18});
}

bool VerifyClientCode(std::uintptr_t base) {
    return Supported(base) &&
        Matches(base, kCarUpdate, {0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57,0x48}) &&
        Matches(base, 0x1700A7, {0xE8,0xA4,0x22,0x13,0x00,0x48,0x8B,0x83,0x10,0xE5,0x9F,0x00}) &&
        Matches(base, 0x2A23F7, {0x4D,0x8D,0xAE,0x90,0x02,0x9F,0x00,0x48,0xBF,0x89,0x88,0x88}) &&
        Matches(base, 0x22BE20, {0x41,0x8B,0xC4,0x4C,0x69,0xF0,0xE0,0x01,0x00,0x00,0x41,0x0F}) &&
        Matches(base, 0x22BEA1, {0x4D,0x8B,0x8C,0x36,0xC0,0x01,0x00,0x00,0x4D,0x8B,0x94,0x36}) &&
        Matches(base, 0x2A2AED, {0xC5,0xFA,0x11,0x83,0x90,0x01,0x00,0x00,0xC5,0x92,0x59,0x85}) &&
        Matches(base, 0x2A2B0B, {0xC5,0xFA,0x11,0x93,0x94,0x01,0x00,0x00,0xC5,0x7A,0x11,0x83}) &&
        Matches(base, 0x2A28E4, {0xE8,0x17,0xF3,0xFF,0xFF,0x88,0x83,0xD8,0x01,0x00,0x00,0xC5}) &&
        Matches(base, kWreckFeed, {0x4C,0x89,0x44,0x24,0x18,0x88,0x54,0x24,0x10,0x53,0x56,0x57}) &&
        Matches(base, 0xE7DA0, {0x0F,0xB6,0x43,0x02,0x4C,0x8D,0x8C,0x24,0x80,0x00,0x00,0x00}) &&
        Matches(base, 0xF12B0, {0x88,0x84,0x24,0x90,0x00,0x00,0x00,0x48,0x81,0xC1,0x48,0x01});
}

PostRaceStage ReadPostRace(std::uintptr_t base, std::uintptr_t vm) {
    std::uintptr_t vtable = 0, manager = 0;
    if (!Read(vm, vtable) || vtable != base + kPostRaceVtable) return PostRaceStage::None;
    unsigned char ended = 0, progress = 0, shown = 0;
    int phase = 0;
    if (!Read(vm + 0xA8, ended) || !Read(vm + 0x1C3, progress) || !Read(vm + 0x134, shown))
        return PostRaceStage::None;
    if (!Read(base + kParticipants, manager) || !manager || !Read(manager + 0x16C0, phase) || phase != 5)
        return PostRaceStage::Other;
    // Show the rival cards as soon as the game starts to reveal its rewards.
    if (progress || shown) return PostRaceStage::Rewards;
    // The update that marks the race as ended also decides whether rewards are shown.
    if (ended) return PostRaceStage::Other;

    std::uintptr_t client = 0, server = 0;
    std::uint32_t clientState = 0, serverState = 0;
    Read(base + kClient, client);
    Read(base + kServer, server);
    if (client) Read(client + 0x3C8, clientState);
    if (server) Read(server + 0x108, serverState);
    if ((clientState >= 5 && clientState <= 8) || serverState != 0) return PostRaceStage::Other;
    return PostRaceStage::Waiting;
}

void RefreshResults(std::uintptr_t base, RaceResult& result) {
    std::uintptr_t manager = 0;
    std::uint32_t raceId = 0;
    int phase = 0;
    if (!Read(base + kParticipants, manager) || !manager || manager != result.session ||
        !Read(manager + 0x16C8, raceId) || raceId != result.raceId || !Read(manager + 0x16C0, phase) ||
        phase < 3 || phase == 4)
        return;
    if (result.local >= 0 && result.local < kDrivers) {
        std::array<unsigned char, 0x50> record{};
        if (Read(manager + 0x200 + static_cast<std::uintptr_t>(result.local) * 0xD8, record) &&
            record[0] == result.local && record[0x4B] < kDrivers)
            result.position = record[0x4B] + 1;
    }
    for (auto& r : result.rivals) {
        if (r.index < 0 || r.index >= kDrivers) continue;
        const auto address = manager + 0x200 + static_cast<std::uintptr_t>(r.index) * 0xD8;
        std::array<unsigned char, 0x50> record{};
        std::string name;
        if (!Read(address, record) || record[0] != r.index || !ReadName(address + 8, name) || name != r.name)
            continue;
        if (record[0x4B] < kDrivers) r.position = record[0x4B] + 1;
        switch (record[0x4A]) {
        case 0: case 1: r.status = Status::Racing; break;
        case 2: r.status = Status::Finished; break;
        case 3: r.status = Status::Wrecked; break;
        case 4: case 5: case 6: case 7: r.status = Status::Out; break;
        default: break;
        }
    }
}

bool IsReplay(std::uintptr_t base) {
    std::uintptr_t replay = 0, first = 0;
    int second = 0;
    if (!Read(base + kReplay, replay)) return true;
    if (!replay) return false;
    if (!Read(replay + 0x1C0, first) || !Read(replay + 0x1D0, second)) return true;
    if (first) {
        unsigned char playing = 0;
        if (!Read(first, playing)) return true;
        if (playing) return true;
    }
    return second > 0;
}

bool IsRemoteClient(std::uintptr_t base) {
    std::uintptr_t client = 0, server = 0;
    std::uint32_t clientState = 0, serverState = 0;
    if (Read(base + kServer, server) && server && Read(server + 0x108, serverState) && serverState)
        return false;
    return Read(base + kClient, client) && client && Read(client + 0x3C8, clientState) &&
           clientState >= 5 && clientState <= 8;
}

bool ReadRace(std::uintptr_t base, std::uintptr_t menu, Snapshot& out) {
    out = {};
    if (IsReplay(base)) {
        out.replay = true;
        out.hidden = true;
        return true;
    }
    std::uintptr_t manager = 0;
    if (!Read(base + kParticipants, manager)) return false;
    if (!manager) return true;

    int phase = 0;
    if (!Read(manager + 0x16C0, phase)) return false;
    if (phase < 1 || phase == 4 || phase > 5) return true;

    std::uintptr_t vtable = 0;
    if (!menu || !Read(menu, vtable) || vtable != base + kMenuVtable) return true;

    std::uintptr_t modes = 0, resources = 0, table = 0, modeObject = 0;
    std::int32_t handle = 0, id = 0;
    std::uint32_t type = 0;
    if (!Read(base + kModes, modes) || !modes || !Read(modes + 0x50, handle)) return false;
    if (handle < 1 || handle > 0x1FFFF) return true;
    if (!Read(base + kResources, resources) || !resources || !Read(resources + 0x64D780, table) || !table)
        return false;
    const auto entry = table + static_cast<std::uintptr_t>(handle) * 0xC0;
    if (!Read(entry, modeObject) || !Read(entry + 8, id) || !Read(entry + 12, type)) return false;
    if (!modeObject || id != handle || type != 0x676D6465) return true;
    // The core mode only distinguishes racing (1) from derby (2).
    // Every racing mode has the same id at +0x2D0, so the specific mode comes from
    // the name of the game mode file stored in the resource entry at +0x78.
    int coreMode = 0;
    std::uintptr_t modeId = 0;
    if (!Read(modeObject + 8, coreMode) || !Read(modeObject + 0x2D0, modeId)) return false;
    if (!modeId) return true;
    std::string identifier;
    if (!ReadName(modeId, identifier)) return false;

    struct ModeName {
        const char* name;
        int mode;
    };
    constexpr ModeName modeNames[] = {
        {"bangerrace", 0}, {"bangerracing", 0}, {"deathmatch", 1}, {"lastmanstanding", 2},
        {"demolitionderby", 3}, {"suiciderace", 4}, {"waypointrace", 5}, {"gauntlet", 6},
        {"folkracing", 7}, {"folkrace", 7}, {"timetrial", 8}, {"teamderby", 9},
        {"teamdeathmatch", 10},
    };
    auto find = [&](std::string name) {
        for (char& c : name)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (name.compare(0, 3, "qc_") == 0) name.erase(0, 3);
        for (const auto& known : modeNames)
            if (name == known.name) return known.mode;
        return -1;
    };
    std::string path;
    if (ReadName(entry + 0x78, path) && !path.empty()) {
        const auto slash = path.find_last_of("/\\");
        std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
        const auto dot = file.find('.');
        if (dot != std::string::npos) file.erase(dot);
        out.mode = find(file);
    }
    if (out.mode < 0) out.mode = find(identifier);
    const bool racing = out.mode == 0 || (out.mode >= 4 && out.mode <= 8);
    if (racing && coreMode != 1) out.mode = -1;

    unsigned char local = 255, primaryHud = 1, hud = 0;
    if (!Read(menu + 0x10DC, local) || !Read(menu + 0x10DE, primaryHud) || !Read(menu + 0x10DF, hud))
        return false;
    if (local >= kDrivers) {
        out = {};
        return true;
    }

    std::uintptr_t client = 0, server = 0;
    std::uint32_t clientState = 0, serverState = 0;
    if (!Read(base + kClient, client) || !Read(base + kServer, server)) return false;
    if (client && !Read(client + 0x3C8, clientState)) return false;
    if (server && !Read(server + 0x108, serverState)) return false;
    out.online = (clientState >= 5 && clientState <= 8) || serverState != 0;
    if (!client && !server) {
        // Unknown network state: hide the display.
        out.hidden = true;
    }

    out.session = manager;
    out.phase = phase;
    out.local = local;
    out.hidden = out.hidden || hud == 0;
    out.teams = out.mode == 6;
    if (!Read(manager + 0x1664, out.time) || !Read(manager + 0x16C8, out.raceId)) return false;

    std::uintptr_t cars = 0;
    Read(base + kCars, cars);
    std::array<std::array<float, 3>, kDrivers> positions{};
    std::array<bool, kDrivers> hasPosition{};

    for (int i = 0; i < kDrivers; ++i) {
        std::array<unsigned char, 0x50> record{};
        const auto address = manager + 0x200 + static_cast<std::uintptr_t>(i) * 0xD8;
        if (!Read(address, record)) return false;
        if (record[0] != i) continue;
        auto& d = out.drivers[i];
        if (!ReadName(address + 8, d.name)) return false;
        if (d.name.empty()) continue;
        d.present = true;
        d.team = record[1];
        switch (record[0x4A]) {
        case 0:
        case 1: d.status = Status::Racing; break;
        case 2: d.status = Status::Finished; break;
        case 3: d.status = Status::Wrecked; break;
        case 4: case 5: case 6: case 7: d.status = Status::Out; break;
        default: d.status = Status::Unknown; break;
        }
        d.position = record[0x4B] < kDrivers ? record[0x4B] + 1 : 0;
        float health = -1;
        if (Read(menu + 0x1128 + static_cast<std::uintptr_t>(i) * 0x20, health) &&
            std::isfinite(health) && health >= 0 && health <= 1.001f)
            d.health = std::clamp(health, 0.0f, 1.0f);

        // +0x10DE identifies the primary HUD. +0x2DB tells whether the car is in the
        // camera view, which the game uses for the tags above cars.
        if (i != local && primaryHud) {
            unsigned char visible = 0;
            const auto info = Car(cars, i, true);
            d.visible = info && Read(info + 0x2DB, visible) && visible != 0;
        }
        const auto car = Car(cars, i, false);
        if (car && Read(car + 0xF80, positions[i])) {
            const auto& p = positions[i];
            hasPosition[i] = std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
        }
    }
    if (!out.drivers[local].present) {
        out = {};
        return true;
    }
    for (int i = 0; i < kDrivers; ++i) {
        if (i == local || !out.drivers[i].present) continue;
        if (hasPosition[local] && hasPosition[i]) {
            const float x = positions[i][0] - positions[local][0];
            const float y = positions[i][1] - positions[local][1];
            const float z = positions[i][2] - positions[local][2];
            out.drivers[i].distance = std::sqrt(x * x + y * y + z * z);
        }
    }
    out.active = true;
    return true;
}

std::vector<Hit> DecodeCollision(std::uintptr_t event) {
    std::vector<Hit> hits;
    std::array<unsigned char, 0x38> data{};
    if (!Read(event, data)) return hits;
    const int a = data[0], b = data[1];
    if (a >= kDrivers || b >= kDrivers || a == b) return hits;
    if (Value<int>(data.data(), 0x10) <= 0 && Value<int>(data.data(), 0x14) <= 0) return hits;
    const float damageB = Value<float>(data.data(), 0x20);
    const float damageA = Value<float>(data.data(), 0x24);
    const float momentumA = Value<float>(data.data(), 0x30);
    const float momentumB = Value<float>(data.data(), 0x34);
    // These values are percentages of the victim's maximum hit points.
    if (std::isfinite(damageB) && damageB > 0 && std::isfinite(momentumA) && momentumA >= 2.5f)
        hits.push_back({a, b, damageB, false, true, DamageKind::Exact, damageB});
    if (std::isfinite(damageA) && damageA > 0 && std::isfinite(momentumB) && momentumB >= 2.5f)
        hits.push_back({b, a, damageA, false, true, DamageKind::Exact, damageA});
    return hits;
}

std::vector<Hit> DecodeContactDamage(std::uintptr_t event) {
    std::vector<Hit> hits;
    std::array<unsigned char, 0x38> data{};
    if (!Read(event, data)) return hits;
    const int a = data[0], b = data[1];
    if (a >= kDrivers || b >= kDrivers || a == b) return hits;
    const bool moving = Value<int>(data.data(), 0x10) > 0 || Value<int>(data.data(), 0x14) > 0;
    auto add = [&](int attacker, int victim, float damage, float speed) {
        if (!std::isfinite(damage) || damage <= 0) return;
        if (moving && std::isfinite(speed) && speed >= 2.5f) return; // Returned by DecodeCollision.
        hits.push_back({attacker, victim, 0, false, false, DamageKind::Exact, damage});
    };
    add(a, b, Value<float>(data.data(), 0x20), Value<float>(data.data(), 0x30));
    add(b, a, Value<float>(data.data(), 0x24), Value<float>(data.data(), 0x34));
    return hits;
}

bool DecodeScoring(std::uintptr_t event, Hit& hit) {
    std::array<unsigned char, 0x10> data{};
    if (!Read(event, data)) return false;
    const int type = Value<int>(data.data(), 0);
    const int magnitude = Value<int>(data.data(), 4);
    const int attacker = data[12], victim = data[13];
    if (attacker >= kDrivers || victim >= kDrivers || attacker == victim) return false;
    if (type < 0 || type > 24 || type == 18) return false;
    hit = {};
    hit.attacker = attacker;
    hit.victim = victim;
    hit.wreck = type == 7;
    hit.weight = static_cast<float>(1 + std::clamp(magnitude, 0, 3));
    if (hit.wreck) hit.weight = 5;
    hit.damageKind = DamageKind::Credit;
    return true;
}

std::vector<Contact> ReadContacts(std::uintptr_t base, std::uintptr_t car, int local) {
    std::vector<Contact> contacts;
    constexpr std::size_t kSize = 0x1E0;
    constexpr std::uintptr_t kIndex = 0x9F02C8;
    std::array<std::uintptr_t, 2> list{};
    if (!car || local < 0 || local >= kDrivers || !Read(car + 0x9F0290, list)) return contacts;
    if (!list[0] || list[1] <= list[0] || (list[1] - list[0]) % kSize) return contacts;
    const std::size_t count = std::min<std::size_t>((list[1] - list[0]) / kSize, 256);

    std::uintptr_t cars = 0;
    int owner = -1;
    if (!Read(base + kCars, cars) || !cars || !Read(car + kIndex, owner) || owner < 0 || owner >= kDrivers ||
        Car(cars, owner, false) != car)
        return contacts;

    std::vector<unsigned char> data(count * kSize);
    SIZE_T read = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(list[0]), data.data(),
                           data.size(), &read) || read != data.size())
        return contacts;

    std::array<float, kDrivers> strongest{};
    std::array<int, kDrivers> slot{};
    slot.fill(-1);
    for (std::size_t i = 0; i < count; ++i) {
        const unsigned char* c = data.data() + i * kSize;
        if (!c[0x1D8]) continue;
        const auto body = Value<std::uintptr_t>(c, 0x58);
        const auto otherBody = Value<std::uintptr_t>(c, 0x1C0);
        std::uintptr_t bodyCar = 0, otherCar = 0;
        int other = -1;
        if (!body || !otherBody || !Read(body + 0x1C0, bodyCar) || bodyCar == car ||
            !Read(otherBody + 0x1C0, otherCar) || !otherCar || otherCar == car ||
            !Read(otherCar + kIndex, other) || other < 0 || other >= kDrivers || other == owner)
            continue;
        if (owner != local && other != local) continue;
        if (Car(cars, other, false) != otherCar) continue;
        float impulse = std::fabs(Value<float>(c, 0x40));
        const float own = Value<float>(c, 0x190);
        const float theirs = Value<float>(c, 0x194);
        if (!std::isfinite(own) || !std::isfinite(theirs)) continue;
        if (!std::isfinite(impulse)) impulse = 0;
        const Contact contact = owner == local ? Contact{other, theirs, own} : Contact{owner, own, theirs};
        const int index = contact.other;
        if (slot[index] < 0) {
            slot[index] = static_cast<int>(contacts.size());
            contacts.push_back(contact);
            strongest[index] = impulse;
        } else if (impulse > strongest[index]) {
            contacts[slot[index]] = contact;
            strongest[index] = impulse;
        }
    }
    return contacts;
}

bool DecodeWreck(std::uintptr_t type, std::uintptr_t attacker, std::uintptr_t victim, Hit& hit) {
    unsigned char a = 255, v = 255;
    if ((type & 0xFF) != 0 || !Read(attacker, a) || !Read(victim, v)) return false;
    if (a >= kDrivers || v >= kDrivers || a == v) return false;
    hit = {a, v, 0, true, false, DamageKind::None, 0};
    return true;
}

thread_local MarkerContext markerContext;

int ChooseMarker(int current, int previous) {
    auto& c = markerContext;
    if (!c.active) return previous;
    if (!c.captured) {
        c.original = previous;
        c.captured = true;
    }
    if (current >= 0 && current < kDrivers && (c.mask & (1u << current))) return current;
    return c.original;
}

MinimapContext minimapContext;

int ChooseMinimapRival(std::uintptr_t menu, int index, int previous) {
    struct Pass {
        bool active = false;
        int original = -1;
        std::uint32_t mask = 0;
    };
    thread_local Pass pass;
    if (index == 0) {
        pass.active = menu && menu == minimapContext.menu.load(std::memory_order_relaxed);
        pass.mask = pass.active ? minimapContext.mask.load(std::memory_order_relaxed) : 0;
        pass.original = previous & 0xFF;
    }
    if (!pass.active) return previous;
    if (index >= 0 && index < kDrivers && (pass.mask & (1u << index))) return index;
    // Only the low byte of this register holds the game's rival.
    return pass.original;
}

} // namespace rivals::game
