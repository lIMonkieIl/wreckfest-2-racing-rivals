#pragma once
namespace ms {

// Claims the per-process Mod Settings host role and hooks the game's Settings screen.
// Only the first caller in a process becomes the host.
bool StartGameHost();

// Same as StartGameHost, with the two modules given. Used by the tests.
bool StartGameHostFor(void* exe, void* noesis);

// Whether a compatible host is running in this process and could attach to the Settings screen.
bool GameHostAvailable();

// Whether the host is waiting for the player to press a key for a binding.
bool GameHostCapturingKey();

} // namespace ms
