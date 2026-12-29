#pragma once
#include <atomic>
#include <cstdint>
#include "core.h"

namespace rivals::game {

constexpr std::uint32_t kTimestamp = 0x6B23FEE6;
constexpr std::uint32_t kImageSize = 0x055BE000;

constexpr std::uintptr_t kHudUpdate = 0x73CB50;
constexpr std::uintptr_t kTagUpdate = 0x75D440;
constexpr std::uintptr_t kTagCall = 0x75DD5F;
constexpr std::uintptr_t kLookup = 0x0E8C90;
constexpr std::uintptr_t kMinimapCall = 0x7664DC;
constexpr std::uintptr_t kCollision = 0x0EE770;
constexpr std::uintptr_t kScoring = 0x0E8070;
constexpr std::uintptr_t kCarUpdate = 0x170340;
constexpr std::uintptr_t kWreckFeed = 0x0E87A0;

constexpr std::uintptr_t kParticipants = 0x1BA2828;
constexpr std::uintptr_t kCars = 0x1BA29B0;
constexpr std::uintptr_t kModes = 0x1BA29A0;
constexpr std::uintptr_t kResources = 0x1AA2400;
constexpr std::uintptr_t kClient = 0x1BA2838;
constexpr std::uintptr_t kServer = 0x1BA2840;
constexpr std::uintptr_t kReplay = 0x1BA29C8;
constexpr std::uintptr_t kMenuVtable = 0x12BC4F8;

// Per-frame updates of the main menu and post-race screens.
constexpr std::uintptr_t kMainMenuUpdate = 0x84AC20;
constexpr std::uintptr_t kMainMenuVtable = 0x12D4268;
constexpr std::uintptr_t kPostRaceUpdate = 0x820810;
constexpr std::uintptr_t kPostRaceVtable = 0x12BD328;

enum class PostRaceStage {
    None,    // No post-race screen.
    Other,   // Post-race screen without rewards, such as online or before the race ends.
    Waiting, // The race is over and the rewards are about to appear.
    Rewards, // The game's rewards are on screen.
};

bool Supported(std::uintptr_t base);
bool VerifyCode(std::uintptr_t base);
bool VerifyMenuCode(std::uintptr_t base); // Optional screen detection.
bool VerifyMinimapCode(std::uintptr_t base); // Optional minimap markers.
bool VerifyClientCode(std::uintptr_t base); // Optional hit detection for online clients.
PostRaceStage ReadPostRace(std::uintptr_t base, std::uintptr_t vm);
// Refreshes positions and statuses from the participant list after the HUD stops updating.
void RefreshResults(std::uintptr_t base, RaceResult& result);
bool IsReplay(std::uintptr_t base);
bool IsRemoteClient(std::uintptr_t base);

// Returns false for a transient read failure; the caller should keep its previous state.
bool ReadRace(std::uintptr_t base, std::uintptr_t menu, Snapshot& out);

std::vector<Hit> DecodeCollision(std::uintptr_t event);
// Glancing contacts that cause damage without counting as hits for rival selection.
std::vector<Hit> DecodeContactDamage(std::uintptr_t event);
bool DecodeScoring(std::uintptr_t event, Hit& hit);
// Contacts between this car and another car that involve the local driver.
std::vector<Contact> ReadContacts(std::uintptr_t base, std::uintptr_t car, int local);
bool DecodeWreck(std::uintptr_t type, std::uintptr_t attacker, std::uintptr_t victim, Hit& hit);

struct MarkerContext {
    bool active = false;
    bool captured = false;
    int original = -1;
    std::uint32_t mask = 0;
};
extern thread_local MarkerContext markerContext;
int ChooseMarker(int current, int previous);

// The HUD whose minimap shows rivals, and the drivers to mark on it.
struct MinimapContext {
    std::atomic<std::uintptr_t> menu{0};
    std::atomic<std::uint32_t> mask{0};
};
extern MinimapContext minimapContext;
// Called for each car in order while the game draws its minimap.
int ChooseMinimapRival(std::uintptr_t menu, int index, int previous);

} // namespace rivals::game
