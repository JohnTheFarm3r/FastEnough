#define NOMINMAX
#include "player.h"

#include "app.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "imgui_internal.h"
#include "player_audio.h"
#include "player_gpu.h"
#include "resources.h"
#include "ui_widgets.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <commdlg.h>
#include <deque>
#include <dwmapi.h>
#include <dxgi1_4.h>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <timeapi.h>
#include <utility>
#include <windowsx.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace player {
namespace {

using ui::alpha;
using ui::col;
using ui::tok;

// Accent for text and thin lines, lifted when the chosen colour is too dark on black.
ImVec4 accentInk() {
    const float light = ui::brightness(tok().accent);
    return light < 0.55f ? ui::shade(tok().accent, std::min(0.55f, (0.55f - light) * 1.3f)) : tok().accent;
}

double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string narrow(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, wide.data(), (int)wide.size(), nullptr, 0, nullptr, nullptr);
    std::string out(length, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), (int)wide.size(), out.data(), length, nullptr, nullptr);
    return out;
}

template <typename... Args>
std::string format(const char* pattern, Args... args) {
    char text[256];
    snprintf(text, sizeof(text), pattern, args...);
    return text;
}

bool isClip(const std::filesystem::path& path) { return _wcsicmp(path.extension().c_str(), L".mcraw") == 0; }

struct LevelChoice {
    LevelMode mode = LevelMode::Auto;
    int black = 64, white = 1023;
};

// An opened clip with everything that loads in the background.
struct Session {
    enum State { Loading, Ready, Failed };
    std::wstring path;
    std::shared_ptr<Clip> clip = std::make_shared<Clip>();
    std::unique_ptr<FrameStore> store;
    std::string error;
    std::atomic<int> state{Loading};
    std::atomic<bool> stop{false};
    std::atomic<bool> audioReady{false};
    std::shared_ptr<std::vector<int16_t>> audio;
    float autoWhite = 1023;
    FrameMeta firstMeta;
    std::thread loader;
    double openedAt = now();

    explicit Session(std::wstring file) : path(std::move(file)) {
        loader = std::thread([this] { load(); });
    }
    ~Session() {
        stop = true;
        if (loader.joinable()) loader.join();
    }
    void load() {
        if (!clip->open(path, error)) { state = Failed; return; }
        void* handle = clip->openHandle();
        auto first = clip->readFrame(handle, 0, [this] { return stop.load(); }, &error);
        Clip::closeHandle(handle);
        if (!first) { state = Failed; return; }
        firstMeta = first->meta;
        autoWhite = detectWhite(clip->info(), firstMeta, measurePeak(*first));
        MEMORYSTATUSEX memory{sizeof(memory)};
        GlobalMemoryStatusEx(&memory);
        const uint64_t budget = std::clamp<uint64_t>(memory.ullAvailPhys / 5 * 2, 512ull << 20, 24ull << 30);
        store = std::make_unique<FrameStore>(clip, budget);
        store->insert(std::move(first));
        state = Ready;
        auto samples = std::make_shared<std::vector<int16_t>>();
        if (clip->loadAudio(*samples, stop)) {
            audio = std::move(samples);
            audioReady = true;
        }
    }
};

struct Options {
    int targetShort = 1080;
    float volume = 0.8f;
    bool muted = false, loop = false, panel = false, lens = true, loadFirst = false;
    ToneMode tone = ToneMode::Natural;
    MatrixMode matrix = MatrixMode::Forward;
};

struct Resolution { const char* name; int target; };
constexpr Resolution kResolutions[] = {{"720p", 720}, {"1080p", 1080}, {"2K", 1440}, {"4K", 2160}, {"Native", 0}};
constexpr double kSpeeds[] = {0.25, 0.5, 1.0, 2.0};

enum class Glyph { Play, Pause, Previous, Next, Volume, Muted, Loop, Fullscreen, Windowed, Sliders, Rotate };

void drawGlyph(ImDrawList* draw, Glyph glyph, ImVec2 center, float size, ImU32 color) {
    const float u = size / 24.0f, stroke = std::max(1.2f, size * 0.08f);
    auto P = [&](float x, float y) { return ImVec2(center.x + (x - 12) * u, center.y + (y - 12) * u); };
    auto line = [&](std::initializer_list<ImVec2> points, bool closed = false) {
        for (auto p : points) draw->PathLineTo(P(p.x, p.y));
        draw->PathStroke(color, closed ? ImDrawFlags_Closed : 0, stroke);
    };
    // Filled triangle with softened corners.
    auto triangle = [&](ImVec2 a, ImVec2 b, ImVec2 c) {
        const ImVec2 pa = P(a.x, a.y), pb = P(b.x, b.y), pc = P(c.x, c.y);
        draw->PathLineTo(pa); draw->PathLineTo(pb); draw->PathLineTo(pc);
        draw->PathFillConvex(color);
        draw->PathLineTo(pa); draw->PathLineTo(pb); draw->PathLineTo(pc);
        draw->PathStroke(color, ImDrawFlags_Closed, 1.6f * u);
    };
    switch (glyph) {
    case Glyph::Play: triangle({8.2f, 5.5f}, {18.6f, 12}, {8.2f, 18.5f}); break;
    case Glyph::Pause:
        draw->AddRectFilled(P(7, 5.5f), P(10.4f, 18.5f), color, 1.1f * u);
        draw->AddRectFilled(P(13.6f, 5.5f), P(17, 18.5f), color, 1.1f * u);
        break;
    case Glyph::Previous:
        draw->AddRectFilled(P(5.5f, 6), P(7.6f, 18), color, 0.9f * u);
        triangle({18, 6.8f}, {18, 17.2f}, {10, 12});
        break;
    case Glyph::Next:
        draw->AddRectFilled(P(16.4f, 6), P(18.5f, 18), color, 0.9f * u);
        triangle({6, 6.8f}, {14, 12}, {6, 17.2f});
        break;
    case Glyph::Volume: case Glyph::Muted:
        line({{4, 9.5f}, {7.5f, 9.5f}, {12, 5.5f}, {12, 18.5f}, {7.5f, 14.5f}, {4, 14.5f}}, true);
        if (glyph == Glyph::Muted) { line({{15.5f, 9.5f}, {20.5f, 14.5f}}); line({{20.5f, 9.5f}, {15.5f, 14.5f}}); }
        else {
            draw->PathArcTo(P(12.5f, 12), 4 * u, -0.8f, 0.8f); draw->PathStroke(color, 0, stroke);
            draw->PathArcTo(P(12.5f, 12), 7.5f * u, -0.8f, 0.8f); draw->PathStroke(color, 0, stroke);
        }
        break;
    case Glyph::Loop:
        line({{5, 11}, {5, 9.5f}, {7.5f, 7}, {19, 7}}); line({{16, 4}, {19, 7}, {16, 10}});
        line({{19, 13}, {19, 14.5f}, {16.5f, 17}, {5, 17}}); line({{8, 14}, {5, 17}, {8, 20}});
        break;
    case Glyph::Fullscreen:
        line({{5, 9.5f}, {5, 5}, {9.5f, 5}}); line({{14.5f, 5}, {19, 5}, {19, 9.5f}});
        line({{19, 14.5f}, {19, 19}, {14.5f, 19}}); line({{9.5f, 19}, {5, 19}, {5, 14.5f}});
        break;
    case Glyph::Windowed:
        line({{9.5f, 5}, {9.5f, 9.5f}, {5, 9.5f}}); line({{14.5f, 5}, {14.5f, 9.5f}, {19, 9.5f}});
        line({{19, 14.5f}, {14.5f, 14.5f}, {14.5f, 19}}); line({{9.5f, 19}, {9.5f, 14.5f}, {5, 14.5f}});
        break;
    case Glyph::Sliders:
        line({{4, 7.5f}, {12, 7.5f}}); line({{17, 7.5f}, {20, 7.5f}}); draw->AddCircle(P(14.5f, 7.5f), 2.5f * u, color, 0, stroke);
        line({{4, 16.5f}, {7, 16.5f}}); line({{12, 16.5f}, {20, 16.5f}}); draw->AddCircle(P(9.5f, 16.5f), 2.5f * u, color, 0, stroke);
        break;
    case Glyph::Rotate:
        draw->PathArcTo(P(12, 12.5f), 7 * u, -0.6f, 4.2f); draw->PathStroke(color, 0, stroke);
        line({{18.6f, 4.5f}, {18.2f, 8.8f}, {13.9f, 8.2f}});
        break;
    }
}

class Player {
public:
    bool create(HINSTANCE instance, const std::wstring& path);
    int loop();
    LRESULT message(HWND window, UINT msg, WPARAM wParam, LPARAM lParam);

private:
    // Setup
    bool createDevice();
    void createTarget();
    void applyScale();
    void loadOptions();
    void saveOptions();
    // Clips
    void openPath(const std::wstring& path);
    void openIndex(int index);
    void openDialog();
    bool ready() const { return m_session && m_session->state == Session::Ready; }
    // Playback
    void play(bool on);
    void seek(double seconds);
    void stepFrames(int frames);
    void updateClock(double delta);
    void updateAudio(double delta);
    void updateImage();
    void updatePreview();
    DevelopSettings develop(const FrameMeta& meta) const;
    LevelChoice& levels() { return m_levels[m_session->path]; }
    const LevelChoice& levels() const { return m_levels.at(m_session->path); }
    Levels effectiveLevels(const FrameMeta& meta) const;
    // Interface
    void frame();
    void shortcuts();
    void drawVideo();
    void drawInterface();
    void drawTopBar(float width);
    void drawControls(float width, float height);
    void drawScrubber(ImVec2 origin, float width);
    void drawPanel(float x, float top, float width, float height);
    void drawCenter(float width, float height);
    bool iconButton(const char* id, Glyph glyph, float size, const char* hint, bool active = false, bool enabled = true);
    bool chip(const char* id, const std::string& text, const char* hint, bool active = false);
    bool beginMenu(const char* id, ImVec2 anchor);
    bool menuRow(const std::string& label, const std::string& detail, bool selected, bool enabled = true);
    int segmented(const char* id, std::initializer_list<const char*> labels, int selected);
    bool slider(const char* id, float& value, float low, float high, float width);
    void caption(const char* text);
    bool toggle(const char* label, bool& value, bool enabled = true);
    void row(const char* label, const std::string& value, ImU32 color = 0);
    std::string timecode(double seconds) const;
    void setFullscreen(bool on);
    void toast(const std::string& text) { m_toast = text; m_toastAt = now(); }
    LRESULT hitTest(LPARAM lParam);

    HWND m_window = nullptr;
    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<IDXGISwapChain1> m_swap;
    ComPtr<ID3D11RenderTargetView> m_target;
    int m_width = 0, m_height = 0;
    bool m_resize = false, m_occluded = false, m_inSizeMove = false, m_imgui = false, m_rendering = false;
    float m_dpi = 1;
    bool m_rescale = false;
    AppTheme m_theme;

    GpuShaders m_shaders;
    std::future<bool> m_shaderJob;
    std::string m_shaderError;
    bool m_shadersReady = false;
    FrameRenderer m_renderer, m_previewRenderer;
    Presenter m_presenter;

    std::vector<std::wstring> m_playlist;
    int m_index = -1;
    int m_nextIndex = -1;           // chosen in the controls, opened before the next frame is drawn
    std::unique_ptr<Session> m_session;
    std::vector<std::future<void>> m_retired;
    std::map<std::wstring, LevelChoice> m_levels;
    std::map<std::wstring, int> m_rotations;

    Options m_options;
    float m_exposure = 0;
    bool m_playing = false, m_waiting = false, m_scrubbing = false, m_resume = false;
    float m_loadProgress = 1;
    double m_scrubLast = 0, m_scrubSpeed = 0, m_scrubMoved = 0;
    double m_waitSince = 0, m_position = 0, m_speed = 1, m_last = 0;
    AudioOutput m_audio;

    PacketPtr m_packet;             // frame on screen
    std::wstring m_packetPath;
    bool m_dirty = true;
    std::string m_renderError;
    int m_imageRotation = 0;
    std::deque<double> m_shownTimes;
    int m_hover = -1;
    int m_previewFrame = -1;
    bool m_previewDirty = false;
    std::vector<uint8_t> m_coverage;
    double m_coverageAt = 0;

    float m_chrome = 1, m_panel = 0, m_scrubGrow = 0;
    double m_activity = 0;
    POINT m_cursor{};
    bool m_overChrome = false;
    bool m_menuOpen = false;
    float m_captionRight = 0;
    float m_zoom = 1;
    ImVec2 m_pan{};
    bool m_pressed = false, m_panned = false;
    double m_clickAt = 0;
    bool m_clickPending = false;
    std::string m_toast;
    double m_toastAt = -10;
    bool m_fullscreen = false;
    WINDOWPLACEMENT m_placement{sizeof(WINDOWPLACEMENT)};
    bool m_quit = false;
};

Player* g_player = nullptr;

LRESULT CALLBACK windowProc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam) {
    return g_player ? g_player->message(window, msg, wParam, lParam) : DefWindowProcW(window, msg, wParam, lParam);
}

std::filesystem::path optionsPath() {
    PWSTR folder = nullptr;
    std::filesystem::path path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &folder))) path = std::filesystem::path(folder) / L"FastEnough" / L"player.ini";
    CoTaskMemFree(folder);
    return path;
}

void Player::loadOptions() {
    std::ifstream file(optionsPath());
    std::string line;
    while (std::getline(file, line)) {
        const size_t split = line.find('=');
        if (split == std::string::npos) continue;
        const std::string key = line.substr(0, split);
        const double value = std::atof(line.c_str() + split + 1);
        if (key == "resolution") { for (const auto& r : kResolutions) if (r.target == (int)value) m_options.targetShort = r.target; }
        else if (key == "volume") m_options.volume = (float)std::clamp(value, 0.0, 1.0);
        else if (key == "muted") m_options.muted = value != 0;
        else if (key == "loop") m_options.loop = value != 0;
        else if (key == "panel") m_options.panel = value != 0;
        else if (key == "lens") m_options.lens = value != 0;
        else if (key == "loadfirst") m_options.loadFirst = value != 0;
        else if (key == "tone") m_options.tone = (ToneMode)std::clamp((int)value, 0, 2);
        else if (key == "matrix") m_options.matrix = (MatrixMode)std::clamp((int)value, 0, 2);
    }
}

void Player::saveOptions() {
    const auto path = optionsPath();
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream file(path);
    file << "resolution=" << m_options.targetShort << "\nvolume=" << m_options.volume << "\nmuted=" << m_options.muted << "\nloop=" << m_options.loop
         << "\npanel=" << m_options.panel << "\nlens=" << m_options.lens << "\nloadfirst=" << m_options.loadFirst << "\ntone=" << (int)m_options.tone << "\nmatrix=" << (int)m_options.matrix << "\n";
}

bool Player::createDevice() {
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &m_device, nullptr, &m_context);
    if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &m_device, nullptr, &m_context);
    if (FAILED(hr)) return false;
    ComPtr<IDXGIDevice1> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(m_device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) return false;
    dxgi->SetMaximumFrameLatency(1);
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 3;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Scaling = DXGI_SCALING_NONE;
    if (FAILED(factory->CreateSwapChainForHwnd(m_device.Get(), m_window, &desc, nullptr, nullptr, &m_swap))) return false;
    factory->MakeWindowAssociation(m_window, DXGI_MWA_NO_ALT_ENTER);
    createTarget();
    return true;
}

void Player::createTarget() {
    ComPtr<ID3D11Texture2D> buffer;
    m_target.Reset();
    if (FAILED(m_swap->GetBuffer(0, IID_PPV_ARGS(&buffer)))) return;
    D3D11_TEXTURE2D_DESC desc{};
    buffer->GetDesc(&desc);
    m_width = (int)desc.Width;
    m_height = (int)desc.Height;
    m_device->CreateRenderTargetView(buffer.Get(), nullptr, &m_target);
}

void Player::applyScale() {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    ui::layoutScale = m_dpi * m_theme.userScale;
    const float size = std::round(13.0f * ui::layoutScale * m_theme.fontScale);
    static const ImWchar ranges[] = {0x0020, 0x024F, 0x0370, 0x03FF, 0x0400, 0x04FF, 0x2000, 0x206F, 0};
    auto load = [&](int id, float pixels) -> ImFont* {
        HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
        HGLOBAL handle = resource ? LoadResource(nullptr, resource) : nullptr;
        void* data = handle ? LockResource(handle) : nullptr;
        ImFontConfig config;
        config.OversampleH = 2;
        config.OversampleV = 1;
        config.PixelSnapH = true;
        config.FontDataOwnedByAtlas = false;
        if (data) return io.Fonts->AddFontFromMemoryTTF(data, (int)SizeofResource(nullptr, resource), std::round(pixels), &config, ranges);
        ImFontConfig fallback;
        fallback.SizePixels = pixels;
        return io.Fonts->AddFontDefault(&fallback);
    };
    load(IDR_FONT_SANS_REGULAR, size);
    ui::mediumFont = load(IDR_FONT_SANS_MEDIUM, size);
    ui::semiboldFont = load(IDR_FONT_SANS_SEMIBOLD, size);
    ui::monoFont = load(IDR_FONT_MONO_REGULAR, size * 12 / 13);
    ui::monoMediumFont = load(IDR_FONT_MONO_MEDIUM, size * 12 / 13);
    ui::labelFont = load(IDR_FONT_SANS_SEMIBOLD, size * 11 / 13);
    ui::titleFont = load(IDR_FONT_SANS_SEMIBOLD, size * 17 / 13);
    io.Fonts->Build();
    ImGui_ImplDX11_InvalidateDeviceObjects();

    ui::setTokens(false, m_theme.gradientPrimary);
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle();
    ImGui::StyleColorsDark(&style);
    style.WindowBorderSize = 0;
    style.PopupBorderSize = 1;
    style.PopupRounding = 8;
    style.FrameRounding = 5;
    style.WindowPadding = ImVec2(6, 6);
    style.FramePadding = ImVec2(9, 6);
    style.ItemSpacing = ImVec2(8, 6);
    style.Colors[ImGuiCol_PopupBg] = alpha(tok().surface, 0.97f);
    style.Colors[ImGuiCol_Border] = tok().borderStrong;
    style.Colors[ImGuiCol_Text] = tok().text;
    style.Colors[ImGuiCol_FrameBg] = tok().field;
    style.Colors[ImGuiCol_FrameBgHovered] = tok().hover;
    style.Colors[ImGuiCol_FrameBgActive] = tok().pressed;
    style.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ScrollbarGrab] = tok().borderStrong;
    style.ScrollbarSize = 8;
    style.ScaleAllSizes(ui::layoutScale);
}

bool Player::create(HINSTANCE instance, const std::wstring& path) {
    m_theme.load();
    loadOptions();
    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = windowProc;
    wc.hInstance = instance;
    wc.lpszClassName = L"FastEnoughPlayerClass";
    wc.hIcon = wc.hIconSm = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassExW(&wc);

    // Start on the monitor of the cursor at a comfortable 16:9 size.
    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor);
    const int areaWidth = monitor.rcWork.right - monitor.rcWork.left, areaHeight = monitor.rcWork.bottom - monitor.rcWork.top;
    const int width = std::min(areaWidth * 7 / 10, areaHeight * 7 / 10 * 16 / 9), height = width * 9 / 16;
    m_window = CreateWindowExW(0, wc.lpszClassName, L"MCRAW Player", WS_OVERLAPPEDWINDOW,
        monitor.rcWork.left + (areaWidth - width) / 2, monitor.rcWork.top + (areaHeight - height) / 2, width, height, nullptr, nullptr, instance, nullptr);
    if (!m_window) return false;
    m_dpi = GetDpiForWindow(m_window) / 96.0f;
    const MARGINS margins{0, 0, 1, 0};
    DwmExtendFrameIntoClientArea(m_window, &margins);
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(m_window, 20, &dark, sizeof(dark));
    SetWindowPos(m_window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    if (!createDevice()) {
        MessageBoxW(m_window, L"The player needs a graphics card with DirectX 11 support.", L"MCRAW Player", MB_ICONERROR);
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui_ImplWin32_Init(m_window);
    ImGui_ImplDX11_Init(m_device.Get(), m_context.Get());
    applyScale();
    m_imgui = true;
    DragAcceptFiles(m_window, TRUE);

    m_shaderJob = std::async(std::launch::async, [this] { return m_shaders.create(m_device.Get(), m_shaderError); });
    m_last = m_activity = now();
    if (!path.empty()) openPath(path);
    ShowWindow(m_window, SW_SHOW);
    SetForegroundWindow(m_window);
    return true;
}

void Player::openPath(const std::wstring& path) {
    std::error_code error;
    std::filesystem::path file = std::filesystem::absolute(path, error);
    m_playlist.clear();
    for (std::filesystem::directory_iterator it(file.parent_path(), std::filesystem::directory_options::skip_permission_denied, error), end; !error && it != end; it.increment(error)) {
        std::error_code ignored;
        if (isClip(it->path()) && it->is_regular_file(ignored)) m_playlist.push_back(it->path().wstring());
    }
    std::sort(m_playlist.begin(), m_playlist.end(), [](const auto& a, const auto& b) { return StrCmpLogicalW(a.c_str(), b.c_str()) < 0; });
    int index = -1;
    for (int i = 0; i < (int)m_playlist.size(); ++i)
        if (_wcsicmp(m_playlist[i].c_str(), file.c_str()) == 0) index = i;
    if (index < 0) {
        m_playlist.insert(m_playlist.begin(), file.wstring());
        index = 0;
    }
    m_index = -1;
    openIndex(index);
}

void Player::openIndex(int index) {
    if (index < 0 || index >= (int)m_playlist.size() || index == m_index) return;
    m_audio.stop();
    // Closing waits for running reads, so it happens away from the window thread.
    std::erase_if(m_retired, [](auto& job) { return job.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
    if (m_session) m_retired.push_back(std::async(std::launch::async, [old = std::shared_ptr<Session>(std::move(m_session))]() mutable { old.reset(); }));
    m_index = index;
    m_session = std::make_unique<Session>(m_playlist[index]);
    m_levels.try_emplace(m_session->path);
    m_position = 0;
    m_scrubbing = false;
    m_playing = true;
    m_waiting = true;
    m_waitSince = now();
    m_hover = m_previewFrame = -1;
    m_coverage.clear();
    m_shownTimes.clear();
    m_zoom = 1;
    m_pan = {};
    m_renderError.clear();
    m_activity = now();
    const std::wstring name = std::filesystem::path(m_session->path).filename().wstring();
    SetWindowTextW(m_window, (name + L" - MCRAW Player").c_str());
}

void Player::openDialog() {
    wchar_t file[32768] = {};
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = m_window;
    dialog.lpstrFilter = L"MotionCam RAW video\0*.mcraw\0";
    dialog.lpstrFile = file;
    dialog.nMaxFile = (DWORD)std::size(file);
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (GetOpenFileNameW(&dialog)) openPath(file);
    m_last = now();
}

// Playback

void Player::play(bool on) {
    if (!ready()) return;
    const Clip& clip = *m_session->clip;
    if (on && clip.frameAt(m_position) >= clip.frameCount() - 1) m_position = 0;
    m_playing = on;
    m_waiting = on;
    m_waitSince = now();
    m_shownTimes.clear();
    if (!on) {
        m_audio.stop();
        // Stop exactly on the frame that is visible.
        if (m_packet && m_packetPath == m_session->path) m_position = m_session->clip->frameTime(m_packet->index);
    }
}

void Player::seek(double seconds) {
    if (!ready()) return;
    const Clip& clip = *m_session->clip;
    m_position = std::clamp(seconds, 0.0, clip.frameTime(clip.frameCount() - 1));
    m_waiting = m_playing;
    m_waitSince = now();
    m_audio.stop();
}

void Player::stepFrames(int frames) {
    if (!ready()) return;
    if (m_playing) play(false);
    const Clip& clip = *m_session->clip;
    seek(clip.frameTime(clip.frameAt(m_position) + frames));
}

void Player::updateClock(double delta) {
    if (!ready()) return;
    const Clip& clip = *m_session->clip;
    FrameStore& store = *m_session->store;
    const ClipInfo& info = clip.info();
    const int target = clip.frameAt(m_position);

    if (m_playing && !m_scrubbing) {
        if (m_waiting) {
            // Begin once a few frames are ready so the start is smooth.
            const int want = std::min(6, clip.frameCount() - target);
            const bool shaders = m_shadersReady || !m_shaderError.empty();
            m_loadProgress = 1;
            if (m_options.loadFirst && !store.fullRateReady(m_loadProgress)) {}
            else if (shaders && store.readyAhead(target, want) >= want) m_waiting = false;
            else if (shaders && store.get(target) && now() - m_waitSince > 0.6) m_waiting = false;
        } else {
            m_position += delta * m_speed;
            updateAudio(delta);
            const int shown = m_packet && m_packetPath == m_session->path ? m_packet->index : target;
            if (target - shown > info.fps * m_speed * 0.8 && !store.newestInRange(shown + 1, target)) {
                m_waiting = true;
                m_waitSince = now();
                m_position = clip.frameTime(shown);
                m_audio.stop();
            }
        }
        if (m_position >= info.duration) {
            m_audio.stop();
            if (m_options.loop) m_position = std::fmod(m_position, info.duration);
            else {
                m_position = clip.frameTime(clip.frameCount() - 1);
                m_playing = false;
                m_activity = now();
            }
        }
    }
    const int current = clip.frameAt(m_position);
    int wanted = current;
    if (m_scrubbing) {
        // Read where the knob will be once the frame arrives, and the exact frame when it rests.
        const double moved = m_position - m_scrubLast;
        if (moved != 0) m_scrubMoved = now();
        m_scrubSpeed = now() - m_scrubMoved > 0.05 ? 0 : m_scrubSpeed + (moved / std::max(delta, 0.001) - m_scrubSpeed) * 0.2;
        const double rate = store.bytesPerSecond();
        const double lead = rate > 0 ? std::min(0.25, 2 * info.averageFrameBytes / rate) : 0.05;
        wanted = clip.frameAt(std::clamp(m_position + m_scrubSpeed * lead, 0.0, clip.frameTime(clip.frameCount() - 1)));
    } else m_scrubSpeed = 0;
    m_scrubLast = m_position;
    store.request(wanted);
    store.setPlayhead({current, m_playing && !m_waiting, m_scrubbing, m_options.loop, m_speed, m_playing && m_waiting && m_options.loadFirst});
}

void Player::updateAudio(double delta) {
    const float volume = m_options.muted ? 0.0f : m_options.volume * m_options.volume;
    if (!m_session->audioReady || m_speed != 1.0) { m_audio.stop(); return; }
    const auto& info = m_session->clip->info();
    if (!m_audio.playing()) { m_audio.start(m_session->audio, info.audioRate, info.audioChannels, m_position, volume); return; }
    m_audio.setVolume(volume);
    double heard = 0;
    if (!m_audio.position(heard)) return;
    // The picture follows the sound, which is never interrupted. Being ahead only slows the picture down.
    const double error = heard - m_position;
    if (error > 0.25) m_position = heard;
    else m_position += std::clamp(error * 2.0, -0.5, 0.5) * delta;
}

Levels Player::effectiveLevels(const FrameMeta& meta) const {
    const LevelChoice& choice = levels();
    switch (choice.mode) {
    case LevelMode::Bits10: return presetLevels(10);
    case LevelMode::Bits12: return presetLevels(12);
    case LevelMode::Bits14: return presetLevels(14);
    case LevelMode::Bits16: return presetLevels(16);
    case LevelMode::Custom: {
        Levels custom;
        custom.black.fill((float)choice.black);
        custom.white = (float)std::max(choice.white, choice.black + 1);
        return custom;
    }
    default: return autoLevels(m_session->clip->info(), meta, m_session->autoWhite);
    }
}

DevelopSettings Player::develop(const FrameMeta& meta) const {
    const ClipInfo& info = m_session->clip->info();
    DevelopSettings settings;
    settings.levels = effectiveLevels(meta);
    settings.color = solveColor(info, meta, m_options.matrix);
    settings.sensor = info.sensor;
    settings.exposure = std::exp2(m_exposure + info.baselineExposure);
    settings.tone = m_options.tone;
    settings.lensCorrection = m_options.lens;
    settings.targetShort = m_options.targetShort;
    return settings;
}

void Player::updateImage() {
    if (!ready() || !m_shadersReady) return;
    const Clip& clip = *m_session->clip;
    FrameStore& store = *m_session->store;
    const int target = clip.frameAt(m_position);
    const bool sameClip = m_packetPath == m_session->path && m_packet;
    const int shown = sameClip ? m_packet->index : -1;

    PacketPtr next = store.get(target);
    if (!next && shown != target) {
        if (m_playing && !m_scrubbing && !m_waiting) next = store.newestInRange(shown <= target ? shown + 1 : 0, target);
        else if (m_scrubbing) {
            // Show the closest frame already in memory until the exact one arrives.
            const int reach = shown < 0 ? clip.frameCount() : std::abs(shown - target) - 1;
            if (reach >= 0) next = store.nearest(target, reach);
        }
    }
    if (next && (next != m_packet || !sameClip)) {
        m_packet = next;
        m_packetPath = m_session->path;
        m_dirty = true;
        if (m_playing) m_shownTimes.push_back(now());
    }
    while (!m_shownTimes.empty() && now() - m_shownTimes.front() > 1.0) m_shownTimes.pop_front();
    if (!m_dirty || !m_packet || m_packetPath != m_session->path) return;
    m_dirty = false;
    m_renderError.clear();
    if (!m_renderer.render(*m_packet, develop(m_packet->meta), m_renderError) && m_options.targetShort != 1080) {
        toast("Not enough graphics memory, switched to 1080p");
        m_options.targetShort = 1080;
        m_dirty = true;
    }
    const auto turn = m_rotations.find(m_session->path);
    m_imageRotation = displayRotation(clip.info(), m_packet->meta) + (turn == m_rotations.end() ? 0 : turn->second);
}

void Player::updatePreview() {
    if (!ready() || !m_shadersReady) return;
    FrameStore& store = *m_session->store;
    store.requestPreview(m_scrubbing ? -1 : m_hover);
    if (m_hover < 0 || (m_hover == m_previewFrame && !m_previewDirty)) return;
    PacketPtr packet = store.get(m_hover);
    if (!packet) return;
    DevelopSettings settings = develop(packet->meta);
    settings.targetShort = (int)std::round(150 * ui::scale());
    std::string ignored;
    if (m_previewRenderer.render(*packet, settings, ignored)) {
        m_previewFrame = m_hover;
        m_previewDirty = false;
    }
}

// Interface

std::string Player::timecode(double seconds) const {
    const double fps = ready() ? m_session->clip->info().fps : 30;
    const int rounded = std::max(1, (int)std::lround(fps));
    const int64_t frames = (int64_t)std::floor(seconds * rounded + 0.01);
    const int64_t whole = frames / rounded;
    if (whole >= 3600) return format("%lld:%02lld:%02lld:%02lld", whole / 3600, whole / 60 % 60, whole % 60, frames % rounded);
    return format("%02lld:%02lld:%02lld", whole / 60, whole % 60, frames % rounded);
}

bool Player::iconButton(const char* id, Glyph glyph, float size, const char* hint, bool active, bool enabled) {
    const float s = ui::scale();
    ImGui::BeginDisabled(!enabled);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(size, size));
    const bool hovered = ImGui::IsItemHovered() && enabled;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (hovered) draw->AddRectFilled(p, ImVec2(p.x + size, p.y + size), IM_COL32(255, 255, 255, ImGui::IsItemActive() ? 44 : 26), 6 * s);
    const ImVec4 ink = !enabled ? alpha(tok().text, 0.28f) : active ? accentInk() : hovered ? tok().text : tok().text2;
    drawGlyph(draw, glyph, ImVec2(p.x + size / 2, p.y + size / 2), std::round(20 * s), col(ink));
    ui::tooltip(hint);
    ImGui::EndDisabled();
    return pressed;
}

bool Player::chip(const char* id, const std::string& text, const char* hint, bool active) {
    const float s = ui::scale();
    ImFont* font = ui::monoMedium();
    const ImVec2 size(std::round(ui::textSize(font, font->FontSize, text.c_str()).x + 20 * s), std::round(28 * s));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, size);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + size.x, p.y + size.y);
    draw->AddRectFilled(p, q, active ? col(alpha(tok().accent, 0.18f)) : col(ImVec4(1, 1, 1, hovered ? 0.16f : 0.08f)), 5 * s);
    draw->AddText(font, font->FontSize, ImVec2(std::round(p.x + 10 * s), std::round(p.y + (size.y - font->FontSize) / 2)), col(active ? accentInk() : hovered ? tok().text : tok().text2), text.c_str());
    ui::tooltip(hint);
    return pressed;
}

bool Player::beginMenu(const char* id, ImVec2 anchor) {
    ImGui::SetNextWindowPos(anchor, ImGuiCond_Always, ImVec2(1, 1));
    ImGui::SetNextWindowSize(ImVec2(230 * ui::scale(), 0));
    if (!ImGui::BeginPopup(id, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar)) return false;
    m_menuOpen = true;
    return true;
}

bool Player::menuRow(const std::string& label, const std::string& detail, bool selected, bool enabled) {
    const float s = ui::scale();
    const float height = std::round(30 * s), width = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(label.c_str(), ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered() && enabled;
    ImGui::EndDisabled();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (hovered) draw->AddRectFilled(p, ImVec2(p.x + width, p.y + height), col(tok().hover), 5 * s);
    const float center = p.y + height / 2;
    if (selected) ui::icon(ui::Icon::Check, ImVec2(p.x + 8 * s, center - 7 * s), 14 * s, col(accentInk()));
    ui::drawTextCentered(ImVec2(p.x + 30 * s, 0), center, label, width, col(!enabled ? tok().disabled : selected ? accentInk() : tok().text), ui::medium());
    ImFont* mono = ui::mono();
    const float detailWidth = ui::textSize(mono, mono->FontSize, detail.c_str()).x;
    ui::drawTextCentered(ImVec2(p.x + width - detailWidth - 10 * s, 0), center, detail, detailWidth + 2, col(enabled ? tok().dim : tok().disabled), mono);
    if (pressed) ImGui::CloseCurrentPopup();
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + height));
    return pressed;
}

int Player::segmented(const char* id, std::initializer_list<const char*> labels, int selected) {
    const float s = ui::scale();
    const float width = ImGui::GetContentRegionAvail().x, height = std::round(30 * s), cell = width / labels.size();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(p, ImVec2(p.x + width, p.y + height), col(tok().field), 6 * s);
    draw->AddRect(p, ImVec2(p.x + width, p.y + height), col(tok().border), 6 * s);
    int result = -1, i = 0;
    ImGui::PushID(id);
    for (const char* label : labels) {
        const ImVec2 a(std::round(p.x + cell * i), p.y), b(std::round(p.x + cell * (i + 1)), p.y + height);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##cell", ImVec2(b.x - a.x, height))) result = i;
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        const ImVec2 inset(2 * s, 2 * s);
        if (i == selected) {
            draw->AddRectFilled(ImVec2(a.x + inset.x, a.y + inset.y), ImVec2(b.x - inset.x, b.y - inset.y), col(alpha(tok().accent, 0.17f)), 4 * s);
            draw->AddRect(ImVec2(a.x + inset.x, a.y + inset.y), ImVec2(b.x - inset.x, b.y - inset.y), col(alpha(tok().accent, 0.5f)), 4 * s);
        } else if (hovered) draw->AddRectFilled(ImVec2(a.x + inset.x, a.y + inset.y), ImVec2(b.x - inset.x, b.y - inset.y), col(tok().hover), 4 * s);
        ImFont* font = ui::medium();
        const ImVec2 text = ui::textSize(font, font->FontSize, label);
        draw->AddText(font, font->FontSize, ImVec2(std::round((a.x + b.x - text.x) / 2), std::round((a.y + b.y - font->FontSize) / 2)),
            col(i == selected ? accentInk() : hovered ? tok().text : tok().muted), label);
        ++i;
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(width, height));
    return result;
}

bool Player::slider(const char* id, float& value, float low, float high, float width) {
    const float s = ui::scale(), height = std::round(28 * s), knob = 6 * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(width, height));
    const bool active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
    bool changed = false;
    if (active) {
        const float next = low + std::clamp((ImGui::GetIO().MousePos.x - p.x - knob) / (width - 2 * knob), 0.0f, 1.0f) * (high - low);
        changed = next != value;
        value = next;
    }
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float y = std::round(p.y + height / 2), left = p.x + knob, right = p.x + width - knob;
    const float x = left + (value - low) / (high - low) * (right - left);
    const float zero = left + std::clamp((0 - low) / (high - low), 0.0f, 1.0f) * (right - left);
    draw->AddRectFilled(ImVec2(left, y - 1.5f * s), ImVec2(right, y + 1.5f * s), IM_COL32(255, 255, 255, 50), 2 * s);
    draw->AddRectFilled(ImVec2(std::min(zero, x), y - 1.5f * s), ImVec2(std::max(zero, x), y + 1.5f * s), col(hovered || active ? tok().accent : tok().text2), 2 * s);
    draw->AddCircleFilled(ImVec2(x, y), hovered || active ? knob : knob * 0.8f, col(hovered || active ? tok().accent : tok().text), 24);
    return changed;
}

void Player::caption(const char* text) {
    const float s = ui::scale();
    ImGui::Dummy(ImVec2(1, 8 * s));
    ui::drawCaption(ImGui::GetCursorScreenPos(), text, col(tok().dim));
    ImGui::Dummy(ImVec2(1, ui::caption()->FontSize + 4 * s));
}

bool Player::toggle(const char* label, bool& value, bool enabled) {
    const float s = ui::scale(), width = ImGui::GetContentRegionAvail().x, height = std::round(30 * s);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(label, ImVec2(width, height));
    ImGui::EndDisabled();
    if (pressed) value = !value;
    const bool on = value && enabled;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ui::drawTextCentered(p, p.y + height / 2, label, width, col(enabled ? tok().muted : tok().disabled));
    const float w = 32 * s, h = 18 * s, left = p.x + width - w, y = p.y + height / 2;
    draw->AddRectFilled(ImVec2(left, y - h / 2), ImVec2(left + w, y + h / 2), col(on ? tok().accent : tok().borderStrong), h / 2);
    draw->AddCircleFilled(ImVec2(on ? left + w - h / 2 : left + h / 2, y), h / 2 - 3 * s, col(on ? tok().onAccent : tok().text2), 24);
    return pressed;
}

void Player::row(const char* label, const std::string& value, ImU32 color) {
    const float s = ui::scale(), width = ImGui::GetContentRegionAvail().x, height = std::round(22 * s);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ui::drawTextCentered(p, p.y + height / 2, label, width * 0.45f, col(tok().muted));
    ImFont* mono = ui::mono();
    const float size = std::min(ui::textSize(mono, mono->FontSize, value.c_str()).x, width * 0.68f);
    ui::drawTextCentered(ImVec2(p.x + width - size, 0), p.y + height / 2, value, size + 1, color ? color : col(tok().text2), mono);
    ImGui::Dummy(ImVec2(width, height - ImGui::GetStyle().ItemSpacing.y + 4 * s));
}

void Player::shortcuts() {
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    auto pressed = [](ImGuiKey key, bool repeat = false) { return ImGui::IsKeyPressed(key, repeat); };
    if (io.KeyCtrl) {
        if (pressed(ImGuiKey_O)) openDialog();
        return;
    }
    if (pressed(ImGuiKey_Escape) && !m_menuOpen && m_fullscreen) setFullscreen(false);
    if (pressed(ImGuiKey_F) || pressed(ImGuiKey_F11)) setFullscreen(!m_fullscreen);
    if (pressed(ImGuiKey_PageUp) || pressed(ImGuiKey_P)) openIndex(m_index - 1);
    if (pressed(ImGuiKey_PageDown) || pressed(ImGuiKey_N)) openIndex(m_index + 1);
    if (pressed(ImGuiKey_I)) m_options.panel = !m_options.panel;
    if (!ready()) return;
    if (pressed(ImGuiKey_Space) || pressed(ImGuiKey_K)) { play(!m_playing); m_activity = now(); }
    const bool left = pressed(ImGuiKey_LeftArrow, true), right = pressed(ImGuiKey_RightArrow, true);
    if (left || right) {
        if (io.KeyShift) stepFrames(left ? -1 : 1);
        else seek(m_position + (left ? -1 : 1));
        m_activity = now();
    }
    if (pressed(ImGuiKey_Comma, true)) stepFrames(-1);
    if (pressed(ImGuiKey_Period, true)) stepFrames(1);
    if (pressed(ImGuiKey_Home)) seek(0);
    if (pressed(ImGuiKey_End)) seek(m_session->clip->info().duration);
    if (pressed(ImGuiKey_UpArrow, true) || pressed(ImGuiKey_DownArrow, true)) {
        m_options.volume = std::clamp(m_options.volume + (ImGui::IsKeyDown(ImGuiKey_UpArrow) ? 0.05f : -0.05f), 0.0f, 1.0f);
        m_options.muted = false;
        toast(format("Volume %d%%", (int)std::lround(m_options.volume * 100)));
    }
    if (pressed(ImGuiKey_M)) { m_options.muted = !m_options.muted; toast(m_options.muted ? "Muted" : "Sound on"); }
    if (pressed(ImGuiKey_L)) { m_options.loop = !m_options.loop; toast(m_options.loop ? "Repeat on" : "Repeat off"); }
    if (pressed(ImGuiKey_R)) { m_rotations[m_session->path] += 90; m_dirty = true; }
    if (pressed(ImGuiKey_0)) { m_zoom = 1; m_pan = {}; }
}

void Player::drawVideo() {
    if (!m_renderer.output() || !m_shadersReady) return;
    if (m_session && m_session->state == Session::Failed) return;
    // The previous picture stays visible, dimmed, while the next clip opens.
    const bool stale = !m_session || m_packetPath != m_session->path;
    const OutputPlan& plan = m_renderer.plan();
    const float areaWidth = m_width - m_panel * 320 * ui::scale(), areaHeight = (float)m_height;
    const bool turned = (m_imageRotation / 90) & 1;
    const float w = (float)(turned ? plan.height : plan.width), h = (float)(turned ? plan.width : plan.height);
    const float fit = std::min(areaWidth / w, areaHeight / h) * m_zoom;
    PresentView view;
    view.width = std::round(w * fit);
    view.height = std::round(h * fit);
    const float limitX = std::max(0.0f, (view.width - areaWidth) / 2), limitY = std::max(0.0f, (view.height - areaHeight) / 2);
    m_pan.x = std::clamp(m_pan.x, -limitX, limitX);
    m_pan.y = std::clamp(m_pan.y, -limitY, limitY);
    view.centerX = std::floor(areaWidth / 2 + m_pan.x) + std::fmod(view.width, 2.0f) / 2;
    view.centerY = std::floor(areaHeight / 2 + m_pan.y) + std::fmod(view.height, 2.0f) / 2;
    view.rotation = m_imageRotation;
    view.opacity = stale ? 0.35f : 1.0f;
    m_presenter.draw(m_renderer.output(), plan.width, plan.height, view, m_width, m_height);
}

void Player::drawTopBar(float width) {
    const float s = ui::scale(), height = std::round(44 * s);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(width, height * 1.7f), col(ImVec4(0, 0, 0, 0.72f)), col(ImVec4(0, 0, 0, 0.72f)), col(ImVec4(0, 0, 0, 0)), col(ImVec4(0, 0, 0, 0)));
    const float buttonWidth = m_fullscreen ? 0 : std::round(46 * s);
    m_captionRight = width - buttonWidth * 3;
    const std::string name = m_session ? narrow(std::filesystem::path(m_session->path).stem().wstring()) : "MCRAW Player";
    ImFont* bold = ui::semibold();
    const float nameWidth = std::min(ui::textSize(bold, bold->FontSize, name.c_str()).x + 2, m_captionRight - 120 * s);
    ui::drawTextCentered(ImVec2(18 * s, 0), height / 2, name, nameWidth, col(tok().text), bold);
    if (m_playlist.size() > 1)
        ui::drawTextCentered(ImVec2(18 * s + nameWidth + 12 * s, 0), height / 2, format("%d of %d", m_index + 1, (int)m_playlist.size()), 120 * s, col(tok().muted), ui::mono());
    if (m_fullscreen) return;
    const ui::Icon icons[] = {ui::Icon::Minimize, IsZoomed(m_window) ? ui::Icon::Restore : ui::Icon::Maximize, ui::Icon::Close};
    for (int i = 0; i < 3; ++i) {
        const ImVec2 p(m_captionRight + buttonWidth * i, 0);
        ImGui::SetCursorScreenPos(p);
        ImGui::PushID(i);
        const bool pressed = ImGui::InvisibleButton("##caption", ImVec2(buttonWidth, height));
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        if (hovered) draw->AddRectFilled(p, ImVec2(p.x + buttonWidth, height), i == 2 ? IM_COL32(196, 43, 28, 255) : IM_COL32(255, 255, 255, 30));
        const float size = std::round(16 * s);
        ui::icon(icons[i], ImVec2(p.x + (buttonWidth - size) / 2, (height - size) / 2), size, col(hovered ? tok().text : tok().text2));
        if (pressed && i == 0) ShowWindow(m_window, SW_MINIMIZE);
        if (pressed && i == 1) ShowWindow(m_window, IsZoomed(m_window) ? SW_RESTORE : SW_MAXIMIZE);
        if (pressed && i == 2) PostMessageW(m_window, WM_CLOSE, 0, 0);
    }
}

void Player::drawScrubber(ImVec2 origin, float width) {
    const float s = ui::scale(), height = std::round(24 * s);
    const Clip& clip = *m_session->clip;
    const int count = clip.frameCount();
    const double last = std::max(1e-6, clip.frameTime(count - 1));
    ImGui::SetCursorScreenPos(origin);
    ImGui::InvisibleButton("##scrubber", ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    const float fraction = std::clamp((ImGui::GetIO().MousePos.x - origin.x) / width, 0.0f, 1.0f);
    if (ImGui::IsItemActivated()) {
        m_resume = m_playing;
        m_scrubbing = true;
        m_audio.stop();
    }
    if (active && ImGui::IsMousePosValid()) m_position = clip.frameTime(clip.frameAt(fraction * last));
    if (m_scrubbing && !active) {
        m_scrubbing = false;
        m_playing = m_resume;
        m_waiting = m_playing;
        m_waitSince = now();
    }
    m_hover = hovered && !active ? clip.frameAt(fraction * last) : -1;

    const float target = hovered || active ? 1.0f : 0.0f;
    m_scrubGrow += (target - m_scrubGrow) * std::min(1.0f, ImGui::GetIO().DeltaTime * 18);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float y = std::round(origin.y + height / 2), half = (2 + m_scrubGrow) * s;
    draw->AddRectFilled(ImVec2(origin.x, y - half), ImVec2(origin.x + width, y + half), col(ImVec4(1, 1, 1, 0.17f)), half);

    // Frames held in memory.
    if (now() - m_coverageAt > 0.1 || (int)m_coverage.size() != count) {
        m_session->store->coverage(m_coverage);
        m_coverageAt = now();
    }
    const int columns = std::max(1, (int)(width / std::max(1.0f, std::round(s))));
    int runStart = -1;
    for (int c = 0; c <= columns; ++c) {
        bool filled = false;
        if (c < columns) {
            const int a = (int)((int64_t)c * count / columns), b = std::max(a + 1, (int)((int64_t)(c + 1) * count / columns));
            filled = true;
            for (int i = a; i < b && filled; ++i) filled = m_coverage[i] != 0;
        }
        if (filled && runStart < 0) runStart = c;
        if (!filled && runStart >= 0) {
            draw->AddRectFilled(ImVec2(origin.x + width * runStart / columns, y - half), ImVec2(origin.x + width * c / columns, y + half), col(ImVec4(1, 1, 1, 0.24f)), half);
            runStart = -1;
        }
    }
    const float x = origin.x + (float)std::clamp(m_position / last, 0.0, 1.0) * width;
    draw->AddRectFilled(ImVec2(origin.x, y - half), ImVec2(x, y + half), col(tok().accent), half);
    const float knob = (5 + 2.5f * m_scrubGrow) * s;
    draw->AddCircleFilled(ImVec2(x, y + s), knob + s, col(ImVec4(0, 0, 0, 0.35f)), 32);
    draw->AddCircleFilled(ImVec2(x, y), knob, col(tok().accent), 32);

    if (hovered && !active && count > 1) {
        const double time = clip.frameTime(m_hover);
        const float hx = origin.x + fraction * width;
        draw->AddRectFilled(ImVec2(hx - 0.75f * s, y - half - 2 * s), ImVec2(hx + 0.75f * s, y + half + 2 * s), col(tok().text), s);
        const std::string text = timecode(time);
        ImFont* mono = ui::monoMedium();
        const ImVec2 textSize = ui::textSize(mono, mono->FontSize, text.c_str());
        ImDrawList* top = ImGui::GetForegroundDrawList();
        const float bottom = origin.y - 10 * s;
        if (m_previewFrame >= 0 && m_previewRenderer.output()) {
            const OutputPlan& plan = m_previewRenderer.plan();
            const int turn = ((m_imageRotation % 360 + 360) % 360) / 90;
            const float unit = 150 * s / std::min(plan.width, plan.height) * (turn & 1 ? 0.8f : 0.75f);
            const float w = std::round((turn & 1 ? plan.height : plan.width) * unit), h = std::round((turn & 1 ? plan.width : plan.height) * unit);
            const float left = std::round(std::clamp(hx - w / 2, 12 * s, std::max(12 * s, origin.x * 2 + width - w - 12 * s)));
            const ImVec2 a(left, bottom - h), b(left + w, bottom);
            const ImVec2 corners[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            top->AddRectFilled(ImVec2(a.x - 3 * s, a.y - 3 * s), ImVec2(b.x + 3 * s, b.y + 3 * s), IM_COL32(12, 11, 10, 235), 7 * s);
            top->AddImageQuad((ImTextureID)m_previewRenderer.output(), a, ImVec2(b.x, a.y), b, ImVec2(a.x, b.y),
                corners[(4 - turn) % 4], corners[(5 - turn) % 4], corners[(6 - turn) % 4], corners[(7 - turn) % 4]);
            const ImVec2 t(std::round(left + (w - textSize.x) / 2), std::round(b.y - textSize.y - 7 * s));
            top->AddRectFilled(ImVec2(t.x - 6 * s, t.y - 3 * s), ImVec2(t.x + textSize.x + 6 * s, t.y + textSize.y + 3 * s), IM_COL32(12, 11, 10, 205), 4 * s);
            top->AddText(mono, mono->FontSize, t, col(tok().text), text.c_str());
        } else {
            const ImVec2 t(std::round(hx - textSize.x / 2), std::round(bottom - textSize.y - 4 * s));
            top->AddRectFilled(ImVec2(t.x - 7 * s, t.y - 4 * s), ImVec2(t.x + textSize.x + 7 * s, t.y + textSize.y + 4 * s), IM_COL32(12, 11, 10, 230), 5 * s);
            top->AddText(mono, mono->FontSize, t, col(tok().text), text.c_str());
        }
    }
}

void Player::drawControls(float width, float height) {
    const float s = ui::scale();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float bar = std::round(104 * s), top = height - bar;
    draw->AddRectFilledMultiColor(ImVec2(0, top - 50 * s), ImVec2(width, height), col(ImVec4(0, 0, 0, 0)), col(ImVec4(0, 0, 0, 0)), col(ImVec4(0, 0, 0, 0.88f)), col(ImVec4(0, 0, 0, 0.88f)));
    const float margin = std::round(20 * s);
    const bool usable = ready();
    if (usable) drawScrubber(ImVec2(margin, top + 12 * s), width - 2 * margin);
    else m_hover = -1;

    const float center = std::round(height - 36 * s), button = std::round(36 * s);
    // Previous, play and next sit in the middle of the bar.
    const float playSize = std::round(48 * s), groupGap = std::round(12 * s);
    const float groupLeft = std::round(width / 2 - playSize / 2 - groupGap - button), groupRight = std::round(width / 2 + playSize / 2 + groupGap + button);
    float x = groupLeft;
    auto place = [&](float size) { ImGui::SetCursorScreenPos(ImVec2(std::round(x), std::round(center - size / 2))); x += size + 4 * s; };
    place(button);
    if (iconButton("##previous", Glyph::Previous, button, "Previous clip (P)", false, m_index > 0)) m_nextIndex = m_index - 1;
    {
        const float size = playSize;
        x = std::round(width / 2 - size / 2);
        place(size);
        const ImVec2 p = ImGui::GetCursorScreenPos(), middle(p.x + size / 2, p.y + size / 2);
        ImGui::BeginDisabled(!usable);
        if (ImGui::InvisibleButton("##play", ImVec2(size, size))) play(!m_playing);
        const bool hovered = ImGui::IsItemHovered();
        ImGui::EndDisabled();
        draw->AddCircleFilled(middle, size / 2 * (hovered ? 1.05f : 1.0f), col(usable ? hovered ? ui::shade(tok().accent, 0.12f) : tok().accent : alpha(tok().text, 0.2f)), 48);
        drawGlyph(draw, m_playing ? Glyph::Pause : Glyph::Play, ImVec2(middle.x + (m_playing ? 0 : s), middle.y), std::round(23 * s), col(tok().onAccent));
        ui::tooltip(m_playing ? "Pause (Space)" : "Play (Space)");
    }
    x = groupRight - button;
    place(button);
    if (iconButton("##next", Glyph::Next, button, "Next clip (N)", false, m_index + 1 < (int)m_playlist.size())) m_nextIndex = m_index + 1;

    x = margin - 6 * s;

    const bool roomy = width > 900 * s;
    if (!usable || m_session->clip->info().audioChannels > 0) {
        place(button);
        const bool silent = m_options.muted || m_options.volume <= 0.001f;
        if (iconButton("##mute", silent ? Glyph::Muted : Glyph::Volume, button, silent ? "Sound on (M)" : "Mute (M)")) m_options.muted = !m_options.muted;
        if (roomy) {
            ImGui::SetCursorScreenPos(ImVec2(std::round(x), std::round(center - 14 * s)));
            float volume = m_options.muted ? 0 : m_options.volume;
            if (slider("##volume", volume, 0, 1, 84 * s)) { m_options.volume = volume; m_options.muted = false; }
            x += 96 * s;
        }
    }
    if (usable) {
        ImFont* mono = ui::monoMedium();
        const std::string current = timecode(m_position), total = " / " + timecode(m_session->clip->frameTime(m_session->clip->frameCount() - 1));
        const float y = std::round(center - mono->FontSize / 2);
        x += 6 * s;
        draw->AddText(mono, mono->FontSize, ImVec2(std::round(x), y), col(tok().text), current.c_str());
        x += ui::textSize(mono, mono->FontSize, current.c_str()).x;
        if (x + ui::textSize(mono, mono->FontSize, total.c_str()).x < groupLeft - 8 * s)
            draw->AddText(mono, mono->FontSize, ImVec2(std::round(x), y), col(tok().muted), total.c_str());
        x += ui::textSize(mono, mono->FontSize, total.c_str()).x + 16 * s;
    }
    const float leftEnd = std::max(x, groupRight + 12 * s);

    // Right side, laid out from the edge.
    float r = width - margin + 6 * s;
    auto placeRight = [&](float size, float tall) { r -= size; ImGui::SetCursorScreenPos(ImVec2(std::round(r), std::round(center - tall / 2))); r -= 4 * s; };
    placeRight(button, button);
    if (iconButton("##fullscreen", m_fullscreen ? Glyph::Windowed : Glyph::Fullscreen, button, m_fullscreen ? "Exit full screen (F)" : "Full screen (F)")) setFullscreen(!m_fullscreen);
    placeRight(button, button);
    if (iconButton("##panel", Glyph::Sliders, button, "Image and clip details (I)", m_options.panel)) m_options.panel = !m_options.panel;
    placeRight(button, button);
    if (iconButton("##loop", Glyph::Loop, button, m_options.loop ? "Repeat is on (L)" : "Repeat (L)", m_options.loop)) m_options.loop = !m_options.loop;
    if (!usable) return;
    r -= 6 * s;
    const float menuY = center - 24 * s;
    auto rightChip = [&](const char* id, const char* popup, const std::string& text, const char* hint, bool active) {
        ImFont* font = ui::monoMedium();
        const float size = std::round(ui::textSize(font, font->FontSize, text.c_str()).x + 20 * s);
        if (r - size < leftEnd) return ImVec2(-1, 0);
        placeRight(size, 28 * s);
        const ImVec2 anchor(r + 4 * s + size, menuY);
        r -= 2 * s;
        if (chip(id, text, hint, active)) ImGui::OpenPopup(popup);
        return anchor;
    };

    const Clip& clip = *m_session->clip;
    const FrameMeta& meta = m_session->firstMeta;
    const char* resolution = "Native";
    for (const auto& item : kResolutions) if (item.target == m_options.targetShort) resolution = item.name;
    ImVec2 anchor = rightChip("##resolution", "##resolutionMenu", resolution, "Playback resolution", false);
    if (anchor.x > 0 && beginMenu("##resolutionMenu", anchor)) {
        for (const auto& item : kResolutions) {
            const bool available = item.target == 0 || item.target < std::min(meta.width, meta.height);
            OutputPlan plan = planOutput(meta.width, meta.height, item.target);
            if (displayRotation(clip.info(), meta) / 90 & 1) std::swap(plan.width, plan.height);
            if (menuRow(item.name, available ? format("%d x %d", plan.width, plan.height) : "Above native", item.target == m_options.targetShort, available)) {
                m_options.targetShort = item.target;
                m_dirty = true;
            }
        }
        ImGui::EndPopup();
    }

    LevelChoice& choice = levels();
    const Levels automatic = autoLevels(clip.info(), meta, m_session->autoWhite);
    const int automaticBits = bitDepth(automatic.white);
    std::string levelText = "Auto " + std::to_string(automaticBits) + "-bit";
    if (choice.mode == LevelMode::Custom) levelText = format("%d / %d", choice.black, choice.white);
    else if (choice.mode != LevelMode::Auto) levelText = std::to_string(8 + 2 * (int)choice.mode) + "-bit";
    anchor = rightChip("##levels", "##levelsMenu", levelText, "Black and white levels", choice.mode != LevelMode::Auto);
    if (anchor.x > 0 && beginMenu("##levelsMenu", anchor)) {
        auto detail = [](const Levels& l) { return format("%d / %d", (int)std::lround(l.black[0]), (int)l.white); };
        if (menuRow("Automatic", detail(automatic), choice.mode == LevelMode::Auto)) { choice.mode = LevelMode::Auto; m_dirty = m_previewDirty = true; }
        for (int i = 1; i <= 4; ++i) {
            const int bits = 8 + 2 * i;
            if (menuRow(std::to_string(bits) + "-bit", detail(presetLevels(bits)), choice.mode == (LevelMode)i)) { choice.mode = (LevelMode)i; m_dirty = m_previewDirty = true; }
        }
        if (menuRow("Custom...", "", choice.mode == LevelMode::Custom)) {
            const Levels start = effectiveLevels(meta);
            choice = {LevelMode::Custom, (int)std::lround(start.black[0]), (int)start.white};
            m_options.panel = true;
            m_dirty = m_previewDirty = true;
        }
        ImGui::EndPopup();
    }

    auto speedText = [](double speed) { return speed == 1 ? std::string("1x") : speed == 2 ? std::string("2x") : format("%gx", speed); };
    anchor = rightChip("##speed", "##speedMenu", speedText(m_speed), "Playback speed", m_speed != 1);
    if (anchor.x > 0 && beginMenu("##speedMenu", anchor)) {
        for (double speed : kSpeeds)
            if (menuRow(speedText(speed), format("%.4g fps", clip.info().fps * speed), speed == m_speed)) { m_speed = speed; m_audio.stop(); }
        ImGui::EndPopup();
    }

    // Tell when the drive cannot deliver every frame.
    const double stride = m_session->store->stride();
    if (m_playing && stride > 1) {
        const std::string text = format("Drive limit, %d of %d fps", (int)std::lround(clip.info().fps / stride), (int)std::lround(clip.info().fps));
        ImFont* font = ui::medium();
        const float size = ui::textSize(font, font->FontSize, text.c_str()).x;
        if (r - size - 8 * s > leftEnd) {
            const ImVec2 p(std::round(r - size - 8 * s), std::round(center - font->FontSize / 2));
            draw->AddText(font, font->FontSize, p, col(tok().gold), text.c_str());
            ImGui::SetCursorScreenPos(p);
            if (ImGui::InvisibleButton("##drive", ImVec2(size, font->FontSize))) {
                m_options.loadFirst = true;
                seek(m_position);
            }
            ui::tooltip("This drive is slower than the clip.\nClick to load clips into memory first and play every frame.");
        }
    }
}

void Player::drawPanel(float x, float top, float width, float height) {
    const float s = ui::scale();
    ImGui::SetNextWindowPos(ImVec2(x, top));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18 * s, 8 * s));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, tok().surface);
    ImGui::Begin("##image", nullptr, ImGuiWindowFlags_NoDecoration & ~ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (!ready()) { ImGui::End(); return; }
    const Clip& clip = *m_session->clip;
    const ClipInfo& info = clip.info();
    const FrameMeta& meta = m_packet && m_packetPath == m_session->path ? m_packet->meta : m_session->firstMeta;
    LevelChoice& choice = levels();
    auto changed = [&] { m_dirty = m_previewDirty = true; };

    caption("Levels");
    const int mode = segmented("levels", {"Auto", "10", "12", "14", "16"}, choice.mode == LevelMode::Custom ? -1 : (int)choice.mode);
    if (mode >= 0) { choice.mode = (LevelMode)mode; changed(); }
    const Levels current = effectiveLevels(meta);
    int black = (int)std::lround(current.black[0]), white = (int)std::lround(current.white);
    const float half = (ImGui::GetContentRegionAvail().x - 10 * s) / 2;
    ImGui::PushFont(ui::mono());
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::SetNextItemWidth(half);
    bool edited = ImGui::DragInt("##black", &black, std::max(0.2f, white / 4000.0f), 0, white - 1, "Black %d", ImGuiSliderFlags_AlwaysClamp);
    ui::tooltip("Drag to change, double-click to type");
    ImGui::SameLine(0, 10 * s);
    ImGui::SetNextItemWidth(half);
    edited |= ImGui::DragInt("##white", &white, std::max(1.0f, white / 400.0f), black + 1, 65535, "White %d", ImGuiSliderFlags_AlwaysClamp);
    ui::tooltip("Drag to change, double-click to type");
    ImGui::PopStyleVar();
    ImGui::PopFont();
    if (edited) { choice = {LevelMode::Custom, black, white}; changed(); }
    const float recordedWhite = meta.hasWhite ? meta.white : info.white, recordedBlack = meta.hasBlack ? meta.black[0] : info.black[0];
    row("In the file", format("%g / %g", std::round(recordedBlack * 10) / 10, recordedWhite), m_session->autoWhite != recordedWhite ? col(tok().gold) : 0);
    if (m_session->autoWhite != recordedWhite && choice.mode == LevelMode::Auto) {
        ImGui::PushStyleColor(ImGuiCol_Text, tok().dim);
        ImGui::TextWrapped("The file says %d-bit but holds %d-bit data. Automatic levels correct this.", bitDepth(recordedWhite), bitDepth(m_session->autoWhite));
        ImGui::PopStyleColor();
    }

    caption("Color matrix");
    const int matrix = segmented("matrix", {"Forward", "Color", "Off"}, (int)m_options.matrix);
    if (matrix >= 0) { m_options.matrix = (MatrixMode)matrix; changed(); }
    const ColorSolution solution = solveColor(info, meta, m_options.matrix);
    row("Source", solution.usedForward ? "Forward matrix in file" : solution.usedColor ? "Color matrix in file" : "Camera RGB");
    if (solution.temperature > 0) row("White balance", format("%d K", (int)std::lround(solution.temperature / 10) * 10));

    caption("Picture");
    const int tone = segmented("tone", {"Natural", "Rec.709", "Log"}, (int)m_options.tone);
    if (tone >= 0) { m_options.tone = (ToneMode)tone; changed(); }
    row("Exposure", format("%+.1f EV", m_exposure));
    if (slider("##exposure", m_exposure, -4, 4, ImGui::GetContentRegionAvail().x)) {
        m_exposure = std::round(m_exposure * 10) / 10;
        changed();
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) { m_exposure = 0; changed(); }
    if (toggle("Lens shading correction", m_options.lens, !meta.shading.empty())) changed();

    caption("Clip");
    if (!info.camera.empty()) row("Camera", info.camera);
    if (info.focalLength > 0) row("Lens", info.aperture > 0 ? format("%.0f mm f/%.2g", info.focalLength, info.aperture) : format("%.0f mm", info.focalLength));
    if (meta.exposureNs > 0) row("Exposure time", meta.exposureNs > 3e8 ? format("%.1f s", meta.exposureNs / 1e9) : format("1/%d s", (int)std::lround(1e9 / meta.exposureNs)));
    if (meta.iso > 0) row("ISO", std::to_string(meta.iso));
    row("Recorded size", format("%d x %d", meta.width, meta.height));
    row("Frame rate", info.timelapse ? format("Timelapse, 1 per %.3g s", 1 / info.captureFps) : format("%.2f fps", info.captureFps));
    row("Frames", std::to_string(clip.frameCount()));
    row("Data rate", format("%.0f MB/s", info.averageFrameBytes * info.fps / 1e6));

    caption("Playback");
    toggle("Load first for full frame rate", m_options.loadFirst);
    row("Showing", m_playing && !m_waiting ? format("%d fps", (int)m_shownTimes.size()) : "Paused");
    row("Output", format("%d x %d", m_renderer.plan().width, m_renderer.plan().height));
    if (m_session->store->bytesPerSecond() > 0) row("Drive speed", format("%.0f MB/s", m_session->store->bytesPerSecond() / 1e6));
    row("In memory", format("%.1f GB", m_session->store->cachedBytes() / 1e9));
    ImGui::Dummy(ImVec2(1, 10 * s));
    ImGui::End();
}

void Player::drawCenter(float width, float height) {
    const float s = ui::scale();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 center(width / 2, height / 2);
    auto message = [&](const char* title, const std::string& detail) {
        ImFont* font = ui::title();
        ImVec2 size = ui::textSize(font, font->FontSize, title);
        draw->AddText(font, font->FontSize, ImVec2(std::round(center.x - size.x / 2), std::round(center.y - size.y)), col(tok().text), title);
        size = ui::textSize(ImGui::GetFont(), ImGui::GetFontSize(), detail.c_str());
        draw->AddText(ImVec2(std::round(center.x - size.x / 2), std::round(center.y + 8 * s)), col(tok().muted), detail.c_str());
    };
    if (!m_session) message("Drop an MCRAW clip here", "or press Ctrl+O to choose one");
    else if (m_session->state == Session::Failed) message("This clip cannot be played", m_session->error);
    else if (!m_shaderError.empty()) message("The player could not start", m_shaderError);
    else if (!m_renderError.empty()) message("This frame cannot be shown", m_renderError);
    else {
        const double since = m_session->state == Session::Loading || m_packetPath != m_session->path ? now() - m_session->openedAt
            : m_waiting && m_playing ? now() - m_waitSince : 0;
        if (since > 0.35) {
            const float angle = (float)std::fmod(now() * 5, 6.2831853);
            draw->PathArcTo(center, 20 * s, angle, angle + 4.4f, 40);
            draw->PathStroke(col(tok().accent), 0, 3 * s);
            if (m_options.loadFirst && ready() && m_waiting && m_loadProgress < 1) {
                const std::string text = format("Loading for full frame rate, %d%%", (int)(m_loadProgress * 100));
                const ImVec2 size = ui::textSize(ImGui::GetFont(), ImGui::GetFontSize(), text.c_str());
                draw->AddText(ImVec2(std::round(center.x - size.x / 2), std::round(center.y + 34 * s)), col(tok().text), text.c_str());
            }
        }
    }
    const double age = now() - m_toastAt;
    if (age < 1.3) {
        const float fade = (float)std::clamp((1.3 - age) / 0.3, 0.0, 1.0);
        ImFont* font = ui::medium();
        const ImVec2 size = ui::textSize(font, font->FontSize, m_toast.c_str());
        const ImVec2 p(std::round(center.x - size.x / 2), std::round(64 * s));
        draw->AddRectFilled(ImVec2(p.x - 14 * s, p.y - 8 * s), ImVec2(p.x + size.x + 14 * s, p.y + size.y + 8 * s), col(ImVec4(0.05f, 0.045f, 0.04f, 0.88f * fade)), 7 * s);
        draw->AddText(font, font->FontSize, p, col(alpha(tok().text, fade)), m_toast.c_str());
    }
}

void Player::drawInterface() {
    const float s = ui::scale(), delta = ImGui::GetIO().DeltaTime;
    const float width = (float)m_width, height = (float)m_height;
    const float panelTarget = m_options.panel && width > 640 * s ? 1.0f : 0.0f;
    m_panel += (panelTarget - m_panel) * std::min(1.0f, delta * 16);
    if (std::abs(m_panel - panelTarget) < 0.004f) m_panel = panelTarget;
    const float panelWidth = std::round(320 * s * m_panel), videoWidth = width - panelWidth;

    // The controls fade out while a clip plays and the mouse rests.
    POINT cursor{};
    GetCursorPos(&cursor);
    if (std::abs(cursor.x - m_cursor.x) + std::abs(cursor.y - m_cursor.y) > 2) { m_cursor = cursor; m_activity = now(); }
    const bool keep = !m_playing || m_scrubbing || m_menuOpen || m_overChrome || !ready();
    const bool visible = keep || now() - m_activity < 2.2;
    m_chrome = std::clamp(m_chrome + (visible ? delta * 9 : -delta * 4), 0.0f, 1.0f);
    m_menuOpen = false;

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##player", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    drawCenter(videoWidth, height);

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool shown = m_chrome > 0.01f;
    const bool inside = mouse.x >= 0 && mouse.y >= 0 && mouse.x < videoWidth && mouse.y < height;
    m_overChrome = shown && inside && (mouse.y > height - 104 * s || mouse.y < 44 * s) && GetForegroundWindow() == m_window;

    // Picture area: click plays, double-click toggles full screen, wheel zooms, dragging moves a zoomed picture.
    ImGui::SetCursorScreenPos(ImVec2(0, 44 * s));
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##picture", ImVec2(std::max(1.0f, videoWidth), std::max(1.0f, height - 44 * s - (shown ? 104 * s : 0))));
    if (ImGui::IsItemHovered()) {
        const float wheel = ImGui::GetIO().MouseWheel;
        if (wheel != 0 && ready()) {
            const float next = std::clamp(m_zoom * std::pow(1.2f, wheel), 1.0f, 16.0f), change = next / m_zoom;
            const ImVec2 anchor(mouse.x - videoWidth / 2, mouse.y - height / 2);
            m_pan = ImVec2(anchor.x - (anchor.x - m_pan.x) * change, anchor.y - (anchor.y - m_pan.y) * change);
            m_zoom = next;
            toast(format("Zoom %d%%", (int)std::lround(m_zoom * 100)));
        }
        if (ImGui::IsMouseDoubleClicked(0)) { m_clickPending = false; setFullscreen(!m_fullscreen); }
    }
    if (ImGui::IsItemActivated()) m_panned = ImGui::IsMouseDoubleClicked(0);
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0, 4 * s)) {
        m_panned = true;
        m_pan.x += ImGui::GetIO().MouseDelta.x;
        m_pan.y += ImGui::GetIO().MouseDelta.y;
    }
    if (ImGui::IsItemDeactivated() && !m_panned) { m_clickPending = true; m_clickAt = now(); }
    // Wait for a possible second click before toggling playback.
    if (m_clickPending && now() - m_clickAt > 0.22) { m_clickPending = false; play(!m_playing); }

    if (shown) {
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, m_chrome);
        drawControls(videoWidth, height);
        drawTopBar(width);
        ImGui::PopStyleVar();
    } else {
        m_hover = -1;
        if (inside && GetForegroundWindow() == m_window) ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    }
    ImGui::End();
    if (panelWidth > 1) drawPanel(videoWidth, m_fullscreen ? 0 : std::round(44 * s), std::round(320 * s), height - (m_fullscreen ? 0 : std::round(44 * s)));
}

void Player::frame() {
    if (m_rendering || !m_imgui) return;
    m_rendering = true;
    if (m_resize) {
        m_resize = false;
        RECT client{};
        GetClientRect(m_window, &client);
        if (client.right > 0 && client.bottom > 0) {
            m_context->OMSetRenderTargets(0, nullptr, nullptr);
            m_target.Reset();
            m_swap->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);
            createTarget();
        }
    }
    if (m_rescale) { m_rescale = false; applyScale(); }
    if (!m_shadersReady && m_shaderJob.valid() && m_shaderJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_shadersReady = m_shaderJob.get();
        if (m_shadersReady) {
            m_shaderError.clear();
            m_renderer.initialize(m_device.Get(), m_context.Get(), &m_shaders);
            m_previewRenderer.initialize(m_device.Get(), m_context.Get(), &m_shaders);
            m_presenter.initialize(m_device.Get(), m_context.Get(), &m_shaders);
        } else if (m_shaderError.empty()) m_shaderError = "The graphics card is not supported.";
    }
    if (m_nextIndex >= 0) openIndex(std::exchange(m_nextIndex, -1));
    const double time = now(), delta = std::min(0.25, time - m_last);
    m_last = time;
    updateClock(delta);
    updateImage();
    updatePreview();

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    shortcuts();
    drawInterface();
    ImGui::Render();

    if (!IsIconic(m_window) && m_target) {
        const float background[4] = {0.02f, 0.019f, 0.018f, 1};
        ID3D11RenderTargetView* target = m_target.Get();
        m_context->OMSetRenderTargets(1, &target, nullptr);
        m_context->ClearRenderTargetView(target, background);
        drawVideo();
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        m_occluded = m_swap->Present(1, 0) == DXGI_STATUS_OCCLUDED;
    }
    m_rendering = false;
}

int Player::loop() {
    while (!m_quit) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) m_quit = true;
        }
        if (m_quit) break;
        frame();
        const bool hidden = IsIconic(m_window) || m_occluded;
        const bool still = !m_playing && now() - m_activity > 1.0 && now() - m_toastAt > 1.5;
        if (hidden || still) MsgWaitForMultipleObjectsEx(0, nullptr, hidden ? 40 : 25, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
    saveOptions();
    m_audio.stop();
    m_session.reset();
    m_retired.clear();
    if (m_shaderJob.valid()) m_shaderJob.wait();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    return 0;
}

void Player::setFullscreen(bool on) {
    if (on == m_fullscreen) return;
    m_fullscreen = on;
    const LONG_PTR style = GetWindowLongPtrW(m_window, GWL_STYLE);
    if (on) {
        GetWindowPlacement(m_window, &m_placement);
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(m_window, MONITOR_DEFAULTTONEAREST), &monitor);
        const RECT& r = monitor.rcMonitor;
        SetWindowLongPtrW(m_window, GWL_STYLE, (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
        SetWindowPos(m_window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    } else {
        SetWindowLongPtrW(m_window, GWL_STYLE, (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(m_window, &m_placement);
        SetWindowPos(m_window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    m_resize = true;
    m_activity = now();
}

LRESULT Player::hitTest(LPARAM lParam) {
    POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    ScreenToClient(m_window, &p);
    if (m_fullscreen) return HTCLIENT;
    RECT client{};
    GetClientRect(m_window, &client);
    if (!IsZoomed(m_window)) {
        const int border = (int)std::lround(6 * m_dpi);
        const bool left = p.x < border, right = p.x >= client.right - border, top = p.y < border, bottom = p.y >= client.bottom - border;
        if (top) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
        if (bottom) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
    }
    return p.y < 44 * ui::scale() && p.x < m_captionRight ? HTCAPTION : HTCLIENT;
}

LRESULT Player::message(HWND window, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (m_imgui && ImGui_ImplWin32_WndProcHandler(window, msg, wParam, lParam)) return TRUE;
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wParam) {
            if (IsZoomed(window) && !m_fullscreen) {
                // A maximized window reaches past the monitor by its frame.
                auto& area = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0];
                const UINT dpi = GetDpiForWindow(window);
                const int x = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                const int y = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                area.left += x; area.right -= x; area.top += y; area.bottom -= y;
            }
            return 0;
        }
        break;
    case WM_NCHITTEST: return hitTest(lParam);
    case WM_NCACTIVATE: return DefWindowProcW(window, msg, wParam, -1);
    case WM_ERASEBKGND: return 1;
    case WM_GETMINMAXINFO: {
        const float dpi = GetDpiForWindow(window) / 96.0f;
        reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = {(LONG)(560 * dpi), (LONG)(360 * dpi)};
        return 0;
    }
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) {
            m_resize = true;
            if (m_inSizeMove) frame();
        }
        return 0;
    case WM_ENTERSIZEMOVE: m_inSizeMove = true; SetTimer(window, 1, 8, nullptr); return 0;
    case WM_EXITSIZEMOVE: m_inSizeMove = false; KillTimer(window, 1); return 0;
    case WM_TIMER: if (wParam == 1) frame(); return 0;
    case WM_DPICHANGED: {
        const RECT& r = *reinterpret_cast<RECT*>(lParam);
        m_dpi = HIWORD(wParam) / 96.0f;
        m_rescale = true;
        if (!m_fullscreen) SetWindowPos(window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wParam;
        const UINT length = DragQueryFileW(drop, 0, nullptr, 0);
        std::wstring file(length + 1, L'\0');
        DragQueryFileW(drop, 0, file.data(), length + 1);
        file.resize(length);
        DragFinish(drop);
        if (isClip(file)) openPath(file);
        else toast("Only MCRAW clips can be played");
        return 0;
    }
    case WM_SYSCOMMAND: if ((wParam & 0xFFF0) == SC_KEYMENU) return 0; break;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window, msg, wParam, lParam);
}

} // namespace

int run(HINSTANCE instance, const std::wstring& path) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SetCurrentProcessExplicitAppUserModelID(L"JohnTheFarm3r.FastEnough.Player");
    timeBeginPeriod(1);
    int result = 1;
    {
        auto player = std::make_unique<Player>();
        g_player = player.get();
        if (player->create(instance, path)) result = player->loop();
        g_player = nullptr;
    }
    timeEndPeriod(1);
    CoUninitialize();
    return result;
}

bool launch(const std::wstring& path) {
    std::wstring exe(32768, L'\0');
    exe.resize(GetModuleFileNameW(nullptr, exe.data(), (DWORD)exe.size()));
    std::wstring command = L"\"" + exe + L"\" --play \"" + path + L"\"";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return false;
    AllowSetForegroundWindow(process.dwProcessId);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

} // namespace player
