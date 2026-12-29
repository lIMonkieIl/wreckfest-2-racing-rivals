#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

#include "core.h"
#include "game.h"

using namespace rivals;

int checks = 0;
#define CHECK(condition) do { ++checks; if (!(condition)) { \
    std::fprintf(stderr, "Failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); std::exit(1); } } while (0)

template <class T> void Put(std::uintptr_t address, const T& value) {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}
template <class T> T Get(const std::vector<unsigned char>& data, std::size_t offset) {
    T value{};
    CHECK(offset + sizeof(T) <= data.size());
    std::memcpy(&value, data.data() + offset, sizeof(T));
    return value;
}

struct Memory {
    std::vector<std::vector<unsigned char>> blocks;
    std::uintptr_t Allocate(std::size_t size) {
        blocks.emplace_back(size, static_cast<unsigned char>(0));
        return reinterpret_cast<std::uintptr_t>(blocks.back().data());
    }
};

void Name(std::uintptr_t record, const std::string& name, Memory& memory) {
    const auto address = record + 8;
    if (name.size() <= 15) {
        std::memcpy(reinterpret_cast<void*>(address), name.data(), name.size());
        Put<std::uint64_t>(address + 24, 15);
    } else {
        const auto heap = memory.Allocate(name.size() + 1);
        std::memcpy(reinterpret_cast<void*>(heap), name.c_str(), name.size() + 1);
        Put(address, heap);
        Put<std::uint64_t>(address + 24, name.size());
    }
    Put<std::uint64_t>(address + 16, name.size());
}

int main(int argc, char** argv) {
    if (argc > 1) {
        std::ifstream file(argv[1], std::ios::binary);
        CHECK(file.good());
        std::vector<unsigned char> data((std::istreambuf_iterator<char>(file)), {});
        const auto dos = Get<IMAGE_DOS_HEADER>(data, 0);
        const auto nt = Get<IMAGE_NT_HEADERS64>(data, dos.e_lfanew);
        auto* image = static_cast<unsigned char*>(
            VirtualAlloc(nullptr, nt.OptionalHeader.SizeOfImage, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        CHECK(image != nullptr);
        std::memcpy(image, data.data(), nt.OptionalHeader.SizeOfHeaders);
        const std::size_t sections = dos.e_lfanew + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) +
                                     nt.FileHeader.SizeOfOptionalHeader;
        for (unsigned i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
            const auto section = Get<IMAGE_SECTION_HEADER>(data, sections + i * sizeof(IMAGE_SECTION_HEADER));
            if (section.SizeOfRawData) {
                CHECK(section.VirtualAddress + section.SizeOfRawData <= nt.OptionalHeader.SizeOfImage);
                CHECK(section.PointerToRawData + section.SizeOfRawData <= data.size());
                std::memcpy(image + section.VirtualAddress, data.data() + section.PointerToRawData,
                            section.SizeOfRawData);
            }
        }
        const auto base = reinterpret_cast<std::uintptr_t>(image);
        CHECK(game::VerifyCode(base));
        CHECK(game::VerifyMenuCode(base));
        CHECK(game::VerifyMinimapCode(base));
        image[game::kTagCall] = 0x90;
        CHECK(!game::VerifyCode(base));
        image[game::kTagCall] = 0xE8;
        auto* headers = reinterpret_cast<IMAGE_NT_HEADERS64*>(image + dos.e_lfanew);
        headers->FileHeader.TimeDateStamp ^= 1;
        CHECK(!game::VerifyCode(base));
        VirtualFree(image, 0, MEM_RELEASE);
        std::puts("Installed game executable matches the supported build.");
    }

    auto* image = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, game::kImageSize, MEM_RESERVE, PAGE_NOACCESS));
    CHECK(image != nullptr);
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    for (auto offset : {game::kParticipants, game::kCars, game::kModes, game::kResources,
                        game::kClient, game::kServer, game::kReplay}) {
        const auto page = (base + offset) & ~std::uintptr_t(4095);
        CHECK(VirtualAlloc(reinterpret_cast<void*>(page), 4096, MEM_COMMIT, PAGE_READWRITE) != nullptr);
    }

    Memory memory;
    memory.blocks.reserve(256);
    const auto manager = memory.Allocate(0x2000);
    const auto cars = memory.Allocate(0x1000);
    const auto modes = memory.Allocate(0x100);
    const auto mode = memory.Allocate(0x2E8);
    const auto modeIdRecord = memory.Allocate(0x28);
    const auto modeId = modeIdRecord + 8;
    const auto resources = memory.Allocate(0x64D800);
    const auto table = memory.Allocate(0x300);
    const auto menu = memory.Allocate(0x3000);
    const auto client = memory.Allocate(0x1000);
    const auto server = memory.Allocate(0x1000);

    Put(base + game::kParticipants, manager);
    Put(base + game::kCars, cars);
    Put(base + game::kModes, modes);
    Put(base + game::kResources, resources);
    Put(base + game::kClient, client);
    Put(base + game::kServer, server);
    Put<int>(modes + 0x50, 1);
    Put(resources + 0x64D780, table);
    Put(table + 0xC0, mode);
    Put<int>(table + 0xC0 + 8, 1);
    Put<std::uint32_t>(table + 0xC0 + 12, 0x676D6465);
    Put<int>(mode + 8, 1); // Core mode: racing.
    Put(mode + 0x2D0, modeId);
    Name(modeIdRecord, "bangerrace", memory);
    Put(menu, base + game::kMenuVtable);
    Put<unsigned char>(menu + 0x10DC, 0);
    Put<unsigned char>(menu + 0x10DF, 1);
    Put<int>(manager + 0x16C0, 3);
    Put<int>(manager + 0x1664, 12000);
    Put<std::uint32_t>(manager + 0x16C8, 7);

    std::array<std::uintptr_t, 3> infos{};
    for (int i = 0; i < kDrivers; ++i) {
        const auto record = manager + 0x200 + i * 0xD8;
        Put<unsigned char>(record, 255);
    }
    for (int i = 0; i < 3; ++i) {
        const auto record = manager + 0x200 + i * 0xD8;
        Put<unsigned char>(record, static_cast<unsigned char>(i));
        Put<unsigned char>(record + 1, 255);
        Name(record, i == 2 ? "A driver with a long name" : "Driver " + std::to_string(i), memory);
        Put<unsigned char>(record + 0x4A, 1);
        Put<unsigned char>(record + 0x4B, static_cast<unsigned char>(i));
        Put<float>(menu + 0x1128 + i * 0x20, 0.75f);

        const auto holder = memory.Allocate(0x40);
        // Car positions are at a large offset; reserve and commit only the required page.
        auto* car = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x2000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        CHECK(car != nullptr);
        const auto carAddress = reinterpret_cast<std::uintptr_t>(car);
        Put<std::array<float, 3>>(carAddress + 0xF80, {static_cast<float>(i * 3), static_cast<float>(i * 4), 0.0f});
        infos[i] = memory.Allocate(0x400);
        Put(holder, carAddress);
        Put(holder + 0x28, infos[i]);
        Put(cars + 0x208 + i * 0x48, holder);
    }

    Snapshot s;
    CHECK(game::ReadRace(base, menu, s));
    CHECK(s.active && !s.online && s.local == 0 && s.raceId == 7 && s.time == 12000);
    CHECK(s.drivers[0].name == "Driver 0");
    CHECK(s.drivers[2].name == "A driver with a long name");
    CHECK(s.drivers[1].position == 2 && s.drivers[1].health == 0.75f);
    CHECK(s.drivers[1].distance == 5.0f);
    CHECK(!s.drivers[3].present);

    struct ModeCase {
        const char* identifier;
        int core;
        int expected;
        bool racing;
    };
    const ModeCase modeCases[] = {
        {"bangerrace", 1, 0, true},
        {"deathmatch", 2, 1, false},
        {"demolitionderby", 2, 3, false},
        {"gauntlet", 1, 6, true},
        {"lastmanstanding", 2, 2, false},
        {"qc_bangerracing", 1, 0, true},
        {"qc_deathmatch", 2, 1, false},
        {"qc_demolitionderby", 2, 3, false},
        {"qc_folkracing", 1, 7, true},
        {"qc_gauntlet", 1, 6, true},
        {"qc_lastmanstanding", 2, 2, false},
        {"qc_suiciderace", 1, 4, true},
        {"qc_timetrial", 1, 8, true},
        {"qc_waypointrace", 1, 5, true},
        {"suiciderace", 1, 4, true},
        {"waypointrace", 1, 5, true},
        {"folkrace", 1, 7, true},
        {"timetrial", 1, 8, true},
        {"teamderby", 2, 9, false},
        {"teamdeathmatch", 2, 10, false},
        {"", 0, -1, false},
        {"unknown", 1, -1, false},
        {"bangerrace", 2, -1, false},
    };
    for (const auto& test : modeCases) {
        std::memset(reinterpret_cast<void*>(modeId), 0, 0x20);
        Name(modeIdRecord, test.identifier, memory);
        Put<int>(mode + 8, test.core);
        for (int online = 0; online < 2; ++online) {
            Put<int>(client + 0x3C8, online ? 5 : 0);
            CHECK(game::ReadRace(base, menu, s) && s.active);
            CHECK(s.mode == test.expected && s.online == (online != 0));
            CHECK(s.teams == (test.expected == 6));
            Tracker tracker;
            std::string error;
            CHECK(tracker.AddManual("Driver 1", error));
            tracker.Update(s);
            CHECK(tracker.Race().active == test.racing);
            CHECK(tracker.Mask() == (test.racing ? 2u : 0u));
        }
    }
    Put<int>(client + 0x3C8, 0);
    Put<int>(mode + 8, 1);
    Name(modeIdRecord, "bangerrace", memory);
    {
        Config config;
        config.banger = false;
        CHECK(game::ReadRace(base, menu, s));
        Tracker tracker(config);
        tracker.Update(s);
        CHECK(!tracker.Race().active);
    }
    Put<std::uintptr_t>(mode + 0x2D0, 0);
    CHECK(game::ReadRace(base, menu, s) && !s.active);
    Put(mode + 0x2D0, modeId);
    CHECK(game::ReadRace(base, menu, s) && s.active && s.mode == 0);

    Put<int>(client + 0x3C8, 5);
    CHECK(game::ReadRace(base, menu, s) && s.online);
    CHECK(game::IsRemoteClient(base));
    Put<int>(server + 0x108, 1);
    CHECK(game::ReadRace(base, menu, s) && s.online);
    CHECK(!game::IsRemoteClient(base));
    Put<int>(server + 0x108, 0);
    Put<int>(client + 0x3C8, 0);

    // The game marks the primary player's HUD with 1 at +0x10DE.
    Put<unsigned char>(menu + 0x10DE, 1);
    Put<unsigned char>(infos[1] + 0x2DB, 1);
    CHECK(game::ReadRace(base, menu, s) && s.active && !s.limited);
    CHECK(s.drivers[1].visible && !s.drivers[2].visible);
    for (int online = 0; online < 2; ++online) {
        Put<int>(client + 0x3C8, online ? 5 : 0);
        CHECK(game::ReadRace(base, menu, s) && s.active && s.online == (online != 0));
        {
            Tracker tracker;
            std::string error;
            CHECK(tracker.AddManual("Driver 1", error));
            CHECK(tracker.AddManual("A driver with a long name", error));
            tracker.Update(s);
            CHECK(tracker.Displayable());
            CHECK(tracker.Mask() == 2u);
            CHECK(tracker.Adjacent(1) == 1);
            CHECK(!tracker.TakeNotices().empty());
        }
        {
            Config config;
            config.automaticLimit = 3;
            Tracker tracker(config);
            tracker.Update(s);
            tracker.Record({1, 0, 4.5f, false, true});
            CHECK(tracker.Rivals().size() == 1);
            CHECK(tracker.Mask() == 2u);
            tracker.Record({2, 0, 3.0f, false, true});
            CHECK(tracker.Rivals().size() == 2);
            CHECK(tracker.Mask() == 2u); // The overhead marker waits for the car to be in view.
            CHECK(tracker.MinimapMask() == 6u && tracker.Results().rivals.size() == 2);
        }
        Put<unsigned char>(infos[2] + 0x2DB, 1);
        CHECK(game::ReadRace(base, menu, s) && s.drivers[2].visible);
        Put<unsigned char>(infos[2] + 0x2DB, 0);
    }
    Put<int>(client + 0x3C8, 0);
    Put<unsigned char>(menu + 0x10DF, 0);
    CHECK(game::ReadRace(base, menu, s) && s.hidden);
    Put<unsigned char>(menu + 0x10DF, 1);
    Put<unsigned char>(menu + 0x10DE, 0);
    CHECK(game::ReadRace(base, menu, s) && !s.limited && s.drivers[2].visible);

    const auto replay = memory.Allocate(0x300);
    Put(base + game::kReplay, replay);
    Put<int>(replay + 0x1D0, 1);
    CHECK(game::ReadRace(base, menu, s) && s.replay && !s.active);
    Put<int>(replay + 0x1D0, 0);

    Put<unsigned char>(menu + 0x10DC, 255);
    CHECK(game::ReadRace(base, menu, s) && !s.active);
    Put<unsigned char>(menu + 0x10DC, 0);
    {
        const auto post = memory.Allocate(0x1C8);
        CHECK(game::ReadPostRace(base, post) == game::PostRaceStage::None);
        Put(post, base + game::kPostRaceVtable);
        CHECK(game::ReadPostRace(base, post) == game::PostRaceStage::Other);
        Put<int>(manager + 0x16C0, 5);
        CHECK(game::ReadPostRace(base, post) == game::PostRaceStage::Waiting);
        Put<int>(client + 0x3C8, 5);
        CHECK(game::ReadPostRace(base, post) == game::PostRaceStage::Other);
        Put<int>(client + 0x3C8, 0);
        Put<unsigned char>(post + 0xA8, 1);
        CHECK(game::ReadPostRace(base, post) == game::PostRaceStage::Other);
        Put<unsigned char>(post + 0x1C3, 1);
        CHECK(game::ReadPostRace(base, post) == game::PostRaceStage::Rewards);
        Put<unsigned char>(post + 0x134, 1);
        Put<int>(post + 0x130, 4);
        CHECK(game::ReadPostRace(base, post) == game::PostRaceStage::Rewards);

        RaceResult result;
        result.session = manager;
        result.raceId = 7;
        result.local = 0;
        RivalResult rival;
        rival.index = 2;
        rival.name = "A driver with a long name";
        result.rivals.push_back(rival);
        const auto record = manager + 0x200 + 2 * 0xD8;
        Put<unsigned char>(record + 0x4A, 3);
        Put<unsigned char>(record + 0x4B, 5);
        game::RefreshResults(base, result);
        CHECK(result.position == 1 && result.rivals[0].position == 6 && result.rivals[0].status == Status::Wrecked);
        result.raceId = 8;
        Put<unsigned char>(record + 0x4B, 1);
        game::RefreshResults(base, result);
        CHECK(result.rivals[0].position == 6);
    }
    Put<int>(manager + 0x16C0, 0);
    CHECK(game::ReadRace(base, menu, s) && !s.active);

    const auto collision = memory.Allocate(0x40);
    Put<unsigned char>(collision, 1);
    Put<unsigned char>(collision + 1, 0);
    Put<int>(collision + 0x10, 10);
    Put<float>(collision + 0x20, 4.5f);
    Put<float>(collision + 0x24, 1.5f);
    Put<float>(collision + 0x30, 8.0f);
    Put<float>(collision + 0x34, 1.0f);
    auto hits = game::DecodeCollision(collision);
    CHECK(hits.size() == 1 && hits[0].attacker == 1 && hits[0].victim == 0 && hits[0].weight == 4.5f);
    CHECK(hits[0].damageKind == DamageKind::Exact && hits[0].damage == 4.5f);
    auto contact = game::DecodeContactDamage(collision);
    CHECK(contact.size() == 1 && contact[0].attacker == 0 && contact[0].damage == 1.5f && !contact[0].count);
    Put<float>(collision + 0x34, 3.0f);
    hits = game::DecodeCollision(collision);
    CHECK(hits.size() == 2 && hits[1].attacker == 0 && hits[1].victim == 1);
    CHECK(game::DecodeContactDamage(collision).empty());

    const auto scoring = memory.Allocate(0x18);
    Put<int>(scoring, 1);
    Put<int>(scoring + 4, 2);
    Put<unsigned char>(scoring + 12, 2);
    Put<unsigned char>(scoring + 13, 0);
    Hit hit;
    CHECK(game::DecodeScoring(scoring, hit));
    CHECK(hit.attacker == 2 && hit.victim == 0 && hit.weight == 3 && !hit.wreck);
    CHECK(hit.damageKind == DamageKind::Credit);
    Put<int>(scoring, 7);
    CHECK(game::DecodeScoring(scoring, hit) && hit.wreck);
    Put<int>(scoring, 25);
    CHECK(!game::DecodeScoring(scoring, hit));
    Put<int>(scoring, 0);
    Put<unsigned char>(scoring + 13, 2);
    CHECK(!game::DecodeScoring(scoring, hit));

    CHECK(game::ChooseMarker(1, 4) == 4);
    game::markerContext = {};
    game::markerContext.active = true;
    game::markerContext.mask = (1u << 1) | (1u << 3);
    int value = game::ChooseMarker(0, 4);
    CHECK(value == 4);
    value = game::ChooseMarker(1, value);
    CHECK(value == 1);
    value = game::ChooseMarker(2, value);
    CHECK(value == 4);
    value = game::ChooseMarker(3, value);
    CHECK(value == 3);
    value = game::ChooseMarker(4, value);
    CHECK(value == 4);
    game::markerContext = {};
    game::markerContext.active = true;
    game::markerContext.mask = 1u << 0;
    CHECK(game::ChooseMarker(0, -1) == 0);
    CHECK(game::ChooseMarker(1, 0) == -1);

    game::minimapContext.menu = 0x1000;
    game::minimapContext.mask = (1u << 0) | (1u << 2);
    int rival = game::ChooseMinimapRival(0x1000, 0, 0x1FF);
    CHECK(rival == 0);
    rival = game::ChooseMinimapRival(0x1000, 1, rival);
    CHECK(rival == 0xFF);
    rival = game::ChooseMinimapRival(0x1000, 2, rival);
    CHECK(rival == 2);
    rival = game::ChooseMinimapRival(0x1000, 3, rival);
    CHECK(rival == 0xFF);
    CHECK(game::ChooseMinimapRival(0x2000, 0, 5) == 5); // Other HUDs are left alone.
    CHECK(game::ChooseMinimapRival(0x2000, 2, 5) == 5);

    std::printf("%d game checks passed.\n", checks);
    return 0;
}
