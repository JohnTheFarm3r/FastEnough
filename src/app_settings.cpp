#include "app.h"
#include "ui_widgets.h"
#include "ui_panels.h"
#include <algorithm>
#include <cmath>

namespace {
const char* kSettingsSections[] = {"General", "Transfers", "ADB", "Appearance", "Keyboard shortcuts", "About"};

float settingsRowHeight() { return std::round(std::max(54 * ui::scale(), ImGui::GetFontSize() * 2 + 26 * ui::scale())); }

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
        const float gap = 4 * s;
        const float top = std::round(p.y + (height - line * 2 - gap) * 0.5f);
        ui::drawTextClipped(ImVec2(p.x, top), title, textWidth, ui::col(ui::tok().text));
        ui::drawTextClipped(ImVec2(p.x, top + line + gap), note, textWidth, ui::col(ui::tok().muted));
    } else {
        ui::drawTextClipped(ImVec2(p.x, std::round(p.y + (height - line) * 0.5f)), title, textWidth, ui::col(ui::tok().text));
    }
    draw->AddLine(ImVec2(p.x, p.y + height - 1), ImVec2(p.x + width, p.y + height - 1), ui::col(ui::tok().divider));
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
    const float w = std::round(36 * s), h = std::round(20 * s);
    SettingsRow row = beginSettingsRow(title, note, w);
    placeControl(row, h);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, h));
    if (pressed) *value = !*value;
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ui::Tokens& t = ui::tok();
    draw->AddRectFilled(a, ImVec2(a.x + w, a.y + h), ui::col(*value ? (hovered ? ui::shade(t.accent, 0.08f) : t.accent) : t.field), h * 0.5f);
    if (!*value) draw->AddRect(a, ImVec2(a.x + w, a.y + h), ui::col(hovered ? t.muted : t.borderStrong), h * 0.5f);
    const float knob = h * 0.5f - 3 * s;
    const float cx = *value ? a.x + w - h * 0.5f : a.x + h * 0.5f;
    draw->AddCircleFilled(ImVec2(std::round(cx), std::round(a.y + h * 0.5f)), knob, ui::col(*value ? t.onAccent : t.muted), 16);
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
        ImGui::SetCursorScreenPos(ImVec2(std::round(start.x + i * (itemWidth + 4 * s)), start.y));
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
    ImFont* font = ui::medium();
    for (int i = 0; i < count; ++i) item = std::max(item, std::round(font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, labels[i]).x + 28 * s));
    return item;
}

void sectionTitle(const char* title) {
    const float s = ui::scale();
    ImFont* font = ui::title();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddText(font, font->FontSize, ImVec2(std::round(p.x), std::round(p.y)), ui::col(ui::tok().text), title);
    const float lineY = std::round(p.y + font->FontSize + 12 * s);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, lineY), ImVec2(p.x + ImGui::GetContentRegionAvail().x, lineY), ui::col(ui::tok().border));
    ImGui::Dummy(ImVec2(1, font->FontSize + 13 * s));
}

void groupLabel(const char* title) {
    const float s = ui::scale();
    ImGui::Dummy(ImVec2(1, 18 * s));
    ui::sectionLabel(title);
    ImGui::Dummy(ImVec2(1, 2 * s));
}
}

void App::renderSettingsPage() {
    const float s = ui::scale();
    const ui::Tokens& t = ui::tok();
    const float navWidth = std::round(200 * s);
    // One card: section list on the left, settings on the right.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6 * s);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.surface);
    ImGui::PushStyleColor(ImGuiCol_Border, t.border);
    ImGui::BeginChild("##SettingsCard", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetContentRegionAvail().y;

    // Section list
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8 * s, 10 * s));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("##SettingsNav", ImVec2(navWidth, height), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 wp = ImGui::GetWindowPos();
        draw->AddLine(ImVec2(wp.x + navWidth - 1, wp.y), ImVec2(wp.x + navWidth - 1, wp.y + height), ui::col(t.border));
        ui::sectionLabel("Settings");
        ImGui::Dummy(ImVec2(1, 4 * s));
        const float rowH = ui::controlHeight(30);
        const float w = ImGui::GetContentRegionAvail().x;
        ImFont* font = ui::medium();
        for (int i = 0; i < IM_ARRAYSIZE(kSettingsSections); ++i) {
            const ImVec2 a = ImGui::GetCursorScreenPos();
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##Section", ImVec2(w, rowH))) { m_settingsSection = i; m_settingsScrollToTop = true; }
            ImGui::PopID();
            const bool hovered = ImGui::IsItemHovered();
            const bool selected = m_settingsSection == i;
            if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (selected || hovered)
                draw->AddRectFilled(a, ImVec2(a.x + w, a.y + rowH), ui::col(selected ? ui::alpha(t.accent, 0.12f) : t.hover), 4 * s);
            if (selected) draw->AddRectFilled(a, ImVec2(a.x + std::round(2 * s), a.y + rowH), ui::col(t.accent));
            draw->AddText(font, font->FontSize, ImVec2(a.x + std::round(12 * s), std::round(a.y + (rowH - font->FontSize) * 0.5f)),
                ui::col(selected ? t.text : hovered ? t.text : t.muted), kSettingsSections[i]);
            ImGui::Dummy(ImVec2(w, 2 * s));
        }
    }
    ImGui::EndChild();

    ImGui::SetCursorScreenPos(ImVec2(origin.x + navWidth, origin.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28 * s, 22 * s));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("##SettingsBody", ImVec2(0, height), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();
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
        {
            const char* label = "Reset color";
            const float w = std::round(ui::medium()->CalcTextSizeA(ui::medium()->FontSize, FLT_MAX, 0, label).x + 24 * s);
            SettingsRow row = beginSettingsRow("Default accent", "Restore the amber accent", w);
            placeControl(row, h);
            if (ui::button(label, ui::Icon::None, ui::Appearance::Secondary, ImVec2(w, h))) {
                m_theme.gradientPrimary = AppTheme().gradientPrimary;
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
        ImFont* mono = ui::monoMedium();
        for (const auto& shortcut : shortcuts) {
            const ImVec2 keySize = ui::textSize(mono, mono->FontSize, shortcut.key);
            const float capW = std::round(keySize.x + 16 * s);
            const float capH = std::round(mono->FontSize + 10 * s);
            SettingsRow row = beginSettingsRow(shortcut.label, nullptr, capW);
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImVec2 capMin(std::round(row.controlPos.x), std::round(row.controlPos.y + (row.height - capH) * 0.5f));
            const ImVec2 capMax(capMin.x + capW, capMin.y + capH);
            draw->AddRectFilled(capMin, capMax, ui::col(t.raised), 3 * s);
            draw->AddRect(capMin, capMax, ui::col(t.borderStrong), 3 * s);
            draw->AddText(mono, mono->FontSize, ImVec2(capMin.x + std::round(8 * s), std::round(capMin.y + (capH - mono->FontSize) * 0.5f)), ui::col(t.text2), shortcut.key);
            endSettingsRow(row);
        }
        break;
    }
    default: {
        sectionTitle("About");
        auto info = [&](const char* title, const char* value) {
            ImFont* mono = ui::mono();
            const float w = std::round(ui::textSize(mono, mono->FontSize, value).x + 2);
            SettingsRow row = beginSettingsRow(title, nullptr, w);
            ImGui::GetWindowDrawList()->AddText(mono, mono->FontSize, ImVec2(std::round(row.controlPos.x), std::round(row.controlPos.y + (row.height - mono->FontSize) * 0.5f)),
                ui::col(t.muted), value);
            endSettingsRow(row);
        };
        info("Application", "Fast Enough? - Android File Explorer");
        info("Version", "1.0.24");
        info("Build date", __DATE__);
        info("Made by", "JohnTheFarm3r");
        {
            const float h = ui::controlHeight();
            const float w = std::round(ImGui::CalcTextSize("Support on Ko-fi").x + 52 * s);
            SettingsRow row = beginSettingsRow("Support development", "ko-fi.com/johnthefarmer", w);
            placeControl(row, h);
            if (ui::button("Support on Ko-fi##SupportKofi", ui::Icon::Heart, ui::Appearance::Primary, ImVec2(w, h))) openSupportPage();
            endSettingsRow(row);
        }
        break;
    }
    }

    ImGui::EndChild();
    ImGui::EndGroup();
    if (avail > maxWidth) ImGui::PopItemWidth();
    ImGui::EndChild();
    ImGui::EndChild(); // settings card

    if (prefsChanged) {
        m_prefs.save();
        m_statusMessage = "Settings saved";
        m_statusTime = std::chrono::steady_clock::now();
    }
    if (themeChanged) m_theme.save();
}
