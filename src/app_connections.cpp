#include "app.h"
#include "ui_panels.h"
#include "companion.h"
#include <algorithm>
#include <cctype>
#include <map>

namespace {
ImVec4 rgb(int r, int g, int b) {
    return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f);
}

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return (char)std::tolower(c); });
    return value;
}

std::string wifiAddress(const SavedWifiDevice& device) {
    return device.wifiIp + ":" + std::to_string(device.port);
}

std::string savedName(const SavedWifiDevice& device) {
    if (!device.model.empty()) return device.model;
    if (!device.serial.empty() && device.serial != wifiAddress(device)) return device.serial;
    return device.wifiIp;
}




}

std::map<std::string, App::AdbTransports> App::onlineAdbTransports(const std::vector<DeviceInfo>& devices) const {
    std::map<std::string, AdbTransports> transports;
    for (const auto& device : devices) {
        if (device.state != "device" || companion::isSerial(device.serial)) continue;
        auto& entry = transports[deviceIdentity(device.serial)];
        (isWirelessAdbSerial(device.serial) ? entry.wifiSerial : entry.usbSerial) = device.serial;
    }
    return transports;
}

void App::connectFromManager(const std::string& serial, bool savedWifi) {
    if (m_connectionPendingSerial == serial) return;
    m_connectionPendingSerial = serial;
    m_connectionFeedback.clear();
    postAsync("Connecting to " + serial + "...", [this, serial, savedWifi]() {
        UiMessage message;
        message.connectionRequestFinished = true;
        message.connectionSerial = serial;
        message.hasStatus = true;
        try {
            std::string connectSerial = serial;
            const std::string identity = deviceIdentity(serial);
            auto readySlot = [&]() {
                for (int slot = 0; slot < deviceSessionCount(); ++slot)
                    if (deviceSession(slot).connected && deviceSession(slot).client.isServerRunning() &&
                        (deviceSession(slot).serial == connectSerial || deviceIdentity(deviceSession(slot).serial) == identity)) return slot;
                return -1;
            };
            bool connected = true;
            message.connectionSlot = readySlot();
            if (savedWifi && message.connectionSlot < 0) {
                for (const auto& saved : m_prefs.savedWifiDevices) {
                    if (saved.serial != identity || !saved.wirelessDebugging || saved.pairingGuid.empty()) continue;
                    auto discovery = m_device.runAdbCommandResult("mdns services", 5000);
                    for (const auto& service : parseAdbMdnsServices(discovery.standardOutput)) {
                        if (service.type == "_adb-tls-connect._tcp" &&
                            (service.name == saved.pairingGuid || service.name == "adb-" + saved.pairingGuid)) {
                            connectSerial = service.address;
                            break;
                        }
                    }
                    break;
                }
                std::string result = m_device.runAdbCommand("connect " + connectSerial, 8000);
                connected = result.find("connected") != std::string::npos && result.find("failed") == std::string::npos;
                if (!connected) message.status = "Connection failed: " + result;
            }
            if (connected) {
                if (message.connectionSlot < 0) connectDeviceBySerialNow(connectSerial);
                message.connectionSlot = readySlot();
                bool ready = message.connectionSlot >= 0;
                message.status = ready ? "Connected to " + serial : "Could not connect to " + serial + ". Check the device and try again.";
                if (savedWifi && ready) {
                    message.connectedWifiAddress = connectSerial;
                    message.connectedWifiName = queryDeviceDisplayName(connectSerial);
                }
            }
        } catch (const std::exception& error) {
            message.status = "Connection failed: " + std::string(error.what());
        } catch (...) {
            message.status = "Connection failed. Please try again.";
        }
        postUiMessage(std::move(message));
    });
}

void App::renderWifiWizard() {
    if (!m_showWifiWizard) {
        if (m_wizardProbeBusy) {
            ++m_wizardProbeGeneration;
            m_wizardProbeBusy = false;
        }
        return;
    }
    ui::PanelStyle theme(m_resolvedLightTheme);
    const float s = theme.s;
    auto* viewport = ImGui::GetMainViewport();
    ImGui::OpenPopup("WiFi Setup Wizard");
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(.5f, .5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(600 * s, viewport->WorkSize.x - 32 * s),
        std::min(650 * s, viewport->WorkSize.y - 40 * s)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24 * s, 24 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s, 10 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, theme.surface);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, theme.text);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, theme.muted);
    ImGui::PushStyleColor(ImGuiCol_Border, theme.border);
    if (ImGui::BeginPopupModal("WiFi Setup Wizard", nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar)) {
        const int step = m_wizardStep;
        ImVec2 origin = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        auto close = [&]() {
            ++m_wizardProbeGeneration;
            m_wizardProbeBusy = false;
            m_showWifiWizard = false;
            if (m_wizardSucceeded) m_wifiBannerDismissed = true;
            ImGui::CloseCurrentPopup();
        };
        theme.tile(ui::Icon::Wifi, origin, 46, theme.green);
        theme.label(ImVec2(origin.x + 64 * s, origin.y - s), "WiFi Setup Wizard", width - 104 * s, theme.text, 24, true);
        theme.label(ImVec2(origin.x + 64 * s, origin.y + 30 * s), "Connect your phone wirelessly", width - 104 * s, theme.muted, 13);
        if (theme.button("##CloseWifiWizard", "", ui::Icon::Close,
            ImVec2(origin.x + width - 32 * s, origin.y), ImVec2(32 * s, 32 * s), theme.muted)) close();
        ui::tooltip(step == 2 ? "Close this window. Setup will continue in the background." : "Close setup wizard");
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) close();

        const char* steps[] = { "Choose device", "Check WiFi", "Connect" };
        float stepWidth = (width - 16 * s) / 3;
        for (int i = 0; i < 3; ++i) {
            bool complete = step > i && (i < 2 || m_wizardSucceeded);
            bool active = std::min(step, 2) == i;
            ImVec2 p(origin.x + i * (stepWidth + 8 * s), origin.y + 70 * s);
            const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
            ImVec4 activeFill = accent; activeFill.w = 0.12f;
            ImVec4 activeEdge = accent; activeEdge.w = 0.65f;
            theme.box(p, ImVec2(stepWidth, 42 * s), active ? activeFill : theme.background,
                active ? activeFill : theme.background, active ? activeEdge : theme.border, 9);
            auto* stepDraw = ImGui::GetWindowDrawList();
            ImFont* stepFont = ui::semiboldFont ? ui::semiboldFont : ImGui::GetFont();
            const float labelWidth = stepFont->CalcTextSizeA(13 * s, FLT_MAX, 0, steps[i]).x;
            const float dot = 22 * s;
            const float groupWidth = dot + 10 * s + labelWidth;
            const float startX = p.x + std::max(8 * s, (stepWidth - groupWidth) * 0.5f);
            const ImVec2 dotCenter(startX + dot * 0.5f, p.y + 21 * s);
            ImVec4 dotFill = complete ? theme.green : active ? accent : theme.raised;
            if (complete) dotFill.w = 0.20f;
            stepDraw->AddCircleFilled(dotCenter, dot * 0.5f, theme.color(dotFill));
            if (complete) {
                ui::icon(ui::Icon::Check, ImVec2(dotCenter.x - 7 * s, dotCenter.y - 7 * s), 14 * s, theme.color(theme.green));
            } else {
                const std::string number = std::to_string(i + 1);
                const ImVec2 numberSize = stepFont->CalcTextSizeA(12 * s, FLT_MAX, 0, number.c_str());
                stepDraw->AddText(stepFont, 12 * s, ImVec2(dotCenter.x - numberSize.x * 0.5f, dotCenter.y - numberSize.y * 0.5f),
                    active ? (ui::brightness(accent) > 0.55f ? IM_COL32(10, 15, 24, 255) : IM_COL32(255, 255, 255, 255)) : theme.color(theme.muted),
                    number.c_str());
            }
            theme.label(ImVec2(startX + dot + 10 * s, p.y + (42 * s - 13 * s) * 0.5f - 1 * s), steps[i],
                stepWidth - (startX - p.x) - dot - 14 * s, active ? theme.text : theme.muted, 13, active);
        }

        std::vector<DeviceInfo> snapshot;
        {
            std::lock_guard<std::mutex> lock(m_deviceMutex);
            snapshot = m_devices;
        }
        std::vector<DeviceInfo> devices;
        std::map<std::string, size_t> identities;
        const auto transports = onlineAdbTransports(snapshot);
        for (const auto& device : snapshot) {
            if (device.state != "device") continue;
            auto [it, inserted] = identities.emplace(deviceIdentity(device.serial), devices.size());
            if (inserted) devices.push_back(device);
            else if (isWirelessAdbSerial(devices[it->second].serial) && !isWirelessAdbSerial(device.serial)) devices[it->second] = device;
        }
        auto displayName = [&](const std::string& serial) {
            auto cached = m_deviceDisplayNames.find(serial);
            if (cached != m_deviceDisplayNames.end() && !cached->second.empty()) return cached->second;
            for (const auto& saved : m_prefs.savedWifiDevices)
                if ((serial == saved.serial || serial == wifiAddress(saved)) && !saved.model.empty()) return saved.model;
            for (const auto& device : snapshot)
                if (device.serial == serial && !device.model.empty()) return device.model;
            return serial;
        };
        bool selectionAvailable = false;
        for (const auto& device : devices) {
            if (deviceIdentity(device.serial) == deviceIdentity(m_wizardSerial)) {
                selectionAvailable = true;
                if (step == 0) m_wizardSerial = device.serial;
                break;
            }
        }

        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + 132 * s));
        float bodyHeight = std::max(80 * s, ImGui::GetContentRegionAvail().y - 66 * s);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::BeginChild("##WifiWizardBody", ImVec2(0, bodyHeight));
        ImGui::PopStyleVar();
        float bodyWidth = ImGui::GetContentRegionAvail().x;
        auto paragraph = [&](const std::string& text, ImVec4 color) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
            ImGui::TextColored(color, "%s", text.c_str());
            ImGui::PopTextWrapPos();
        };
        auto heading = [&](const char* title, const char* subtitle) {
            ImVec2 p = ImGui::GetCursorScreenPos();
            theme.label(p, title, bodyWidth, theme.text, 18, true);
            ImGui::Dummy(ImVec2(bodyWidth, 20 * s));
            paragraph(subtitle, theme.muted);
            ImGui::Spacing();
        };
        auto deviceCard = [&](const std::string& serial, bool interactive) {
            ImGui::PushID(serial.c_str());
            ImVec2 p = ImGui::GetCursorScreenPos();
            bool selected = serial == m_wizardSerial;
            if (interactive) {
                if (theme.button("##WizardDevice", "", ui::Icon::None, p, ImVec2(bodyWidth, 66 * s), theme.blue)) {
                    m_wizardSerial = serial;
                    selected = selectionAvailable = true;
                }
                ui::tooltip((displayName(serial) + "\n" + serial).c_str());
                if (selected) theme.box(p, ImVec2(bodyWidth, 66 * s), theme.raised, theme.background, theme.blue, 7);
            } else theme.box(p, ImVec2(bodyWidth, 66 * s), theme.raised, theme.background, theme.border, 7);
            theme.tile(ui::Icon::Phone, ImVec2(p.x + 12 * s, p.y + 13 * s), 40, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
            theme.label(ImVec2(p.x + 66 * s, p.y + 13 * s), displayName(serial), bodyWidth - 172 * s, theme.text, 15, true);
            theme.label(ImVec2(p.x + 66 * s, p.y + 39 * s), serial, bodyWidth - 172 * s, theme.muted, 13);
            auto transport = transports.find(deviceIdentity(serial));
            const bool both = transport != transports.end() && transport->second.both();
            bool wifi = both || isWirelessAdbSerial(serial);
            auto ink = wifi ? theme.green : theme.blue;
            const char* badgeLabel = both ? "USB + WiFi" : wifi ? "WiFi" : "USB";
            const ImVec2 badgeSize = theme.pillSize(badgeLabel);
            ImVec2 badge(p.x + bodyWidth - (interactive ? 44 * s : 16 * s) - badgeSize.x, p.y + (66 * s - badgeSize.y) * 0.5f);
            theme.pill(badge, badgeSize, wifi ? ui::Icon::Wifi : ui::Icon::Usb, badgeLabel, ink);
            if (interactive) {
                ImVec2 center(p.x + bodyWidth - 22 * s, p.y + 33 * s);
                const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
                ImGui::GetWindowDrawList()->AddCircle(center, 9 * s, theme.color(selected ? accent : theme.border), 24, 1.5f * s);
                if (selected) ImGui::GetWindowDrawList()->AddCircleFilled(center, 5 * s, theme.color(accent));
            }
            ImGui::SetCursorScreenPos(p);
            ImGui::Dummy(ImVec2(bodyWidth, 66 * s));
            ImGui::PopID();
        };
        auto statusCard = [&](ui::Icon icon, const char* title, const std::string& detail, ImVec4 ink, bool animated) {
            ImVec2 p = ImGui::GetCursorScreenPos();
            float detailWidth = std::max(60 * s, bodyWidth - 80 * s);
            float detailHeight = ImGui::CalcTextSize(detail.c_str(), nullptr, false, detailWidth).y;
            float height = std::max(92 * s, detailHeight + 56 * s);
            theme.box(p, ImVec2(bodyWidth, height), theme.raised, theme.background, theme.border, 9);
            if (animated) {
                float angle = (float)ImGui::GetTime() * 4;
                auto* draw = ImGui::GetWindowDrawList();
                draw->PathArcTo(ImVec2(p.x + 32 * s, p.y + 33 * s), 12 * s, angle, angle + 4.6f, 24);
                draw->PathStroke(theme.color(ink), 0, 2 * s);
            } else ui::icon(icon, ImVec2(p.x + 18 * s, p.y + 19 * s), 28 * s, theme.color(ink));
            theme.label(ImVec2(p.x + 64 * s, p.y + 18 * s), title, detailWidth, ink, 16, true);
            ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x + 64 * s, p.y + 46 * s),
                theme.color(theme.muted), detail.c_str(), nullptr, detailWidth);
            ImGui::Dummy(ImVec2(bodyWidth, height));
        };

        if (step == 0) {
            heading("Choose your device", "Select the phone you want to connect over WiFi.");
            if (devices.empty()) {
                statusCard(ui::Icon::Usb, "Connect a phone to get started", "Available devices will appear here automatically.", theme.blue, false);
                paragraph("1. Connect your phone with a USB data cable.", theme.text);
                paragraph("2. Enable USB debugging in Settings > Developer Options.", theme.text);
                paragraph("3. Unlock your phone and tap Allow when prompted.", theme.text);
                paragraph("To enable Developer Options, tap Build number 7 times in Settings > About phone.", theme.muted);
            } else {
                for (const auto& device : devices) deviceCard(device.serial, true);
                ImGui::Spacing();
                paragraph("Keep USB connected until wireless setup is complete.", theme.muted);
            }
        } else if (step == 1) {
            heading("Check your WiFi connection", "Your phone and computer need to be on the same network.");
            deviceCard(m_wizardSerial, false);
            ImGui::Spacing();
            auto transport = transports.find(deviceIdentity(m_wizardSerial));
            const bool wifiActive = transport != transports.end() && !transport->second.wifiSerial.empty();
            if (m_wizardProbeBusy) statusCard(ui::Icon::Wifi, "Checking your phone...", "Looking for an active WiFi connection.", theme.blue, true);
            else if (!m_wizardWifiIp.empty()) statusCard(ui::Icon::Wifi, wifiActive ? "WiFi is already connected" : "WiFi is ready",
                "Phone address: " + m_wizardWifiIp, theme.green, false);
            else statusCard(ui::Icon::Info, "WiFi needs attention", m_wizardProbeError.empty() ?
                "Connect your phone to WiFi, then choose Check again." : m_wizardProbeError, theme.gold, false);
            ImGui::Spacing();
            paragraph(wifiActive ? "This phone is already reachable over WiFi. The next step saves it for automatic reconnection." :
                "The next step enables wireless access and saves this phone for automatic reconnection.", theme.muted);
        } else if (step == 2) {
            heading("Connecting your phone", "Keep your phone connected while setup finishes.");
            deviceCard(m_wizardSerial, false);
            ImGui::Spacing();
            statusCard(ui::Icon::Wifi, "Setting up wireless access", m_wizardStatus, theme.blue, true);
            ImGui::Spacing();
            paragraph("Setup will continue in the background if you close this window.", theme.muted);
        } else {
            heading(m_wizardSucceeded ? "Your wireless connection is ready" : "Setup could not be completed",
                m_wizardSucceeded ? "Your phone is ready for wireless file transfers." : "Check your connection, then try again.");
            deviceCard(m_wizardSerial, false);
            ImGui::Spacing();
            statusCard(m_wizardSucceeded ? ui::Icon::Check : ui::Icon::Info,
                m_wizardSucceeded ? "Connected over WiFi" : "Connection unsuccessful", m_wizardStatus,
                m_wizardSucceeded ? theme.green : theme.red, false);
            ImGui::Spacing();
            paragraph(m_wizardSucceeded ? "Manage this phone in Saved WiFi devices on the Connections page." :
                "Keep the USB cable connected and check that both devices are on the same WiFi network.", theme.muted);
        }
        ImGui::EndChild();

        ImVec2 footer(origin.x, ImGui::GetWindowPos().y + ImGui::GetWindowHeight() - 64 * s);
        ImGui::GetWindowDrawList()->AddLine(ImVec2(footer.x, footer.y - 16 * s), ImVec2(footer.x + width, footer.y - 16 * s), theme.color(theme.border), s);
        bool back = step == 1 || (step == 3 && !m_wizardSucceeded);
        ImGui::SetCursorScreenPos(footer);
        if (ui::button(back ? "Back##WizardBack" : step == 0 ? "Cancel##WizardBack" : "Close##WizardBack",
                back ? ui::Icon::Back : ui::Icon::None, ui::Appearance::Secondary, ImVec2(110 * s, 40 * s))) {
            if (back) { ++m_wizardProbeGeneration; m_wizardProbeBusy = false; m_wizardStep = 0; }
            else close();
        }
        const char* action = step == 0 ? "Next" : step == 1 ? (m_wizardProbeBusy ? "Checking..." : m_wizardWifiIp.empty() ? "Check again" : "Set up WiFi") :
            step == 2 ? "Setting up..." : m_wizardSucceeded ? "Done" : "Try again";
        bool disabled = (step == 0 && !selectionAvailable) || (step == 1 && m_wizardProbeBusy) || step == 2;
        ImGui::BeginDisabled(disabled);
        ImGui::SetCursorScreenPos(ImVec2(footer.x + width - 160 * s, footer.y));
        if (ui::button((std::string(action) + "##WizardNext").c_str(),
                step == 0 ? ui::Icon::Forward : step == 3 && m_wizardSucceeded ? ui::Icon::Check : ui::Icon::Wifi,
                ui::Appearance::Primary, ImVec2(160 * s, 40 * s))) {
            if (step == 0 || (step == 3 && !m_wizardSucceeded)) { m_wizardStep = 1; requestWizardWifiProbe(); }
            else if (step == 1) { if (m_wizardWifiIp.empty()) requestWizardWifiProbe(); else startWizardWifiSetup(); }
            else if (step == 3) close();
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(4);
}

namespace {
// Flat section card with a title row; returns the y where rows start.
float deviceSectionHeader(const ui::PanelStyle& theme, ImVec2 p, float width, float height, const char* title, const std::string& detail) {
    const float s = ui::scale();
    theme.card(p, ImVec2(width, height), theme.blue);
    ImFont* bold = ui::semiboldFont ? ui::semiboldFont : ImGui::GetFont();
    const float headerH = 56 * s;
    const float textY = std::round(p.y + (headerH - ImGui::GetTextLineHeight()) * 0.5f);
    ImGui::GetWindowDrawList()->AddText(bold, ImGui::GetFontSize(), ImVec2(p.x + 16 * s, textY), theme.color(theme.text), title);
    if (!detail.empty()) {
        const float titleW = bold->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0, title).x;
        ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + 16 * s + titleW + 10 * s, textY), theme.color(theme.muted), detail.c_str());
    }
    return p.y + headerH;
}

void deviceRowDivider(const ui::PanelStyle& theme, float x0, float x1, float y) {
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x0, y), ImVec2(x1, y), theme.color(theme.border));
}

void badge(const ui::PanelStyle& theme, ImVec2 p, const char* text, ImVec4 ink) {
    const float s = ui::scale();
    const ImVec2 size = ImGui::CalcTextSize(text);
    const float h = std::round(size.y + 8 * s);
    ImVec4 fill = ink; fill.w = 0.14f;
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(ImVec2(p.x, p.y - h * 0.5f), ImVec2(p.x + size.x + 16 * s, p.y + h * 0.5f), theme.color(fill), 4 * s);
    draw->AddText(ImVec2(p.x + 8 * s, std::round(p.y - size.y * 0.5f)), theme.color(ink), text);
}

void statusDot(const ui::PanelStyle& theme, ImVec2 p, const char* text, ImVec4 ink) {
    const float s = ui::scale();
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddCircleFilled(ImVec2(p.x + 4 * s, p.y), 4 * s, theme.color(ink));
    draw->AddText(ImVec2(p.x + 14 * s, std::round(p.y - ImGui::GetTextLineHeight() * 0.5f)), theme.color(theme.text), text);
}
}

void App::renderConnectionManager(FilePanel& panel) {
    ui::PanelStyle theme(m_resolvedLightTheme);
    const float s = ui::scale();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * s, 20 * s));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("##ConnectionManager", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float fullWidth = ImGui::GetContentRegionAvail().x;
    const bool twoColumns = fullWidth >= 1000 * s;
    const float sideWidth = twoColumns ? 340 * s : fullWidth;
    const float width = twoColumns ? fullWidth - sideWidth - 20 * s : fullWidth;
    const float h = ui::controlHeight();
    const float rowH = std::round(std::max(52 * s, ImGui::GetFontSize() * 2 + 18 * s));
    const ImU32 text = theme.color(theme.text), muted = theme.color(theme.muted);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    float y = origin.y;

    std::vector<DeviceInfo> devices;
    {
        std::lock_guard<std::mutex> lock(m_deviceMutex);
        devices = m_devices;
    }
    std::vector<DeviceInfo> physicalDevices;
    std::map<std::string, size_t> identities;
    for (const auto& device : devices) {
        std::string identity = deviceIdentity(device.serial);
        auto [it, inserted] = identities.emplace(identity, physicalDevices.size());
        if (inserted) physicalDevices.push_back(device);
        else {
            auto& existing = physicalDevices[it->second];
            if ((existing.state != "device" && device.state == "device") ||
                (existing.state == device.state && isWirelessAdbSerial(existing.serial) && !isWirelessAdbSerial(device.serial)))
                existing = device;
        }
    }
    const int available = (int)std::count_if(physicalDevices.begin(), physicalDevices.end(),
        [](const DeviceInfo& device) { return device.state == "device" || device.state == "unpaired"; });

    // Connection status line
    const bool busy = !m_connectionPendingSerial.empty() || deviceFor(panel).isConnecting() ||
        m_primaryReconnectActive || m_wifiTransitionActive;
    if (busy || !m_connectionFeedback.empty()) {
        const float bannerH = h + 12 * s;
        theme.card(ImVec2(origin.x, y), ImVec2(width, bannerH), theme.blue);
        std::string pending = m_connectionPendingSerial;
        if (companion::isSerial(pending)) {
            CompanionDeviceView view;
            const bool known = companion::find(companion::idFromSerial(pending), view);
            pending = (known && !view.paired ? "Tap Allow on " : "Connecting to ") + (known ? view.name : std::string("the phone"));
        }
        const std::string detail = busy ? (!pending.empty() ? pending : deviceFor(panel).statusText()) : m_connectionFeedback;
        const float cy = y + bannerH * 0.5f;
        draw->AddCircleFilled(ImVec2(origin.x + 20 * s, cy), 4 * s, theme.color(busy ? theme.gold : theme.blue));
        ui::drawTextClipped(ImVec2(origin.x + 34 * s, std::round(cy - ImGui::GetTextLineHeight() * 0.5f)), detail, width - 34 * s - 48 * s, text);
        if (!busy) {
            ImGui::SetCursorScreenPos(ImVec2(origin.x + width - 6 * s - h, y + 6 * s));
            if (ui::button("##DismissConnectionStatus", ui::Icon::Close, ui::Appearance::Quiet, ImVec2(h, h), "Dismiss")) m_connectionFeedback.clear();
        }
        y += bannerH + 16 * s;
    }

    auto connectedSlot = [&](const std::string& serial) {
        for (int slot = 0; slot < deviceSessionCount(); ++slot) {
            if (deviceSession(slot).connected && deviceSession(slot).client.isServerRunning() &&
                deviceIdentity(deviceSession(slot).serial) == deviceIdentity(serial)) return slot;
        }
        return -1;
    };
    auto openDevice = [&](const DeviceInfo& device) {
        if (device.state != "device" && device.state != "unpaired") {
            m_connectionFeedback = device.state == "unauthorized" ? "Unlock the phone and tap Allow on the USB debugging prompt." : "The device is offline. Check the cable or WiFi.";
            return;
        }
        int slot = connectedSlot(device.serial);
        FilePanel& target = &panel == &m_leftPanel ? m_leftPanel : m_rightPanel;
        if (slot >= 0) openDeviceSession(target, slot);
        else {
            rememberDeviceView(target);
            ++target.listingGeneration;
            target.refreshInProgress = false;
            target.isAndroid = true;
            target.isApps = target.isConnections = false;
            target.androidEntries.clear();
            target.selectedIndices.clear();
            target.currentPath = "/sdcard";
            strcpy_s(target.pathInput, target.currentPath.c_str());
            target.needsRefresh = true;
        }
        target.pendingDeviceSerial = slot < 0 ? device.serial : "";
        target.pendingDeviceName = slot < 0 ? (device.model.empty() ? device.serial : device.model) : "";
        target.deviceOpenError.clear();
        m_showConnectionsWorkspace = m_showAppsWorkspace = m_showBackupManager = m_showSettingsWorkspace = false;
        m_lastFocusedPanel = &target;
        if (slot < 0) {
            if (device.state == "unpaired") pairCompanionDevice(device.serial);
            else connectFromManager(device.serial, false);
        }
    };

    auto isWifiDevice = [](const DeviceInfo& device) {
        return companion::isSerial(device.serial) ? device.transportType == AdbTransportType::Network
                                                  : isWirelessAdbSerial(device.serial);
    };
    const auto transports = onlineAdbTransports(devices);
    auto pairedWifiSerial = [&](const DeviceInfo& device) {
        if (device.state != "device" || companion::isSerial(device.serial)) return std::string();
        auto found = transports.find(deviceIdentity(device.serial));
        return found != transports.end() && found->second.both() ? found->second.wifiSerial : std::string();
    };
    std::vector<DeviceInfo> visibleDevices;
    std::string query = lower(m_connectionSearch);
    for (const auto& device : physicalDevices) {
        const bool wifi = isWifiDevice(device);
        const bool both = !pairedWifiSerial(device).empty();
        if ((m_connectionFilter == 1 && wifi && !both) || (m_connectionFilter == 2 && !wifi && !both)) continue;
        if (lower(device.model + " " + device.serial).find(query) != std::string::npos) visibleDevices.push_back(device);
    }

    // ---- Devices table ----
    {
        const int rows = std::max(1, (int)visibleDevices.size());
        const float headerH = 56 * s, columnsH = 30 * s;
        const float height = headerH + columnsH + rows * rowH + 8 * s;
        const std::string detail = m_connectionsRefreshing ? "Refreshing" : std::to_string(available) + " available";
        const float rowsTop = deviceSectionHeader(theme, ImVec2(origin.x, y), width, height, "Devices", detail);

        // Controls: search, transport filter, refresh
        const float controlsY = y + (headerH - h) * 0.5f;
        float cx = origin.x + width - 16 * s - h;
        ImGui::SetCursorScreenPos(ImVec2(cx, controlsY));
        ImGui::BeginDisabled(m_connectionsRefreshing);
        if (ui::button("##RefreshConnections", ui::Icon::Refresh, ui::Appearance::Secondary, ImVec2(h, h), "Refresh")) {
            m_connectionsRefreshing = true;
            postAsync("Refreshing devices...", [this]() {
                UiMessage message;
                message.connectionRefreshFinished = true;
                try { message.connectionDevices = m_device.getDevices(); }
                catch (const std::exception& error) { message.hasStatus = true; message.status = error.what(); }
                catch (...) { message.hasStatus = true; message.status = "Could not refresh devices."; }
                postUiMessage(std::move(message));
            });
        }
        ImGui::EndDisabled();
        const char* filters[] = { "All", "USB", "WiFi" };
        const float filterW = 96 * s;
        cx -= filterW + 8 * s;
        ImGui::SetCursorScreenPos(ImVec2(cx, controlsY + (h - ImGui::GetFrameHeight()) * 0.5f));
        ImGui::SetNextItemWidth(filterW);
        ui::combo("##ConnectionTransport", &m_connectionFilter, filters, 3);
        const float searchW = std::min(260 * s, std::max(120 * s, cx - origin.x - 260 * s));
        cx -= searchW + 8 * s;
        theme.search("##AvailableDeviceSearch", "Search", m_connectionSearch, sizeof(m_connectionSearch), ImVec2(cx, controlsY), searchW);

        // Column layout
        const float x0 = origin.x + 16 * s, x1 = origin.x + width - 16 * s;
        const float actionW = 96 * s, statusW = 150 * s, linkW = 130 * s;
        const float actionX = x1 - actionW, statusX = actionX - 16 * s - statusW, linkX = statusX - 16 * s - linkW;
        const float nameX = x0 + 44 * s, nameW = linkX - 16 * s - nameX;
        deviceRowDivider(theme, origin.x, origin.x + width, rowsTop);
        const float colY = std::round(rowsTop + (columnsH - ImGui::GetTextLineHeight()) * 0.5f);
        draw->AddText(ImVec2(nameX, colY), muted, "Name");
        draw->AddText(ImVec2(linkX, colY), muted, "Connection");
        draw->AddText(ImVec2(statusX, colY), muted, "Status");
        float ry = rowsTop + columnsH;
        deviceRowDivider(theme, origin.x, origin.x + width, ry);
        if (visibleDevices.empty()) {
            draw->AddText(ImVec2(nameX, std::round(ry + (rowH - ImGui::GetTextLineHeight()) * 0.5f)), muted,
                physicalDevices.empty() ? "No devices found" : "No matching devices");
        }
        for (int i = 0; i < (int)visibleDevices.size(); ++i) {
            const auto& device = visibleDevices[i];
            ImGui::PushID(device.serial.c_str());
            const float top = ry + i * rowH, cy = top + rowH * 0.5f;
            if (i > 0) deviceRowDivider(theme, x0, x1, top);
            const bool ready = connectedSlot(device.serial) >= 0;
            const std::string pairedWifi = pairedWifiSerial(device);
            const bool both = !pairedWifi.empty();
            const bool wifi = both || isWifiDevice(device);
            const bool app = companion::isSerial(device.serial);
            theme.tile(ui::Icon::Phone, ImVec2(x0, std::round(cy - 16 * s)), 32 * s / theme.s, wifi ? theme.green : theme.blue);
            const std::string name = device.model.empty() ? device.serial : device.model;
            const float line = ImGui::GetTextLineHeight();
            ui::drawTextClipped(ImVec2(nameX, std::round(cy - line - 1 * s)), name, nameW, text);
            ui::drawTextClipped(ImVec2(nameX, std::round(cy + 1 * s)), app ? "Companion app" : (both ? device.serial + ", " + pairedWifi : device.serial), nameW, muted);
            const char* link = app ? (wifi ? "App, WiFi" : "App, USB") : both ? "USB + WiFi" : wifi ? "WiFi" : "USB";
            badge(theme, ImVec2(linkX, cy), link, wifi ? theme.green : theme.blue);
            const char* status = ready ? "Ready" : device.state == "device" ? "Preparing" : device.state == "unpaired" ? "Not paired" :
                device.state == "unauthorized" ? "Allow on phone" : "Offline";
            const ImVec4 statusInk = ready ? theme.green : device.state == "device" || device.state == "unpaired" || device.state == "unauthorized" ? theme.gold : theme.muted;
            statusDot(theme, ImVec2(statusX, cy), status, statusInk);
            ImGui::SetCursorScreenPos(ImVec2(actionX, std::round(cy - h * 0.5f)));
            const bool canOpen = device.state == "device" || device.state == "unpaired";
            if (ui::button(device.state == "unpaired" ? "Pair" : "Open", ui::Icon::None, ready ? ui::Appearance::Primary : ui::Appearance::Secondary,
                    ImVec2(actionW, h), canOpen ? nullptr : status) && true)
                openDevice(device);
            ImGui::PopID();
        }
        y += height + 16 * s;
    }

    // ---- Saved WiFi devices ----
    {
        std::vector<int> savedIndices;
        const std::string savedQuery = lower(m_savedConnectionSearch);
        for (int i = 0; i < (int)m_prefs.savedWifiDevices.size(); ++i) {
            const auto& saved = m_prefs.savedWifiDevices[i];
            if (!saved.wifiIp.empty() && lower(savedName(saved) + " " + wifiAddress(saved) + " " + saved.serial).find(savedQuery) != std::string::npos)
                savedIndices.push_back(i);
        }
        std::stable_sort(savedIndices.begin(), savedIndices.end(), [&](int a, int b) {
            const auto& left = m_prefs.savedWifiDevices[a];
            const auto& right = m_prefs.savedWifiDevices[b];
            if (m_savedConnectionSort == 1) return lower(wifiAddress(left)) < lower(wifiAddress(right));
            if (m_savedConnectionSort == 2 && left.autoConnect != right.autoConnect) return left.autoConnect > right.autoConnect;
            return lower(savedName(left)) < lower(savedName(right));
        });
        const int rows = std::max(1, (int)savedIndices.size());
        const float headerH = 56 * s, columnsH = 30 * s;
        const float height = headerH + columnsH + rows * rowH + 8 * s;
        const float rowsTop = deviceSectionHeader(theme, ImVec2(origin.x, y), width, height, "Saved WiFi devices",
            std::to_string(m_prefs.savedWifiDevices.size()));
        const float controlsY = y + (headerH - h) * 0.5f;
        const char* sorts[] = { "Name", "Address", "Auto first" };
        const float sortW = 120 * s;
        float cx = origin.x + width - 16 * s - sortW;
        ImGui::SetCursorScreenPos(ImVec2(cx, controlsY + (h - ImGui::GetFrameHeight()) * 0.5f));
        ImGui::SetNextItemWidth(sortW);
        ui::combo("##SavedDeviceSort", &m_savedConnectionSort, sorts, 3);
        const float searchW = std::min(260 * s, std::max(120 * s, cx - origin.x - 300 * s));
        cx -= searchW + 8 * s;
        theme.search("##SavedDeviceSearch", "Search", m_savedConnectionSearch, sizeof(m_savedConnectionSearch), ImVec2(cx, controlsY), searchW);

        const float x0 = origin.x + 16 * s, x1 = origin.x + width - 16 * s;
        const float moreW = h, deleteW = ImGui::CalcTextSize("Delete").x + 28 * s, connectW = std::max(96 * s, ImGui::CalcTextSize("Connecting").x + 28 * s);
        const float moreX = x1 - moreW, deleteX = moreX - 6 * s - deleteW, connectX = deleteX - 6 * s - connectW;
        const float autoW = 130 * s, autoX = connectX - 16 * s - autoW;
        const float addressW = 180 * s, addressX = autoX - 16 * s - addressW;
        const float nameX = x0 + 44 * s, nameW = addressX - 16 * s - nameX;
        deviceRowDivider(theme, origin.x, origin.x + width, rowsTop);
        const float colY = std::round(rowsTop + (columnsH - ImGui::GetTextLineHeight()) * 0.5f);
        draw->AddText(ImVec2(nameX, colY), muted, "Name");
        draw->AddText(ImVec2(addressX, colY), muted, "Address");
        draw->AddText(ImVec2(autoX, colY), muted, "On launch");
        float ry = rowsTop + columnsH;
        deviceRowDivider(theme, origin.x, origin.x + width, ry);
        if (savedIndices.empty()) {
            draw->AddText(ImVec2(nameX, std::round(ry + (rowH - ImGui::GetTextLineHeight()) * 0.5f)), muted,
                m_prefs.savedWifiDevices.empty() ? "No saved devices" : "No matching devices");
        }
        int deleteIndex = -1;
        for (int row = 0; row < (int)savedIndices.size(); ++row) {
            const int index = savedIndices[row];
            auto& saved = m_prefs.savedWifiDevices[index];
            const std::string address = wifiAddress(saved);
            const float top = ry + row * rowH, cy = top + rowH * 0.5f;
            if (row > 0) deviceRowDivider(theme, x0, x1, top);
            ImGui::PushID(address.c_str());
            theme.tile(ui::Icon::Wifi, ImVec2(x0, std::round(cy - 16 * s)), 32 * s / theme.s, theme.green);
            const float textY = std::round(cy - ImGui::GetTextLineHeight() * 0.5f);
            ui::drawTextClipped(ImVec2(nameX, textY), savedName(saved), nameW, text);
            ui::drawTextClipped(ImVec2(addressX, textY), address, addressW, muted);
            ImGui::SetCursorScreenPos(ImVec2(autoX, std::round(cy - ImGui::GetFrameHeight() * 0.5f)));
            if (ui::checkbox("Connect##Reconnect", &saved.autoConnect)) m_prefs.save();
            ImGui::BeginDisabled(!m_connectionPendingSerial.empty());
            ImGui::SetCursorScreenPos(ImVec2(connectX, std::round(cy - h * 0.5f)));
            if (ui::button(m_connectionPendingSerial == address ? "Connecting##ConnectSaved" : "Connect##ConnectSaved", ui::Icon::None,
                    ui::Appearance::Secondary, ImVec2(connectW, h))) {
                if (connectedSlot(address) >= 0) openDevice(DeviceInfo{address, savedName(saved), "device"});
                else connectFromManager(address, true);
            }
            ImGui::EndDisabled();
            ImGui::SetCursorScreenPos(ImVec2(deleteX, std::round(cy - h * 0.5f)));
            if (ui::button("Delete##DeleteSaved", ui::Icon::None, ui::Appearance::Secondary, ImVec2(deleteW, h))) deleteIndex = index;
            ImGui::SetCursorScreenPos(ImVec2(moreX, std::round(cy - h * 0.5f)));
            if (ui::button("##SavedDeviceMore", ui::Icon::MoreVertical, ui::Appearance::Quiet, ImVec2(moreW, h), "More")) ImGui::OpenPopup("##SavedDeviceMenu");
            if (ImGui::BeginPopup("##SavedDeviceMenu")) {
                if (ImGui::MenuItem("Copy address")) ImGui::SetClipboardText(address.c_str());
                if (!saved.serial.empty() && ImGui::MenuItem("Copy serial")) ImGui::SetClipboardText(saved.serial.c_str());
                if (ImGui::MenuItem("Connect on launch", nullptr, &saved.autoConnect)) m_prefs.save();
                ImGui::Separator();
                if (ImGui::MenuItem("Remove")) deleteIndex = index;
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        if (deleteIndex >= 0) {
            const std::string name = savedName(m_prefs.savedWifiDevices[deleteIndex]);
            m_prefs.savedWifiDevices.erase(m_prefs.savedWifiDevices.begin() + deleteIndex);
            m_prefs.save();
            m_statusMessage = "Removed saved device: " + name;
            m_statusTime = std::chrono::steady_clock::now();
        }
        y += height + 16 * s;
    }

    // ---- Companion app ----
    y = renderCompanionSection(panel, ImVec2(origin.x, origin.y), width, y, openDevice);
    float leftBottom = y;

    // ---- Add a device ----
    {
        const ImVec2 p = twoColumns ? ImVec2(origin.x + width + 20 * s, origin.y) : ImVec2(origin.x, y);
        const float w = sideWidth;
        const float pad = 16 * s;
        const float inner = w - pad * 2;
        const float line = ImGui::GetTextLineHeight();
        const char* usbSteps[] = { "Turn on USB debugging in Developer options", "Connect the USB cable", "Tap Allow on the phone" };
        const float groupGap = 18 * s;
        const float stepH = std::round(line + 12 * s);
        const float height = 56 * s + (line + 8 * s) + 3 * stepH + 10 * s + h + groupGap + (line + 8 * s) + h + groupGap +
            (line + 8 * s) + line + 10 * s + h + pad;
        const float top = deviceSectionHeader(theme, p, w, height, "Add a device", "");
        deviceRowDivider(theme, p.x, p.x + w, top);
        float cy = top + 14 * s;
        auto group = [&](const char* title) {
            draw->AddText(ImVec2(p.x + pad, cy), muted, title);
            cy += line + 8 * s;
        };
        group("USB");
        ImFont* bold = ui::semiboldFont ? ui::semiboldFont : ImGui::GetFont();
        for (int i = 0; i < 3; ++i) {
            const float r = 9 * s;
            const ImVec2 c(p.x + pad + r, cy + stepH * 0.5f);
            draw->AddCircleFilled(c, r, ImGui::GetColorU32(ImGuiCol_FrameBgHovered));
            const char number[] = { static_cast<char>('1' + i), '\0' };
            const float numSize = ImGui::GetFontSize() * 0.85f;
            const ImVec2 numExtent = bold->CalcTextSizeA(numSize, FLT_MAX, 0, number);
            draw->AddText(bold, numSize, ImVec2(std::round(c.x - numExtent.x * 0.5f), std::round(c.y - numExtent.y * 0.5f)), text, number);
            ui::drawTextClipped(ImVec2(p.x + pad + 2 * r + 10 * s, std::round(c.y - line * 0.5f)), usbSteps[i], inner - 2 * r - 10 * s, text);
            cy += stepH;
        }
        cy += 10 * s;
        ImGui::SetCursorScreenPos(ImVec2(p.x + pad, cy));
        if (ui::button("Switch a USB phone to WiFi##RunConnectionSetup", ui::Icon::Wand, ui::Appearance::Secondary, ImVec2(inner, h))) openWifiWizard();
        cy += h + groupGap;
        group("WiFi, Android 11 or newer");
        ImGui::SetCursorScreenPos(ImVec2(p.x + pad, cy));
        if (ui::button("Pair with QR code##PairConnectionWifi", ui::Icon::Link, ui::Appearance::Primary, ImVec2(inner, h))) openWifiPairing();
        cy += h + groupGap;
        group("Without USB debugging");
        ui::drawTextClipped(ImVec2(p.x + pad, cy), "Use the Fast Enough Companion app", inner, text);
        cy += line + 10 * s;
        const float addW = ImGui::CalcTextSize("Add").x + 32 * s;
        theme.search("##CompanionAddress", "Phone IP address", m_companionAddress, sizeof(m_companionAddress),
            ImVec2(p.x + pad, cy), inner - addW - 8 * s, ui::Icon::None);
        ImGui::SetCursorScreenPos(ImVec2(p.x + pad + inner - addW, cy));
        if (ui::button("Add##AddCompanionAddress", ui::Icon::None, ui::Appearance::Secondary, ImVec2(addW, h), "Add a phone by its IP address")) {
            std::string address = m_companionAddress;
            address.erase(0, address.find_first_not_of(" \t"));
            address.erase(address.find_last_not_of(" \t") + 1);
            if (!address.empty()) {
                companion::addAddress(address);
                m_connectionFeedback = "Looking for the companion app at " + address;
                m_companionAddress[0] = '\0';
            }
        }
        leftBottom = std::max(leftBottom, p.y + height + 16 * s);
    }

    ImGui::SetCursorScreenPos(ImVec2(origin.x, leftBottom));
    ImGui::Dummy(ImVec2(fullWidth, 1));
    ImGui::EndChild();
    ImGui::PopStyleVar();
}
