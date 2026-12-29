// Loads the built plugin into a separate Direct3D 12 process and checks rendered pixels.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "mod_hook_lock.h"
#include "mod_notice_layout.h"
#include "core.h"
#include "mod_settings_api.h"
#include "platform.h"

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

namespace {
fs::path diagnosticLog;
ID3D12Device* diagnosticDevice = nullptr; // Owned by Graphics.

void Require(bool ok, const char* message) {
    if (!ok) {
        std::printf("FAIL: %s\n", message);
        if (diagnosticDevice) {
            const HRESULT reason = diagnosticDevice->GetDeviceRemovedReason();
            std::printf("Graphics device status: 0x%08lX\n", static_cast<unsigned long>(reason));
        }
        if (!diagnosticLog.empty()) {
            std::ifstream f(diagnosticLog);
            std::string line;
            while (std::getline(f, line)) std::printf("%s\n", line.c_str());
        }
        std::exit(1);
    }
}
void Hr(HRESULT hr, const char* message) {
    if (FAILED(hr)) {
        std::printf("HRESULT 0x%08lX\n", static_cast<unsigned long>(hr));
        Require(false, message);
    }
}
template <class T> void Put(std::vector<unsigned char>& p, std::size_t o, T value) {
    std::memcpy(p.data() + o, &value, sizeof(value));
}

struct Graphics {
    HWND window = nullptr;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<IDXGISwapChain3> swap;
    ComPtr<ID3D12DescriptorHeap> rtvs;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    HANDLE event = nullptr;
    UINT64 value = 0;
    UINT width = 1280, height = 720;

    void Init() {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"RacingRivalsRenderTest";
        RegisterClassW(&wc);
        window = CreateWindowExW(0, wc.lpszClassName, L"Racing Rivals render test", WS_OVERLAPPEDWINDOW,
                                 0, 0, width, height, nullptr, nullptr, wc.hInstance, nullptr);
        Require(window != nullptr, "create window");
        Hr(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)), "create device");
    diagnosticDevice = device.Get();
        D3D12_COMMAND_QUEUE_DESC qd{};
        Hr(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)), "create queue");
        ComPtr<IDXGIFactory2> factory;
        Hr(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "create factory");
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = width;
        sd.Height = height;
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain1> s;
        Hr(factory->CreateSwapChainForHwnd(queue.Get(), window, &sd, nullptr, nullptr, &s), "create swap chain");
        Hr(s.As(&swap), "query swap chain");
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 1;
        Hr(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvs)), "create RTV heap");
        Hr(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "create allocator");
        Hr(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                     IID_PPV_ARGS(&list)), "create command list");
        Hr(list->Close(), "close command list");
        Hr(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "create fence");
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }

    void Frame(bool present1 = false) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Hr(allocator->Reset(), "reset allocator");
        Hr(list->Reset(allocator.Get(), nullptr), "reset list");
        ComPtr<ID3D12Resource> buffer;
        Hr(swap->GetBuffer(swap->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer)), "get back buffer");
        auto rtv = rtvs->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(buffer.Get(), nullptr, rtv);
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = buffer.Get();
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        list->ResourceBarrier(1, &b);
        const float clear[] = {0.12f, 0.16f, 0.20f, 1};
        list->ClearRenderTargetView(rtv, clear, 0, nullptr);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        list->ResourceBarrier(1, &b);
        Hr(list->Close(), "close list");
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        Hr(queue->Signal(fence.Get(), ++value), "signal");
        Hr(fence->SetEventOnCompletion(value, event), "set event");
        WaitForSingleObject(event, 5000);
        if (present1) {
            DXGI_PRESENT_PARAMETERS params{};
            Hr(swap->Present1(0, 0, &params), "Present1");
        } else {
            Hr(swap->Present(0, 0), "Present");
        }
    }

    void Resize(UINT w, UINT h) {
        width = w;
        height = h;
        Hr(swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0), "resize swap chain");
    }
};

struct Image {
    unsigned width = 0, height = 0;
    std::vector<unsigned char> pixels;
};

HMODULE plugin = nullptr;

Image Capture(Graphics& g, bool present1 = false) {
    auto request = reinterpret_cast<void(__stdcall*)()>(GetProcAddress(plugin, "RacingRivals_TestRequestCapture"));
    auto get = reinterpret_cast<int(__stdcall*)(unsigned char*, int, unsigned*, unsigned*)>(
        GetProcAddress(plugin, "RacingRivals_TestGetCapture"));
    Require(request && get, "capture exports");
    request();
    g.Frame(present1);
    Image image;
    int size = get(nullptr, 0, &image.width, &image.height);
    Require(size > 0, "capture frame");
    image.pixels.resize(size);
    get(image.pixels.data(), size, &image.width, &image.height);
    return image;
}

void Save(const Image& image, const fs::path& path) {
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(image.width);
    info.biHeight = -static_cast<LONG>(image.height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;
    info.biSizeImage = static_cast<DWORD>(image.pixels.size());
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + info.biSizeImage;
    std::vector<unsigned char> bgra = image.pixels;
    for (std::size_t i = 0; i < bgra.size(); i += 4) std::swap(bgra[i], bgra[i + 2]);
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<char*>(&file), sizeof(file));
    f.write(reinterpret_cast<char*>(&info), sizeof(info));
    f.write(reinterpret_cast<char*>(bgra.data()), static_cast<std::streamsize>(bgra.size()));
}

template <class T> T Export(const char* name) {
    auto p = GetProcAddress(plugin, name);
    Require(p != nullptr, name);
    return reinterpret_cast<T>(p);
}

void Frames(Graphics& g, int count = 3) {
    for (int i = 0; i < count; ++i) g.Frame();
}

bool HasItem(const char* name) {
    float x = 0, y = 0;
    return Export<BOOL(__stdcall*)(const char*, float*, float*)>("RacingRivals_TestItem")(name, &x, &y) != FALSE;
}

void Click(Graphics& g, const char* name) {
    float x = 0, y = 0;
    auto item = Export<BOOL(__stdcall*)(const char*, float*, float*)>("RacingRivals_TestItem");
    std::string message = std::string("find UI item ") + name;
    Require(item(name, &x, &y) != FALSE, message.c_str());
    RECT client{};
    GetClientRect(g.window, &client);
    const int cx = static_cast<int>(x * (client.right - client.left) / g.width);
    const int cy = static_cast<int>(y * (client.bottom - client.top) / g.height);
    const LPARAM position = MAKELPARAM(cx, cy);
    SendMessageW(g.window, WM_MOUSEMOVE, 0, position);
    Frames(g, 2);
    SendMessageW(g.window, WM_LBUTTONDOWN, MK_LBUTTON, position);
    Frames(g, 2);
    SendMessageW(g.window, WM_LBUTTONUP, 0, position);
    Frames(g, 3);
}

void Drag(Graphics& g, const char* name, int dx, int dy) {
    float x = 0, y = 0;
    auto item = Export<BOOL(__stdcall*)(const char*, float*, float*)>("RacingRivals_TestItem");
    Require(item(name, &x, &y) != FALSE, "find draggable item");
    RECT client{};
    GetClientRect(g.window, &client);
    auto at = [&](float px, float py) {
        return MAKELPARAM(static_cast<int>(px * (client.right - client.left) / g.width),
                          static_cast<int>(py * (client.bottom - client.top) / g.height));
    };
    SendMessageW(g.window, WM_MOUSEMOVE, 0, at(x, y));
    Frames(g, 2);
    SendMessageW(g.window, WM_LBUTTONDOWN, MK_LBUTTON, at(x, y));
    Frames(g, 2);
    for (int i = 1; i <= 4; ++i) {
        SendMessageW(g.window, WM_MOUSEMOVE, MK_LBUTTON, at(x + dx * i / 4.0f, y + dy * i / 4.0f));
        Frames(g, 1);
    }
    SendMessageW(g.window, WM_LBUTTONUP, 0, at(x + dx, y + dy));
    Frames(g, 3);
}

int Changed(const Image& image, float from = 0, float to = 1) {
    int count = 0;
    const auto left = static_cast<unsigned>(image.width * from), right = static_cast<unsigned>(image.width * to);
    for (unsigned y = 0; y < image.height; ++y) {
        for (unsigned x = left; x < right; ++x) {
            const auto* p = &image.pixels[(static_cast<std::size_t>(y) * image.width + x) * 4];
            if (std::abs(p[0] - 31) > 12 || std::abs(p[1] - 41) > 12 || std::abs(p[2] - 51) > 12) ++count;
        }
    }
    return count;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    Require(argc >= 5, "usage: render_tests <RacingRivalsTest.asi> <output directory> <game directory> <RacingRivals.asi> [<other_mod.asi> <order>]");
    const fs::path source = argv[1], dir = argv[2];
    fs::remove_all(dir);
    fs::create_directories(dir);
    fs::copy_file(source, dir / L"RacingRivals.asi", fs::copy_options::overwrite_existing);
    diagnosticLog = dir / L"RacingRivals.log";
    {
        rivals::Config config;
        config.manualLimit = config.automaticLimit = 3;
        std::string error;
        Require(rivals::SaveConfig(dir / L"RacingRivals.ini", config, error), "write test configuration");
    }

    HMODULE release = LoadLibraryExW(fs::absolute(argv[4]).c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    Require(release != nullptr, "load release plugin");
    Require(GetProcAddress(release, WF2_MOD_SETTINGS_EXPORT) != nullptr, "release plugin provides its settings page");
    Require(!GetProcAddress(release, "RacingRivals_TestStart") && !GetProcAddress(release, "RacingRivals_TestRequestCapture"),
            "release plugin has no test exports");
    FreeLibrary(release);

    Graphics g;
    g.Init();

    HMODULE other = nullptr;
    const fs::path otherDir = dir / L"other";
    if (argc > 5) {
        fs::create_directories(otherDir);
        fs::copy_file(argv[5], otherDir / L"OtherMod.asi", fs::copy_options::overwrite_existing);
        other = LoadLibraryW((otherDir / L"OtherMod.asi").c_str());
        Require(other != nullptr, "load the other mod");
    }

    plugin = LoadLibraryW((dir / L"RacingRivals.asi").c_str());
    Require(plugin != nullptr, "load plugin");

    std::atomic<int> sequence{0};
    int otherSequence = 0, pluginSequence = 0;
    auto startOther = [&] {
        if (!other) return;
        auto start = reinterpret_cast<BOOL(__stdcall*)(const wchar_t*)>(GetProcAddress(other, "OtherMod_Start"));
        Require(start && start(otherDir.c_str()), "start the other mod");
        otherSequence = ++sequence;
    };
    const std::wstring order = argc > 6 ? argv[6] : L"";
    auto testStart = Export<BOOL(__stdcall*)()>("RacingRivals_TestStart");
    auto startPlugin = [&] {
        const BOOL ok = testStart();
        pluginSequence = ++sequence;
        return ok;
    };
    if (order.empty() || order == L"together") {
        // Start while the shared hook lock is held, as when mods load at the same time.
        std::atomic<bool> started{false}, otherStarted{false};
        std::thread starter, otherStarter;
        {
            modhooks::Lock lock;
            Require(lock.Held(), "hold shared hook lock");
            starter = std::thread([&] { started = startPlugin() != FALSE; });
            if (other) otherStarter = std::thread([&] { startOther(); otherStarted = true; });
            Sleep(1500);
            Require(!started && !otherStarted, "rendering hooks wait for other mods");
        }
        starter.join();
        if (otherStarter.joinable()) otherStarter.join();
        Require(started, "start plugin");
    } else {
        const bool otherFirst = order == L"other-first";
        if (otherFirst) startOther();
        Require(startPlugin() != FALSE, "start plugin");
        if (!otherFirst) startOther();
    }

    {
        const fs::path font = fs::path(argv[3]) / L"data/gui/font/barlow_condensed_bold.ttf";
        if (fs::exists(font)) Export<void(__stdcall*)(const wchar_t*)>("RacingRivals_TestFont")(font.c_str());
    }

    auto snapshot = Export<void(__stdcall*)(const void*)>("RacingRivals_TestSnapshot");
    auto hit = Export<void(__stdcall*)(int, int, float)>("RacingRivals_TestHit");
    auto key = Export<void(__stdcall*)(int)>("RacingRivals_TestKey");
    auto mask = Export<unsigned(__stdcall*)()>("RacingRivals_TestMask");

    Frames(g);
    auto otherFrames = other ? reinterpret_cast<unsigned(__stdcall*)()>(GetProcAddress(other, "OtherMod_Frames")) : nullptr;
    if (other) Require(otherFrames && otherFrames() > 0, "the other mod's renderer starts");
    rivals::Snapshot s;
    s.active = true;
    s.online = true;
    s.mode = 0;
    s.phase = 3;
    s.time = 1000;
    s.local = 0;
    s.raceId = 1;
    s.session = 1;
    const char* names[] = {"You", "Alex", "Morgan", "Sam", "Taylor", "Jordan", "Casey", "Riley"};
    for (int i = 0; i < 8; ++i) {
        auto& d = s.drivers[i];
        d.present = true;
        d.name = names[i];
        d.position = i + 1;
        d.status = rivals::Status::Racing;
        d.health = 1.0f - 0.1f * i;
        d.distance = 12.0f * i;
    }
    s.drivers[0].position = 3;
    s.drivers[2].position = 1;
    snapshot(&s);
    Frames(g);
    const auto initial = Capture(g);
    Save(initial, dir / L"initial.bmp");
    Require(Changed(initial) > 500, "show rival panel before the first collision");

    key('V');
    Frames(g);
    Require(HasItem("Add:Alex"), "open driver menu");
    Click(g, "Add:Alex");
    Click(g, "Add:Morgan");
    Click(g, "Add:Sam");
    Require(mask() == ((1u << 1) | (1u << 2) | (1u << 3)), "select three manual rivals");
    Click(g, "Add:Taylor");
    Require((mask() & (1u << 4)) == 0, "manual limit prevents fourth rival");
    Save(Capture(g), dir / L"menu.bmp");

    for (int i = 4; i <= 7; ++i) hit(i, 0, static_cast<float>(i));
    Frames(g);
    Require(mask() == ((1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 6)),
            "three automatic rivals alongside manual rivals");

    std::vector<std::string> saved;
    std::string error;
    Require(rivals::LoadManualRivals(dir / L"ManualRivals.txt", saved) && saved.size() == 3,
            "manual rivals saved");

    Require(!HasItem("Settings"), "no duplicate settings tab while native settings work");
    auto native = Export<void(__stdcall*)(BOOL)>("RacingRivals_TestNativeSettings");
    native(FALSE);
    Frames(g);
    Click(g, "Settings");
    Require(HasItem("Manual rival limit") && HasItem("Automatic rival limit"), "settings show separate limits");
    Save(Capture(g), dir / L"settings.bmp");

    Require(HasItem("Completion damage"), "settings show completion damage");
    native(TRUE);
    Frames(g);
    Require(!HasItem("Settings"), "remove fallback settings tab");
    {
        auto get = Export<Wf2ModSettingsGetPage>(WF2_MOD_SETTINGS_EXPORT);
        const Wf2SettingsPage* page = get(WF2_MOD_SETTINGS_VERSION);
        Require(page && std::string(page->title) == "Racing Rivals", "export native settings page");
        const Wf2Setting* minimap = nullptr;
        for (uint32_t i = 0; i < page->settingCount; ++i)
            if (std::string(page->settings[i].label) == "Minimap rival markers") minimap = &page->settings[i];
        Require(minimap && minimap->get(page->context) == 1, "minimap markers default on");
        minimap->set(page->context, 0);
        Require(rivals::LoadConfig(dir / L"RacingRivals.ini").minimapMarkers, "save native settings on commit");
        page->commit(page->context);
        Require(!rivals::LoadConfig(dir / L"RacingRivals.ini").minimapMarkers, "native settings saved");
        minimap->set(page->context, 1);
        page->commit(page->context);
    }

    Click(g, "Saved and automatic");
    Click(g, "Dismiss:Taylor");
    Require((mask() & (1u << 4)) == 0, "dismiss automatic rival");

    const auto before = rivals::LoadConfig(dir / L"RacingRivals.ini");
    Drag(g, "Panel", 64, -72);
    const auto after = rivals::LoadConfig(dir / L"RacingRivals.ini");
    Require(std::abs(after.panelX - before.panelX - 0.05f) < 0.01f &&
            std::abs(after.panelY - before.panelY + 0.1f) < 0.01f, "drag and save panel position");
    Drag(g, "Panel", -64, 72);

    auto damage = Export<void(__stdcall*)(int, int, float, BOOL)>("RacingRivals_TestDamage");
    damage(0, 5, 12, FALSE);
    damage(5, 0, 8, FALSE);
    s.drivers[6].visible = false; // Out of the camera view but still listed.
    snapshot(&s);
    Frames(g);
    Require(HasItem("Dismiss:Jordan"), "list rivals outside the camera view");
    Click(g, "Drivers");
    Require(HasItem("Add:Jordan"), "driver picker lists drivers outside the camera view");
    s.drivers[6].visible = true;
    snapshot(&s);
    Frames(g);

    key('V');
    Frames(g);
    Require(!HasItem("Drivers"), "close menu");
    const auto panel = Capture(g);
    Save(panel, dir / L"panel.bmp");
    Require(Changed(panel) > 500, "render rival panel");

    key('B');
    Frames(g);
    Require(!rivals::LoadConfig(dir / L"RacingRivals.ini").showPanel, "toggle panel");
    key('B');
    Frames(g);

    s.limited = true;
    snapshot(&s);
    Frames(g);
    Require(mask() == 0, "limited visibility hides rivals");
    if (!other) Require(Changed(Capture(g)) == 0, "limited visibility clears display");
    s.limited = false;

    ++s.raceId;
    snapshot(&s);
    Frames(g);
    Require(mask() == ((1u << 1) | (1u << 2) | (1u << 3)), "new race retains only manual rivals");

    s.online = false;
    hit(5, 0, 6);
    hit(6, 0, 5);
    damage(5, 0, 14, FALSE);
    damage(0, 5, 9, FALSE);
    damage(0, 1, 23, FALSE);
    damage(1, 0, 11, FALSE);
    damage(0, 2, 31, FALSE);
    damage(3, 0, 18, FALSE);
    snapshot(&s);
    g.Resize(1920, 1080);
    Frames(g, 4);
    key('V'); // Opening the menu clears queued popups.
    Frames(g);
    key('V');
    Frames(g);
    damage(0, 6, 25, FALSE);
    Require((mask() & (1u << 6)) == 0, "complete automatic rival");
    Sleep(250);
    Frames(g, 2);
    Save(Capture(g), dir / L"preview-panel.bmp");

    hit(4, 0, 3);
    Require((mask() & (1u << 4)) != 0, "select another automatic rival");
    damage(4, 0, 22, FALSE);
    Require((mask() & (1u << 4)) == 0, "automatic rival fails");
    damage(0, 2, 0, TRUE);
    s.drivers[2].status = rivals::Status::Wrecked;
    s.drivers[0].status = rivals::Status::Finished;
    snapshot(&s);
    Frames(g, 4);
    const auto results = Capture(g, true);
    Save(results, dir / L"results.bmp");
    Require(results.width == 1920 && Changed(results) > 500 && HasItem("Results"), "render offline results after resize");

    auto screen = Export<void(__stdcall*)(int)>("RacingRivals_TestScreen");
    s.phase = 5;
    s.drivers[1].status = rivals::Status::Finished;
    s.drivers[3].status = rivals::Status::Finished;
    snapshot(&s);
    screen(2);
    Frames(g);
    if (!other) Require(Changed(Capture(g)) == 0, "wait for rewards to appear");
    screen(3);
    Frames(g);
    const auto rewards = Capture(g);
    Save(rewards, dir / L"rewards.bmp");
    Require(HasItem("Results") && Changed(rewards) > 500, "render results on the rewards screen");
    if (!other) Require(Changed(rewards, 0.25f, 0.75f) == 0, "keep results clear of the game's reward cards");
    key('P');
    Frames(g);
    Require(!HasItem("Results") && !rivals::LoadConfig(dir / L"RacingRivals.ini").showSummary, "hide results");
    key('P');
    Frames(g);
    Require(HasItem("Results"), "show results again");
    screen(0);
    Frames(g);
    Require(!HasItem("Results"), "results end with the rewards screen");

    s.mode = 3;
    snapshot(&s);
    Frames(g);
    Require(mask() == 0, "derby mode disables racing rivals");

    Require(!HasItem("StartupBanner"), "startup notice waits for the main menu");
    screen(-1);
    Frames(g, 2);
    Sleep(350);
    Frames(g, 2);
    Require(HasItem("StartupBanner"), "show startup notice");
    Save(Capture(g), dir / L"startup.bmp");
    auto item = Export<BOOL(__stdcall*)(const char*, float*, float*)>("RacingRivals_TestItem");
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    item("StartupBanner", &x0, &y0);
    auto fail = Export<void(__stdcall*)(const char*)>("RacingRivals_TestFail");
    {
        // Another mod's notice takes the first place, so this one stacks below it.
        screen(-1);
        modnotice::Slot slot;
        auto otherNotice = other ? reinterpret_cast<int(__stdcall*)(BOOL)>(GetProcAddress(other, "OtherMod_Notice")) : nullptr;
        Require((otherNotice ? otherNotice(TRUE) : slot.Acquire()) == 0, "another mod takes the first notice slot");
        fail("Unsupported Wreckfest 2 build. Needs Steam build 27480312.");
        Frames(g, 2);
        Sleep(350);
        Frames(g, 2);
        float x = 0, y = 0;
        Require(item("StartupBanner", &x, &y) && item("StartupBannerEnd", &x1, &y1), "show failure notice");
        const auto s0 = modnotice::Place(0, static_cast<float>(g.width), static_cast<float>(g.height));
        const auto s2 = modnotice::Place(2, static_cast<float>(g.width), static_cast<float>(g.height));
        Require(x == x0 && y0 == s0.y && y >= s0.y + modnotice::kHeight * s0.scale && y1 < s2.y,
                "stack per-mod notices");
        Save(Capture(g), dir / L"startup-failed.bmp");
        if (otherNotice) otherNotice(FALSE);
    }
    fail(nullptr);
    {
        const Wf2SettingsPage* page = Export<Wf2ModSettingsGetPage>(WF2_MOD_SETTINGS_EXPORT)(WF2_MOD_SETTINGS_VERSION);
        const Wf2Setting& enabled = page->settings[0];
        Require(std::string(enabled.label) == "Enabled", "enabled toggle is first");
        s.mode = 0;
        s.phase = 3;
        for (auto& d : s.drivers) d.status = rivals::Status::Racing;
        ++s.raceId;
        snapshot(&s);
        key('V');
        Frames(g);
        Require(HasItem("Drivers"), "menu open before disabling");
        enabled.set(page->context, 0);
        Frames(g);
        Require(mask() == 0 && !HasItem("Drivers") && !HasItem("Panel"), "disabling clears the display");
        key('V');
        key('B');
        snapshot(&s);
        Frames(g);
        Require(mask() == 0 && !HasItem("Drivers") && rivals::LoadConfig(dir / L"RacingRivals.ini").showPanel,
                "shortcuts are ignored while disabled");
        if (!other) Require(Changed(Capture(g)) == 0, "disabled mod draws nothing");
        enabled.set(page->context, 1);
        page->commit(page->context);
        snapshot(&s);
        Frames(g);
        Require(mask() != 0, "enabling restores the mod");
        key('V');
        Frames(g);
        Require(HasItem("Panel"), "panel returns after enabling");
        key('V');
        Frames(g);
    }

    if (other) {
        const unsigned drawn = otherFrames();
        Frames(g);
        Require(otherFrames() > drawn, "the other mod keeps rendering");
        // Remove the outer hooks first.
        auto stopOther = reinterpret_cast<void(__stdcall*)()>(GetProcAddress(other, "OtherMod_Stop"));
        auto stopPlugin = Export<void(__stdcall*)()>("RacingRivals_TestStop");
        if (otherSequence > pluginSequence) { stopOther(); stopPlugin(); }
        else { stopPlugin(); stopOther(); }
    } else {
        Export<void(__stdcall*)()>("RacingRivals_TestStop")();
    }
    std::puts("Rendering and interaction tests passed.");
    return 0;
}