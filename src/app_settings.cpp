#include "app.h"
#include "ui_widgets.h"
#include "ui_panels.h"
#include <algorithm>
#include <cmath>

namespace {
const char* kSettingsSections[] = {"General", "Transfers", "ADB", "Appearance", "Keyboard shortcuts", "About"};

float settingsRowHeight() { return std::round(std::max(52 * ui::scale(), ImGui::GetFontSize() * 2 + 24 * ui::scale())); }

// One settings row: title (and optional one-line note) on the left, control on the right.
// Returns the screen position where the control should be placed.
struct SettingsRow {
    float left;
    ImVec2 controlPos;
    float controlWidth;
    float height;
};

SettingsRow beginSettingsRow(const char* title, const char* note, float controlWidth) {
    const float s = ui::scale();
    const float height = settingsRowHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float textWidth = std::max(40 * s, width - controlWidth - 32 * s);
    const float line = ImGui::GetTextLineHeight();
    if (note && *note) {
        const float gap = 3 * s;
        const float top = std::round(p.y + (height - line * 2 - gap) * 0.5f);
        ui::drawTextClipped(ImVec2(p.x, top), title, textWidth, ImGui::GetColorU32(ImGuiCol_Text));
        ui::drawTextClipped(ImVec2(p.x, top + line + gap), note, textWidth, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    } else {
        ui::drawTextClipped(ImVec2(p.x, std::round(p.y + (height - line) * 0.5f)), title, textWidth, ImGui::GetColorU32(ImGuiCol_Text));
    }
    draw->AddLine(ImVec2(p.x, p.y + height - 1), ImVec2(p.x + width, p.y + height - 1), ImGui::GetColorU32(ImGuiCol_Border));
    return {p.x, ImVec2(p.x + width - controlWidth, p.y), controlWidth, height};
}

void endSettingsRow(const SettingsRow& row) {
    ImGui::SetCursorScreenPos(ImVec2(row.left, row.controlPos.y + row.height));
    ImGui::Dummy(ImVec2(0, 0));
}

void placeControl(const SettingsRow& row, float height) {
    ImGui::SetCursorScreenPos(ImVec2(row.controlPos.x, std::round(row.controlPos.y + (row.height - height) * 0.5f)));
}

bool toggleRow(const char* id, const char* title, const char* note, bool* value) {
    const float s = ui::scale();
    const float w = 40 * s, h = 22 * s;
    SettingsRow row = beginSettingsRow(title, note, w);
    placeControl(row, h);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, h));
    if (pressed) *value = !*value;
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    draw->AddRectFilled(a, ImVec2(a.x + w, a.y + h), *value ? ImGui::GetColorU32(accent) : ImGui::GetColorU32(ImGuiCol_FrameBgHovered), h * 0.5f);
    if (!*value) draw->AddRect(a, ImVec2(a.x + w, a.y + h), ImGui::GetColorU32(ImGuiCol_Border), h * 0.5f);
    const float knob = h * 0.5f - 3 * s;
    const float cx = *value ? a.x + w - h * 0.5f : a.x + h * 0.5f;
    draw->AddCircleFilled(ImVec2(cx, a.y + h * 0.5f), knob, *value ? IM_COL32(255, 255, 255, 255) : ImGui::GetColorU32(ImGuiCol_TextDisabled));
    endSettingsRow(row);
    return pressed;
}

// Segmented control. Returns true when the value changes.
bool segmented(const char* id, int* value, const char* const labels[], int count, float itemWidth) {
    const float s = ui::scale();
    const float h = ui::controlHeight();
    bool changed = false;
    ImGui::PushID(id);
    const ImVec2 start = ImGui::GetCursorScreenPos();
    for (int i = 0; i < count; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(start.x + i * (itemWidth + 4 * s), start.y));
        ImGui::PushID(i);
        if (ui::button(labels[i], ui::Icon::None, *value == i ? ui::Appearance::Selected : ui::Appearance::Secondary, ImVec2(itemWidth, h)) && *value != i) {
            *value = i;
            changed = true;
        }
        ImGui::PopID();
    }
    ImGui::PopID();
    return changed;
}

float segmentedWidth(const char* const labels[], int count) {
    const float s = ui::scale();
    float item = 0;
    for (int i = 0; i < count; ++i) item = std::max(item, ImGui::CalcTextSize(labels[i]).x + 28 * s);
    return item;
}

void sectionTitle(const char* title) {
    const float s = ui::scale();
    ImFont* font = ui::semiboldFont ? ui::semiboldFont : ImGui::GetFont();
    const float size = ImGui::GetFontSize() * 1.15f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddText(font, size, p, ImGui::GetColorU32(ImGuiCol_Text), title);
    ImGui::Dummy(ImVec2(1, size + 14 * s));
}

void groupLabel(const char* title) {
    const float s = ui::scale();
    ImGui::Dummy(ImVec2(1, 14 * s));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(1, 2 * s));
}
}

void App::renderSettingsPage() {
    const float s = ui::scale();
    const float navWidth = std::round(220 * s);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetContentRegionAvail().y;

    // Section list
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * s, 16 * s));
    ImGui::BeginChild("##SettingsNav", ImVec2(navWidth, height), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 wp = ImGui::GetWindowPos();
        draw->AddLine(ImVec2(wp.x + navWidth - 1, wp.y), ImVec2(wp.x + navWidth - 1, wp.y + height), ImGui::GetColorU32(ImGuiCol_Border));
        const float rowH = ui::controlHeight();
        const float w = ImGui::GetContentRegionAvail().x;
        for (int i = 0; i < IM_ARRAYSIZE(kSettingsSections); ++i) {
            const ImVec2 a = ImGui::GetCursorScreenPos();
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##Section", ImVec2(w, rowH))) { m_settingsSection = i; m_settingsScrollToTop = true; }
            ImGui::PopID();
            const bool hovered = ImGui::IsItemHovered();
            const bool selected = m_settingsSection == i;
            if (selected || hovered)
                draw->AddRectFilled(a, ImVec2(a.x + w, a.y + rowH), ImGui::GetColorU32(selected ? ImGuiCol_Header : ImGuiCol_ButtonHovered), 6 * s);
            draw->AddText(ImVec2(a.x + 12 * s, std::round(a.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f)),
                ImGui::GetColorU32(selected || hovered ? ImGuiCol_Text : ImGuiCol_TextDisabled), kSettingsSections[i]);
            ImGui::Dummy(ImVec2(w, 2 * s));
        }
    }
    ImGui::EndChild();

    ImGui::SetCursorScreenPos(ImVec2(origin.x + navWidth, origin.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(32 * s, 24 * s));
    ImGui::BeginChild("##SettingsBody", ImVec2(0, height), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    if (m_settingsScrollToTop) { ImGui::SetScrollY(0); m_settingsScrollToTop = false; }

    // Keep the content at a readable width.
    const float maxWidth = 720 * s;
    const float avail = ImGui::GetContentRegionAvail().x;
    if (avail > maxWidth) ImGui::PushItemWidth(maxWidth);
    ImGui::BeginGroup();
    ImGui::BeginChild("##SettingsColumn", ImVec2(std::min(avail, maxWidth), 0), ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);

    bool prefsChanged = false, themeChanged = false;
    const float h = ui::controlHeight();
    switch (m_settingsSection) {
    case 0: {
        sectionTitle("General");
        prefsChanged |= toggleRow("##ConfirmClose", "Confirm before closing", "When off, closing hides the app to the tray", &m_prefs.confirmOnClose);
        {
            const char* densities[] = {"Comfortable", "Compact"};
            const float item = segmentedWidth(densities, 2);
            SettingsRow row = beginSettingsRow("File row height", nullptr, item * 2 + 4 * s);
            placeControl(row, h);
            int density = m_prefs.compactRows ? 1 : 0;
            if (segmented("##Density", &density, densities, 2, item)) { m_prefs.compactRows = density == 1; prefsChanged = true; }
            endSettingsRow(row);
        }
        {
            const char* label = "Register";
            const float w = ImGui::CalcTextSize(label).x + 32 * s;
            SettingsRow row = beginSettingsRow("APK double-click installer", "Open .apk files from Explorer with this app", w);
            placeControl(row, h);
            if (ui::button(label, ui::Icon::None, ui::Appearance::Secondary, ImVec2(w, h))) registerApkAssociation();
            endSettingsRow(row);
        }
        break;
    }
    case 1: {
        sectionTitle("Transfers");
        prefsChanged |= toggleRow("##Crc", "Verify files after transfer", "CRC32 on both sides", &m_prefs.enableCrcVerification);
        const char* pipes[] = {"1", "2", "3", "4"};
        const float item = std::max(44 * s, segmentedWidth(pipes, 4));
        auto pipeRow = [&](const char* id, const char* title, int& value) {
            SettingsRow row = beginSettingsRow(title, "Devices without their own setting", item * 4 + 12 * s);
            placeControl(row, h);
            int index = std::clamp(value, 1, 4) - 1;
            if (segmented(id, &index, pipes, 4, item)) { value = index + 1; prefsChanged = true; }
            endSettingsRow(row);
        };
        pipeRow("##UsbPipes", "USB channels", m_prefs.usbPipeCount);
        pipeRow("##WifiPipes", "WiFi channels", m_prefs.wifiPipeCount);
        ImGui::Dummy(ImVec2(1, 10 * s));
        ImGui::TextDisabled("Per-device channels are set on each device page.");
        break;
    }
    case 2: {
        sectionTitle("ADB");
        prefsChanged |= toggleRow("##RestartAdb", "Restart ADB on launch", "Interrupts other ADB tools", &m_prefs.restartAdbOnLaunch);
        prefsChanged |= toggleRow("##KillAdb", "Stop ADB on exit", "Leave off to keep ADB running for other tools", &m_prefs.killAdbOnClose);
        {
            const char* label = "Restart now";
            const float w = ImGui::CalcTextSize(label).x + 32 * s;
            SettingsRow row = beginSettingsRow("ADB daemon", nullptr, w);
            placeControl(row, h);
            ImGui::BeginDisabled(m_asyncBusy);
            if (ui::button(label, ui::Icon::None, ui::Appearance::Secondary, ImVec2(w, h))) {
                postAsync("Restarting ADB daemon...", [this]() {
                    m_device.runAdbCommand("kill-server");
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                    m_device.runAdbCommand("start-server");
                    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                    m_statusMessage = "ADB daemon restarted";
                    m_statusTime = std::chrono::steady_clock::now();
                });
            }
            ImGui::EndDisabled();
            endSettingsRow(row);
        }
        break;
    }
    case 3: {
        sectionTitle("Appearance");
        {
            const char* modes[] = {"System", "Dark", "Light"};
            const float item = segmentedWidth(modes, 3);
            SettingsRow row = beginSettingsRow("Theme", nullptr, item * 3 + 8 * s);
            placeControl(row, h);
            if (segmented("##ThemeMode", &m_theme.mode, modes, 3, item)) {
                m_theme.customColors = false;
                m_pendingScale = m_theme.userScale;
                themeChanged = true;
            }
            endSettingsRow(row);
        }
        auto colorRow = [&](const char* id, const char* title, ImVec4& value) {
            const float swatch = 28 * s;
            SettingsRow row = beginSettingsRow(title, nullptr, swatch);
            placeControl(row, swatch);
            if (ImGui::ColorEdit3(id, &value.x, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_PickerHueWheel))
                themeChanged = true;
            if (ImGui::IsItemDeactivatedAfterEdit()) m_pendingScale = m_theme.userScale;
            endSettingsRow(row);
        };
        colorRow("##PrimaryAccent", "Accent color", m_theme.gradientPrimary);
        colorRow("##SecondaryAccent", "Secondary accent", m_theme.gradientSecondary);
        {
            const float w = 240 * s;
            SettingsRow row = beginSettingsRow("Gradient intensity", nullptr, w);
            placeControl(row, ImGui::GetFrameHeight());
            int percent = (int)std::round(m_theme.gradientStrength * 100.0f);
            ImGui::SetNextItemWidth(w);
            if (ImGui::SliderInt("##Gradient", &percent, 0, 100, "%d%%")) { m_theme.gradientStrength = percent / 100.0f; themeChanged = true; }
            if (ImGui::IsItemDeactivatedAfterEdit()) m_pendingScale = m_theme.userScale;
            endSettingsRow(row);
        }
        {
            const char* label = "Reset colors";
            const float w = ImGui::CalcTextSize(label).x + 32 * s;
            SettingsRow row = beginSettingsRow("Accent colors", "Restore the default accent and gradient", w);
            placeControl(row, h);
            if (ui::button(label, ui::Icon::None, ui::Appearance::Secondary, ImVec2(w, h))) {
                m_theme.gradientPrimary = ImVec4(0.184f, 0.420f, 0.875f, 1.00f);
                m_theme.gradientSecondary = ImVec4(0.48f, 0.26f, 0.92f, 1.00f);
                m_theme.gradientStrength = 0.72f;
                m_pendingScale = m_theme.userScale;
                themeChanged = true;
            }
            endSettingsRow(row);
        }

        // Font size and app scale use preview values that apply on demand.
        auto scaleRow = [&](const char* id, const char* title, float& preview, float current, int minPct, int maxPct, bool font) {
            const float sliderW = 200 * s;
            const float applyW = ImGui::CalcTextSize("Apply").x + 28 * s, resetW = ImGui::CalcTextSize("Reset").x + 28 * s;
            SettingsRow row = beginSettingsRow(title, nullptr, sliderW + applyW + resetW + 16 * s);
            placeControl(row, h);
            const ImVec2 start = ImGui::GetCursorScreenPos();
            int pct = std::clamp((int)std::round(preview * 20.0f) * 5, minPct, maxPct);
            int step = (pct - minPct) / 5;
            char label[16];
            snprintf(label, sizeof(label), "%d%%%%", pct);
            ImGui::SetCursorScreenPos(ImVec2(start.x, std::round(row.controlPos.y + (row.height - ImGui::GetFrameHeight()) * 0.5f)));
            ImGui::SetNextItemWidth(sliderW);
            if (ImGui::SliderInt(id, &step, 0, (maxPct - minPct) / 5, label, ImGuiSliderFlags_NoInput)) preview = (step * 5 + minPct) / 100.0f;
            const bool dirty = std::abs(preview - current) > 0.001f;
            ImGui::SetCursorScreenPos(ImVec2(start.x + sliderW + 8 * s, start.y));
            ImGui::BeginDisabled(!dirty);
            ImGui::PushID(id);
            if (ui::button("Apply", ui::Icon::None, ui::Appearance::Primary, ImVec2(applyW, h))) {
                if (font) { m_theme.fontScale = preview; m_pendingScale = m_theme.userScale; }
                else m_pendingScale = preview;
                m_themeNeedsReposition = true;
                themeChanged = true;
            }
            ImGui::EndDisabled();
            ImGui::SetCursorScreenPos(ImVec2(start.x + sliderW + 8 * s + applyW + 8 * s, start.y));
            if (ui::button("Reset", ui::Icon::None, ui::Appearance::Secondary, ImVec2(resetW, h))) {
                preview = 1.0f;
                if (std::abs(current - 1.0f) > 0.001f) {
                    if (font) { m_theme.fontScale = 1.0f; m_pendingScale = m_theme.userScale; }
                    else m_pendingScale = 1.0f;
                    m_themeNeedsReposition = true;
                    themeChanged = true;
                }
            }
            ImGui::PopID();
            endSettingsRow(row);
        };
        if (m_fontScalePreview < 0) m_fontScalePreview = m_theme.fontScale;
        if (m_scalePreview < 0) m_scalePreview = m_theme.userScale;
        scaleRow("##FontSize", "Text size", m_fontScalePreview, m_theme.fontScale, 75, 200, true);
        scaleRow("##AppScale", "Interface scale", m_scalePreview, m_theme.userScale, 50, 300, false);
        ImGui::Dummy(ImVec2(1, 6 * s));
        ImGui::TextDisabled("Windows display scale: %.0f%%", m_systemDpiScale * 100.0f);

        groupLabel("Custom colors");
        {
            const char* label = m_theme.customColors ? "Use default colors" : "Customize";
            const float w = ImGui::CalcTextSize(label).x + 32 * s;
            SettingsRow row = beginSettingsRow("Color overrides", m_theme.customColors ? "Editing individual interface colors" : "Default palette", w);
            placeControl(row, h);
            if (ui::button(label, ui::Icon::None, ui::Appearance::Secondary, ImVec2(w, h))) {
                if (m_theme.customColors) {
                    m_theme.customColors = false;
                    setupStyle();
                    ImGui::GetStyle().ScaleAllSizes(m_systemDpiScale * m_theme.userScale);
                    if (ImGui::GetStyle().WindowMinSize.x < 1.0f) ImGui::GetStyle().WindowMinSize.x = 1.0f;
                    if (ImGui::GetStyle().WindowMinSize.y < 1.0f) ImGui::GetStyle().WindowMinSize.y = 1.0f;
                } else {
                    ImVec4* c = ImGui::GetStyle().Colors;
                    for (int i = 0; i < ImGuiCol_COUNT; i++) m_theme.colors[i] = c[i];
                    m_theme.customColors = true;
                }
                themeChanged = true;
            }
            endSettingsRow(row);
        }
        if (m_theme.customColors) {
            struct ColorGroup { const char* name; std::vector<std::pair<int, const char*>> entries; };
            const ColorGroup groups[] = {
                {"Backgrounds", {{ImGuiCol_WindowBg, "Window"}, {ImGuiCol_ChildBg, "Panel"}, {ImGuiCol_PopupBg, "Popup"}, {ImGuiCol_MenuBarBg, "Menu bar"}}},
                {"Text", {{ImGuiCol_Text, "Text"}, {ImGuiCol_TextDisabled, "Secondary text"}, {ImGuiCol_TextSelectedBg, "Text selection"}}},
                {"Borders", {{ImGuiCol_Border, "Border"}, {ImGuiCol_Separator, "Separator"}, {ImGuiCol_SeparatorHovered, "Separator hovered"}, {ImGuiCol_SeparatorActive, "Separator active"}}},
                {"Buttons", {{ImGuiCol_Button, "Button"}, {ImGuiCol_ButtonHovered, "Button hovered"}, {ImGuiCol_ButtonActive, "Button active"}}},
                {"Inputs", {{ImGuiCol_FrameBg, "Input"}, {ImGuiCol_FrameBgHovered, "Input hovered"}, {ImGuiCol_FrameBgActive, "Input active"}}},
                {"Rows", {{ImGuiCol_Header, "Selected row"}, {ImGuiCol_HeaderHovered, "Hovered row"}, {ImGuiCol_HeaderActive, "Active row"}}},
                {"Tabs", {{ImGuiCol_Tab, "Tab"}, {ImGuiCol_TabHovered, "Tab hovered"}, {ImGuiCol_TabSelected, "Tab selected"}}},
                {"Title bar", {{ImGuiCol_TitleBg, "Title"}, {ImGuiCol_TitleBgActive, "Title active"}}},
                {"Scrollbar", {{ImGuiCol_ScrollbarBg, "Track"}, {ImGuiCol_ScrollbarGrab, "Thumb"}, {ImGuiCol_ScrollbarGrabHovered, "Thumb hovered"}, {ImGuiCol_ScrollbarGrabActive, "Thumb active"}}},
                {"Tables", {{ImGuiCol_TableHeaderBg, "Header"}, {ImGuiCol_TableBorderStrong, "Strong border"}, {ImGuiCol_TableBorderLight, "Light border"}, {ImGuiCol_TableRowBg, "Row"}, {ImGuiCol_TableRowBgAlt, "Alternate row"}}},
                {"Accents", {{ImGuiCol_CheckMark, "Accent"}, {ImGuiCol_SliderGrab, "Slider"}, {ImGuiCol_SliderGrabActive, "Slider active"}, {ImGuiCol_NavHighlight, "Focus ring"},
                    {ImGuiCol_ResizeGrip, "Resize grip"}, {ImGuiCol_ResizeGripHovered, "Resize grip hovered"}, {ImGuiCol_ResizeGripActive, "Resize grip active"}}},
            };
            ImVec4* c = ImGui::GetStyle().Colors;
            for (const auto& group : groups) {
                groupLabel(group.name);
                for (const auto& [index, label] : group.entries) {
                    const float swatch = 28 * s;
                    SettingsRow row = beginSettingsRow(label, nullptr, swatch);
                    placeControl(row, swatch);
                    ImGui::PushID(index);
                    if (ImGui::ColorEdit4("##Color", &c[index].x, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_AlphaPreviewHalf)) {
                        m_theme.colors[index] = c[index];
                        themeChanged = true;
                    }
                    ImGui::PopID();
                    endSettingsRow(row);
                }
            }
        }
        break;
    }
    case 4: {
        sectionTitle("Keyboard shortcuts");
        struct Shortcut { const char* key; const char* label; };
        const Shortcut shortcuts[] = {
            {"Ctrl+K", "Command palette"}, {"F5", "Refresh both panes"}, {"F6", "Copy to the phone"}, {"F7", "Copy to this PC"},
            {"F2", "Rename"}, {"Del", "Delete"}, {"Ctrl+A", "Select all"}, {"Ctrl+C / X / V", "Copy, cut, paste"},
            {"Ctrl+L", "Edit folder path"}, {"Backspace", "Parent folder"}, {"Enter", "Open"}, {"Esc", "Close or clear selection"},
            {"F12", "Activity log"},
        };
        for (const auto& shortcut : shortcuts) {
            const ImVec2 keySize = ImGui::CalcTextSize(shortcut.key);
            const float capW = keySize.x + 16 * s;
            SettingsRow row = beginSettingsRow(shortcut.label, nullptr, capW);
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImVec2 capMin(row.controlPos.x, std::round(row.controlPos.y + (row.height - keySize.y) * 0.5f - 4 * s));
            const ImVec2 capMax(capMin.x + capW, capMin.y + keySize.y + 8 * s);
            draw->AddRectFilled(capMin, capMax, ImGui::GetColorU32(ImGuiCol_Button), 4 * s);
            draw->AddRect(capMin, capMax, ImGui::GetColorU32(ImGuiCol_Border), 4 * s);
            draw->AddText(ImVec2(capMin.x + 8 * s, capMin.y + 4 * s), ImGui::GetColorU32(ImGuiCol_Text), shortcut.key);
            endSettingsRow(row);
        }
        break;
    }
    default: {
        sectionTitle("About");
        auto info = [&](const char* title, const char* value) {
            const float w = ImGui::CalcTextSize(value).x;
            SettingsRow row = beginSettingsRow(title, nullptr, w);
            ImGui::GetWindowDrawList()->AddText(ImVec2(row.controlPos.x, std::round(row.controlPos.y + (row.height - ImGui::GetTextLineHeight()) * 0.5f)),
                ImGui::GetColorU32(ImGuiCol_TextDisabled), value);
            endSettingsRow(row);
        };
        info("Application", "Fast Enough? - Android File Explorer");
        info("Version", "1.0.23");
        info("Build date", __DATE__);
        info("Made by", "JohnTheFarm3r");
        break;
    }
    }

    ImGui::EndChild();
    ImGui::EndGroup();
    if (avail > maxWidth) ImGui::PopItemWidth();
    ImGui::EndChild();

    if (prefsChanged) {
        m_prefs.save();
        m_statusMessage = "Settings saved";
        m_statusTime = std::chrono::steady_clock::now();
    }
    if (themeChanged) m_theme.save();
}
