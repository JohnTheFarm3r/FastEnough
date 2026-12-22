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
    ImGui::SetNextWindowSize(ImVec2(std::round(std::min(580 * ui::scale(), viewport->WorkSize.x - 32 * ui::scale())),
        std::round(std::min(600 * ui::scale(), viewport->WorkSize.y - 40 * ui::scale()))));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * ui::scale(), 18 * ui::scale()));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s, 10 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ui::tok().surface);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, theme.text);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, theme.muted);
    ImGui::PushStyleColor(ImGuiCol_Border, ui::tok().borderStrong);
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
        const ui::Tokens& t = ui::tok();
        const float sc = ui::scale();
        theme.tile(ui::Icon::Wifi, origin, 36, theme.green);
        ImFont* titleFont = ui::title();
        const float headerTextX = origin.x + std::round(48 * sc);
        ui::drawTextClipped(ImVec2(headerTextX, origin.y), "WiFi setup wizard", width - 96 * sc, theme.color(theme.text), titleFont->FontSize, titleFont);
        ui::drawTextClipped(ImVec2(headerTextX, origin.y + titleFont->FontSize + 4 * sc), "Connect your phone wirelessly", width - 96 * sc, theme.color(theme.muted));
        ImGui::SetCursorScreenPos(ImVec2(origin.x + width - 28 * sc, origin.y));
        if (ui::button("##CloseWifiWizard", ui::Icon::Close, ui::Appearance::Quiet, ImVec2(28 * sc, 28 * sc))) close();
        ui::tooltip(step == 2 ? "Close this window. Setup will continue in the background." : "Close setup wizard");
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) close();

        // Step strip: numbered tabs with an accent underline on the current step.
        const char* steps[] = { "Choose device", "Check WiFi", "Connect" };
        const float stripY = origin.y + std::round(54 * sc);
        const float stripH = std::round(36 * sc);
        float stepWidth = std::round(width / 3);
        auto* stepDraw = ImGui::GetWindowDrawList();
        stepDraw->AddLine(ImVec2(origin.x, stripY + stripH - 1), ImVec2(origin.x + width, stripY + stripH - 1), theme.color(t.border));
        for (int i = 0; i < 3; ++i) {
            bool complete = step > i && (i < 2 || m_wizardSucceeded);
            bool active = std::min(step, 2) == i;
            const float x = origin.x + i * stepWidth;
            ImFont* mono = ui::monoMedium();
            ImFont* labelFont = ui::medium();
            const char number[] = { '0', static_cast<char>('1' + i), '\0' };
            const float numW = ui::textSize(mono, mono->FontSize, number).x;
            const float labelW = ui::textSize(labelFont, labelFont->FontSize, steps[i]).x;
            const float group = (complete ? std::round(13 * sc) : numW) + std::round(8 * sc) + labelW;
            float gx = std::round(x + std::max(4 * sc, (stepWidth - group) * 0.5f));
            const float cy = std::round(stripY + (stripH - 1) * 0.5f);
            if (complete) {
                const float g = std::round(13 * sc);
                ui::icon(ui::Icon::Check, ImVec2(gx, std::round(cy - g * 0.5f)), g, theme.color(theme.green));
                gx += g;
            } else {
                stepDraw->AddText(mono, mono->FontSize, ImVec2(gx, std::round(cy - mono->FontSize * 0.5f)), theme.color(active ? t.accent : t.dim), number);
                gx += numW;
            }
            gx += std::round(8 * sc);
            ui::drawTextClipped(ImVec2(gx, std::round(cy - labelFont->FontSize * 0.5f)), steps[i], x + stepWidth - gx - 4 * sc,
                theme.color(active ? t.text : complete ? t.text2 : t.muted), labelFont->FontSize, labelFont);
            if (active) stepDraw->AddRectFilled(ImVec2(x, stripY + stripH - std::round(2 * sc)), ImVec2(x + stepWidth, stripY + stripH), theme.color(t.accent));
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

        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + std::round(108 * sc)));
        float bodyHeight = std::max(80 * s, ImGui::GetContentRegionAvail().y - std::round(60 * sc));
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
            ImFont* f = ui::title();
            ui::drawTextClipped(p, title, bodyWidth, theme.color(theme.text), f->FontSize, f);
            ImGui::Dummy(ImVec2(bodyWidth, f->FontSize + 2 * sc));
            paragraph(subtitle, theme.muted);
            ImGui::Spacing();
        };
        auto deviceCard = [&](const std::string& serial, bool interactive) {
            ImGui::PushID(serial.c_str());
            ImVec2 p = ImGui::GetCursorScreenPos();
            bool selected = serial == m_wizardSerial;
            const float cardH = std::round(60 * sc);
            bool hovered = false;
            if (interactive) {
                ImGui::SetCursorScreenPos(p);
                if (ImGui::InvisibleButton("##WizardDevice", ImVec2(bodyWidth, cardH))) {
                    m_wizardSerial = serial;
                    selected = selectionAvailable = true;
                }
                hovered = ImGui::IsItemHovered();
                if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ui::tooltip((displayName(serial) + "\n" + serial).c_str());
            }
            {
                auto* draw = ImGui::GetWindowDrawList();
                const ImVec2 a(std::round(p.x), std::round(p.y)), b(std::round(p.x + bodyWidth), std::round(p.y + cardH));
                draw->AddRectFilled(a, b, theme.color(selected && interactive ? ui::alpha(t.accent, 0.08f) : hovered ? t.hover : t.raised), 6 * sc);
                draw->AddRect(a, b, theme.color(selected && interactive ? ui::alpha(t.accent, 0.6f) : t.borderStrong), 6 * sc);
            }
            {
                const float g = std::round(20 * sc);
                ui::icon(ui::Icon::Phone, ImVec2(p.x + 16 * sc, std::round(p.y + (cardH - g) * 0.5f)), g, theme.color(t.accent));
            }
            ImFont* bold = ui::semibold();
            ImFont* mono = ui::mono();
            ui::drawTextClipped(ImVec2(p.x + 50 * sc, std::round(p.y + cardH * 0.5f - bold->FontSize - 2 * sc)), displayName(serial), bodyWidth - 180 * sc, theme.color(theme.text), bold->FontSize, bold);
            ui::drawTextClipped(ImVec2(p.x + 50 * sc, std::round(p.y + cardH * 0.5f + 2 * sc)), serial, bodyWidth - 180 * sc, theme.color(theme.muted), mono->FontSize, mono);
            auto transport = transports.find(deviceIdentity(serial));
            const bool both = transport != transports.end() && transport->second.both();
            bool wifi = both || isWirelessAdbSerial(serial);
            auto ink = wifi ? theme.green : theme.blue;
            const char* badgeLabel = both ? "USB + WiFi" : wifi ? "WiFi" : "USB";
            const ImVec2 badgeSize = theme.pillSize(badgeLabel);
            ImVec2 badge(p.x + bodyWidth - (interactive ? 44 * sc : 16 * sc) - badgeSize.x, std::round(p.y + (cardH - badgeSize.y) * 0.5f));
            theme.pill(badge, badgeSize, wifi ? ui::Icon::Wifi : ui::Icon::Usb, badgeLabel, ink);
            if (interactive) {
                ImVec2 center(std::round(p.x + bodyWidth - 22 * sc), std::round(p.y + cardH * 0.5f));
                ImGui::GetWindowDrawList()->AddCircle(center, 8 * sc, theme.color(selected ? t.accent : t.borderStrong), 24, 1.5f * sc);
                if (selected) ImGui::GetWindowDrawList()->AddCircleFilled(center, 4 * sc, theme.color(t.accent), 16);
            }
            ImGui::SetCursorScreenPos(p);
            ImGui::Dummy(ImVec2(bodyWidth, cardH));
            ImGui::PopID();
        };
        auto statusCard = [&](ui::Icon icon, const char* title, const std::string& detail, ImVec4 ink, bool animated) {
            ImVec2 p = ImGui::GetCursorScreenPos();
            float detailWidth = std::max(60 * s, bodyWidth - 80 * s);
            float detailHeight = ImGui::CalcTextSize(detail.c_str(), nullptr, false, detailWidth).y;
            float height = std::round(std::max(80 * s, detailHeight + 50 * s));
            theme.box(p, ImVec2(bodyWidth, height), t.raised, t.raised, t.borderStrong, 6);
            ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + std::round(2 * sc), p.y + height), theme.color(ink));
            if (animated) {
                float angle = (float)ImGui::GetTime() * 4;
                auto* draw = ImGui::GetWindowDrawList();
                draw->PathArcTo(ImVec2(p.x + 30 * sc, p.y + 30 * sc), 10 * sc, angle, angle + 4.6f, 24);
                draw->PathStroke(theme.color(ink), 0, 2 * sc);
            } else ui::icon(icon, ImVec2(p.x + 19 * sc, p.y + 19 * sc), std::round(22 * sc), theme.color(ink));
            ImFont* bold = ui::semibold();
            ui::drawTextClipped(ImVec2(p.x + 56 * sc, p.y + 16 * sc), title, detailWidth, theme.color(ink), bold->FontSize, bold);
            ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x + 56 * sc, p.y + 16 * sc + bold->FontSize + 6 * sc),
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

        const float footerButtonH = ui::footerButtonHeight();
        ImVec2 footer(origin.x, std::round(ImGui::GetWindowPos().y + ImGui::GetWindowHeight() - ImGui::GetStyle().WindowPadding.y - footerButtonH));
        ImGui::GetWindowDrawList()->AddLine(ImVec2(ImGui::GetWindowPos().x, footer.y - 14 * sc), ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), footer.y - 14 * sc), theme.color(theme.border));
        bool back = step == 1 || (step == 3 && !m_wizardSucceeded);
        ImGui::SetCursorScreenPos(footer);
        if (ui::button(back ? "Back##WizardBack" : step == 0 ? "Cancel##WizardBack" : "Close##WizardBack",
                back ? ui::Icon::Back : ui::Icon::None, ui::Appearance::Secondary, ImVec2(std::round(100 * sc), footerButtonH))) {
            if (back) { ++m_wizardProbeGeneration; m_wizardProbeBusy = false; m_wizardStep = 0; }
            else close();
        }
        const char* action = step == 0 ? "Next" : step == 1 ? (m_wizardProbeBusy ? "Checking..." : m_wizardWifiIp.empty() ? "Check again" : "Set up WiFi") :
            step == 2 ? "Setting up..." : m_wizardSucceeded ? "Done" : "Try again";
        bool disabled = (step == 0 && !selectionAvailable) || (step == 1 && m_wizardProbeBusy) || step == 2;
        ImGui::BeginDisabled(disabled);
        const float nextW = std::round(150 * sc);
        ImGui::SetCursorScreenPos(ImVec2(footer.x + width - nextW, footer.y));
        if (ui::button((std::string(action) + "##WizardNext").c_str(),
                step == 0 ? ui::Icon::Forward : step == 3 && m_wizardSucceeded ? ui::Icon::Check : ui::Icon::Wifi,
                ui::Appearance::Primary, ImVec2(nextW, footerButtonH))) {
            if (step == 0 || (step == 3 && !m_wizardSucceeded)) { m_wizardStep = 1; requestWizardWifiProbe(); }
            else if (step == 1) { if (m_wizardWifiIp.empty()) requestWizardWifiProbe(); else startWizardWifiSetup(); }
            else if (step == 3) close();
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(5);
}

namespace {
constexpr float kSectionHeaderH = 44.0f;
constexpr float kColumnsH = 28.0f;

// Flat section card with an uppercase caption, optional mono count badge; returns the y where rows start.
float deviceSectionHeader(const ui::PanelStyle& theme, ImVec2 p, float width, float height, const char* title, const std::string& detail) {
    const float s = ui::scale();
    const ui::Tokens& t = ui::tok();
    theme.card(p, ImVec2(width, height), theme.blue);
    const float headerH = std::round(kSectionHeaderH * s);
    const float centerY = std::round(p.y + headerH * 0.5f);
    const float x = p.x + std::round(14 * s);
    const float titleW = ui::drawCaption(ImVec2(x, std::round(centerY - ui::caption()->FontSize * 0.5f)), title, ui::col(t.text2), 0.08f);
    if (!detail.empty()) {
        const ImVec2 size = ui::badgeSize(detail.c_str());
        ui::drawBadge(ImVec2(x + titleW + std::round(8 * s), std::round(centerY - size.y * 0.5f)), detail.c_str(), t.muted,
            t.light ? ui::alpha(t.text, 0.06f) : ui::hex(0x22201D));
    }
    return p.y + headerH;
}

// Right edge of a section header's title and count badge, so header controls never overlap them.
float deviceSectionTitleEnd(float x, const char* title, const std::string& detail) {
    const float s = ui::scale();
    float end = x + std::round(14 * s) + ui::captionWidth(title);
    if (!detail.empty()) end += std::round(8 * s) + ui::badgeSize(detail.c_str()).x;
    return end + std::round(12 * s);
}

void deviceRowDivider(const ui::PanelStyle& theme, float x0, float x1, float y) {
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x0, std::round(y)), ImVec2(x1, std::round(y)), theme.color(ui::tok().border));
}

void columnCaption(float x, float y, float h, const char* text) {
    ui::drawCaption(ImVec2(x, std::round(y + (h - ui::caption()->FontSize) * 0.5f)), text, ui::col(ui::tok().dim));
}

void badge(const ui::PanelStyle&, ImVec2 p, const char* text, ImVec4 ink) {
    const ImVec2 size = ui::badgeSize(text);
    ui::drawBadge(ImVec2(p.x, std::round(p.y - size.y * 0.5f)), text, ink, ui::alpha(ink, 0.12f));
}

void statusDot(const ui::PanelStyle& theme, ImVec2 p, const char* text, ImVec4 ink) {
    const float s = ui::scale();
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddCircleFilled(ImVec2(std::round(p.x + 3.5f * s), std::round(p.y)), 3.5f * s, theme.color(ink), 12);
    ImFont* mono = ui::mono();
    draw->AddText(mono, mono->FontSize, ImVec2(std::round(p.x + 13 * s), std::round(p.y - mono->FontSize * 0.5f)), theme.color(ink), text);
}
}

void App::renderConnectionManager(FilePanel& panel) {
    ui::PanelStyle theme(m_resolvedLightTheme);
    const float s = ui::scale();
    const bool asPage = &panel == &m_connectionsWorkspacePanel;
    const float pagePad = asPage ? 0.0f : std::round(12 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pagePad, pagePad));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("##ConnectionManager", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();
    const float sectionGap = std::round(12 * s);

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float fullWidth = ImGui::GetContentRegionAvail().x;
    const bool twoColumns = fullWidth >= 980 * s;
    const float sideWidth = twoColumns ? std::round(std::min(380 * s, std::max(320 * s, fullWidth * 0.28f))) : fullWidth;
    const float width = twoColumns ? fullWidth - sideWidth - sectionGap : fullWidth;
    const float h = ui::controlHeight();
    const float rowH = std::round(std::max(54 * s, ImGui::GetFontSize() * 2 + 22 * s));
    const float savedRowH = std::round(std::max(38 * s, ImGui::GetFontSize() + 22 * s));
    ImFont* monoFont = ui::mono();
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
        draw->AddCircleFilled(ImVec2(origin.x + std::round(17 * s), cy), 3.5f * s, theme.color(busy ? theme.blue : theme.green), 12);
        ui::drawTextClipped(ImVec2(origin.x + std::round(30 * s), std::round(cy - monoFont->FontSize * 0.5f)), detail, width - 30 * s - 48 * s, text, monoFont->FontSize, monoFont);
        if (!busy) {
            ImGui::SetCursorScreenPos(ImVec2(origin.x + width - 6 * s - h, y + 6 * s));
            if (ui::button("##DismissConnectionStatus", ui::Icon::Close, ui::Appearance::Quiet, ImVec2(h, h), "Dismiss")) m_connectionFeedback.clear();
        }
        y += bannerH + sectionGap;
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
        const float headerH = std::round(kSectionHeaderH * s), columnsH = std::round(kColumnsH * s);
        const float height = headerH + columnsH + rows * rowH;
        const std::string detail = m_connectionsRefreshing ? "Refreshing" : std::to_string(available) + " available";
        const float rowsTop = deviceSectionHeader(theme, ImVec2(origin.x, y), width, height, "Devices", detail);

        // Controls: search, transport filter, refresh
        const float controlsY = y + (headerH - h) * 0.5f;
        float cx = origin.x + width - std::round(10 * s) - h;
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
        const float filterW = std::round(96 * s);
        const float titleEnd = deviceSectionTitleEnd(origin.x, "Devices", detail);
        if (cx - filterW - std::round(6 * s) >= titleEnd) {
            cx -= filterW + std::round(6 * s);
            ImGui::SetCursorScreenPos(ImVec2(cx, std::round(controlsY + (h - ImGui::GetFrameHeight()) * 0.5f)));
            ImGui::SetNextItemWidth(filterW);
            ui::combo("##ConnectionTransport", &m_connectionFilter, filters, 3);
            const float searchW = std::round(std::min(220 * s, cx - std::round(6 * s) - titleEnd));
            if (searchW >= 90 * s) {
                cx -= searchW + std::round(6 * s);
                theme.search("##AvailableDeviceSearch", "Search", m_connectionSearch, sizeof(m_connectionSearch), ImVec2(cx, controlsY), searchW);
            }
        }

        // Column layout
        const float x0 = origin.x + std::round(14 * s), x1 = origin.x + width - std::round(14 * s);
        // Columns drop out from the middle as the card narrows, so names never collide with them.
        const float actionW = std::round(84 * s), gapW = std::round(16 * s), minName = std::round(140 * s);
        const float nameX = x0 + std::round(30 * s);
        float statusW = std::round(130 * s), linkW = std::round(140 * s);
        if (x1 - actionW - gapW - statusW - gapW - linkW - gapW - nameX < minName) linkW = 0;
        if (x1 - actionW - gapW - statusW - gapW - nameX < minName) statusW = 0;
        const float actionX = x1 - actionW;
        const float statusX = statusW > 0 ? actionX - gapW - statusW : actionX;
        const float linkX = linkW > 0 ? statusX - gapW - linkW : statusX;
        const float nameW = std::max(0.0f, linkX - gapW - nameX);
        deviceRowDivider(theme, origin.x, origin.x + width, rowsTop);
        columnCaption(x0, rowsTop, columnsH, "Name");
        if (linkW > 0) columnCaption(linkX, rowsTop, columnsH, "Connection");
        if (statusW > 0) columnCaption(statusX, rowsTop, columnsH, "Status");
        float ry = rowsTop + columnsH;
        deviceRowDivider(theme, origin.x, origin.x + width, ry);
        if (visibleDevices.empty()) {
            draw->AddText(monoFont, monoFont->FontSize, ImVec2(nameX, std::round(ry + (rowH - monoFont->FontSize) * 0.5f)), muted,
                physicalDevices.empty() ? "No devices found" : "No matching devices");
        }
        for (int i = 0; i < (int)visibleDevices.size(); ++i) {
            const auto& device = visibleDevices[i];
            ImGui::PushID(i);
            const float top = ry + i * rowH, cy = std::round(top + rowH * 0.5f);
            if (i > 0) deviceRowDivider(theme, origin.x, origin.x + width, top);
            const bool ready = connectedSlot(device.serial) >= 0;
            const std::string pairedWifi = pairedWifiSerial(device);
            const bool both = !pairedWifi.empty();
            const bool wifi = both || isWifiDevice(device);
            const bool app = companion::isSerial(device.serial);
            {
                const float g = std::round(18 * s);
                ui::icon(ui::Icon::Phone, ImVec2(x0, std::round(cy - g * 0.5f)), g, theme.color(theme.blue));
            }
            const std::string name = device.model.empty() ? device.serial : device.model;
            ImFont* bold = ui::semibold();
            ui::drawTextClipped(ImVec2(nameX, std::round(cy - bold->FontSize - 2 * s)), name, nameW, text, bold->FontSize, bold);
            ui::drawTextClipped(ImVec2(nameX, std::round(cy + 2 * s)), app ? "Companion app" : (both ? device.serial + " \xC2\xB7 " + pairedWifi : device.serial), nameW, muted, monoFont->FontSize, monoFont);
            const char* link = app ? (wifi ? "App, WiFi" : "App, USB") : both ? "USB + WiFi" : wifi ? "WiFi" : "USB";
            if (linkW > 0) badge(theme, ImVec2(linkX, cy), link, wifi ? theme.green : theme.blue);
            (void)rgb;
            const char* status = ready ? "Ready" : device.state == "device" ? "Preparing" : device.state == "unpaired" ? "Not paired" :
                device.state == "unauthorized" ? "Allow on phone" : "Offline";
            const ImVec4 statusInk = ready ? theme.green : device.state == "device" || device.state == "unpaired" || device.state == "unauthorized" ? theme.gold : theme.muted;
            if (statusW > 0) statusDot(theme, ImVec2(statusX, cy), status, statusInk);
            ImGui::SetCursorScreenPos(ImVec2(actionX, std::round(cy - h * 0.5f)));
            const bool canOpen = device.state == "device" || device.state == "unpaired";
            if (ui::button(device.state == "unpaired" ? "Pair##OpenDevice" : "Open##OpenDevice", ui::Icon::None, ready ? ui::Appearance::Primary : ui::Appearance::Secondary,
                    ImVec2(actionW, h), canOpen ? nullptr : status) && true)
                openDevice(device);
            ImGui::PopID();
        }
        y += height + sectionGap;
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
        const float headerH = std::round(kSectionHeaderH * s), columnsH = std::round(kColumnsH * s);
        const float height = headerH + columnsH + rows * savedRowH;
        const float rowsTop = deviceSectionHeader(theme, ImVec2(origin.x, y), width, height, "Saved WiFi devices",
            std::to_string(m_prefs.savedWifiDevices.size()));
        const float controlsY = y + (headerH - h) * 0.5f;
        const char* sorts[] = { "Name", "Address", "Auto first" };
        const float sortW = std::round(110 * s);
        float cx = origin.x + width - std::round(10 * s) - sortW;
        const float savedTitleEnd = deviceSectionTitleEnd(origin.x, "Saved WiFi devices", std::to_string(m_prefs.savedWifiDevices.size()));
        if (cx >= savedTitleEnd) {
            ImGui::SetCursorScreenPos(ImVec2(cx, std::round(controlsY + (h - ImGui::GetFrameHeight()) * 0.5f)));
            ImGui::SetNextItemWidth(sortW);
            ui::combo("##SavedDeviceSort", &m_savedConnectionSort, sorts, 3);
            const float searchW = std::round(std::min(220 * s, cx - std::round(6 * s) - savedTitleEnd));
            if (searchW >= 90 * s) {
                cx -= searchW + std::round(6 * s);
                theme.search("##SavedDeviceSearch", "Search", m_savedConnectionSearch, sizeof(m_savedConnectionSearch), ImVec2(cx, controlsY), searchW);
            }
        }

        const float rowButtonH = std::round(26 * s);
        const float x0 = origin.x + std::round(14 * s), x1 = origin.x + width - std::round(10 * s);
        ImFont* buttonFont = ui::medium();
        const float moreW = rowButtonH, deleteW = std::round(buttonFont->CalcTextSizeA(buttonFont->FontSize, FLT_MAX, 0, "Delete").x + 22 * s);
        const float connectW = std::round(std::max(80 * s, buttonFont->CalcTextSizeA(buttonFont->FontSize, FLT_MAX, 0, "Connecting").x + 22 * s));
        // Narrow cards drop the address column first, then the Delete button (Remove stays in the More menu),
        // then the checkbox label, so the name always keeps room.
        const float nameX = x0 + std::round(26 * s), minName = std::round(120 * s), gapW = std::round(16 * s);
        float addressW = std::round(ui::textSize(monoFont, monoFont->FontSize, "000.000.000.000:00000").x + 4 * s);
        float autoW = std::round(120 * s);
        float delW = deleteW;
        auto nameRoom = [&]() { return x1 - moreW - (delW > 0 ? 4 * s + delW : 0) - 4 * s - connectW - gapW - autoW - (addressW > 0 ? gapW + addressW : 0) - gapW - nameX; };
        if (nameRoom() < minName) addressW = 0;
        if (nameRoom() < minName) delW = 0;
        if (nameRoom() < minName) autoW = std::round(ImGui::GetFrameHeight());
        const bool autoLabel = autoW > ImGui::GetFrameHeight() + 1;
        const float moreX = x1 - moreW, deleteX = delW > 0 ? moreX - 4 * s - delW : moreX, connectX = deleteX - 4 * s - connectW;
        const float autoX = connectX - gapW - autoW;
        const float addressX = addressW > 0 ? autoX - gapW - addressW : autoX;
        const float nameW = std::max(0.0f, addressX - gapW - nameX);
        deviceRowDivider(theme, origin.x, origin.x + width, rowsTop);
        columnCaption(x0, rowsTop, columnsH, "Name");
        if (addressW > 0) columnCaption(addressX, rowsTop, columnsH, "Address");
        if (autoLabel) columnCaption(autoX, rowsTop, columnsH, "On launch");
        float ry = rowsTop + columnsH;
        deviceRowDivider(theme, origin.x, origin.x + width, ry);
        if (savedIndices.empty()) {
            draw->AddText(monoFont, monoFont->FontSize, ImVec2(nameX, std::round(ry + (savedRowH - monoFont->FontSize) * 0.5f)), muted,
                m_prefs.savedWifiDevices.empty() ? "No saved devices" : "No matching devices");
        }
        int deleteIndex = -1;
        for (int row = 0; row < (int)savedIndices.size(); ++row) {
            const int index = savedIndices[row];
            auto& saved = m_prefs.savedWifiDevices[index];
            const std::string address = wifiAddress(saved);
            const float top = ry + row * savedRowH, cy = std::round(top + savedRowH * 0.5f);
            if (row > 0) deviceRowDivider(theme, origin.x, origin.x + width, top);
            ImGui::PushID(index);
            {
                const float g = std::round(15 * s);
                ui::icon(ui::Icon::Wifi, ImVec2(x0, std::round(cy - g * 0.5f)), g, theme.color(theme.green));
            }
            ui::drawTextClipped(ImVec2(nameX, std::round(cy - ImGui::GetFontSize() * 0.5f)), savedName(saved), nameW, text);
            if (addressW > 0)
                ui::drawTextClipped(ImVec2(addressX, std::round(cy - monoFont->FontSize * 0.5f)), address, addressW, muted, monoFont->FontSize, monoFont);
            ImGui::SetCursorScreenPos(ImVec2(autoX, std::round(cy - std::max(ImGui::GetFrameHeight(), ImGui::GetFontSize() + 8 * s) * 0.5f)));
            if (ui::checkbox(autoLabel ? "Connect##Reconnect" : "##Reconnect", &saved.autoConnect)) m_prefs.save();
            if (!autoLabel) ui::tooltip("Connect on launch");
            ImGui::BeginDisabled(!m_connectionPendingSerial.empty());
            ImGui::SetCursorScreenPos(ImVec2(connectX, std::round(cy - rowButtonH * 0.5f)));
            if (ui::button(m_connectionPendingSerial == address ? "Connecting##ConnectSaved" : "Connect##ConnectSaved", ui::Icon::None,
                    ui::Appearance::Secondary, ImVec2(connectW, rowButtonH))) {
                if (connectedSlot(address) >= 0) openDevice(DeviceInfo{address, savedName(saved), "device"});
                else connectFromManager(address, true);
            }
            ImGui::EndDisabled();
            if (delW > 0) {
                ImGui::SetCursorScreenPos(ImVec2(deleteX, std::round(cy - rowButtonH * 0.5f)));
                if (ui::button("Delete##DeleteSaved", ui::Icon::None, ui::Appearance::Danger, ImVec2(delW, rowButtonH), "Remove this saved device")) deleteIndex = index;
            }
            ImGui::SetCursorScreenPos(ImVec2(moreX, std::round(cy - rowButtonH * 0.5f)));
            if (ui::button("##SavedDeviceMore", ui::Icon::More, ui::Appearance::Quiet, ImVec2(moreW, rowButtonH), "More")) ImGui::OpenPopup("##SavedDeviceMenu");
            if (ImGui::BeginPopup("##SavedDeviceMenu")) {
                if (ui::menuItem("Copy address")) ImGui::SetClipboardText(address.c_str());
                if (!saved.serial.empty() && ui::menuItem("Copy serial")) ImGui::SetClipboardText(saved.serial.c_str());
                if (ui::menuItem("Connect on launch", nullptr, &saved.autoConnect)) m_prefs.save();
                ImGui::Separator();
                if (ui::menuItemDanger("Remove")) deleteIndex = index;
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
        y += height + sectionGap;
    }

    // ---- Companion app ----
    y = renderCompanionSection(panel, ImVec2(origin.x, origin.y), width, y, openDevice);
    float leftBottom = y;

    // ---- Add a device ----
    {
        const ui::Tokens& t = ui::tok();
        const ImVec2 p = twoColumns ? ImVec2(origin.x + width + sectionGap, origin.y) : ImVec2(origin.x, y);
        const float w = sideWidth;
        const float pad = std::round(14 * s);
        const float inner = w - pad * 2;
        const float line = ImGui::GetFontSize();
        const float captionH = ui::caption()->FontSize;
        const char* usbSteps[] = { "Turn on USB debugging in Developer options", "Connect the USB cable", "Tap Allow on the phone" };
        const float stepH = std::round(line + 10 * s);
        const float bigH = std::round(32 * s);
        auto sectionHeight = [&](float content) { return pad + captionH + std::round(10 * s) + content + pad; };
        const float usbH = sectionHeight(3 * stepH + std::round(8 * s) + bigH);
        const float wifiH = sectionHeight(bigH);
        const float appH = sectionHeight(line + std::round(10 * s) + bigH);
        const float headerH = std::round(kSectionHeaderH * s);
        const float height = headerH + usbH + wifiH + appH;
        const float top = deviceSectionHeader(theme, p, w, height, "Add a device", "");
        float cy = top;
        auto group = [&](const char* title) {
            deviceRowDivider(theme, p.x, p.x + w, cy);
            cy += pad;
            ui::drawCaption(ImVec2(p.x + pad, cy), title, ui::col(t.dim));
            cy += captionH + std::round(10 * s);
        };
        group("USB");
        for (int i = 0; i < 3; ++i) {
            const char number[] = { '0', static_cast<char>('1' + i), '\0' };
            const float rowCenter = std::round(cy + stepH * 0.5f);
            draw->AddText(monoFont, monoFont->FontSize, ImVec2(p.x + pad, std::round(rowCenter - monoFont->FontSize * 0.5f)), ui::col(t.accent), number);
            const float numW = ui::textSize(monoFont, monoFont->FontSize, "00").x + std::round(10 * s);
            ui::drawTextClipped(ImVec2(p.x + pad + numW, std::round(rowCenter - line * 0.5f)), usbSteps[i], inner - numW, ui::col(t.text2));
            cy += stepH;
        }
        cy += std::round(8 * s);
        ImGui::SetCursorScreenPos(ImVec2(p.x + pad, cy));
        if (ui::button("Switch a USB phone to WiFi##RunConnectionSetup", ui::Icon::Wifi, ui::Appearance::Secondary, ImVec2(inner, bigH))) openWifiWizard();
        cy += bigH + pad;
        group("WiFi, Android 11 or newer");
        ImGui::SetCursorScreenPos(ImVec2(p.x + pad, cy));
        if (ui::button("Pair with QR code##PairConnectionWifi", ui::Icon::Qr, ui::Appearance::Primary, ImVec2(inner, bigH))) openWifiPairing();
        cy += bigH + pad;
        group("Without USB debugging");
        ui::drawTextClipped(ImVec2(p.x + pad, cy), "Use the Fast Enough Companion app", inner, ui::col(t.text2));
        cy += line + std::round(10 * s);
        ImFont* buttonFont = ui::medium();
        const float addW = std::round(buttonFont->CalcTextSizeA(buttonFont->FontSize, FLT_MAX, 0, "Add").x + 28 * s);
        ImGui::PushFont(monoFont);
        theme.search("##CompanionAddress", "Phone IP address", m_companionAddress, sizeof(m_companionAddress),
            ImVec2(p.x + pad, cy), inner - addW - std::round(6 * s), ui::Icon::None, bigH);
        ImGui::PopFont();
        ImGui::SetCursorScreenPos(ImVec2(p.x + pad + inner - addW, cy));
        if (ui::button("Add##AddCompanionAddress", ui::Icon::None, ui::Appearance::Secondary, ImVec2(addW, bigH), "Add a phone by its IP address")) {
            std::string address = m_companionAddress;
            address.erase(0, address.find_first_not_of(" \t"));
            address.erase(address.find_last_not_of(" \t") + 1);
            if (!address.empty()) {
                companion::addAddress(address);
                m_connectionFeedback = "Looking for the companion app at " + address;
                m_companionAddress[0] = '\0';
            }
        }
        leftBottom = std::max(leftBottom, p.y + height + sectionGap);
    }

    ImGui::SetCursorScreenPos(ImVec2(origin.x, leftBottom));
    ImGui::Dummy(ImVec2(fullWidth, 1));
    ImGui::EndChild();
    ImGui::PopStyleVar();
}
