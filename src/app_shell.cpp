#include "app.h"
#include "ui_widgets.h"
#include "device_dokan.h"
#include <algorithm>
#include <cctype>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <shellapi.h>

extern bool g_reallyQuit;
extern HWND g_mainHwnd;
std::vector<DetectedNic> enumerateNics();

App::Workspace App::currentWorkspace() const {
    if (m_showAppsWorkspace) return Workspace::Apps;
    if (m_showBackupManager) return Workspace::Backups;
    if (m_showConnectionsWorkspace) return Workspace::Devices;
    if (m_showSettingsWorkspace) return Workspace::Settings;
    return Workspace::Files;
}

void App::switchWorkspace(Workspace workspace) {
    if (workspace == currentWorkspace()) return;
    m_showAppsWorkspace = m_showBackupManager = m_showConnectionsWorkspace = m_showSettingsWorkspace = false;
    switch (workspace) {
    case Workspace::Files:
        m_lastFocusedPanel = &m_rightPanel;
        break;
    case Workspace::Apps: {
        int slot = m_lastFocusedPanel ? m_lastFocusedPanel->deviceSlot : 0;
        m_appsWorkspacePanel.isAndroid = true;
        m_appsWorkspacePanel.isApps = true;
        m_appsWorkspacePanel.deviceSlot = slot;
        m_appsWorkspacePanel.needsRefresh = true;
        m_showAppsWorkspace = true;
        break;
    }
    case Workspace::Backups:
        m_backupManagerNeedsAppRefresh = m_backupManagerNeedsBackupRefresh = true;
        m_backupRootAccess = BackupRootAccess::Unknown;
        m_backupRootAccessSerial.clear();
        m_showBackupManager = true;
        break;
    case Workspace::Devices:
        m_connectionsWorkspacePanel.isConnections = true;
        m_showConnectionsWorkspace = true;
        break;
    case Workspace::Settings:
        m_showSettingsWorkspace = true;
        break;
    }
}

void App::openSupportPage() {
    ShellExecuteW(nullptr, L"open", L"https://ko-fi.com/johnthefarmer", nullptr, nullptr, SW_SHOWNORMAL);
}

void App::renderNavRail(float, float) {}

bool App::isTitleBarDragArea(float x, float y) const {
    if (y < 0 || y >= m_titleBarHeight) return false;
    for (const ImVec4& r : m_titleBarControls)
        if (x >= r.x && x < r.z && y >= r.y && y < r.w) return false;
    return true;
}

void App::renderTitleBar(float height) {
    const float s = ui::scale();
    const ui::Tokens& t = ui::tok();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();
    const float width = ImGui::GetWindowWidth();
    const float centerY = std::round(origin.y + height * 0.5f);
    m_titleBarHeight = height;
    m_titleBarControls.clear();
    draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), ui::col(t.titleBar));

    // App mark: outlined square with a mono F.
    float x = origin.x + std::round(12 * s);
    {
        const float size = std::round(18 * s);
        const ImVec2 a(x, std::round(centerY - size * 0.5f));
        draw->AddRect(a, ImVec2(a.x + size, a.y + size), ui::col(t.accent), 3 * s, 0, std::max(1.0f, 1.5f * s));
        ImFont* font = ui::monoMedium();
        const ImVec2 letter = ui::textSize(font, font->FontSize, "F");
        draw->AddText(font, font->FontSize, ImVec2(std::round(a.x + (size - letter.x) * 0.5f), std::round(a.y + (size - font->FontSize) * 0.5f)),
            ui::col(t.accent), "F");
        x += size + std::round(10 * s);
    }
    ImFont* bold = ui::semibold();
    const float nameW = ui::textSize(bold, bold->FontSize, "Fast Enough?").x;
    draw->AddText(bold, bold->FontSize, ImVec2(x, std::round(centerY - bold->FontSize * 0.5f)), ui::col(t.text), "Fast Enough?");
    x += nameW + std::round(10 * s);

    // Window controls.
    const float buttonW = std::round(44 * s);
    const float controlsW = buttonW * 3;
    const float controlsX = origin.x + width - controlsW;
    auto windowButton = [&](const char* id, ui::Icon glyph, float bx, bool close) {
        ImGui::SetCursorScreenPos(ImVec2(bx, origin.y));
        const bool pressed = ImGui::InvisibleButton(id, ImVec2(buttonW, height));
        const bool hovered = ImGui::IsItemHovered();
        const bool held = ImGui::IsItemActive();
        m_titleBarControls.push_back(ImVec4(bx - origin.x, 0, bx - origin.x + buttonW, height));
        if (hovered || held) {
            const ImVec4 fill = close ? ui::hex(held ? 0xA3261A : 0xC42B1C) : (held ? t.pressed : t.hover);
            draw->AddRectFilled(ImVec2(bx, origin.y), ImVec2(bx + buttonW, origin.y + height), ui::col(fill));
        }
        const float glyphSize = std::round(14 * s);
        const ImVec4 ink = close && (hovered || held) ? ui::hex(0xFFFFFF) : hovered ? t.text : t.muted;
        ui::icon(glyph, ImVec2(std::round(bx + (buttonW - glyphSize) * 0.5f), std::round(centerY - glyphSize * 0.5f)), glyphSize, ui::col(ink));
        return pressed;
    };
    const bool maximized = g_mainHwnd && IsZoomed(g_mainHwnd);
    if (windowButton("##WindowMinimize", ui::Icon::Minimize, controlsX, false) && g_mainHwnd) ShowWindow(g_mainHwnd, SW_MINIMIZE);
    ui::tooltip("Minimize");
    if (windowButton("##WindowMaximize", maximized ? ui::Icon::Restore : ui::Icon::Maximize, controlsX + buttonW, false) && g_mainHwnd)
        ShowWindow(g_mainHwnd, maximized ? SW_RESTORE : SW_MAXIMIZE);
    ui::tooltip(maximized ? "Restore" : "Maximize");
    if (windowButton("##WindowClose", ui::Icon::Close, controlsX + buttonW * 2, true) && g_mainHwnd) PostMessageW(g_mainHwnd, WM_CLOSE, 0, 0);
    ui::tooltip("Close");

    // Command search, right aligned before the window controls.
    const float searchH = std::round(26 * s);
    const float searchRight = controlsX - std::round(10 * s);
    const float searchW = std::round(std::min(360 * s, searchRight - x - 24 * s));
    if (searchW > 140 * s) {
        const ImVec2 a(std::round(searchRight - searchW), std::round(centerY - searchH * 0.5f));
        const ImVec2 b(a.x + searchW, a.y + searchH);
        ImGui::SetCursorScreenPos(a);
        if (ImGui::InvisibleButton("##CommandSearch", ImVec2(searchW, searchH))) m_showCommandPalette = true;
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
        m_titleBarControls.push_back(ImVec4(a.x - origin.x, a.y - origin.y, b.x - origin.x, b.y - origin.y));
        draw->AddRectFilled(a, b, ui::col(t.field), 4 * s);
        draw->AddRect(a, b, ui::col(hovered ? t.borderStrong : t.border), 4 * s);
        const float glyph = std::round(13 * s);
        ui::icon(ui::Icon::Search, ImVec2(a.x + std::round(9 * s), std::round(centerY - glyph * 0.5f)), glyph, ui::col(t.dim));
        ImFont* mono = ui::monoMedium();
        const char* key = "Ctrl+K";
        const float keyW = ui::textSize(mono, mono->FontSize, key).x;
        draw->AddText(mono, mono->FontSize, ImVec2(std::round(b.x - 9 * s - keyW), std::round(centerY - mono->FontSize * 0.5f)), ui::col(t.muted), key);
        ui::drawTextCentered(ImVec2(a.x + std::round(28 * s), 0), centerY, "Search commands", b.x - 20 * s - keyW - (a.x + 28 * s), ui::col(t.dim));
        // App subtitle only when there is room between the name and the search field.
        const float subtitleW = ImGui::CalcTextSize("Android File Explorer").x;
        if (x + subtitleW + 16 * s < a.x)
            ui::drawTextCentered(ImVec2(x, 0), centerY, "Android File Explorer", subtitleW + 2, ui::col(t.dim));
    } else {
        ui::drawTextCentered(ImVec2(x, 0), centerY, "Android File Explorer", std::max(0.0f, controlsX - x - 12 * s), ui::col(t.dim));
    }
}

void App::renderTopNav(float height) {
    const float s = ui::scale();
    const ui::Tokens& t = ui::tok();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), ui::col(t.canvas));
    draw->AddLine(ImVec2(origin.x, origin.y + height - 1), ImVec2(origin.x + width, origin.y + height - 1), ui::col(t.border));
    ImFont* font = ui::medium();
    const float glyph = std::round(15 * s);
    const float pad = std::round(14 * s);
    const float gap = std::round(8 * s);
    auto tabWidth = [&](const char* label) { return std::round(pad * 2 + glyph + gap + ui::textSize(font, font->FontSize, label).x); };
    auto tab = [&](const char* id, const char* label, ui::Icon icon, float x, bool selected) {
        const float w = tabWidth(label);
        ImGui::SetCursorScreenPos(ImVec2(x, origin.y));
        const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, height - 1));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const ImVec4 ink = selected || hovered ? t.text : t.muted;
        const float cy = origin.y + (height - 1) * 0.5f;
        ui::icon(icon, ImVec2(x + pad, std::round(cy - glyph * 0.5f)), glyph, ui::col(selected ? t.accent : ink));
        draw->AddText(font, font->FontSize, ImVec2(x + pad + glyph + gap, std::round(cy - font->FontSize * 0.5f)), ui::col(ink), label);
        if (selected) draw->AddRectFilled(ImVec2(x, origin.y + height - std::round(2 * s)), ImVec2(x + w, origin.y + height), ui::col(t.accent));
        return pressed;
    };
    const Workspace current = currentWorkspace();
    float x = origin.x + std::round(6 * s);
    struct Item { const char* id; const char* label; ui::Icon icon; Workspace workspace; };
    const Item left[] = {
        {"##NavFiles", "Files", ui::Icon::Folder, Workspace::Files},
        {"##NavApps", "Apps", ui::Icon::Apps, Workspace::Apps},
        {"##NavBackups", "Backups", ui::Icon::Backup, Workspace::Backups},
        {"##NavDevices", "Devices", ui::Icon::Phone, Workspace::Devices},
    };
    for (const auto& item : left) {
        if (tab(item.id, item.label, item.icon, x, current == item.workspace)) switchWorkspace(item.workspace);
        x += tabWidth(item.label);
    }
    float right = origin.x + width - std::round(6 * s);
    right -= tabWidth("Settings");
    if (tab("##NavSettings", "Settings", ui::Icon::Settings, right, current == Workspace::Settings)) switchWorkspace(Workspace::Settings);
    ui::tooltip("Settings");
    right -= tabWidth("Activity");
    if (right > x + 8 * s) {
        if (tab("##NavActivity", "Activity", ui::Icon::Log, right, m_showDebugWindow)) m_showDebugWindow = !m_showDebugWindow;
        ui::tooltip("Activity log (F12)");
    }
    right -= tabWidth("Support");
    if (right > x + 8 * s) {
        if (tab("##NavSupport", "Support", ui::Icon::Heart, right, false)) openSupportPage();
        ui::tooltip("Support the developer on Ko-fi");
    }
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + height));
}

namespace {
struct PaletteCommand {
    const char* group;
    std::string label;
    std::string detail;
    const char* shortcut;
    bool enabled;
    std::function<void()> run;
};

std::string lowerText(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return value;
}

bool matchesQuery(const PaletteCommand& command, const std::string& query) {
    if (query.empty()) return true;
    const std::string haystack = lowerText(std::string(command.group) + " " + command.label + " " + command.detail);
    size_t start = 0;
    while (start < query.size()) {
        size_t end = query.find(' ', start);
        if (end == std::string::npos) end = query.size();
        if (end > start && haystack.find(query.substr(start, end - start)) == std::string::npos) return false;
        start = end + 1;
    }
    return true;
}
}

void App::renderCommandPalette() {
    if (!m_showCommandPalette) return;
    const float s = ui::scale();
    if (!ImGui::IsPopupOpen("##CommandPalette")) {
        ImGui::OpenPopup("##CommandPalette");
        m_commandQuery[0] = 0;
        m_commandSelection = 0;
        m_commandPaletteFocus = true;
    }

    FilePanel& source = m_lastFocusedPanel == &m_leftPanel ? m_leftPanel : m_rightPanel;
    FilePanel& destination = &source == &m_leftPanel ? m_rightPanel : m_leftPanel;
    const bool filesView = currentWorkspace() == Workspace::Files;
    const bool fileView = filesView && !source.isApps && !source.isConnections;
    const bool hasSelection = fileView && !source.selectedIndices.empty();
    bool canTransfer = hasSelection && panelAvailable(source) && panelAvailable(destination) && !destination.isApps;
    if (source.isAndroid && destination.isAndroid && source.deviceSlot == destination.deviceSlot) canTransfer = false;
    const bool canMove = canTransfer && !source.isAndroid && !destination.isAndroid;
    const bool serverRunning = m_device.isServerRunning();

    std::vector<PaletteCommand> commands;
    auto add = [&](const char* group, std::string label, std::string detail, const char* shortcut, bool enabled, std::function<void()> run) {
        commands.push_back({group, std::move(label), std::move(detail), shortcut, enabled, std::move(run)});
    };
    const char* copyKey = source.isAndroid ? "F7" : "F6";
    add("Files", "Copy selection to " + panelDisplayName(destination), "", copyKey, canTransfer, [this] { startWorkspaceTransfer(false); });
    add("Files", "Move selection to other pane", "", nullptr, canMove, [this] { startWorkspaceTransfer(true); });
    add("Files", "New folder", "", nullptr, fileView && panelAvailable(source), [this, &source] {
        m_contextPanel = &source; m_newFolderName[0] = 0; m_showNewFolderPopup = true;
    });
    add("Files", "Rename", "", "F2", hasSelection && source.selectedIndices.size() == 1 && panelAvailable(source), [this, &source] {
        m_contextPanel = &source; m_contextIndex = *source.selectedIndices.begin();
        strcpy_s(m_renameBuf, source.entryName(m_contextIndex).c_str()); m_showRenamePopup = true;
    });
    add("Files", "Delete", "", "Del", hasSelection && panelAvailable(source), [this, &source] {
        m_contextPanel = &source; m_contextIndex = *source.selectedIndices.begin(); m_deletePermanent = false; m_showDeleteConfirm = true;
    });
    add("Files", m_compareEnabled ? "Stop comparing folders" : "Compare folders", "", nullptr,
        filesView && !destination.isApps && !destination.isConnections, [this] { m_compareEnabled = !m_compareEnabled; m_compareDirty = true; });
    add("Files", std::string(m_leftPanel.showHidden ? "Hide" : "Show") + " hidden files, left pane", "", nullptr, true,
        [this] { m_leftPanel.showHidden = !m_leftPanel.showHidden; m_leftPanel.needsRefresh = true; });
    add("Files", std::string(m_rightPanel.showHidden ? "Hide" : "Show") + " hidden files, right pane", "", nullptr, true,
        [this] { m_rightPanel.showHidden = !m_rightPanel.showHidden; m_rightPanel.needsRefresh = true; });
    add("Files", "Refresh both panes", "", "F5", true, [this] { m_leftPanel.needsRefresh = m_rightPanel.needsRefresh = true; });

    add("Devices", "Connect a device", "", nullptr, true, [this] { switchWorkspace(Workspace::Devices); });
    add("Devices", "Pair over WiFi", "Android 11+", nullptr, true, [this] { openWifiPairing(); });
    add("Devices", "WiFi setup wizard", "", nullptr, serverRunning, [this] { openWifiWizard(); });
    for (int i = 0; i < (int)m_prefs.savedWifiDevices.size(); ++i) {
        const auto& saved = m_prefs.savedWifiDevices[i];
        const std::string address = saved.wifiIp + ":" + std::to_string(saved.port);
        add("Devices", "Connect " + address, "saved WiFi device", nullptr, true, [this, ip = saved.wifiIp, port = saved.port] {
            postAsync("Connecting WiFi...", [this, ip, port]() {
                const std::string connectAddr = ip + ":" + std::to_string(port);
                const std::string result = m_device.runAdbCommand("connect " + connectAddr, 4000);
                if (result.find("connected") != std::string::npos && result.find("failed") == std::string::npos)
                    connectDeviceBySerialNow(connectAddr);
                else
                    m_statusMessage = result;
                m_statusTime = std::chrono::steady_clock::now();
            });
        });
        add("Devices", "Forget " + address, "saved WiFi device", nullptr, true, [this, i] {
            if (i < (int)m_prefs.savedWifiDevices.size()) {
                m_prefs.savedWifiDevices.erase(m_prefs.savedWifiDevices.begin() + i);
                m_prefs.save();
            }
        });
    }
    for (int slot = 0; slot < deviceSessionCount(); ++slot) {
        if (!deviceSession(slot).connected) continue;
        auto& mount = DeviceMountManager::instance(slot);
        const std::string name = deviceDisplayName(slot);
        if (mount.isMounted()) {
            const std::string point = mount.mountPoint();
            add("Devices", "Open drive " + point, name, nullptr, true, [point] {
                ShellExecuteA(nullptr, "explore", point.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            });
            add("Devices", "Unmount drive " + point, name, nullptr, !m_asyncBusy, [this, slot] {
                postAsync("Unmounting drive...", [slot]() { DeviceMountManager::instance(slot).unmount(); });
            });
        } else {
            add("Devices", "Mount as drive", name, nullptr, !m_asyncBusy, [this, slot] {
                const std::string root = deviceSession(slot).storageRoot, drive = DeviceMountManager::availableMountPoint();
                postAsync("Mounting drive...", [this, slot, root, drive]() {
                    const bool ok = DeviceMountManager::instance(slot).mount(&deviceSession(slot).client, root, drive);
                    m_statusMessage = ok ? "Mounted as " + drive : "Unable to mount the drive. Check the Dokan installation.";
                    m_statusTime = std::chrono::steady_clock::now();
                });
            });
        }
    }
    add("Devices", "Network adapters", "multi-NIC", nullptr, serverRunning, [this] {
        m_showNicConfig = true;
        if (m_detectedNics.empty()) m_detectedNics = enumerateNics();
        m_nicTestResults.assign(m_detectedNics.size(), false);
        m_nicTestDone.assign(m_detectedNics.size(), false);
        m_nicTestReason.assign(m_detectedNics.size(), "");
    });
    add("Devices", "Root, keep awake and ADB", "advanced connection controls", nullptr, true, [this] { m_showDeviceSettings = true; });
    add("Devices", "Reconnect device server", "", nullptr, serverRunning && !m_asyncBusy, [this] {
        const std::string serial = deviceSession(0).serial;
        const bool preferForward = m_preferAdbForward;
        postAsync("Reconnecting server...", [this, serial, preferForward]() {
            m_device.stopServer();
            m_device.startServer(serial, preferForward, m_prefs.rootEnabledForSerial(deviceIdentity(serial)));
            m_statusMessage = m_device.isServerRunning()
                ? ("Reconnected via " + std::string(m_device.isDirectConnection() ? "Direct TCP" : "ADB Forward"))
                : ("Reconnect failed: " + m_device.lastError());
            m_statusTime = std::chrono::steady_clock::now();
        });
    });
    add("Devices", "Restart ADB daemon", "", nullptr, !m_asyncBusy, [this] {
        postAsync("Restarting ADB daemon...", [this]() {
            m_device.runAdbCommand("kill-server");
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            m_device.runAdbCommand("start-server");
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            m_statusMessage = "ADB daemon restarted";
            m_statusTime = std::chrono::steady_clock::now();
        });
    });

    add("Go to", "Files", "", nullptr, true, [this] { switchWorkspace(Workspace::Files); });
    add("Go to", "Apps", "", nullptr, true, [this] { switchWorkspace(Workspace::Apps); });
    add("Go to", "Backups", "", nullptr, true, [this] { switchWorkspace(Workspace::Backups); });
    add("Go to", "Devices", "", nullptr, true, [this] { switchWorkspace(Workspace::Devices); });
    add("Go to", "Activity log", "", "F12", true, [this] { m_showDebugWindow = true; });
    add("Go to", "Transfer details", "", nullptr, true, [this] { m_overlayVisible = true; });
    add("Go to", "Settings", "", nullptr, true, [this] { m_settingsSection = 0; switchWorkspace(Workspace::Settings); });
    add("Go to", "Transfer settings", "", nullptr, true, [this] { m_settingsSection = 1; switchWorkspace(Workspace::Settings); });
    add("Go to", "ADB settings", "", nullptr, true, [this] { m_settingsSection = 2; switchWorkspace(Workspace::Settings); });
    add("Go to", "Appearance", "theme, accent, text size", nullptr, true, [this] { m_settingsSection = 3; switchWorkspace(Workspace::Settings); });
    add("Go to", "Keyboard shortcuts", "", nullptr, true, [this] { m_settingsSection = 4; switchWorkspace(Workspace::Settings); });

    add("App", "Register APK double-click installer", "", nullptr, true, [this] { registerApkAssociation(); });
    add("App", "About Fast Enough", "", nullptr, true, [this] { m_settingsSection = 5; switchWorkspace(Workspace::Settings); });
    add("App", "Support on Ko-fi", "ko-fi.com/johnthefarmer", nullptr, true, [this] { openSupportPage(); });
    add("App", "Exit", "", "Alt+F4", true, [this] {
        if (m_prefs.confirmOnClose) m_showCloseConfirm = true;
        else { g_reallyQuit = true; PostMessage(g_mainHwnd, WM_CLOSE, 0, 0); }
    });

    const std::string query = lowerText(m_commandQuery);
    std::vector<int> visible;
    for (int i = 0; i < (int)commands.size(); ++i) if (commands[i].enabled && matchesQuery(commands[i], query)) visible.push_back(i);
    m_commandSelection = visible.empty() ? 0 : std::clamp(m_commandSelection, 0, (int)visible.size() - 1);

    ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float width = std::min(680 * s, viewport->WorkSize.x - 40 * s);
    ImGui::SetNextWindowPos(ImVec2(std::round(viewport->WorkPos.x + (viewport->WorkSize.x - width) * 0.5f), std::round(viewport->WorkPos.y + 64 * s)));
    ImGui::SetNextWindowSize(ImVec2(width, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8 * s);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize;
    if (!ImGui::BeginPopupModal("##CommandPalette", nullptr, flags)) {
        ImGui::PopStyleVar(3);
        m_showCommandPalette = false;
        return;
    }
    bool close = false;
    int run = -1;

    // Search field
    {
        const float fieldH = std::round(48 * s);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        ui::icon(ui::Icon::Search, ImVec2(a.x + 16 * s, std::round(a.y + (fieldH - 16 * s) * 0.5f)), std::round(16 * s), ui::col(ui::tok().dim));
        const char* esc = "Esc";
        ImFont* mono = ui::monoMedium();
        const ImVec2 escSize = ui::textSize(mono, mono->FontSize, esc);
        const ImVec2 capMin(std::round(a.x + width - 16 * s - escSize.x - 12 * s), std::round(a.y + (fieldH - mono->FontSize) * 0.5f - 4 * s));
        const ImVec2 capMax(std::round(a.x + width - 16 * s), capMin.y + std::round(mono->FontSize + 8 * s));
        draw->AddRect(capMin, capMax, ui::col(ui::tok().borderStrong), 3 * s);
        draw->AddText(mono, mono->FontSize, ImVec2(capMin.x + 6 * s, capMin.y + 4 * s), ui::col(ui::tok().muted), esc);
        ImGui::SetCursorScreenPos(ImVec2(a.x + 42 * s, std::round(a.y + (fieldH - ImGui::GetFrameHeight()) * 0.5f)));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, ImGui::GetStyle().FramePadding.y));
        ImGui::SetNextItemWidth(capMin.x - a.x - 42 * s - 12 * s);
        if (m_commandPaletteFocus) { ImGui::SetKeyboardFocusHere(); m_commandPaletteFocus = false; }
        if (ImGui::InputTextWithHint("##CommandQuery", "Type a command or device", m_commandQuery, sizeof(m_commandQuery)))
            m_commandSelection = 0;
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);
        ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + fieldH));
        draw->AddLine(ImVec2(a.x, a.y + fieldH - 1), ImVec2(a.x + width, a.y + fieldH - 1), ImGui::GetColorU32(ImGuiCol_Border));
    }

    bool keyboardMoved = false;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && !visible.empty()) { m_commandSelection = (m_commandSelection + 1) % (int)visible.size(); keyboardMoved = true; }
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && !visible.empty()) { m_commandSelection = (m_commandSelection + (int)visible.size() - 1) % (int)visible.size(); keyboardMoved = true; }
    if ((ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) && !visible.empty()) run = visible[m_commandSelection];
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) close = true;

    const float rowH = std::round(30 * s), groupH = std::round(28 * s);
    float listH = 8 * s;
    {
        const char* group = nullptr;
        for (int index : visible) {
            if (!group || strcmp(group, commands[index].group) != 0) { listH += groupH; group = commands[index].group; }
            listH += rowH;
        }
        if (visible.empty()) listH += rowH + 16 * s;
    }
    const float maxListH = std::min(560 * s, viewport->WorkSize.y - 220 * s);
    ImGui::BeginChild("##CommandList", ImVec2(width, std::min(listH, maxListH)), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const float innerW = ImGui::GetContentRegionAvail().x;
        const char* group = nullptr;
        if (visible.empty()) {
            const ImVec2 a = ImGui::GetCursorScreenPos();
            draw->AddText(ImVec2(a.x + 18 * s, a.y + 16 * s), ImGui::GetColorU32(ImGuiCol_TextDisabled), "No matching commands");
            ImGui::Dummy(ImVec2(innerW, rowH + 16 * s));
        }
        for (int position = 0; position < (int)visible.size(); ++position) {
            const PaletteCommand& command = commands[visible[position]];
            if (!group || strcmp(group, command.group) != 0) {
                group = command.group;
                const ImVec2 a = ImGui::GetCursorScreenPos();
                ui::drawCaption(ImVec2(a.x + 16 * s, std::round(a.y + groupH - ui::caption()->FontSize - 6 * s)), group, ui::col(ui::tok().dim));
                ImGui::Dummy(ImVec2(innerW, groupH));
            }
            const ImVec2 a = ImGui::GetCursorScreenPos();
            ImGui::PushID(visible[position]);
            const bool clicked = ImGui::InvisibleButton("##Command", ImVec2(innerW, rowH));
            ImGui::PopID();
            const bool hovered = ImGui::IsItemHovered();
            if (hovered && ImGui::GetIO().MouseDelta.x * ImGui::GetIO().MouseDelta.x + ImGui::GetIO().MouseDelta.y * ImGui::GetIO().MouseDelta.y > 0)
                m_commandSelection = position;
            const bool selected = position == m_commandSelection;
            if (selected) {
                draw->AddRectFilled(ImVec2(a.x + 6 * s, a.y), ImVec2(a.x + innerW - 6 * s, a.y + rowH), ui::col(ui::alpha(ui::tok().accent, 0.12f)), 4 * s);
                draw->AddRectFilled(ImVec2(a.x + 6 * s, a.y), ImVec2(a.x + 6 * s + std::round(2 * s), a.y + rowH), ui::col(ui::tok().accent));
                if (keyboardMoved) ImGui::SetScrollHereY(0.5f);
            }
            if (clicked && command.enabled) run = visible[position];
            const float textY = std::round(a.y + (rowH - ImGui::GetFontSize()) * 0.5f);
            const ImU32 ink = ImGui::GetColorU32(command.enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
            float right = a.x + innerW - 16 * s;
            if (command.shortcut) {
                ImFont* mono = ui::monoMedium();
                const ImVec2 keySize = ui::textSize(mono, mono->FontSize, command.shortcut);
                const ImVec2 capMin(std::round(right - keySize.x - 12 * s), std::round(a.y + (rowH - mono->FontSize) * 0.5f - 4 * s));
                draw->AddRect(capMin, ImVec2(std::round(right), capMin.y + std::round(mono->FontSize + 8 * s)), ui::col(ui::tok().borderStrong), 3 * s);
                draw->AddText(mono, mono->FontSize, ImVec2(capMin.x + 6 * s, capMin.y + 4 * s), ui::col(ui::tok().muted), command.shortcut);
                right = capMin.x - 12 * s;
            }
            const float labelX = a.x + 18 * s;
            const float labelW = ImGui::CalcTextSize(command.label.c_str()).x;
            ui::drawTextClipped(ImVec2(labelX, textY), command.label, right - labelX, ink);
            if (!command.detail.empty() && labelX + labelW + 12 * s < right)
                ui::drawTextClipped(ImVec2(labelX + labelW + 12 * s, textY), command.detail, right - (labelX + labelW + 12 * s),
                    ImGui::GetColorU32(ImGuiCol_TextDisabled));
        }
        ImGui::Dummy(ImVec2(innerW, 8 * s));
    }
    ImGui::EndChild();

    // Close when clicking outside the palette.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
        close = true;
    if (run >= 0 && !commands[run].enabled) run = -1;
    if (run >= 0 || close) {
        ImGui::CloseCurrentPopup();
        m_showCommandPalette = false;
    }
    ImGui::EndPopup();
    ImGui::PopStyleVar(3);
    if (run >= 0) commands[run].run();
}

bool App::diskSpaceFor(const FilePanel& panel, uint64_t& total, uint64_t& free) {
    std::string key;
    if (panel.isAndroid) {
        if (!panelAvailable(panel)) return false;
        key = "device:" + deviceSession(panel.deviceSlot).serial;
    } else {
        if (panel.currentPath.size() < 2 || panel.currentPath[1] != ':') return false;
        key = panel.currentPath.substr(0, 2) + "\\";
    }
    const auto now = std::chrono::steady_clock::now();
    bool query = false;
    {
        std::lock_guard<std::mutex> lock(m_diskSpaceMutex);
        auto& info = m_diskSpace[key];
        if (!info.pending && (info.checked.time_since_epoch().count() == 0 || now - info.checked > std::chrono::seconds(10))) {
            info.pending = true;
            query = true;
        }
        total = info.total;
        free = info.free;
        if (!query && !info.valid) return false;
    }
    if (query) {
        const bool android = panel.isAndroid;
        const int slot = panel.deviceSlot;
        m_infoWork.post(0, [this, key, android, slot]() {
            uint64_t totalBytes = 0, freeBytes = 0;
            bool ok = false;
            if (android) {
                DeviceClient dev;
                if (dev.connectParallelFrom(deviceForSlot(slot))) ok = dev.getDiskSpace(totalBytes, freeBytes);
            } else {
                ULARGE_INTEGER available{}, totalSize{}, totalFree{};
                ok = GetDiskFreeSpaceExA(key.c_str(), &available, &totalSize, &totalFree) != 0;
                totalBytes = totalSize.QuadPart;
                freeBytes = available.QuadPart;
            }
            std::lock_guard<std::mutex> lock(m_diskSpaceMutex);
            auto& info = m_diskSpace[key];
            info.pending = false;
            info.checked = std::chrono::steady_clock::now();
            info.valid = ok && totalBytes > 0;
            if (ok) { info.total = totalBytes; info.free = freeBytes; }
        });
    }
    std::lock_guard<std::mutex> lock(m_diskSpaceMutex);
    const auto& info = m_diskSpace[key];
    total = info.total;
    free = info.free;
    return info.valid;
}

void App::renderPaneFooter(FilePanel& panel) {
    const float s = ui::scale();
    const ui::Tokens& t = ui::tok();
    const float height = std::round(28 * s);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const float left = window->Pos.x, width = window->Size.x;
    const float bottom = std::max(origin.y + height, window->Pos.y + window->Size.y);
    const float top = bottom - height;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddLine(ImVec2(left, top), ImVec2(left + width, top), ui::col(t.border));
    ImFont* mono = ui::mono();
    const float centerY = std::round(top + height * 0.5f);
    const float textY = std::round(centerY - mono->FontSize * 0.5f);
    const ImU32 muted = ui::col(t.muted);
    const float pad = std::round(12 * s);

    const int items = panel.cachedEntryCount == panel.entryCount() ? (int)panel.filteredIndices.size() : panel.entryCount();
    std::string count = std::to_string(items) + (items == 1 ? " item" : " items");
    float x = left + pad;
    draw->AddText(mono, mono->FontSize, ImVec2(x, textY), muted, count.c_str());
    x += ui::textSize(mono, mono->FontSize, count.c_str()).x + std::round(14 * s);
    const float right = left + width - pad;
    float spaceLeft = right;

    uint64_t total = 0, free = 0;
    if (diskSpaceFor(panel, total, free)) {
        const std::string space = formatSize(free) + " free / " + formatSize(total);
        const float barW = std::round(80 * s);
        const float barH = std::round(6 * s);
        const float textW = ui::textSize(mono, mono->FontSize, space.c_str()).x;
        if (right - barW - 10 * s - textW > x + 40 * s) {
            const float barY = std::round(centerY - barH * 0.5f);
            draw->AddRectFilled(ImVec2(right - barW, barY), ImVec2(right, barY + barH), ui::col(t.border), 1 * s);
            const float used = total ? 1.0f - (float)((double)free / (double)total) : 0.0f;
            const bool low = total && free < total / 10;
            draw->AddRectFilled(ImVec2(right - barW, barY), ImVec2(std::round(right - barW + barW * std::clamp(used, 0.0f, 1.0f)), barY + barH),
                ui::col(low ? t.red : t.accent), 1 * s);
            spaceLeft = right - barW - std::round(10 * s) - textW;
            draw->AddText(mono, mono->FontSize, ImVec2(std::round(spaceLeft), textY), muted, space.c_str());
            spaceLeft -= std::round(14 * s);
        } else if (right - textW > x + 40 * s) {
            spaceLeft = right - textW;
            draw->AddText(mono, mono->FontSize, ImVec2(std::round(spaceLeft), textY), muted, space.c_str());
            spaceLeft -= std::round(14 * s);
        }
    }
    if (!panel.selectedIndices.empty()) {
        const std::string selection = std::to_string(panel.selectedIndices.size()) + " selected, " + formatSize(panel.selectedFileSize());
        ui::drawTextClipped(ImVec2(x, textY), selection, std::max(0.0f, spaceLeft - x), ui::col(t.text2), mono->FontSize, mono);
    }
    ImGui::SetCursorScreenPos(ImVec2(origin.x, top));
    ImGui::Dummy(ImVec2(1, height));
}
