#include "renderer.h"

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>
#include <mutex>

#include "MinHook.h"
#include "imgui.h"
#include "imgui_impl_dx12.h"
#include "mod_hook_lock.h"
#include "platform.h"

namespace rivals {
namespace {
using Microsoft::WRL::ComPtr;

// Associates a swap chain with the command queue used to create it.
const GUID kQueueKey = {0x6f3c2a71, 0x8b14, 0x4c55, {0x91, 0x2e, 0x52, 0x48, 0x55, 0x44, 0x01, 0x01}};

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using ResizeFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using Resize1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT,
                                               const UINT*, IUnknown* const*);
using ExecuteFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
using CreateSwapFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateHwndFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                 const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);

PresentFn originalPresent = nullptr;
Present1Fn originalPresent1 = nullptr;
ResizeFn originalResize = nullptr;
Resize1Fn originalResize1 = nullptr;
ExecuteFn originalExecute = nullptr;
CreateSwapFn originalCreateSwap = nullptr;
CreateHwndFn originalCreateHwnd = nullptr;

std::recursive_mutex mutex;
DrawCallback drawCallback;
#ifdef RACINGRIVALS_TEST_BUILD
bool captureRequested = false;
std::filesystem::path testFont;
std::vector<unsigned char> captured;
unsigned capturedWidth = 0, capturedHeight = 0;
#else
constexpr bool captureRequested = false;
#endif
ComPtr<ID3D12CommandQueue> observedQueue;
std::atomic<bool> queueObserved{false};
thread_local bool internalSubmit = false;

struct Frame {
    ComPtr<ID3D12CommandAllocator> allocator;
    UINT64 fenceValue = 0;
};

struct State {
    IDXGISwapChain* swapchain = nullptr; // Not retained, so the game can destroy it.
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12DescriptorHeap> rtv;
    ComPtr<ID3D12DescriptorHeap> srv;
    ComPtr<ID3D12GraphicsCommandList> commands;
    ComPtr<ID3D12Fence> fence;
    HANDLE event = nullptr;
    UINT64 fenceValue = 0;
    std::array<Frame, 3> frames;
    ComPtr<ID3D12Resource> pendingReadback;
    unsigned frameIndex = 0;
    std::array<UINT64, 3> drawFences{};
    unsigned drawIndex = 0;
    ImGuiContext* imgui = nullptr;
    bool backend = false;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    double lastPresent = 0;
    bool failed = false;
    Fonts fonts;
    int cursorRect = -1;
    int cursorWidth = 0, cursorHeight = 0;
    int cursorHotspotX = 0, cursorHotspotY = 0;
};
// The plugin remains loaded until process exit.
State* state = nullptr;

void** VTable(void* object) { return *reinterpret_cast<void***>(object); }

bool Wait(UINT64 value) {
    auto& s = *state;
    if (!s.fence || s.fence->GetCompletedValue() >= value) return true;
    if (FAILED(s.fence->SetEventOnCompletion(value, s.event))) return false;
    const ULONGLONG start = GetTickCount64();
    while (s.fence->GetCompletedValue() < value) {
        const ULONGLONG elapsed = GetTickCount64() - start;
        if (elapsed >= 2000) return false;
        if (WaitForSingleObject(s.event, static_cast<DWORD>(2000 - elapsed)) != WAIT_OBJECT_0)
            return s.fence->GetCompletedValue() >= value;
    }
    return true;
}

bool ReleaseState() {
    if (!state) return true;
    auto& s = *state;
    if (!Wait(s.fenceValue)) {
        Log("Timed out waiting for the graphics device.");
        s.failed = true;
        return false;
    }
    if (s.imgui) {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(s.imgui);
        if (s.backend) ImGui_ImplDX12_Shutdown();
        ImGui::DestroyContext(s.imgui);
        ImGui::SetCurrentContext(previous == s.imgui ? nullptr : previous);
    }
    if (s.event) CloseHandle(s.event);
    delete state;
    state = new State;
    return true;
}

void Associate(IUnknown* device, IDXGISwapChain* swapchain) {
    if (!device || !swapchain) return;
    ComPtr<ID3D12CommandQueue> queue;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&queue))))
        swapchain->SetPrivateDataInterface(kQueueKey, queue.Get());
}

ComPtr<ID3D12CommandQueue> QueueFor(IDXGISwapChain* swapchain) {
    ComPtr<ID3D12CommandQueue> queue;
    UINT size = sizeof(ID3D12CommandQueue*);
    ID3D12CommandQueue* stored = nullptr;
    if (SUCCEEDED(swapchain->GetPrivateData(kQueueKey, &size, &stored)) && stored) {
        queue.Attach(stored);
        return queue;
    }
    if (SUCCEEDED(swapchain->GetDevice(IID_PPV_ARGS(&queue))) && queue) return queue;
    return observedQueue;
}

bool LoadGameCursor(ImGuiIO& io, const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;
    const auto length = file.tellg();
    if (length < 22 || length > 4 * 1024 * 1024) return false;
    std::vector<unsigned char> bytes(static_cast<std::size_t>(length));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        return false;
    auto read16 = [&](std::size_t o) {
        std::uint16_t v = 0;
        std::memcpy(&v, bytes.data() + o, sizeof(v));
        return v;
    };
    auto read32 = [&](std::size_t o) {
        std::uint32_t v = 0;
        std::memcpy(&v, bytes.data() + o, sizeof(v));
        return v;
    };
    if (read16(0) != 0 || read16(2) != 2) return false;
    const unsigned count = read16(4);
    if (6 + static_cast<std::size_t>(count) * 16 > bytes.size()) return false;

    for (unsigned i = 0; i < count; ++i) {
        const std::size_t entry = 6 + static_cast<std::size_t>(i) * 16;
        const std::size_t size = read32(entry + 8);
        const std::size_t offset = read32(entry + 12);
        if (size < 40 || offset > bytes.size() || size > bytes.size() - offset) continue;
        const std::uint32_t header = read32(offset);
        const auto width = static_cast<std::int32_t>(read32(offset + 4));
        const auto doubleHeight = static_cast<std::int32_t>(read32(offset + 8));
        const unsigned bits = read16(offset + 14);
        if (header < 40 || header > size || width <= 0 || width > 256 ||
            doubleHeight <= 0 || doubleHeight > 512 || doubleHeight % 2 != 0 ||
            bits != 32 || read32(offset + 16) != 0) continue;
        const int height = doubleHeight / 2;
        const std::size_t pixelBytes = static_cast<std::size_t>(width) * height * 4;
        if (header + pixelBytes > size) continue;
        const int hotX = read16(entry + 4), hotY = read16(entry + 6);
        if (hotX >= width || hotY >= height) continue;

        std::vector<ImU32> cursor(static_cast<std::size_t>(width) * height);
        bool hasAlpha = false;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const std::size_t p = offset + header +
                    (static_cast<std::size_t>(height - 1 - y) * width + x) * 4;
                cursor[static_cast<std::size_t>(y) * width + x] =
                    IM_COL32(bytes[p + 2], bytes[p + 1], bytes[p], bytes[p + 3]);
                hasAlpha = hasAlpha || bytes[p + 3] != 0;
            }
        }
        if (!hasAlpha) {
            const std::size_t mask = offset + header + pixelBytes;
            const std::size_t stride = ((static_cast<std::size_t>(width) + 31) / 32) * 4;
            if (header + pixelBytes + stride * height > size) continue;
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    const bool transparent =
                        (bytes[mask + static_cast<std::size_t>(height - 1 - y) * stride + x / 8] &
                         (0x80 >> (x % 8))) != 0;
                    ImU32& pixel = cursor[static_cast<std::size_t>(y) * width + x];
                    pixel = (pixel & ~IM_COL32_A_MASK) | (transparent ? 0 : IM_COL32_A_MASK);
                }
            }
        }

        auto& s = *state;
        s.cursorRect = io.Fonts->AddCustomRectRegular(width, height);
        unsigned char* atlas = nullptr;
        int atlasWidth = 0, atlasHeight = 0;
        io.Fonts->TexPixelsUseColors = true;
        io.Fonts->GetTexDataAsRGBA32(&atlas, &atlasWidth, &atlasHeight);
        const ImFontAtlasCustomRect* rect = io.Fonts->GetCustomRectByIndex(s.cursorRect);
        if (!atlas || !rect->IsPacked()) {
            s.cursorRect = -1;
            return false;
        }
        for (int y = 0; y < height; ++y) {
            std::memcpy(atlas + (static_cast<std::size_t>(rect->Y + y) * atlasWidth + rect->X) * 4,
                        cursor.data() + static_cast<std::size_t>(y) * width,
                        static_cast<std::size_t>(width) * 4);
        }
        s.cursorWidth = width;
        s.cursorHeight = height;
        s.cursorHotspotX = hotX;
        s.cursorHotspotY = hotY;
        return true;
    }
    return false;
}

bool Initialize(IDXGISwapChain3* swapchain, ID3D12Resource* buffer) {
    auto& s = *state;
    ComPtr<ID3D12Device> device;
    if (FAILED(buffer->GetDevice(IID_PPV_ARGS(&device)))) return false;
    auto queue = QueueFor(swapchain);
    if (!queue) return false;

    ComPtr<ID3D12Device> queueDevice;
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&queueDevice))) || queueDevice.Get() != device.Get())
        return false;

    s.failed = true; // Cleared only after successful initialization.
    s.swapchain = swapchain;
    s.device = device;
    s.queue = queue;
    s.format = buffer->GetDesc().Format;

    D3D12_DESCRIPTOR_HEAP_DESC desc{};
    desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    desc.NumDescriptors = static_cast<UINT>(s.frames.size());
    if (FAILED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&s.rtv)))) return false;
    desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    desc.NumDescriptors = 1;
    desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&s.srv)))) return false;

    for (auto& f : s.frames)
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&f.allocator))))
            return false;
    if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.frames[0].allocator.Get(),
                                         nullptr, IID_PPV_ARGS(&s.commands))))
        return false;
    if (FAILED(s.commands->Close())) return false;
    if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&s.fence)))) return false;
    s.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!s.event) return false;

    ImGuiContext* previous = ImGui::GetCurrentContext();
    s.imgui = ImGui::CreateContext();
    ImGui::SetCurrentContext(s.imgui);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;

    wchar_t windows[MAX_PATH]{};
    GetWindowsDirectoryW(windows, MAX_PATH);
    wchar_t executable[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
    const auto gameFont = std::filesystem::path(executable).parent_path() /
                          L"data" / L"gui" / L"font" / L"barlow_condensed_bold.ttf";
    auto font = gameFont;
    std::error_code ec;
#ifdef RACINGRIVALS_TEST_BUILD
    if (!testFont.empty()) font = testFont;
#endif
    if (!std::filesystem::exists(font, ec))
        font = std::filesystem::path(windows) / L"Fonts" / L"ARIALNB.TTF";
    if (!std::filesystem::exists(font, ec))
        font = std::filesystem::path(windows) / L"Fonts" / L"seguisb.ttf";
    if (!std::filesystem::exists(font, ec))
        font = std::filesystem::path(windows) / L"Fonts" / L"arialbd.ttf";
    auto load = [&](const std::filesystem::path& path, float size) -> ImFont* {
        if (!std::filesystem::exists(path, ec)) return nullptr;
        const auto utf8 = path.u8string();
        return io.Fonts->AddFontFromFileTTF(reinterpret_cast<const char*>(utf8.c_str()), size,
                                            nullptr, io.Fonts->GetGlyphRangesDefault());
    };
    s.fonts.hud = load(font, 20.0f);
    if (s.fonts.hud) {
        const auto directory = font.parent_path();
        auto sibling = [&](const wchar_t* name, float size) {
            ImFont* loaded = load(directory / name, size);
            return loaded ? loaded : load(font, size);
        };
        s.fonts.title = load(font, 44.0f);
        s.fonts.bold = sibling(L"barlow_bold.ttf", 32.0f);
        s.fonts.regular = sibling(L"barlow_medium.ttf", 24.0f);
    } else {
        s.fonts.hud = io.Fonts->AddFontDefault();
    }
    if (!s.fonts.title) s.fonts.title = s.fonts.hud;
    if (!s.fonts.bold) s.fonts.bold = s.fonts.hud;
    if (!s.fonts.regular) s.fonts.regular = s.fonts.hud;

    const auto cursorPath = std::filesystem::path(executable).parent_path() / L"data" / L"menu" / L"textures" / L"cursor.cur";
    if (LoadGameCursor(io, cursorPath))
        Log("Loaded Wreckfest 2 mouse cursor.");
    else
        Log("Could not load Wreckfest 2 mouse cursor; using the default cursor.");

    ImGui_ImplDX12_InitInfo info;
    info.Device = device.Get();
    info.CommandQueue = queue.Get();
    info.NumFramesInFlight = static_cast<int>(s.frames.size());
    info.RTVFormat = s.format;
    info.SrvDescriptorHeap = s.srv.Get();
    info.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* i, D3D12_CPU_DESCRIPTOR_HANDLE* cpu,
                                   D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
        *cpu = i->SrvDescriptorHeap->GetCPUDescriptorHandleForHeapStart();
        *gpu = i->SrvDescriptorHeap->GetGPUDescriptorHandleForHeapStart();
    };
    info.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE,
                                  D3D12_GPU_DESCRIPTOR_HANDLE) {};
    internalSubmit = true;
    s.backend = ImGui_ImplDX12_Init(&info);
    const bool objects = s.backend && ImGui_ImplDX12_CreateDeviceObjects();
    internalSubmit = false;
    ImGui::SetCurrentContext(previous);
    if (!objects) return false;

    s.failed = false;
    Log("Direct3D 12 renderer initialized, format %d.", static_cast<int>(s.format));
    return true;
}

enum class InputType { Position, Button, Wheel, Key, Character, Focus };
struct InputEvent {
    InputType type;
    float x = 0, y = 0;
    int key = 0;
    bool down = false;
};

std::mutex inputMutex;
std::vector<InputEvent> inputEvents;
std::atomic<bool> interactive{false}, keyboardCaptured{false};
std::atomic<bool> escapeSuppressed{false};
std::atomic<HWND> inputWindow{nullptr};
WNDPROC originalWindowProc = nullptr;
bool windowUnicode = true;
ImVec2 mousePosition{0, 0};
bool resetMouse = true;
#ifdef RACINGRIVALS_TEST_BUILD
std::atomic<bool> testInput{false};
#else
constexpr bool testInput = false;
#endif

using SetCursorPosFn = BOOL(WINAPI*)(int, int);
using ClipCursorFn = BOOL(WINAPI*)(const RECT*);
using SetCursorFn = HCURSOR(WINAPI*)(HCURSOR);
SetCursorPosFn originalSetCursorPos = nullptr;
ClipCursorFn originalClipCursor = nullptr;
SetCursorFn originalSetCursor = nullptr;

std::recursive_mutex cursorMutex;
std::atomic<bool> systemCursorHidden{false};
HCURSOR savedSystemCursor = nullptr;
std::atomic<bool> cursorMessagePending{false};

UINT CursorMessage() {
    static const UINT message = RegisterWindowMessageW(L"RacingRivals.UpdateCursor");
    return message;
}

HCURSOR ApplyCursor(HCURSOR cursor) {
    return originalSetCursor ? originalSetCursor(cursor) : SetCursor(cursor);
}

bool CursorInsideGame() {
    HWND window = inputWindow.load();
    if (!window || testInput) return false;
    HWND foreground = GetForegroundWindow();
    if (foreground != window && GetAncestor(foreground, GA_ROOT) != window) return false;
    POINT point{};
    RECT client{};
    if (!GetCursorPos(&point) || !GetClientRect(window, &client)) return false;
    if (!ScreenToClient(window, &point)) return false;
    return PtInRect(&client, point) != FALSE;
}

void UpdateSystemCursor() {
    std::lock_guard lock(cursorMutex);
    if (testInput) return;
    if (interactive && CursorInsideGame()) {
        if (!systemCursorHidden) {
            savedSystemCursor = GetCursor();
            systemCursorHidden = true;
        } else {
            HCURSOR current = GetCursor();
            if (current) savedSystemCursor = current;
        }
        ApplyCursor(nullptr);
    } else if (systemCursorHidden) {
        systemCursorHidden = false;
        // Restore only if nothing else has changed the cursor in the meantime.
        if (!GetCursor()) ApplyCursor(savedSystemCursor);
        savedSystemCursor = nullptr;
    }
}

HCURSOR WINAPI HookSetCursor(HCURSOR cursor) {
    std::lock_guard lock(cursorMutex);
    if (interactive && CursorInsideGame()) {
        if (!systemCursorHidden || cursor) savedSystemCursor = cursor;
        systemCursorHidden = true;
        return originalSetCursor(nullptr);
    }
    if (systemCursorHidden) {
        systemCursorHidden = false;
        savedSystemCursor = nullptr;
    }
    return originalSetCursor(cursor);
}

void RequestCursorUpdate(HWND window) {
    if (!window) return;
    if (GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId()) {
        UpdateSystemCursor();
    } else if (!cursorMessagePending.exchange(true)) {
        if (!PostMessageW(window, CursorMessage(), 0, 0)) cursorMessagePending = false;
    }
}

BOOL WINAPI HookSetCursorPos(int x, int y) {
    if (interactive) return TRUE;
    return originalSetCursorPos(x, y);
}
std::mutex clipMutex;
RECT savedClip{};
bool restoreClip = false;

BOOL WINAPI HookClipCursor(const RECT* rect) {
    std::lock_guard lock(clipMutex);
    if (interactive && rect) {
        savedClip = *rect;
        restoreClip = true;
        return TRUE;
    }
    if (interactive && !rect) restoreClip = false;
    return originalClipCursor(rect);
}

void ReleaseClip() {
    std::lock_guard lock(clipMutex);
    if (!restoreClip) return;
    restoreClip = false;
    HWND window = inputWindow.load();
    HWND foreground = GetForegroundWindow();
    if (!testInput && window && (foreground == window || GetAncestor(foreground, GA_ROOT) == window)) {
        if (originalClipCursor) originalClipCursor(&savedClip);
        else ClipCursor(&savedClip);
    }
}

void QueueInput(InputEvent event) {
    std::lock_guard lock(inputMutex);
    if (event.type == InputType::Position && !inputEvents.empty() &&
        inputEvents.back().type == InputType::Position) {
        inputEvents.back() = event;
        return;
    }
    if (inputEvents.size() < 1024) {
        inputEvents.push_back(event);
        return;
    }
    // Preserve button and key transitions when the queue fills with movement.
    auto position = std::find_if(inputEvents.begin(), inputEvents.end(),
        [](const InputEvent& e) { return e.type == InputType::Position; });
    if (position != inputEvents.end()) {
        inputEvents.erase(position);
        inputEvents.push_back(event);
    } else if (event.type == InputType::Focus ||
               ((event.type == InputType::Button || event.type == InputType::Key) && !event.down)) {
        inputEvents.erase(inputEvents.begin());
        inputEvents.push_back(event);
    }
}

ImGuiKey TranslateKey(WPARAM key) {
    if (key >= 'A' && key <= 'Z') return static_cast<ImGuiKey>(ImGuiKey_A + (key - 'A'));
    if (key >= '0' && key <= '9') return static_cast<ImGuiKey>(ImGuiKey_0 + (key - '0'));
    if (key >= VK_F1 && key <= VK_F12) return static_cast<ImGuiKey>(ImGuiKey_F1 + (key - VK_F1));
    switch (key) {
    case VK_TAB: return ImGuiKey_Tab;
    case VK_LEFT: return ImGuiKey_LeftArrow;
    case VK_RIGHT: return ImGuiKey_RightArrow;
    case VK_UP: return ImGuiKey_UpArrow;
    case VK_DOWN: return ImGuiKey_DownArrow;
    case VK_HOME: return ImGuiKey_Home;
    case VK_END: return ImGuiKey_End;
    case VK_DELETE: return ImGuiKey_Delete;
    case VK_BACK: return ImGuiKey_Backspace;
    case VK_SPACE: return ImGuiKey_Space;
    case VK_RETURN: return ImGuiKey_Enter;
    case VK_ESCAPE: return ImGuiKey_Escape;
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return ImGuiKey_LeftCtrl;
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return ImGuiKey_LeftShift;
    case VK_MENU: case VK_LMENU: case VK_RMENU: return ImGuiKey_LeftAlt;
    default: return ImGuiKey_None;
    }
}

LRESULT CallOriginal(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (!originalWindowProc) return DefWindowProcW(window, message, w, l);
    return windowUnicode ? CallWindowProcW(originalWindowProc, window, message, w, l)
                         : CallWindowProcA(originalWindowProc, window, message, w, l);
}

LRESULT CALLBACK HandleInputWindowProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == CursorMessage()) {
        cursorMessagePending = false;
        UpdateSystemCursor();
        return 0;
    }
    if (message == WM_KILLFOCUS) {
        escapeSuppressed = false;
        QueueInput({InputType::Focus, 0, 0, 0, false});
        return CallOriginal(window, message, w, l);
    }
    // The game reads raw keyboard input. Keep the Escape press that closes the
    // cursor from also opening the game's pause menu, including key repeats.
    if (message == WM_INPUT && (interactive || escapeSuppressed)) {
        RAWINPUT raw{};
        UINT size = sizeof(raw);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(l), RID_INPUT, &raw, &size,
                            sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1) &&
            raw.header.dwType == RIM_TYPEKEYBOARD && raw.data.keyboard.VKey == VK_ESCAPE) {
            if (raw.data.keyboard.Flags & RI_KEY_BREAK) {
                escapeSuppressed = false;
            } else {
                escapeSuppressed = true;
                return DefWindowProcW(window, message, w, l);
            }
        }
    }
    if (!interactive && escapeSuppressed &&
        (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && w == VK_ESCAPE)
        return 0;
    if ((message == WM_KEYUP || message == WM_SYSKEYUP) && w == VK_ESCAPE)
        escapeSuppressed = false;
    if (!interactive) return CallOriginal(window, message, w, l);

    switch (message) {
    case WM_MOUSEMOVE:
        QueueInput({InputType::Position, static_cast<float>(static_cast<short>(LOWORD(l))),
                    static_cast<float>(static_cast<short>(HIWORD(l)))});
        return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
        QueueInput({InputType::Position, static_cast<float>(static_cast<short>(LOWORD(l))),
                    static_cast<float>(static_cast<short>(HIWORD(l)))});
        QueueInput({InputType::Button, 0, 0, 0, true});
        return 0;
    case WM_LBUTTONUP:
        QueueInput({InputType::Position, static_cast<float>(static_cast<short>(LOWORD(l))),
                    static_cast<float>(static_cast<short>(HIWORD(l)))});
        QueueInput({InputType::Button, 0, 0, 0, false});
        return 0;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK:
        QueueInput({InputType::Button, 0, 0, 1, true});
        return 0;
    case WM_RBUTTONUP:
        QueueInput({InputType::Button, 0, 0, 1, false});
        return 0;
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK:
        QueueInput({InputType::Button, 0, 0, 2, true});
        return 0;
    case WM_MBUTTONUP:
        QueueInput({InputType::Button, 0, 0, 2, false});
        return 0;
    case WM_XBUTTONDOWN: case WM_XBUTTONUP: case WM_XBUTTONDBLCLK:
        return TRUE;
    case WM_MOUSEWHEEL:
        QueueInput({InputType::Wheel, 0, static_cast<float>(GET_WHEEL_DELTA_WPARAM(w)) / WHEEL_DELTA});
        return 0;
    case WM_MOUSEHWHEEL:
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            if (!testInput) UpdateSystemCursor();
            return TRUE;
        }
        break;
    case WM_INPUT: {
        RAWINPUT raw{};
        UINT size = sizeof(raw);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(l), RID_INPUT, &raw, &size,
                            sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1)) {
            if (raw.header.dwType == RIM_TYPEMOUSE) {
                return DefWindowProcW(window, message, w, l);
            }
            if (raw.header.dwType == RIM_TYPEKEYBOARD && keyboardCaptured)
                return DefWindowProcW(window, message, w, l);
        }
        break;
    }
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
    case WM_KEYUP: case WM_SYSKEYUP: {
        const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
        if (w == VK_CONTROL || w == VK_LCONTROL || w == VK_RCONTROL)
            QueueInput({InputType::Key, 0, 0, ImGuiMod_Ctrl, down});
        if (w == VK_SHIFT || w == VK_LSHIFT || w == VK_RSHIFT)
            QueueInput({InputType::Key, 0, 0, ImGuiMod_Shift, down});
        if (w == VK_MENU || w == VK_LMENU || w == VK_RMENU)
            QueueInput({InputType::Key, 0, 0, ImGuiMod_Alt, down});
        const ImGuiKey key = TranslateKey(w);
        if (key != ImGuiKey_None) QueueInput({InputType::Key, 0, 0, key, down});
        if (message == WM_SYSKEYDOWN && w == VK_F4) break;
        // Let the game see key releases so that a held driving key does not stick.
        if (w == VK_ESCAPE && down) escapeSuppressed = true;
        if ((keyboardCaptured || w == VK_ESCAPE) && down) return 0;
        break;
    }
    case WM_CHAR:
        QueueInput({InputType::Character, 0, 0, static_cast<int>(w)});
        if (keyboardCaptured || w == 27) return 0;
        break;
    case WM_SYSCHAR:
        if (keyboardCaptured) return 0;
        break;
    }
    return CallOriginal(window, message, w, l);
}

unsigned gameMouseButtons = 0;

LRESULT CALLBACK InputWindowProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    unsigned bit = 0;
    bool release = false;
    switch (message) {
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: bit = 1; break;
    case WM_LBUTTONUP: bit = 1; release = true; break;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: bit = 2; break;
    case WM_RBUTTONUP: bit = 2; release = true; break;
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: bit = 4; break;
    case WM_MBUTTONUP: bit = 4; release = true; break;
    case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK:
        bit = HIWORD(w) == XBUTTON1 ? 8 : 16; break;
    case WM_XBUTTONUP:
        bit = HIWORD(w) == XBUTTON1 ? 8 : 16; release = true; break;
    case WM_KILLFOCUS:
        gameMouseButtons = 0;
        break;
    }
    const bool capturing = interactive.load();
    const bool forward = bit && release && capturing && (gameMouseButtons & bit);
    if (bit) {
        if (release) gameMouseButtons &= ~bit;
        else if (!capturing) gameMouseButtons |= bit;
    }
    const LRESULT result = HandleInputWindowProc(window, message, w, l);
    // Release a button in the game if its press happened before cursor mode began.
    if (forward) return CallOriginal(window, message, w, l);
    return result;
}

void AttachInput(HWND window) {
    if (!window || inputWindow == window) return;
    HWND previous = inputWindow.load();
    if (previous && IsWindow(previous)) {
        const auto current = windowUnicode ? GetWindowLongPtrW(previous, GWLP_WNDPROC)
                                           : GetWindowLongPtrA(previous, GWLP_WNDPROC);
        if (current == reinterpret_cast<LONG_PTR>(InputWindowProc)) {
            if (windowUnicode) SetWindowLongPtrW(previous, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(originalWindowProc));
            else SetWindowLongPtrA(previous, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(originalWindowProc));
        }
    }
    windowUnicode = IsWindowUnicode(window) != FALSE;
    // Store the current procedure before the window can send messages to ours.
    const LONG_PTR existing = windowUnicode ? GetWindowLongPtrW(window, GWLP_WNDPROC)
                                            : GetWindowLongPtrA(window, GWLP_WNDPROC);
    if (existing) originalWindowProc = reinterpret_cast<WNDPROC>(existing);
    const LONG_PTR old = windowUnicode
        ? SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(InputWindowProc))
        : SetWindowLongPtrA(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(InputWindowProc));
    if (old) {
        originalWindowProc = reinterpret_cast<WNDPROC>(old);
        inputWindow = window;
    } else {
        Log("Could not attach input controls to the game window.");
    }
}

void DetachInput() {
    if (interactive.exchange(false)) ReleaseClip();
    if (!testInput) {
        std::lock_guard lock(cursorMutex);
        if (systemCursorHidden) {
            systemCursorHidden = false;
            if (!GetCursor()) ApplyCursor(savedSystemCursor);
            savedSystemCursor = nullptr;
        }
    }
    keyboardCaptured = false;
    escapeSuppressed = false;
    HWND window = inputWindow.exchange(nullptr);
    if (!window || !IsWindow(window) || !originalWindowProc) return;
    const auto current = windowUnicode ? GetWindowLongPtrW(window, GWLP_WNDPROC)
                                       : GetWindowLongPtrA(window, GWLP_WNDPROC);
    if (current == reinterpret_cast<LONG_PTR>(InputWindowProc)) {
        if (windowUnicode) SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(originalWindowProc));
        else SetWindowLongPtrA(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(originalWindowProc));
    }
}

void FeedInput(ImGuiIO& io, HWND window) {
    std::vector<InputEvent> events;
    {
        std::lock_guard lock(inputMutex);
        events.swap(inputEvents);
    }
    RECT client{};
    if (window) GetClientRect(window, &client);
    const float cw = static_cast<float>(client.right - client.left);
    const float ch = static_cast<float>(client.bottom - client.top);
    const float sx = cw > 0 ? io.DisplaySize.x / cw : 1;
    const float sy = ch > 0 ? io.DisplaySize.y / ch : 1;

    auto setPosition = [&](float x, float y) {
        mousePosition = ImVec2(x * sx, y * sy);
        io.AddMousePosEvent(mousePosition.x, mousePosition.y);
    };
    auto readSystemCursor = [&]() {
        POINT point{};
        if (testInput) return false;
        if (!window || !GetCursorPos(&point) || !ScreenToClient(window, &point)) {
            return false;
        }
        setPosition(static_cast<float>(point.x), static_cast<float>(point.y));
        return true;
    };

    if (resetMouse) {
        resetMouse = false;
        mousePosition = ImVec2(io.DisplaySize.x / 2, io.DisplaySize.y / 2);
        io.ClearInputKeys();
        io.ClearInputMouse();
        if (!readSystemCursor()) io.AddMousePosEvent(mousePosition.x, mousePosition.y);
    }
    for (const auto& e : events) {
        switch (e.type) {
        case InputType::Position:
            setPosition(e.x, e.y);
            break;
        case InputType::Button:
            io.AddMousePosEvent(mousePosition.x, mousePosition.y);
            io.AddMouseButtonEvent(e.key, e.down);
            break;
        case InputType::Wheel:
            io.AddMouseWheelEvent(0, e.y);
            break;
        case InputType::Key:
            io.AddKeyEvent(static_cast<ImGuiKey>(e.key), e.down);
            break;
        case InputType::Character:
            io.AddInputCharacterUTF16(static_cast<ImWchar16>(e.key));
            break;
        case InputType::Focus:
            io.ClearInputKeys();
            io.ClearInputMouse();
            break;
        }
    }
    // Draw and click using the same position as the Windows cursor.
    if (interactive) readSystemCursor();
    io.MouseDrawCursor = interactive.load() && !(state && state->cursorRect >= 0) &&
                         (testInput || CursorInsideGame());
    if (!testInput && (interactive || systemCursorHidden)) RequestCursorUpdate(window);
}

void Render(IDXGISwapChain* base, UINT flags) {
    if (flags & DXGI_PRESENT_TEST) return;
    std::lock_guard lock(mutex);
    if (!state || !drawCallback) return;

    ComPtr<IDXGISwapChain3> swapchain;
    if (FAILED(base->QueryInterface(IID_PPV_ARGS(&swapchain)))) return;
    ComPtr<ID3D12Resource> buffer;
    if (FAILED(swapchain->GetBuffer(swapchain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer))))
        return; // Not a Direct3D 12 swap chain.

    const double now = Now();
    if (state->swapchain && state->swapchain != swapchain.Get()) {
        if (now - state->lastPresent < 1.0) return;
        if (!ReleaseState()) return;
    }
    if (state->swapchain && state->format != buffer->GetDesc().Format) {
        if (!ReleaseState()) return;
    }
    if (!state->swapchain) {
        if (!QueueFor(swapchain.Get())) return;
        if (!Initialize(swapchain.Get(), buffer.Get())) {
            state->swapchain = swapchain.Get();
            state->failed = true;
            SetRendererInput(false, false);
            ComPtr<ID3D12Device> device;
            HRESULT reason = E_FAIL;
            if (SUCCEEDED(buffer->GetDevice(IID_PPV_ARGS(&device))))
                reason = device->GetDeviceRemovedReason();
            Log("Direct3D 12 renderer initialization failed. Graphics device status: 0x%08lX.",
                static_cast<unsigned long>(reason));
            return;
        }
    }
    auto& s = *state;
    s.lastPresent = now;
    if (s.failed) {
        SetRendererInput(false, false);
        return;
    }

    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swapchain->GetDesc(&desc))) return;
    const auto bd = buffer->GetDesc();
    if (!bd.Width || !bd.Height) return;

    // Advance only when a frame is submitted, so empty frames do not skip synchronization.
    const unsigned index = s.frameIndex % static_cast<unsigned>(s.frames.size());
    Frame& frame = s.frames[index];
    if (!Wait(frame.fenceValue)) {
        s.failed = true;
        SetRendererInput(false, false);
        Log("Graphics synchronization failed; rendering disabled.");
        return;
    }

    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(s.imgui);
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(bd.Width), static_cast<float>(bd.Height));
    io.DeltaTime = 1.0f / 60.0f;
    AttachInput(desc.OutputWindow);
    FeedInput(io, desc.OutputWindow);
    ImGui_ImplDX12_NewFrame();
    ImGui::NewFrame();
    try {
        drawCallback(desc.OutputWindow, io.DisplaySize.x, io.DisplaySize.y);
    } catch (...) {
        Log("Error while drawing markers.");
    }
    if (s.cursorRect >= 0 && interactive && (testInput || CursorInsideGame())) {
        const ImVec2 mouse = io.MousePos;
        if (ImGui::IsMousePosValid(&mouse)) {
            // Keep the cursor the same size as the game's cursor in the game window.
            RECT client{};
            float sx = 1, sy = 1;
            if (desc.OutputWindow && GetClientRect(desc.OutputWindow, &client) &&
                client.right > 0 && client.bottom > 0) {
                sx = io.DisplaySize.x / static_cast<float>(client.right);
                sy = io.DisplaySize.y / static_cast<float>(client.bottom);
            }
            ImVec2 uv0, uv1;
            io.Fonts->CalcCustomRectUV(io.Fonts->GetCustomRectByIndex(s.cursorRect), &uv0, &uv1);
            const ImVec2 a(mouse.x - s.cursorHotspotX * sx, mouse.y - s.cursorHotspotY * sy);
            const ImVec2 b(a.x + s.cursorWidth * sx, a.y + s.cursorHeight * sy);
            ImGui::GetForegroundDrawList()->AddImage(io.Fonts->TexID, a, b, uv0, uv1);
        }
    }
    ImGui::Render();
    ImDrawData* data = ImGui::GetDrawData();

    if ((data && data->TotalVtxCount > 0) || captureRequested) {
        const bool draws = data && data->TotalVtxCount > 0;
        const unsigned drawSlot = s.drawIndex % static_cast<unsigned>(s.drawFences.size());
        // ImGui advances its own buffers only when it draws.
        bool ok = (!draws || Wait(s.drawFences[drawSlot])) &&
                  SUCCEEDED(frame.allocator->Reset()) &&
                  SUCCEEDED(s.commands->Reset(frame.allocator.Get(), nullptr));
        if (ok) {
            auto rtv = s.rtv->GetCPUDescriptorHandleForHeapStart();
            rtv.ptr += static_cast<SIZE_T>(index) *
                       s.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
            s.device->CreateRenderTargetView(buffer.Get(), nullptr, rtv);

            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = buffer.Get();
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
            s.commands->ResourceBarrier(1, &barrier);
            s.commands->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
            ID3D12DescriptorHeap* heaps[] = {s.srv.Get()};
            s.commands->SetDescriptorHeaps(1, heaps);
            if (data && data->TotalVtxCount > 0)
                ImGui_ImplDX12_RenderDrawData(data, s.commands.Get());

#ifdef RACINGRIVALS_TEST_BUILD
            ComPtr<ID3D12Resource> readback;
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            if (captureRequested) {
                UINT64 total = 0;
                s.device->GetCopyableFootprints(&bd, 0, 1, 0, &footprint, nullptr, nullptr, &total);
                D3D12_HEAP_PROPERTIES heap{};
                heap.Type = D3D12_HEAP_TYPE_READBACK;
                D3D12_RESOURCE_DESC rd{};
                rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                rd.Width = total;
                rd.Height = 1;
                rd.DepthOrArraySize = 1;
                rd.MipLevels = 1;
                rd.SampleDesc.Count = 1;
                rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                if (SUCCEEDED(s.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rd,
                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)))) {
                    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
                    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
                    s.commands->ResourceBarrier(1, &barrier);
                    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
                    dst.pResource = readback.Get();
                    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    dst.PlacedFootprint = footprint;
                    src.pResource = buffer.Get();
                    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    s.commands->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
                }
            }
#endif
            barrier.Transition.StateBefore = barrier.Transition.StateAfter;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
            s.commands->ResourceBarrier(1, &barrier);
            ok = SUCCEEDED(s.commands->Close());
            if (ok) {
                ID3D12CommandList* lists[] = {s.commands.Get()};
                internalSubmit = true;
                s.queue->ExecuteCommandLists(1, lists);
                internalSubmit = false;
                frame.fenceValue = ++s.fenceValue;
                ++s.frameIndex;
                if (draws && s.drawIndex == 0) Log("First Racing Rivals display frame submitted.");
                if (draws) {
                    s.drawFences[drawSlot] = s.fenceValue;
                    ++s.drawIndex;
                }
                ok = SUCCEEDED(s.queue->Signal(s.fence.Get(), s.fenceValue));
            }
#ifdef RACINGRIVALS_TEST_BUILD
            if (readback) {
                if (Wait(frame.fenceValue)) {
                    void* mapped = nullptr;
                    if (SUCCEEDED(readback->Map(0, nullptr, &mapped))) {
                        capturedWidth = static_cast<unsigned>(bd.Width);
                        capturedHeight = bd.Height;
                        captured.resize(static_cast<std::size_t>(capturedWidth) * capturedHeight * 4);
                        for (unsigned y = 0; y < capturedHeight; ++y)
                            std::memcpy(captured.data() + static_cast<std::size_t>(y) * capturedWidth * 4,
                                        static_cast<unsigned char*>(mapped) + footprint.Offset +
                                            static_cast<std::size_t>(y) * footprint.Footprint.RowPitch,
                                        static_cast<std::size_t>(capturedWidth) * 4);
                        readback->Unmap(0, nullptr);
                    }
                } else {
                    // Keep the buffer alive until the GPU has finished with it.
                    s.pendingReadback = readback;
                    ok = false;
                }
                captureRequested = false;
            }
#endif
        }
        if (!ok) {
            s.failed = true;
            SetRendererInput(false, false);
            Log("Graphics command submission failed; rendering disabled.");
        }
    }
    ImGui::SetCurrentContext(previous);
}

HRESULT STDMETHODCALLTYPE HookPresent(IDXGISwapChain* s, UINT interval, UINT flags) {
    Render(s, flags);
    return originalPresent(s, interval, flags);
}

HRESULT STDMETHODCALLTYPE HookPresent1(IDXGISwapChain1* s, UINT interval, UINT flags,
                                       const DXGI_PRESENT_PARAMETERS* params) {
    Render(s, flags);
    return originalPresent1(s, interval, flags, params);
}

void BeforeResize(IDXGISwapChain* swapchain) {
    std::lock_guard lock(mutex);
    if (state && state->swapchain &&
        (state->swapchain == swapchain || [&] {
             ComPtr<IDXGISwapChain3> s3;
             return SUCCEEDED(swapchain->QueryInterface(IID_PPV_ARGS(&s3))) && s3.Get() == state->swapchain;
         }())) {
        ReleaseState();
        Log("Swap chain resized.");
    }
}

HRESULT STDMETHODCALLTYPE HookResize(IDXGISwapChain* s, UINT count, UINT width, UINT height,
                                     DXGI_FORMAT format, UINT flags) {
    BeforeResize(s);
    return originalResize(s, count, width, height, format, flags);
}

HRESULT STDMETHODCALLTYPE HookResize1(IDXGISwapChain3* s, UINT count, UINT width, UINT height,
                                      DXGI_FORMAT format, UINT flags, const UINT* masks,
                                      IUnknown* const* queues) {
    BeforeResize(s);
    HRESULT hr = originalResize1(s, count, width, height, format, flags, masks, queues);
    if (SUCCEEDED(hr) && queues && queues[0]) Associate(queues[0], s);
    return hr;
}

void STDMETHODCALLTYPE HookExecute(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) {
    if (!internalSubmit && queue && !queueObserved.load(std::memory_order_acquire) &&
        queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
        std::lock_guard lock(mutex);
        if (!observedQueue) {
            observedQueue = queue;
            queueObserved.store(true, std::memory_order_release);
            Log("Captured Direct3D 12 command queue.");
        }
    }
    originalExecute(queue, count, lists);
}

HRESULT STDMETHODCALLTYPE HookCreateSwap(IDXGIFactory* f, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc,
                                         IDXGISwapChain** out) {
    HRESULT hr = originalCreateSwap(f, device, desc, out);
    if (SUCCEEDED(hr) && out && *out) Associate(device, *out);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookCreateHwnd(IDXGIFactory2* f, IUnknown* device, HWND window,
                                         const DXGI_SWAP_CHAIN_DESC1* desc,
                                         const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen,
                                         IDXGIOutput* output, IDXGISwapChain1** out) {
    HRESULT hr = originalCreateHwnd(f, device, window, desc, fullscreen, output, out);
    if (SUCCEEDED(hr) && out && *out) Associate(device, *out);
    return hr;
}

template <class T> bool Hook(void* target, void* detour, T& original, const char* name, bool required = true) {
    MH_STATUS status = MH_CreateHook(target, detour, reinterpret_cast<void**>(&original));
    if (status == MH_OK) status = MH_QueueEnableHook(target);
    if (status != MH_OK) {
        Log("Could not hook %s: %s.", name, MH_StatusToString(status));
        return !required;
    }
    return true;
}
} // namespace

Fonts RendererFonts() { return state ? state->fonts : Fonts{}; }

bool InstallRenderer(DrawCallback callback) {
    std::lock_guard lock(mutex);
    if (state) return false;
    state = new State;
    drawCallback = std::move(callback);

    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = L"RacingRivalsDiscoveryWindow";
    RegisterClassExW(&wc);
    HWND window = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                                  nullptr, nullptr, instance, nullptr);
    bool ok = false;
    {
        ComPtr<IDXGIFactory2> factory;
        ComPtr<ID3D12Device> device;
        ComPtr<ID3D12CommandQueue> queue;
        ComPtr<IDXGISwapChain1> swapchain;
        if (window && SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
            D3D12_COMMAND_QUEUE_DESC qd{};
            qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            if (SUCCEEDED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) {
                DXGI_SWAP_CHAIN_DESC1 sd{};
                sd.Width = sd.Height = 64;
                sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                sd.SampleDesc.Count = 1;
                sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                sd.BufferCount = 2;
                sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
                factory->CreateSwapChainForHwnd(queue.Get(), window, &sd, nullptr, nullptr, &swapchain);
            }
        }
        ComPtr<IDXGISwapChain3> swapchain3;
        if (swapchain && SUCCEEDED(swapchain.As(&swapchain3))) {
            // Other mods hook these same functions while the game starts.
            modhooks::Lock hookLock;
            if (!hookLock.Held()) Log("Could not wait for other mods' rendering hooks.");
            MH_STATUS init = MH_Initialize();
            if (init == MH_OK || init == MH_ERROR_ALREADY_INITIALIZED) {
                auto** sc = VTable(swapchain3.Get());
                auto** fa = VTable(factory.Get());
                ok = Hook(sc[8], reinterpret_cast<void*>(HookPresent), originalPresent, "Present") &&
                     Hook(sc[22], reinterpret_cast<void*>(HookPresent1), originalPresent1, "Present1") &&
                     Hook(sc[13], reinterpret_cast<void*>(HookResize), originalResize, "ResizeBuffers") &&
                     Hook(sc[39], reinterpret_cast<void*>(HookResize1), originalResize1, "ResizeBuffers1") &&
                     Hook(VTable(queue.Get())[10], reinterpret_cast<void*>(HookExecute), originalExecute,
                          "ExecuteCommandLists");
                Hook(fa[10], reinterpret_cast<void*>(HookCreateSwap), originalCreateSwap, "CreateSwapChain", false);
                Hook(fa[15], reinterpret_cast<void*>(HookCreateHwnd), originalCreateHwnd, "CreateSwapChainForHwnd", false);
                HMODULE user = GetModuleHandleW(L"user32.dll");
                if (user) {
                    Hook(reinterpret_cast<void*>(GetProcAddress(user, "SetCursorPos")),
                         reinterpret_cast<void*>(HookSetCursorPos), originalSetCursorPos, "SetCursorPos", false);
                    Hook(reinterpret_cast<void*>(GetProcAddress(user, "ClipCursor")),
                         reinterpret_cast<void*>(HookClipCursor), originalClipCursor, "ClipCursor", false);
                    Hook(reinterpret_cast<void*>(GetProcAddress(user, "SetCursor")),
                         reinterpret_cast<void*>(HookSetCursor), originalSetCursor, "SetCursor", false);
                }
                if (ok) ok = MH_ApplyQueued() == MH_OK;
                if (!ok) {
                    MH_DisableHook(MH_ALL_HOOKS);
                    MH_Uninitialize();
                }
            }
        }
    }
    if (window) DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, instance);
    Log(ok ? "Rendering hooks installed." : "Could not install Direct3D 12 rendering hooks.");
    return ok;
}

void SetRendererInput(bool active, bool captureKeyboard) {
    const bool previous = interactive.exchange(active);
    keyboardCaptured = captureKeyboard;
    if (!active && previous) ReleaseClip();
    if (active && !previous) {
        resetMouse = true;
        if (!testInput) {
            {
                std::lock_guard lock(clipMutex);
                RECT clip{};
                const int left = GetSystemMetrics(SM_XVIRTUALSCREEN);
                const int top = GetSystemMetrics(SM_YVIRTUALSCREEN);
                const int right = left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
                const int bottom = top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
                restoreClip = GetClipCursor(&clip) &&
                    (clip.left > left || clip.top > top || clip.right < right || clip.bottom < bottom);
                savedClip = clip;
                if (originalClipCursor) originalClipCursor(nullptr);
                else ClipCursor(nullptr);
            }
            HWND window = inputWindow.load();
            POINT point{};
            RECT client{};
            if (window && GetForegroundWindow() == window && GetCursorPos(&point) &&
                ScreenToClient(window, &point) && GetClientRect(window, &client) &&
                !PtInRect(&client, point)) {
                POINT center{(client.right - client.left) / 2, (client.bottom - client.top) / 2};
                if (ClientToScreen(window, &center)) {
                    if (originalSetCursorPos) originalSetCursorPos(center.x, center.y);
                    else SetCursorPos(center.x, center.y);
                }
            }
        }
    }
    if (active != previous && !testInput) RequestCursorUpdate(inputWindow.load());
}

void SuppressRendererEscape() {
    escapeSuppressed = true;
}

#ifdef RACINGRIVALS_TEST_BUILD
void SetRendererTestInput() {
    testInput = true;
}

void SetRendererTestFont(const wchar_t* path) {
    if (testInput && path) testFont = path;
}
#endif

void ShutdownRenderer() {
    DetachInput();
    MH_DisableHook(MH_ALL_HOOKS);
    std::lock_guard lock(mutex);
    if (state) ReleaseState();
    observedQueue.Reset();
    queueObserved = false;
    drawCallback = {};
}

} // namespace rivals

#ifdef RACINGRIVALS_TEST_BUILD
extern "C" __declspec(dllexport) void __stdcall RacingRivals_TestRequestCapture() {
    std::lock_guard lock(rivals::mutex);
    rivals::captured.clear();
    rivals::captureRequested = true;
}

extern "C" __declspec(dllexport) int __stdcall RacingRivals_TestGetCapture(
    unsigned char* output, int capacity, unsigned* width, unsigned* height) {
    std::lock_guard lock(rivals::mutex);
    *width = rivals::capturedWidth;
    *height = rivals::capturedHeight;
    const int size = static_cast<int>(rivals::captured.size());
    if (output && capacity >= size && size > 0)
        std::memcpy(output, rivals::captured.data(), size);
    return size;
}
#endif
