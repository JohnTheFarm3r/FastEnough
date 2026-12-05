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

void App::renderNavRail(float width, float height) {
    const float s = ui::scale();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();
    const bool light = m_resolvedLightTheme;
    const ImVec4 railBg = light ? ImVec4(0.925f,0.937f,0.953f,1) : ImVec4(0.043f,0.055f,0.075f,1);
    draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), ImGui::GetColorU32(railBg));
    draw->AddLine(ImVec2(origin.x + width - 1, origin.y), ImVec2(origin.x + width - 1, origin.y + height), ImGui::GetColorU32(ImGuiCol_Border));

    // App mark
    {
        const float size = 32 * s;
        const ImVec2 a(origin.x + (width - size) * 0.5f, origin.y + 12 * s);
        const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
        draw->AddRectFilled(a, ImVec2(a.x + size, a.y + size), ImGui::GetColorU32(accent), 8 * s);
        ImFont* font = ui::semiboldFont ? ui::semiboldFont : ImGui::GetFont();
        const float fontSize = ImGui::GetFontSize();
        const ImVec2 letter = font->CalcTextSizeA(fontSize, FLT_MAX, 0, "F");
        draw->AddText(font, fontSize, ImVec2(std::round(a.x + (size - letter.x) * 0.5f), std::round(a.y + (size - letter.y) * 0.5f)),
            ui::brightness(accent) > 0.6f ? IM_COL32(10,15,24,255) : IM_COL32(255,255,255,255), "F");
    }

    const float itemW = width - 12 * s, itemH = 54 * s;
    ImFont* labelFont = ImGui::GetFont();
    const float labelSize = std::max(11.0f * s, ImGui::GetFontSize() * 0.82f);
    auto item = [&](const char* id, const char* label, ui::Icon glyph, float y, bool selected) {
        const ImVec2 a(origin.x + 6 * s, y);
        ImGui::SetCursorScreenPos(a);
        const bool pressed = ImGui::InvisibleButton(id, ImVec2(itemW, itemH));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (selected || hovered)
            draw->AddRectFilled(a, ImVec2(a.x + itemW, a.y + itemH),
                ImGui::GetColorU32(selected ? ImGuiCol_Header : ImGuiCol_ButtonHovered), 8 * s);
        const ImU32 ink = ImGui::GetColorU32(selected || hovered ? ImGuiCol_Text : ImGuiCol_TextDisabled);
        const ImVec2 textSize = labelFont->CalcTextSizeA(labelSize, FLT_MAX, 0, label);
        const float iconSize = 18 * s;
        const float gap = 5 * s;
        const float top = a.y + (itemH - iconSize - gap - textSize.y) * 0.5f;
        ui::icon(glyph, ImVec2(std::round(a.x + (itemW - iconSize) * 0.5f), std::round(top)), iconSize, ink);
        draw->AddText(labelFont, labelSize, ImVec2(std::round(a.x + (itemW - textSize.x) * 0.5f), std::round(top + iconSize + gap)), ink, label);
        return pressed;
    };

    const Workspace current = currentWorkspace();
    float y = origin.y + 60 * s;
    const float step = itemH + 4 * s;
    if (item("##NavFiles", "Files", ui::Icon::Folder, y, current == Workspace::Files)) switchWorkspace(Workspace::Files);
    y += step;
    if (item("##NavApps", "Apps", ui::Icon::Apps, y, current == Workspace::Apps)) switchWorkspace(Workspace::Apps);
    y += step;
    if (item("##NavBackups", "Backups", ui::Icon::Backup, y, current == Workspace::Backups)) switchWorkspace(Workspace::Backups);
    y += step;
    if (item("##NavDevices", "Devices", ui::Icon::Phone, y, current == Workspace::Devices)) switchWorkspace(Workspace::Devices);

    float bottom = origin.y + height - 12 * s - itemH;
    if (item("##NavSettings", "Settings", ui::Icon::Settings, bottom, current == Workspace::Settings)) switchWorkspace(Workspace::Settings);
    bottom -= step;
    if (item("##NavActivity", "Activity", ui::Icon::Log, bottom, m_showDebugWindow)) m_showDebugWindow = !m_showDebugWindow;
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
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + (viewport->WorkSize.x - width) * 0.5f, viewport->WorkPos.y + 72 * s));
    ImGui::SetNextWindowSize(ImVec2(width, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10 * s);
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
        const float fieldH = 52 * s;
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        ui::icon(ui::Icon::Search, ImVec2(a.x + 18 * s, a.y + (fieldH - 18 * s) * 0.5f), 18 * s, ImGui::GetColorU32(ImGuiCol_TextDisabled));
        const char* esc = "Esc";
        const ImVec2 escSize = ImGui::CalcTextSize(esc);
        const ImVec2 capMin(a.x + width - 18 * s - escSize.x - 12 * s, a.y + (fieldH - escSize.y) * 0.5f - 3 * s);
        const ImVec2 capMax(a.x + width - 18 * s, capMin.y + escSize.y + 6 * s);
        draw->AddRect(capMin, capMax, ImGui::GetColorU32(ImGuiCol_Border), 4 * s);
        draw->AddText(ImVec2(capMin.x + 6 * s, capMin.y + 3 * s), ImGui::GetColorU32(ImGuiCol_TextDisabled), esc);
        ImGui::SetCursorScreenPos(ImVec2(a.x + 46 * s, a.y + (fieldH - ImGui::GetFrameHeight()) * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, ImGui::GetStyle().FramePadding.y));
        ImGui::SetNextItemWidth(capMin.x - a.x - 46 * s - 12 * s);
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

    const float rowH = 32 * s, groupH = 30 * s;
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
                const float small = std::max(11.0f * s, ImGui::GetFontSize() * 0.82f);
                draw->AddText(ImGui::GetFont(), small, ImVec2(a.x + 18 * s, a.y + groupH - small - 6 * s),
                    ImGui::GetColorU32(ImGuiCol_TextDisabled), group);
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
                draw->AddRectFilled(ImVec2(a.x + 6 * s, a.y), ImVec2(a.x + innerW - 6 * s, a.y + rowH), ImGui::GetColorU32(ImGuiCol_Header), 6 * s);
                if (keyboardMoved) ImGui::SetScrollHereY(0.5f);
            }
            if (clicked && command.enabled) run = visible[position];
            const float textY = a.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
            const ImU32 ink = ImGui::GetColorU32(command.enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
            float right = a.x + innerW - 18 * s;
            if (command.shortcut) {
                const ImVec2 keySize = ImGui::CalcTextSize(command.shortcut);
                const ImVec2 capMin(right - keySize.x - 12 * s, a.y + (rowH - keySize.y) * 0.5f - 3 * s);
                draw->AddRect(capMin, ImVec2(right, capMin.y + keySize.y + 6 * s), ImGui::GetColorU32(ImGuiCol_Border), 4 * s);
                draw->AddText(ImVec2(capMin.x + 6 * s, capMin.y + 3 * s), ImGui::GetColorU32(ImGuiCol_TextDisabled), command.shortcut);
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
    const float height = std::max(30 * s, ImGui::GetFontSize() + 14 * s);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddLine(ImVec2(a.x - 12 * s, a.y), ImVec2(a.x + width + 12 * s, a.y), ImGui::GetColorU32(ImGuiCol_Border));
    const float textY = a.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
    const ImU32 muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);

    const int items = panel.cachedEntryCount == panel.entryCount() ? (int)panel.filteredIndices.size() : panel.entryCount();
    std::string count = std::to_string(items) + (items == 1 ? " item" : " items");
    float x = a.x;
    draw->AddText(ImVec2(x, textY), muted, count.c_str());
    x += ImGui::CalcTextSize(count.c_str()).x + 14 * s;
    if (!panel.selectedIndices.empty()) {
        const std::string selection = std::to_string(panel.selectedIndices.size()) + " selected, " + formatSize(panel.selectedFileSize());
        draw->AddText(ImVec2(x, textY), ImGui::GetColorU32(ImGuiCol_Text), selection.c_str());
        x += ImGui::CalcTextSize(selection.c_str()).x + 14 * s;
    }

    uint64_t total = 0, free = 0;
    if (diskSpaceFor(panel, total, free)) {
        const std::string space = formatSize(free) + " free of " + formatSize(total);
        const float barW = 72 * s;
        const float textW = ImGui::CalcTextSize(space.c_str()).x;
        const float right = a.x + width;
        if (right - barW - 10 * s - textW > x) {
            const float barY = a.y + height * 0.5f - 2 * s;
            draw->AddRectFilled(ImVec2(right - barW, barY), ImVec2(right, barY + 4 * s), ImGui::GetColorU32(ImGuiCol_FrameBgHovered), 2 * s);
            const float used = total ? 1.0f - (float)((double)free / (double)total) : 0.0f;
            const bool low = total && free < total / 10;
            ImVec4 fill = low ? ImVec4(0.91f, 0.42f, 0.36f, 1) : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
            draw->AddRectFilled(ImVec2(right - barW, barY), ImVec2(right - barW + barW * std::clamp(used, 0.0f, 1.0f), barY + 4 * s),
                ImGui::GetColorU32(fill), 2 * s);
            draw->AddText(ImVec2(right - barW - 10 * s - textW, textY), muted, space.c_str());
        }
    }
    ImGui::Dummy(ImVec2(width, height));
}
