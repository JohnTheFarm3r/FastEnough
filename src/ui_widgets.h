#pragma once
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <string>
#include <type_traits>

namespace ui {
enum class Icon { None, Folder, File, Image, Video, Music, Archive, Apps, Phone, Computer,
    Back, Forward, Up, Down, Refresh, Search, Star, Copy, Move, Trash, Plus, Compare,
    Info, Settings, Transfer, Pause, Play, Close, More, Check, Usb, Wifi,
    Link, Help, Gear, Wand, MoreVertical, Backup, Log, Shield, Pencil, Drive,
    Minimize, Maximize, Restore, Qr, SortUp, SortDown, Minus, Warning, Heart };
enum class Appearance { Quiet, Secondary, Primary, Selected, Danger };

// Fonts. All are rebuilt by App::applyScale. Missing fonts fall back to the default font.
inline ImFont* semiboldFont=nullptr;          // IBM Plex Sans SemiBold, body size
inline ImFont* mediumFont=nullptr;            // IBM Plex Sans Medium, body size (buttons, tabs)
inline ImFont* monoFont=nullptr;              // IBM Plex Mono Regular, small (paths, sizes, dates)
inline ImFont* monoMediumFont=nullptr;        // IBM Plex Mono Medium, caption size (badges, chips)
inline ImFont* labelFont=nullptr;             // IBM Plex Sans SemiBold, caption size (uppercase labels)
inline ImFont* titleFont=nullptr;             // IBM Plex Sans SemiBold, dialog title size
inline ImFont* connectionHeadingFont=nullptr; // IBM Plex Sans SemiBold, heading size

inline float layoutScale = 1.0f;
inline float scale() { return layoutScale; }
// Body text is 13 px at 100%. Layout code multiplies by this to follow the font size setting.
inline float textScale() { return ImGui::GetFontSize() / 13.0f; }
inline float controlHeight(float height = 28.0f) {
    return std::round(std::max(height * scale(), ImGui::GetFontSize() + 10.0f * scale()));
}

inline ImFont* fontOr(ImFont* font) { return font ? font : ImGui::GetFont(); }
inline ImFont* medium() { return fontOr(mediumFont); }
inline ImFont* semibold() { return fontOr(semiboldFont); }
inline ImFont* mono() { return fontOr(monoFont); }
inline ImFont* monoMedium() { return fontOr(monoMediumFont); }
inline ImFont* caption() { return fontOr(labelFont); }
inline ImFont* title() { return titleFont ? titleFont : semibold(); }

// Design tokens for the Console look. setTokens() is called from App::setupStyle.
struct Tokens {
    bool light = false;
    ImVec4 titleBar, canvas, surface, zebra, raised, hover, pressed, field;
    ImVec4 border, borderStrong, divider;
    ImVec4 text, text2, muted, dim, disabled;
    ImVec4 accent, onAccent;
    ImVec4 green, red, purple, blue, gold;
};
inline Tokens g_tokens;
inline const Tokens& tok() { return g_tokens; }
inline ImVec4 hex(unsigned value, float alpha = 1.0f) {
    return ImVec4(((value >> 16) & 0xFF) / 255.0f, ((value >> 8) & 0xFF) / 255.0f, (value & 0xFF) / 255.0f, alpha);
}
inline ImVec4 alpha(ImVec4 value, float a) { value.w = a; return value; }
inline ImVec4 blendColor(ImVec4 a, ImVec4 b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}
inline float brightness(ImVec4 color) { return color.x * 0.299f + color.y * 0.587f + color.z * 0.114f; }

inline void setTokens(bool light, ImVec4 accent) {
    Tokens t;
    t.light = light;
    if (light) {
        t.titleBar = hex(0xE9E6E0); t.canvas = hex(0xF2F0EC); t.surface = hex(0xFBFAF8); t.zebra = hex(0xF5F3EF);
        t.raised = hex(0xFFFFFF); t.hover = hex(0xEAE7E1); t.pressed = hex(0xE0DCD4); t.field = hex(0xFFFFFF);
        t.border = hex(0xDAD5CC); t.borderStrong = hex(0xC9C3B8); t.divider = hex(0xE8E4DD);
        t.text = hex(0x1C1A16); t.text2 = hex(0x34302A); t.muted = hex(0x5F5A52); t.dim = hex(0x6E685F); t.disabled = hex(0xA9A399);
        t.green = hex(0x1E7B3A); t.red = hex(0xB8402E); t.purple = hex(0x7A4FC2); t.blue = hex(0x1F64B8); t.gold = hex(0x9A5B00);
    } else {
        t.titleBar = hex(0x0E0D0C); t.canvas = hex(0x121110); t.surface = hex(0x171614); t.zebra = hex(0x191816);
        t.raised = hex(0x1C1B19); t.hover = hex(0x23211E); t.pressed = hex(0x2A2825); t.field = hex(0x0F0E0D);
        t.border = hex(0x2A2825); t.borderStrong = hex(0x34312D); t.divider = hex(0x23211E);
        t.text = hex(0xECE8E1); t.text2 = hex(0xDAD5CC); t.muted = hex(0xA29D94); t.dim = hex(0x8C877E); t.disabled = hex(0x5E5A54);
        t.green = hex(0x7BD88F); t.red = hex(0xF08F7E); t.purple = hex(0xC79BFF); t.blue = hex(0x6CB6FF); t.gold = hex(0xF2C46D);
    }
    t.accent = accent;
    t.onAccent = brightness(accent) > 0.55f ? hex(0x1A1206) : hex(0xFFFFFF);
    g_tokens = t;
}

inline ImU32 col(ImVec4 value) { return ImGui::GetColorU32(value); }
inline bool itemDisabled() {
    ImGuiContext* g = ImGui::GetCurrentContext();
    return g && (g->CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
}

template<typename T>
inline std::optional<T> endDropTargetChild(const char* payloadType, bool enabled) {
    static_assert(std::is_trivially_copyable_v<T>);
    // EndChild registers the whole pane, including its nested table, as the last item.
    ImGui::EndChild();
    std::optional<T> value;
    if (enabled && ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(payloadType)) {
            if (payload->DataSize == sizeof(T)) {
                // Delivery clears the payload when the target ends.
                value.emplace();
                std::memcpy(&*value, payload->Data, sizeof(T));
            }
        }
        ImGui::EndDragDropTarget();
    }
    return value;
}

// Line icons on a 24 unit grid, drawn with round caps so they match at every size.
inline void icon(Icon type, ImVec2 position, float size, ImU32 color) {
    if (type == Icon::None || size <= 0) return;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    position = ImVec2(std::round(position.x), std::round(position.y));
    const float unit = size / 24.0f;
    const float stroke = std::max(1.0f, size * 0.075f);
    const float cap = stroke * 0.5f;
    auto P = [&](float x, float y) { return ImVec2(position.x + x * unit, position.y + y * unit); };
    auto dot = [&](ImVec2 p) { draw->AddCircleFilled(p, cap, color, 8); };
    auto line = [&](std::initializer_list<ImVec2> points, bool closed = false) {
        for (auto p : points) draw->PathLineTo(P(p.x, p.y));
        draw->PathStroke(color, closed ? ImDrawFlags_Closed : 0, stroke);
        if (!closed && points.size() > 0) { dot(P(points.begin()->x, points.begin()->y)); dot(P((points.end() - 1)->x, (points.end() - 1)->y)); }
    };
    auto rrect = [&](float x, float y, float w, float h, float r) {
        draw->AddRect(P(x, y), P(x + w, y + h), color, r * unit, 0, stroke);
    };
    auto circle = [&](float x, float y, float r) { draw->AddCircle(P(x, y), r * unit, color, 0, stroke); };
    auto filled = [&](float x, float y, float r) { draw->AddCircleFilled(P(x, y), std::max(r * unit, cap * 1.2f), color, 12); };
    auto arc = [&](float cx, float cy, float r, float a0, float a1) { draw->PathArcTo(P(cx, cy), r * unit, a0, a1, 0); };
    constexpr float PI = 3.14159265f;
    switch (type) {
    case Icon::Folder:
        arc(5.5f,7.5f,2.5f,PI,PI*1.5f); draw->PathLineTo(P(9,5)); draw->PathLineTo(P(11,7)); arc(18.5f,9.5f,2.5f,PI*1.5f,PI*2);
        arc(18.5f,16.5f,2.5f,0,PI*0.5f); arc(5.5f,16.5f,2.5f,PI*0.5f,PI); draw->PathStroke(color,ImDrawFlags_Closed,stroke); break;
    case Icon::File: case Icon::Archive:
        draw->PathLineTo(P(14,3)); arc(7.5f,5.5f,2.5f,PI*1.5f,PI); arc(7.5f,18.5f,2.5f,PI,PI*0.5f); arc(16.5f,18.5f,2.5f,PI*0.5f,0);
        draw->PathLineTo(P(19,8)); draw->PathStroke(color,ImDrawFlags_Closed,stroke);
        line({{14,3},{14,8},{19,8}});
        if (type == Icon::Archive) { line({{11,5},{12,5}}); line({{11,8},{12,8}}); line({{11,11},{12,11}}); rrect(10.5f,14,2.5f,3,0.5f); }
        else { line({{9,13},{15,13}}); line({{9,17},{13,17}}); }
        break;
    case Icon::Image: rrect(3,3,18,18,2.5f); circle(8.5f,8.5f,1.6f); line({{21,15},{16,10},{5,21}}); break;
    case Icon::Video: rrect(2.5f,5,14,14,2.5f); line({{16.5f,10},{21.5f,7},{21.5f,17},{16.5f,14}}); break;
    case Icon::Music: line({{9,18},{9,5},{20,3},{20,16}}); circle(6.5f,18,2.5f); circle(17.5f,16,2.5f); break;
    case Icon::Apps: rrect(4,4,6.5f,6.5f,1.8f); rrect(13.5f,4,6.5f,6.5f,1.8f); rrect(4,13.5f,6.5f,6.5f,1.8f); rrect(13.5f,13.5f,6.5f,6.5f,1.8f); break;
    case Icon::Phone: rrect(6.5f,2.5f,11,19,2.5f); line({{11,18},{13,18}}); break;
    case Icon::Computer: rrect(3,4,18,12,2); line({{8.5f,20},{15.5f,20}}); line({{12,16},{12,20}}); break;
    case Icon::Back: line({{15,6},{9,12},{15,18}}); break;
    case Icon::Forward: line({{9,6},{15,12},{9,18}}); break;
    case Icon::Up: line({{6,15},{12,9},{18,15}}); break;
    case Icon::Down: line({{6,9},{12,15},{18,9}}); break;
    case Icon::SortUp: line({{8,14},{12,10},{16,14}}); break;
    case Icon::SortDown: line({{8,10},{12,14},{16,10}}); break;
    case Icon::Refresh:
        arc(12,12,7.5f,-PI*0.25f,PI*1.5f); draw->PathStroke(color,0,stroke);
        line({{19.5f,4.5f},{19.5f,8.5f},{15.5f,8.5f}}); break;
    case Icon::Search: circle(11,11,6.5f); line({{20,20},{15.8f,15.8f}}); break;
    case Icon::Star: line({{12,3.8f},{14.5f,8.9f},{20.1f,9.7f},{16.1f,13.6f},{17.1f,19.2f},{12,16.5f},{6.9f,19.2f},{7.9f,13.6f},{3.8f,9.7f},{9.4f,8.9f}}, true); break;
    case Icon::Copy:
        rrect(9,9,11,11,2);
        draw->PathLineTo(P(5.5f,15)); arc(5,13.5f,1.5f,PI*0.5f,PI); arc(5,5.5f,1.5f,PI,PI*1.5f);
        arc(13.5f,5.5f,1.5f,PI*1.5f,PI*2); draw->PathLineTo(P(15,6)); draw->PathStroke(color,0,stroke); break;
    case Icon::Move: line({{4,12},{19,12}}); line({{14,7},{19,12},{14,17}}); break;
    case Icon::Trash:
        line({{4,7},{20,7}}); line({{10,11},{10,17}}); line({{14,11},{14,17}});
        line({{6,7},{7,19},{8.5f,20.4f},{15.5f,20.4f},{17,19},{18,7}}); line({{9,7},{9,4.5f},{15,4.5f},{15,7}}); break;
    case Icon::Plus: line({{12,5},{12,19}}); line({{5,12},{19,12}}); break;
    case Icon::Minus: case Icon::Minimize: line({{6,12},{18,12}}); break;
    case Icon::Maximize: rrect(6,6,12,12,1.5f); break;
    case Icon::Restore: rrect(5,8,11,11,1.5f); line({{8,8},{8,5},{19,5},{19,16},{16,16}}); break;
    case Icon::Compare: rrect(3,4,18,16,2.5f); line({{12,4},{12,20}}); break;
    case Icon::Heart: line({{12,20.5f},{4.2f,12.6f},{2.9f,10},{2.9f,7.6f},{4.2f,5.2f},{6.5f,4},{9,4.2f},{11,5.4f},{12,6.8f},
        {13,5.4f},{15,4.2f},{17.5f,4},{19.8f,5.2f},{21.1f,7.6f},{21.1f,10},{19.8f,12.6f},{12,20.5f}}); break;
    case Icon::Info: circle(12,12,8.5f); line({{12,11},{12,16}}); filled(12,8,0.9f); break;
    case Icon::Warning: line({{12,3.5f},{21.5f,19.5f},{2.5f,19.5f}}, true); line({{12,10},{12,14}}); filled(12,16.8f,0.9f); break;
    case Icon::Settings:
        line({{5,20},{5,14}}); line({{5,10},{5,4}}); line({{12,20},{12,12}}); line({{12,8},{12,4}});
        line({{19,20},{19,16}}); line({{19,12},{19,4}}); line({{3,14},{7,14}}); line({{10,8},{14,8}}); line({{17,16},{21,16}}); break;
    case Icon::Transfer: line({{4,8},{19,8}}); line({{15,4},{19,8},{15,12}}); line({{20,16},{5,16}}); line({{9,12},{5,16},{9,20}}); break;
    case Icon::Pause: line({{9,6},{9,18}}); line({{15,6},{15,18}}); break;
    case Icon::Play: line({{8,5},{19,12},{8,19}}, true); break;
    case Icon::Close: line({{7,7},{17,17}}); line({{17,7},{7,17}}); break;
    case Icon::More: filled(5.5f,12,1.3f); filled(12,12,1.3f); filled(18.5f,12,1.3f); break;
    case Icon::MoreVertical: filled(12,5.5f,1.3f); filled(12,12,1.3f); filled(12,18.5f,1.3f); break;
    case Icon::Check: line({{5,12.5f},{9.5f,17},{19,7.5f}}); break;
    case Icon::Usb: line({{9,3},{9,7}}); line({{15,3},{15,7}}); draw->PathLineTo(P(7,7)); draw->PathLineTo(P(17,7)); draw->PathLineTo(P(17,11.5f));
        arc(12,11.5f,5,0,PI); draw->PathLineTo(P(7,7)); draw->PathStroke(color,ImDrawFlags_Closed,stroke); line({{12,16.5f},{12,21}}); break;
    case Icon::Wifi:
        arc(12,22,15,PI*1.25f,PI*1.75f); draw->PathStroke(color,0,stroke);
        arc(12,22,10,PI*1.25f,PI*1.75f); draw->PathStroke(color,0,stroke);
        arc(12,22,5,PI*1.25f,PI*1.75f); draw->PathStroke(color,0,stroke); filled(12,19.5f,1.1f); break;
    case Icon::Link:
        line({{10,14},{14,10}});
        arc(15.5f,8.5f,3.5f,PI*0.75f,PI*2.25f); draw->PathStroke(color,0,stroke);
        arc(8.5f,15.5f,3.5f,-PI*0.25f,PI*1.25f); draw->PathStroke(color,0,stroke); break;
    case Icon::Help:
        circle(12,12,8.5f); arc(12,9.5f,2.6f,PI,PI*2.35f); draw->PathLineTo(P(12,13.5f)); draw->PathStroke(color,0,stroke); filled(12,16.8f,0.9f); break;
    case Icon::Gear:
        for (int i = 0; i < 8; ++i) {
            const float a = i * PI * 0.25f;
            line({{12 + std::cos(a) * 7.2f, 12 + std::sin(a) * 7.2f}, {12 + std::cos(a) * 9.2f, 12 + std::sin(a) * 9.2f}});
        }
        circle(12,12,6); circle(12,12,2.5f); break;
    case Icon::Wand:
        line({{4,20},{15,9}}); line({{13.5f,7.5f},{16.5f,10.5f}}); line({{17,3},{17,6}}); line({{15.5f,4.5f},{18.5f,4.5f}});
        line({{20,9},{20,11}}); line({{19,10},{21,10}}); line({{9,4},{9,6}}); line({{8,5},{10,5}}); break;
    case Icon::Backup: line({{4,5},{20,5},{20,9},{4,9}}, true); line({{5.5f,9},{5.5f,18.5f},{7,20},{17,20},{18.5f,18.5f},{18.5f,9}}); line({{10,13},{14,13}}); break;
    case Icon::Log: rrect(3,4,18,16,2.5f); line({{7,9.5f},{10,12},{7,14.5f}}); line({{13,15},{17,15}}); break;
    case Icon::Shield: line({{12,3},{19.5f,6},{19.5f,11.5f},{17.6f,16.6f},{12,21},{6.4f,16.6f},{4.5f,11.5f},{4.5f,6}}, true); break;
    case Icon::Pencil: line({{4,20},{8,20},{19,9},{15,5},{4,16}}, true); line({{13.5f,6.5f},{17.5f,10.5f}}); break;
    case Icon::Drive: rrect(3,13,18,7,2); line({{5,13},{7.5f,5},{16.5f,5},{19,13}}); filled(16.5f,16.5f,0.9f); break;
    case Icon::Qr:
        rrect(4,4,6,6,1); rrect(14,4,6,6,1); rrect(4,14,6,6,1);
        rrect(14,14,2.5f,2.5f,0.3f); rrect(18,18,2,2,0.3f); line({{14,19},{15.5f,19}}); line({{19,14},{19,16}}); break;
    default: break;
    }
}

inline void tooltip(const char* text) {
    if (text && *text && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", text);
}

inline ImVec2 textSize(ImFont* font, float size, const char* text) {
    return font->CalcTextSizeA(size, FLT_MAX, 0, text);
}

// Draws text shortened with "..." to fit width. Font defaults to the current font.
inline void drawTextClipped(ImVec2 position, const std::string& text, float width, ImU32 color, float fontSize=0, ImFont* font=nullptr) {
    if (width <= 0) return;
    if (!font) font = ImGui::GetFont();
    if (fontSize<=0) fontSize = font == ImGui::GetFont() ? ImGui::GetFontSize() : font->FontSize;
    position = ImVec2(std::round(position.x), std::round(position.y));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(position, ImVec2(position.x + width, position.y + fontSize * 1.4f), true);
    if (font->CalcTextSizeA(fontSize,FLT_MAX,0,text.c_str()).x <= width+1.0f) {
        draw->AddText(font,fontSize,position,color,text.c_str());
    } else {
        const char* end = text.c_str();
        float ellipsisWidth = font->CalcTextSizeA(fontSize,FLT_MAX,0,"...").x;
        font->CalcTextSizeA(fontSize, std::max(1.0f, width - ellipsisWidth), 0, text.c_str(), nullptr, &end);
        std::string shortened(text.c_str(), end);
        shortened += "...";
        draw->AddText(font,fontSize,position,color,shortened.c_str());
    }
    draw->PopClipRect();
}

// Text vertically centered on centerY.
inline void drawTextCentered(ImVec2 left, float centerY, const std::string& text, float width, ImU32 color, ImFont* font=nullptr) {
    if (!font) font = ImGui::GetFont();
    const float size = font == ImGui::GetFont() ? ImGui::GetFontSize() : font->FontSize;
    drawTextClipped(ImVec2(left.x, centerY - size * 0.5f), text, width, color, size, font);
}

inline ImVec4 shade(ImVec4 color, float amount) {
    auto channel = [&](float value) {
        return std::clamp(amount >= 0 ? value + (1.0f - value) * amount : value * (1.0f + amount), 0.0f, 1.0f);
    };
    return ImVec4(channel(color.x), channel(color.y), channel(color.z), color.w);
}

// Flat fill. Kept for call sites that used the old gradient.
inline void gradientRect(ImDrawList* draw, ImVec2 a, ImVec2 b, ImVec4 top, ImVec4, float rounding, ImDrawFlags flags = 0) {
    draw->AddRectFilled(a, b, ImGui::GetColorU32(top), rounding, flags);
}

// Toolbar button: icon and label centered as one group, fixed heights, 4 px corners.
inline bool button(const char* label, Icon glyph = Icon::None,
    Appearance appearance = Appearance::Quiet, ImVec2 size = ImVec2(0,0), const char* hint = nullptr) {
    const float s = scale();
    const Tokens& t = tok();
    const char* end = strstr(label,"##");
    std::string visible = end ? std::string(label,end) : std::string(label);
    ImFont* font = medium();
    const float fontSize = font->FontSize;
    float iconWidth = glyph == Icon::None ? 0.0f : std::round(15.0f*s);
    float gap = iconWidth > 0 && !visible.empty() ? std::round(7.0f*s) : 0.0f;
    ImVec2 labelSize = textSize(font, fontSize, visible.c_str());
    if (size.y == 0) size.y = controlHeight();
    if (size.x == 0) size.x = visible.empty() ? size.y : std::round(labelSize.x + iconWidth + gap + (iconWidth > 0 ? 20.0f : 22.0f)*s);
    else if (size.x < 0) size.x = std::max(4.0f, ImGui::GetContentRegionAvail().x + size.x);
    if (visible.empty() && iconWidth > 0) iconWidth = std::round(std::min(size.y - 10*s, std::max(15.0f*s, size.y*0.52f)));
    if (!visible.empty()) size.y = std::max(size.y, std::round(fontSize + 8.0f*s));

    ImGui::PushID(label);
    const bool disabled = itemDisabled();
    const bool pressed = ImGui::InvisibleButton("##action", size);
    const bool hovered = ImGui::IsItemHovered() && !disabled;
    const bool held = ImGui::IsItemActive() && !disabled;
    const bool focused = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    min = ImVec2(std::round(min.x), std::round(min.y)); max = ImVec2(std::round(max.x), std::round(max.y));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float rounding = std::round(4.0f*s);
    ImVec4 ink = t.text2;
    switch (appearance) {
    case Appearance::Quiet:
        ink = disabled ? t.disabled : hovered ? t.text : (visible.empty() ? t.muted : t.text2);
        if (hovered || held) draw->AddRectFilled(min, max, col(held ? t.pressed : t.hover), rounding);
        break;
    case Appearance::Secondary:
        draw->AddRectFilled(min, max, col(held ? t.pressed : hovered ? t.hover : t.raised), rounding);
        draw->AddRect(min, max, col(hovered ? blendColor(t.borderStrong, t.muted, 0.35f) : t.borderStrong), rounding, 0, 1.0f);
        ink = disabled ? t.disabled : hovered ? t.text : t.text2;
        break;
    case Appearance::Primary:
        if (disabled) {
            draw->AddRectFilled(min, max, col(t.raised), rounding);
            draw->AddRect(min, max, col(t.border), rounding, 0, 1.0f);
            ink = t.disabled;
        } else {
            draw->AddRectFilled(min, max, col(held ? shade(t.accent, -0.12f) : hovered ? shade(t.accent, 0.10f) : t.accent), rounding);
            ink = t.onAccent;
        }
        break;
    case Appearance::Selected:
        draw->AddRectFilled(min, max, col(alpha(t.accent, hovered ? 0.20f : 0.14f)), rounding);
        draw->AddRect(min, max, col(alpha(t.accent, 0.50f)), rounding, 0, 1.0f);
        ink = disabled ? t.disabled : t.accent;
        break;
    case Appearance::Danger:
        if (hovered || held) draw->AddRectFilled(min, max, col(alpha(t.red, held ? 0.20f : 0.12f)), rounding);
        ink = disabled ? t.disabled : t.red;
        break;
    }
    if (focused) draw->AddRect(ImVec2(min.x - 2*s, min.y - 2*s), ImVec2(max.x + 2*s, max.y + 2*s), col(alpha(t.accent, 0.8f)), rounding + 2*s, 0, 1.5f*s);

    draw->PushClipRect(min, max, true);
    const ImU32 inkColor = ImGui::GetColorU32(ImVec4(ink.x, ink.y, ink.z, ink.w));
    const float contentWidth = labelSize.x + iconWidth + gap;
    const float slack = (max.x - min.x - contentWidth) * 0.5f;
    const float startX = std::round(min.x + (slack >= 0.0f ? slack : 6.0f*s));
    if (glyph != Icon::None) icon(glyph, ImVec2(startX, std::round(min.y + (size.y - iconWidth) * 0.5f)), iconWidth, inkColor);
    if (!visible.empty()) {
        const ImVec2 textPosition(startX + iconWidth + gap, std::round(min.y + (size.y - fontSize) * 0.5f));
        drawTextClipped(textPosition, visible, std::max(0.0f, max.x - 6*s - textPosition.x), inkColor, fontSize, font);
    }
    draw->PopClipRect();
    ImGui::PopID();
    tooltip(hint);
    return pressed;
}

inline void textClipped(const std::string& text, float width, ImU32 color, float height = 0) {
    ImVec2 pos=ImGui::GetCursorScreenPos();
    if(height<=0)height=ImGui::GetTextLineHeight();
    drawTextClipped(ImVec2(pos.x,pos.y+(height-ImGui::GetFontSize())*0.5f),text,width,color);
    ImGui::Dummy(ImVec2(std::max(1.0f,width),height));
    if (ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(),FLT_MAX,0,text.c_str()).x > width) tooltip(text.c_str());
}

// Small status dot.
inline void statusDot(ImVec2 center, ImVec4 color, float radius = 3.5f) {
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(std::round(center.x), std::round(center.y)), radius * scale(), col(color), 16);
}

// Compact mono badge: tinted fill, optional leading dot. Returns its size.
inline ImVec2 badgeSize(const char* text, bool withDot = false) {
    const float s = scale();
    ImFont* font = monoMedium();
    const ImVec2 size = textSize(font, font->FontSize, text);
    return ImVec2(std::round(size.x + (withDot ? 27.0f : 14.0f) * s), std::round(std::max(20.0f * s, font->FontSize + 8 * s)));
}

inline ImVec2 drawBadge(ImVec2 p, const char* text, ImVec4 ink, ImVec4 fill, bool withDot = false) {
    const float s = scale();
    ImFont* font = monoMedium();
    const ImVec2 size = badgeSize(text, withDot);
    p = ImVec2(std::round(p.x), std::round(p.y));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), col(fill), 3 * s);
    float x = p.x + 7 * s;
    if (withDot) {
        draw->AddCircleFilled(ImVec2(x + 3 * s, p.y + size.y * 0.5f), 3 * s, col(ink), 12);
        x += 13 * s;
    }
    draw->AddText(font, font->FontSize, ImVec2(std::round(x), std::round(p.y + (size.y - font->FontSize) * 0.5f)), col(ink), text);
    return size;
}

// Uppercase caption with letter spacing, used for table headers and section titles.
inline float drawCaption(ImVec2 p, const char* text, ImU32 color, float spacing = 0.07f) {
    ImFont* font = caption();
    const float size = font->FontSize;
    float x = std::round(p.x);
    const float y = std::round(p.y);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    char glyph[5] = {};
    for (const char* c = text; *c; ++c) {
        glyph[0] = (char)std::toupper((unsigned char)*c);
        draw->AddText(font, size, ImVec2(x, y), color, glyph);
        x += font->CalcTextSizeA(size, FLT_MAX, 0, glyph).x + size * spacing;
    }
    return x - p.x;
}

inline float captionWidth(const char* text, float spacing = 0.07f) {
    ImFont* font = caption();
    float width = 0;
    char glyph[2] = {};
    for (const char* c = text; *c; ++c) {
        glyph[0] = (char)std::toupper((unsigned char)*c);
        width += font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, glyph).x + font->FontSize * spacing;
    }
    return width;
}

// Mono shortcut chip (drive letters, folder shortcuts). Returns true when pressed.
inline float chipWidth(const char* label) {
    ImFont* font = monoMedium();
    const char* end = strstr(label, "##");
    std::string visible = end ? std::string(label, end) : std::string(label);
    return std::round(textSize(font, font->FontSize, visible.c_str()).x + 16 * scale());
}

inline bool chip(const char* label, bool selected, float height = 0, const char* hint = nullptr) {
    const float s = scale();
    const Tokens& t = tok();
    if (height <= 0) height = std::round(24 * s);
    ImFont* font = monoMedium();
    const char* end = strstr(label, "##");
    std::string visible = end ? std::string(label, end) : std::string(label);
    const float width = chipWidth(label);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(label, ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 a(std::round(p.x), std::round(p.y)), b(a.x + width, a.y + height);
    if (selected) {
        draw->AddRectFilled(a, b, col(alpha(t.accent, 0.14f)), 3 * s);
        draw->AddRect(a, b, col(alpha(t.accent, 0.50f)), 3 * s);
    } else {
        if (hovered) draw->AddRectFilled(a, b, col(t.hover), 3 * s);
        draw->AddRect(a, b, col(hovered ? t.borderStrong : t.border), 3 * s);
    }
    const ImVec2 size = textSize(font, font->FontSize, visible.c_str());
    draw->AddText(font, font->FontSize, ImVec2(std::round(a.x + (width - size.x) * 0.5f), std::round(a.y + (height - font->FontSize) * 0.5f)),
        col(selected ? t.accent : hovered ? t.text : t.muted), visible.c_str());
    tooltip(hint);
    return pressed;
}

// Maps a legacy hard-coded status color onto the nearest Console token by hue, so older
// call sites (green = ok, red = error, orange = warning, blue = info) follow the theme.
inline ImVec4 semantic(ImVec4 legacy) {
    const Tokens& t = tok();
    float h, sat, v;
    ImGui::ColorConvertRGBtoHSV(legacy.x, legacy.y, legacy.z, h, sat, v);
    ImVec4 out;
    if (sat < 0.22f) out = v > 0.55f ? t.muted : t.dim;
    else {
        const float deg = h * 360.0f;
        if (deg < 22 || deg >= 335) out = t.red;
        else if (deg < 70) out = t.gold;
        else if (deg < 175) out = t.green;
        else if (deg < 265) out = t.accent;
        else out = t.purple;
    }
    out.w = legacy.w;
    return out;
}

// Console menu row: sans label, optional check mark, mono shortcut right-aligned in dim.
// Same return and auto-close behaviour as ImGui::MenuItem so call sites can swap 1:1.
inline bool menuItemEx(const char* label, const char* shortcut, bool selected, bool enabled, bool danger) {
    const float s = scale();
    const Tokens& t = tok();
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    const char* end = strstr(label, "##");
    const std::string visible = end ? std::string(label, end) : std::string(label);
    ImFont* font = ImGui::GetFont();
    ImFont* mono = monoMedium();
    const float fs = ImGui::GetFontSize();
    const float padL = std::round(26 * s), padR = std::round(10 * s);
    const float textW = textSize(font, fs, visible.c_str()).x;
    const float keyW = shortcut && *shortcut ? textSize(mono, mono->FontSize, shortcut).x : 0.0f;
    const float desired = std::round(padL + textW + (keyW > 0 ? 28 * s + keyW : 0) + padR);
    const float h = std::round(std::max(26 * s, fs + 12 * s));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = std::max(desired, ImGui::GetContentRegionAvail().x);
    ImGui::PushID(label);
    if (!enabled) ImGui::BeginDisabled();
    const bool pressed = ImGui::InvisibleButton("##menu", ImVec2(w, h), ImGuiButtonFlags_PressedOnRelease);
    const bool hovered = enabled && ImGui::IsItemHovered();
    if (!enabled) ImGui::EndDisabled();
    ImGui::PopID();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 a(std::round(p.x), std::round(p.y)), b(std::round(p.x + w), std::round(p.y + h));
    if (hovered) draw->AddRectFilled(a, b, col(danger ? alpha(t.red, 0.14f) : t.hover), 4 * s);
    const ImVec4 ink = !enabled ? t.disabled : danger ? t.red : t.text;
    if (selected) icon(Icon::Check, ImVec2(a.x + 7 * s, std::round(a.y + (h - 13 * s) * 0.5f)), std::round(13 * s), col(enabled ? t.accent : t.disabled));
    draw->AddText(font, fs, ImVec2(a.x + padL, std::round(a.y + (h - fs) * 0.5f)), col(ink), visible.c_str());
    if (keyW > 0)
        draw->AddText(mono, mono->FontSize, ImVec2(std::round(b.x - padR - keyW), std::round(a.y + (h - mono->FontSize) * 0.5f)),
            col(enabled ? t.dim : t.disabled), shortcut);
    const bool activated = pressed && enabled;
    if (activated && (window->Flags & ImGuiWindowFlags_Popup)) ImGui::CloseCurrentPopup();
    return activated;
}
inline bool menuItem(const char* label, const char* shortcut = nullptr, bool selected = false, bool enabled = true) {
    return menuItemEx(label, shortcut, selected, enabled, false);
}
inline bool menuItem(const char* label, const char* shortcut, bool* selected, bool enabled = true) {
    if (menuItemEx(label, shortcut, selected && *selected, enabled, false)) {
        if (selected) *selected = !*selected;
        return true;
    }
    return false;
}
inline bool menuItemDanger(const char* label, const char* shortcut = nullptr, bool enabled = true) {
    return menuItemEx(label, shortcut, false, enabled, true);
}
// Hairline between menu groups, spanning the popup edge to edge.
inline void menuSeparator() {
    const float s = scale();
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    ImGui::Dummy(ImVec2(1, 1 * s));
    const float y = std::round(ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y * 0.5f);
    window->DrawList->AddLine(ImVec2(window->Pos.x, y), ImVec2(window->Pos.x + window->Size.x, y), col(tok().border));
}
}
