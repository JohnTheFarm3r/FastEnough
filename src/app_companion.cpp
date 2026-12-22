#include "app.h"
#include "companion.h"
#include "ui_panels.h"
#include "device_dokan.h"


namespace {

std::string companionStatus(const CompanionDeviceView& device) {
    if (!device.online) return "Offline. Open the companion app on the phone.";
    if (!companion::linkedAdb(device.id).empty() && !companion::usesIp(device.id))
        return "Also connected over USB debugging. Using ADB.";
    std::vector<std::string> links;
    for (const auto& endpoint : device.endpoints) {
        std::string name = endpoint.kind == "usb" ? "USB tethering" :
            endpoint.kind == "ethernet" ? "Ethernet" : "WiFi " + endpoint.host;
        if (std::find(links.begin(), links.end(), name) == links.end()) links.push_back(name);
    }
    std::string joined;
    for (const auto& link : links) joined += (joined.empty() ? "" : ", ") + link;
    if (!device.paired) return "Not paired. " + joined;
    if (!device.storageGranted) return "Allow All files access in the companion app. " + joined;
    return "Ready over " + joined;
}

// Reads the companion device id from "Row: 0 id=<value>".
std::string companionIdFromQuery(const std::string& output) {
    auto start = output.find("id=");
    if (start == std::string::npos) return {};
    start += 3;
    auto end = output.find_first_of(" ,\t\r\n", start);
    std::string id = output.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (id.empty() || id == "NULL") return {};
    for (char ch : id)
        if (!isalnum((unsigned char)ch) && ch != '-' && ch != '_') return {};
    return id;
}

} // namespace

void App::linkCompanionDevices(const std::vector<DeviceInfo>& adbDevices) {
    std::set<std::string> unlinked;
    for (const auto& view : companion::devices())
        if (view.online && companion::linkedAdb(view.id).empty()) unlinked.insert(view.id);
    if (unlinked != m_unlinkedCompanions) {
        // A phone with the companion app just appeared, so ask every ADB device again.
        m_unlinkedCompanions = unlinked;
        m_companionLinkAttempts.clear();
    }
    if (!unlinked.empty()) probeCompanionLinks(adbDevices);

    // One session per phone, even when it was opened over both connections
    // before they were linked. The primary session wins if either is primary.
    bool changed = false;
    for (const auto& [id, identity] : companion::links()) {
        const std::string appSerial = companion::serialFor(id);
        const int appSlot = m_deviceSessions.find(appSerial);
        if (appSlot < 0) continue;
        const int adbSlot = m_deviceSessions.find(identity);
        if (adbSlot >= 0) {
            const int retired = appSlot == 0 ? adbSlot : appSlot;
            auto& session = deviceSession(retired);
            DeviceMountManager::instance(retired).unmount();
            session.client.stopServer();
            session.connected = false;
            session.serial.clear();
            m_deviceSessions.release(retired == appSlot ? appSerial : identity);
            LOG_INFO("Companion", "Merged the sessions of " + identity + " and " + appSerial);
            changed = true;
        }
        changed = m_deviceSessions.rename(appSerial, identity) || changed;
    }
    if (changed) {
        UiMessage message;
        message.saveDeviceSessions = true;
        postUiMessage(std::move(message));
    }
}

void App::probeCompanionLinks(const std::vector<DeviceInfo>& adbDevices) {
    struct Probe { std::string serial, identity, id; };
    std::vector<Probe> pending;
    const auto now = std::chrono::steady_clock::now();
    for (const auto& device : adbDevices) {
        if (device.state != "device" || companion::isSerial(device.serial)) continue;
        std::string identity = deviceIdentity(device.serial);
        if (isWirelessAdbSerial(device.serial) && identity == device.serial) continue;
        if (!companion::deviceForAdb(identity).empty()) continue;
        auto& last = m_companionLinkAttempts[device.serial];
        if (last != std::chrono::steady_clock::time_point{} && now - last < std::chrono::seconds(60)) continue;
        last = now;
        pending.push_back({device.serial, std::move(identity), {}});
    }
    const std::string adbPath = m_device.getAdbPath();
    runDeviceTasks(pending.size(), [&](size_t index) {
        if (m_shutdownPoll) return;
        DeviceClient probe;
        probe.setOwnsServer(false);
        probe.setAdbPath(adbPath);
        auto result = probe.runAdbCommandResult("-s " + pending[index].serial +
            " shell content query --uri content://com.fastenough.companion.info/id", 4000,
            [this]() { return m_shutdownPoll.load(); });
        if (result.succeeded()) pending[index].id = companionIdFromQuery(result.standardOutput);
    });
    for (const auto& probe : pending)
        if (!probe.id.empty()) companion::linkAdb(probe.id, probe.identity);
}

std::vector<DeviceInfo> App::applyConnectionModes(const std::vector<DeviceInfo>& adbDevices) {
    std::vector<DeviceInfo> result;
    std::set<std::string> onlineAdb;
    for (const auto& device : adbDevices) {
        const std::string identity = deviceIdentity(device.serial);
        const std::string id = companion::deviceForAdb(identity);
        if (!id.empty() && companion::usesIp(id)) continue;
        if (device.state == "device") onlineAdb.insert(identity);
        result.push_back(device);
    }
    for (auto& device : companion::deviceInfos()) {
        const std::string id = companion::idFromSerial(device.serial);
        const std::string adbIdentity = companion::linkedAdb(id);
        if (!adbIdentity.empty() && !companion::usesIp(id) && onlineAdb.count(adbIdentity)) continue;
        result.push_back(std::move(device));
    }
    return result;
}

void App::setCompanionConnectionMode(const std::string& deviceId, bool useIp) {
    if (companion::usesIp(deviceId) == useIp) return;
    {
        std::lock_guard<std::mutex> lock(m_batchMutex);
        for (const auto& batch : m_batchQueue) {
            auto state = batch->state.load();
            if (batch->isLocalCopy) continue;
            if (state == BatchState::Preparing || state == BatchState::Running || state == BatchState::Paused ||
                state == BatchState::Verifying || state == BatchState::WaitingConflict) {
                m_statusMessage = "Wait for the current transfer to finish before switching the connection.";
                m_statusTime = std::chrono::steady_clock::now();
                return;
            }
        }
    }
    if (m_connectionModeSwitching.exchange(true)) return;
    const std::string identity = companion::linkedAdb(deviceId);
    postAsync(useIp ? "Switching to the companion app..." : "Switching to ADB...", [this, deviceId, identity, useIp]() {
        struct Done {
            std::atomic<bool>& flag;
            ~Done() { flag = false; }
        } done{m_connectionModeSwitching};
        // The async worker already holds m_deviceWorkMutex, so the poller waits for this.
        for (int slot = 0; slot < deviceSessionCount(); ++slot) {
            auto& session = deviceSession(slot);
            if (session.serial.empty() || deviceIdentity(session.serial) != identity) continue;
            if (companion::isSerial(session.serial) == useIp) continue;
            DeviceMountManager::instance(slot).unmount();
            if (slot == 0) {
                m_extraChannels.clear();
                m_nicChannels.clear();
                m_secondaryChannel.disconnectTcp();
                m_dualChannelAvailable = false;
                m_secondaryChannelType.clear();
                m_activeChannelCount = 1;
            }
            session.client.stopServer();
            session.connected = false;
            LOG_INFO("Companion", "Stopped " + session.serial + " to use " + (useIp ? "the companion app" : "ADB"));
        }
        companion::setUsesIp(deviceId, useIp);
        m_statusMessage = useIp ? "Using the companion app for this phone. ADB is no longer used for it." :
            "Using ADB for this phone.";
        m_statusTime = std::chrono::steady_clock::now();
    });
}

bool App::renderConnectionModeSwitch(const std::string& deviceId, ImVec2 pos, ImVec2 size) {
    const bool useIp = companion::usesIp(deviceId);
    const bool busy = m_connectionModeSwitching;
    const float half = size.x * 0.5f;
    const ui::Tokens& t = ui::tok();
    const float rounding = 4 * ui::scale();
    pos = ImVec2(std::round(pos.x), std::round(pos.y));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ui::col(t.field), rounding);
    draw->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), ui::col(t.borderStrong), rounding);
    bool changed = false;
    ImGui::PushID(deviceId.c_str());
    ImGui::BeginDisabled(busy);
    const char* labels[] = { "ADB", "IP" };
    const char* tips[] = {
        "Use USB debugging (ADB) for this phone",
        "Use the companion app over USB tethering or WiFi. ADB is not used for this phone." };
    for (int option = 0; option < 2; ++option) {
        const bool selected = (option == 1) == useIp;
        ImVec2 a(pos.x + option * half, pos.y);
        ImVec2 b(a.x + half, pos.y + size.y);
        ImGui::SetCursorScreenPos(a);
        const bool clicked = ImGui::InvisibleButton(option ? "##UseIp" : "##UseAdb", ImVec2(half, size.y));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetTooltip("%s", tips[option]);
        if (selected)
            draw->AddRectFilled(ImVec2(a.x + 2, a.y + 2), ImVec2(b.x - 2, b.y - 2),
                ui::col(ui::alpha(t.accent, 0.16f)), std::max(0.0f, rounding - 1));
        else if (hovered)
            draw->AddRectFilled(ImVec2(a.x + 2, a.y + 2), ImVec2(b.x - 2, b.y - 2),
                ui::col(t.hover), std::max(0.0f, rounding - 1));
        ImFont* mono = ui::monoMedium();
        ImVec2 text = ui::textSize(mono, mono->FontSize, labels[option]);
        draw->AddText(mono, mono->FontSize, ImVec2(std::round(a.x + (half - text.x) * 0.5f), std::round(a.y + (size.y - mono->FontSize) * 0.5f)),
            ui::col(selected ? t.accent : t.muted), labels[option]);
        if (clicked && !selected) {
            setCompanionConnectionMode(deviceId, option == 1);
            changed = true;
        }
    }
    ImGui::EndDisabled();
    ImGui::PopID();
    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy(size);
    return changed;
}

void App::pairCompanionDevice(const std::string& serial) {
    if (m_connectionPendingSerial == serial) return;
    m_connectionPendingSerial = serial;
    m_connectionFeedback.clear();
    postAsync("Waiting for approval on the phone...", [this, serial]() {
        UiMessage message;
        message.connectionRequestFinished = true;
        message.connectionSerial = serial;
        message.hasStatus = true;
        std::string error;
        const std::string id = companion::idFromSerial(serial);
        CompanionDeviceView view;
        const std::string name = companion::find(id, view) ? view.name : "the phone";
        try {
            if (companion::pair(id, error)) {
                connectDeviceBySerialNow(serial);
                for (int slot = 0; slot < deviceSessionCount(); ++slot) {
                    auto& session = deviceSession(slot);
                    if (session.connected && session.client.isServerRunning() && session.serial == serial) {
                        message.connectionSlot = slot;
                        break;
                    }
                }
                message.status = message.connectionSlot >= 0 ? "Paired with " + name + "." :
                    "Paired with " + name + ". Connecting...";
            } else {
                message.status = "Could not pair with " + name + ". " + error;
            }
        } catch (const std::exception& failure) {
            message.status = "Pairing failed: " + std::string(failure.what());
        }
        postUiMessage(std::move(message));
    });
}

float App::renderCompanionSection(FilePanel& panel, ImVec2 origin, float width, float y,
                                  const std::function<void(const DeviceInfo&)>& openDevice) {
    (void)panel;
    ui::PanelStyle theme(m_resolvedLightTheme);
    const float s = ui::scale();
    const float h = ui::controlHeight();
    const float rowH = std::round(std::max(54 * s, ImGui::GetFontSize() * 2 + 22 * s));
    auto devices = companion::devices();
    const int rows = std::max(1, (int)devices.size());
    const float headerH = std::round(44 * s);
    const float emptyH = std::round(64 * s);
    const float height = headerH + (devices.empty() ? emptyH : rows * rowH);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    theme.card(ImVec2(origin.x, y), ImVec2(width, height), theme.blue);
    ui::drawCaption(ImVec2(origin.x + std::round(14 * s), std::round(y + (headerH - ui::caption()->FontSize) * 0.5f)), "Companion app", ui::col(ui::tok().text2), 0.08f);
    float ry = y + headerH;
    draw->AddLine(ImVec2(origin.x, ry), ImVec2(origin.x + width, ry), theme.color(theme.border));
    const float x0 = origin.x + std::round(14 * s), x1 = origin.x + width - std::round(10 * s);
    ImFont* monoFont = ui::mono();
    if (devices.empty()) {
        const char* empty = "No companion phones found";
        const float tw = ui::textSize(monoFont, monoFont->FontSize, empty).x;
        draw->AddText(monoFont, monoFont->FontSize, ImVec2(std::round(origin.x + (width - tw) * 0.5f), std::round(ry + (emptyH - monoFont->FontSize) * 0.5f)),
            theme.color(ui::tok().dim), empty);
    }
    std::string forgetId;
    for (int i = 0; i < (int)devices.size(); ++i) {
        const auto& device = devices[i];
        ImGui::PushID(device.id.c_str());
        const float top = ry + i * rowH, cy = std::round(top + rowH * 0.5f);
        if (i > 0) draw->AddLine(ImVec2(origin.x, top), ImVec2(origin.x + width, top), theme.color(theme.border));
        {
            const float g = std::round(18 * s);
            ui::icon(ui::Icon::Phone, ImVec2(x0, std::round(cy - g * 0.5f)), g, theme.color(theme.blue));
        }
        const bool linked = !companion::linkedAdb(device.id).empty();
        const float switchW = linked ? 112 * s : 0.0f;
        const float forgetW = device.saved ? ImGui::CalcTextSize("Forget").x + 28 * s : 0.0f;
        const float openW = std::max(96 * s, ImGui::CalcTextSize("Connecting").x + 28 * s);
        float bx = x1 - forgetW - (device.saved ? 6 * s : 0) - openW - (linked ? switchW + 6 * s : 0);
        const float textX = x0 + std::round(30 * s);
        const float textW = bx - 16 * s - textX;
        ImFont* bold = ui::semibold();
        ui::drawTextClipped(ImVec2(textX, std::round(cy - bold->FontSize - 2 * s)), device.name.empty() ? "Android phone" : device.name, textW, theme.color(theme.text), bold->FontSize, bold);
        const bool attention = device.online && (!device.paired || !device.storageGranted);
        ui::drawTextClipped(ImVec2(textX, std::round(cy + 2 * s)), companionStatus(device), textW,
            theme.color(attention ? theme.gold : device.online ? theme.green : theme.muted), monoFont->FontSize, monoFont);
        if (linked) {
            renderConnectionModeSwitch(device.id, ImVec2(bx, std::round(cy - h * 0.5f)), ImVec2(switchW, h));
            bx += switchW + 6 * s;
        }
        const bool pending = m_connectionPendingSerial == device.serial;
        ImGui::BeginDisabled(!device.online || pending);
        ImGui::SetCursorScreenPos(ImVec2(bx, std::round(cy - h * 0.5f)));
        if (!device.paired) {
            if (ui::button(pending ? "Waiting##PairCompanion" : "Pair##PairCompanion", ui::Icon::None, ui::Appearance::Primary, ImVec2(openW, h),
                    "Asks the phone to allow this computer"))
                openDevice(DeviceInfo{device.serial, device.name, "unpaired"});
        } else if (ui::button(pending ? "Connecting##OpenCompanion" : "Open##OpenCompanion", ui::Icon::None, ui::Appearance::Secondary, ImVec2(openW, h))) {
            openDevice(DeviceInfo{device.serial, device.name, "device"});
        }
        ImGui::EndDisabled();
        if (device.saved) {
            ImGui::SetCursorScreenPos(ImVec2(bx + openW + 6 * s, std::round(cy - h * 0.5f)));
            if (ui::button("Forget##ForgetCompanion", ui::Icon::None, ui::Appearance::Danger, ImVec2(forgetW, h), "Pair again to reconnect"))
                forgetId = device.id;
        }
        ImGui::PopID();
    }
    if (!forgetId.empty()) {
        companion::forget(forgetId);
        m_connectionFeedback = "Removed. Also remove this computer in the phone app.";
    }
    return y + height + std::round(12 * s);
}

