#pragma once
#include "ui_widgets.h"

namespace ui {
inline ImVec4 rgb(int r, int g, int b) {
    return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f);
}

struct PanelStyle {
    float s = ui::textScale();
    ImVec4 background, surface, raised, border, text, muted, blue, green, red, gold;

    explicit PanelStyle(bool) {
        const Tokens& t = tok();
        background = t.canvas;
        surface = t.surface;
        raised = t.raised;
        border = t.border;
        text = t.text;
        muted = t.muted;
        blue = t.accent;
        green = t.green;
        red = t.red;
        gold = t.gold;
    }

    ImU32 color(ImVec4 value) const { return ImGui::GetColorU32(value); }

    // Flat box with a hairline border. Top and bottom colors are kept for older call sites.
    void box(ImVec2 p, ImVec2 size, ImVec4 top, ImVec4, ImVec4 edge, float radius = 6) const {
        auto* draw = ImGui::GetWindowDrawList();
        const float r = std::min(radius, 6.0f) * ui::scale();
        draw->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), color(top), r);
        draw->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), color(edge), r, 0, 1.0f);
    }

    void label(ImVec2 p, const std::string& value, float width, ImVec4 ink,
        float size = 13, bool bold = false) const {
        if (width <= 0) return;
        ImFont* font = bold ? ui::semibold() : ImGui::GetFont();
        if (size >= 20 && ui::connectionHeadingFont) font = ui::connectionHeadingFont;
        else if (size >= 15 && bold && ui::titleFont) font = ui::titleFont;
        float fontSize = std::round(size * s);
        if (font != ImGui::GetFont() && std::abs(font->FontSize - fontSize) < 3.0f * ui::scale()) fontSize = font->FontSize;
        ui::drawTextClipped(p, value, width, color(ink), fontSize, font);
    }

    // Square icon tile tinted with an accent color.
    void tile(ui::Icon glyph, ImVec2 p, float size, ImVec4 tint) const {
        const float edge = std::round(size * s);
        auto* draw = ImGui::GetWindowDrawList();
        p = ImVec2(std::round(p.x), std::round(p.y));
        draw->AddRectFilled(p, ImVec2(p.x + edge, p.y + edge), color(ui::alpha(tint, 0.13f)), 5 * ui::scale());
        const float glyphSize = std::round(edge * 0.5f);
        ui::icon(glyph, ImVec2(std::round(p.x + (edge - glyphSize) * .5f), std::round(p.y + (edge - glyphSize) * .5f)), glyphSize, color(tint));
    }

    void tile(ui::Icon glyph, ImVec2 p, float size = 36) const { tile(glyph, p, size, blue); }

    void heading(ImVec2 p, float width, ui::Icon glyph, const char* title, const char* subtitle) const {
        heading(p, width, glyph, title, subtitle, blue);
    }

    void heading(ImVec2 p, float width, ui::Icon glyph, const char* title, const char* subtitle, ImVec4 tint) const {
        tile(glyph, p, 36, tint);
        const float x = p.x + 50 * s;
        ui::drawTextClipped(ImVec2(x, p.y + 1 * s), title, width - 50 * s, color(text), 0, ui::title());
        ui::drawTextClipped(ImVec2(x, p.y + 22 * s), subtitle, width - 50 * s, color(muted));
    }

    // Section card: flat surface with a hairline border.
    void card(ImVec2 p, ImVec2 size, ImVec4, float radius = 6) const {
        auto* draw = ImGui::GetWindowDrawList();
        const float r = std::min(radius, 6.0f) * ui::scale();
        draw->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), color(surface), r);
        draw->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), color(border), r, 0, 1.0f);
    }

    ImVec2 pillSize(const char* value, bool withIcon = true) const {
        const ImVec2 base = ui::badgeSize(value);
        return ImVec2(base.x + (withIcon ? 18 * ui::scale() : 0), base.y);
    }

    // Mono badge with optional icon; icon and text are centered as one group.
    void pill(ImVec2 p, ImVec2 size, ui::Icon glyph, const char* value, ImVec4 ink) const {
        auto* draw = ImGui::GetWindowDrawList();
        const float sc = ui::scale();
        p = ImVec2(std::round(p.x), std::round(p.y));
        draw->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), color(ui::alpha(ink, 0.13f)), 3 * sc);
        ImFont* font = ui::monoMedium();
        const ImVec2 textSize = ui::textSize(font, font->FontSize, value);
        const float iconSize = glyph == ui::Icon::None ? 0 : std::round(13 * sc);
        const float gap = iconSize > 0 ? 5 * sc : 0;
        float x = std::round(p.x + (size.x - textSize.x - iconSize - gap) * 0.5f);
        if (iconSize > 0) ui::icon(glyph, ImVec2(x, std::round(p.y + (size.y - iconSize) * 0.5f)), iconSize, color(ink));
        draw->AddText(font, font->FontSize, ImVec2(std::round(x + iconSize + gap), std::round(p.y + (size.y - font->FontSize) * 0.5f)), color(ink), value);
    }

    // Treatment: 0 secondary, 1 primary, 2 warning, 3 danger, 4 primary.
    bool button(const char* id, const char* title, ui::Icon glyph, ImVec2 p, ImVec2 size,
        ImVec4, int treatment = 0) const {
        ImGui::SetCursorScreenPos(p);
        const char* hash = strstr(id, "##");
        std::string label = std::string(title) + (hash ? std::string(hash) : std::string("##") + id);
        ui::Appearance look = treatment == 1 || treatment == 4 ? ui::Appearance::Primary :
            treatment == 2 ? ui::Appearance::Selected : treatment == 3 ? ui::Appearance::Danger : ui::Appearance::Secondary;
        return ui::button(label.c_str(), glyph, look, size);
    }

    bool search(const char* id, const char* hint, char* value, size_t capacity, ImVec2 p, float width, ui::Icon glyph = ui::Icon::Search, float height = 0) const {
        const float sc = ui::scale();
        const float h = height > 0 ? height : ui::controlHeight();
        auto* draw = ImGui::GetWindowDrawList();
        p = ImVec2(std::round(p.x), std::round(p.y));
        const ImGuiID inputId = ImGui::GetID(id);
        const bool active = ImGui::GetActiveID() == inputId;
        draw->AddRectFilled(p, ImVec2(p.x + width, p.y + h), col(tok().field), 4 * sc);
        draw->AddRect(p, ImVec2(p.x + width, p.y + h), col(active ? ui::alpha(tok().accent, 0.7f) : tok().borderStrong), 4 * sc);
        const float iconSize = std::round(13 * sc);
        const float textX = glyph == ui::Icon::None ? 9 * sc : 28 * sc;
        if (glyph != ui::Icon::None) ui::icon(glyph, ImVec2(p.x + 9 * sc, std::round(p.y + (h - iconSize) * .5f)), iconSize, col(tok().dim));
        const float frame = ImGui::GetFontSize() + 2 * ImGui::GetStyle().FramePadding.y;
        ImGui::SetCursorScreenPos(ImVec2(p.x + textX, std::round(p.y + (h - frame) * .5f)));
        ImGui::SetNextItemWidth(std::max(1.0f, width - textX - 6 * sc));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_TextDisabled, tok().dim);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, ImGui::GetStyle().FramePadding.y));
        bool changed = ImGui::InputTextWithHint(id, hint, value, capacity);
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(4);
        return changed;
    }

    void status(ImVec2 p, const std::string& value, bool available, float width) const {
        auto ink = available ? green : muted;
        const float line = ImGui::GetFontSize();
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(std::round(p.x + 4 * s), std::round(p.y + line * 0.5f)), 3.5f * ui::scale(), color(ink), 12);
        label(ImVec2(p.x + 14 * s, p.y), value, width - 14 * s, ink, 13, false);
    }
};

inline bool lightTheme() { return tok().light; }

inline ImVec4 mix(ImVec4 a, ImVec4 b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

inline ImVec4 withAlpha(ImVec4 value, float alpha) {
    value.w = alpha;
    return value;
}

enum class Tone { Secondary, Primary, Danger, Quiet };
enum class Accent { Info, Success, Warning, Danger };

inline ImVec4 accentColor(Accent accent) {
    const Tokens& t = tok();
    switch (accent) {
    case Accent::Success: return t.green;
    case Accent::Warning: return t.gold;
    case Accent::Danger: return t.red;
    default: return t.accent;
    }
}

// Dialog and form button. Accepts the same label and size conventions as ImGui::Button,
// including "##id" suffixes and negative widths.
inline bool actionButton(const char* label, ImVec2 size = ImVec2(0, 0), Tone tone = Tone::Secondary) {
    if (size.y == 0) size.y = controlHeight();
    {
        // Older call sites pass unscaled widths; never let a label clip.
        const char* hashMark = strstr(label, "##");
        const std::string text = hashMark ? std::string(label, hashMark) : std::string(label);
        ImFont* f = medium();
        const float minimum = std::round(f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, text.c_str()).x + 24 * scale());
        if (size.x > 0) size.x = std::max(size.x, minimum);
        size.y = std::max(size.y, std::round(f->FontSize + 12 * scale()));
    }
    const Appearance look = tone == Tone::Primary ? Appearance::Primary : tone == Tone::Danger ? Appearance::Danger :
        tone == Tone::Quiet ? Appearance::Quiet : Appearance::Secondary;
    if (tone == Tone::Danger) {
        // Destructive confirm buttons are filled so they read as the default action.
        const Tokens& t = tok();
        const char* hash = strstr(label, "##");
        const std::string visible = hash ? std::string(label, hash) : std::string(label);
        ImFont* font = medium();
        const float sc = scale();
        const ImVec2 textSize = ui::textSize(font, font->FontSize, visible.c_str());
        if (size.x == 0) size.x = std::round(textSize.x + 24 * sc);
        else if (size.x < 0) size.x = std::max(4.0f, ImGui::GetContentRegionAvail().x + size.x);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool disabled = itemDisabled();
        const bool pressed = ImGui::InvisibleButton(label, size);
        const bool hovered = ImGui::IsItemHovered() && !disabled, held = ImGui::IsItemActive() && !disabled;
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 a(std::round(p.x), std::round(p.y)), b(std::round(p.x + size.x), std::round(p.y + size.y));
        const ImVec4 fill = held ? shade(t.red, -0.15f) : hovered ? shade(t.red, 0.08f) : t.red;
        draw->AddRectFilled(a, b, col(fill), 4 * sc);
        const ImVec4 ink = brightness(t.red) > 0.55f ? hex(0x1C0A06) : hex(0xFFFFFF);
        draw->AddText(font, font->FontSize, ImVec2(std::round(a.x + (size.x - textSize.x) * 0.5f), std::round(a.y + (size.y - font->FontSize) * 0.5f)), col(ink), visible.c_str());
        return pressed;
    }
    return button(label, Icon::None, look, size);
}

// Modal dialog frame shared by all dialogs. Always pair a true result with endDialog().
inline bool beginDialog(const char* id, float width, bool autoResize = true, ImGuiWindowFlags extraFlags = 0,
    bool keepCentered = false) {
    const float s = scale();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), keepCentered ? ImGuiCond_Always : ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (keepCentered) extraFlags |= ImGuiWindowFlags_NoMove;
    if (width > 0 && autoResize)
        ImGui::SetNextWindowSize(ImVec2(std::min(width * s, viewport->WorkSize.x * 0.92f), 0));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(viewport->WorkSize.x * 0.96f, viewport->WorkSize.y * 0.92f));
    const Tokens& t = tok();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * s, 18 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s, 10 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.0f, 0.0f, 0.0f, t.light ? 0.30f : 0.62f));
    ImGui::PushStyleColor(ImGuiCol_Border, t.borderStrong);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | extraFlags;
    if (autoResize) flags |= ImGuiWindowFlags_AlwaysAutoResize;
    const bool open = ImGui::BeginPopupModal(id, nullptr, flags);
    if (!open) {
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(4);
    }
    return open;
}

inline void endDialog() {
    ImGui::EndPopup();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(4);
}

// Icon tile, title and optional subtitle. Returns true when the close button or Escape is used.
inline bool dialogHeader(Icon glyph, ImVec4 accent, const char* title, const std::string& subtitle = {},
    bool closable = false) {
    const float s = scale();
    const Tokens& t = tok();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float tile = std::round(36 * s);
    const float closeSize = std::round(28 * s);
    bool closed = false;

    if (closable) {
        const ImVec2 closePos(std::round(start.x + ImGui::GetContentRegionAvail().x - closeSize), start.y);
        ImGui::SetCursorScreenPos(closePos);
        closed = button("##DialogClose", Icon::Close, Appearance::Quiet, ImVec2(closeSize, closeSize), "Close");
        if (ImGui::IsKeyPressed(ImGuiKey_Escape) && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
            closed = true;
        ImGui::SetCursorScreenPos(start);
    }

    if (glyph != Icon::None) {
        draw->AddRectFilled(start, ImVec2(start.x + tile, start.y + tile), col(alpha(accent, 0.13f)), 6 * s);
        const float glyphSize = std::round(18 * s);
        icon(glyph, ImVec2(std::round(start.x + (tile - glyphSize) * 0.5f), std::round(start.y + (tile - glyphSize) * 0.5f)), glyphSize, col(accent));
        ImGui::Dummy(ImVec2(tile, tile));
        ImGui::SameLine(0, 12 * s);
    }

    const float textWidth = std::max(40 * s, ImGui::GetContentRegionAvail().x - (closable ? closeSize + 8 * s : 0));
    ImFont* headingFont = ui::title();
    const float titleHeight = headingFont->FontSize;
    float groupHeight = titleHeight;
    if (!subtitle.empty())
        groupHeight += 3 * s + ImGui::CalcTextSize(subtitle.c_str(), nullptr, false, textWidth).y;
    if (groupHeight < tile && glyph != Icon::None)
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::round((tile - groupHeight) * 0.5f));

    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 3 * s));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textWidth);
    ImGui::PushFont(headingFont);
    ImGui::PushStyleColor(ImGuiCol_Text, t.text);
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    if (!subtitle.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, t.muted);
        ImGui::TextUnformatted(subtitle.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PopTextWrapPos();
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    // Hairline under the header, full dialog width.
    const ImVec2 after = ImGui::GetCursorScreenPos();
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const float lineY = std::round(after.y + 6 * s);
    draw->AddLine(ImVec2(window->Pos.x, lineY), ImVec2(window->Pos.x + window->Size.x, lineY), col(t.border));
    ImGui::Dummy(ImVec2(0, 8 * s));
    return closed;
}

// Right-aligns the next row of footer buttons whose combined width is buttonsWidth.
inline void dialogFooter(float buttonsWidth) {
    const float s = scale();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const float lineY = std::round(at.y + 4 * s);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(window->Pos.x, lineY), ImVec2(window->Pos.x + window->Size.x, lineY), col(tok().border));
    ImGui::Dummy(ImVec2(0, 8 * s));
    const float available = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, available - buttonsWidth));
}

// Width a footer/action button needs for its label, never below minWidth (already scaled).
inline float buttonWidth(const char* label, float minWidth = 0.0f) {
    const char* hashMark = strstr(label, "##");
    const std::string text = hashMark ? std::string(label, hashMark) : std::string(label);
    ImFont* f = medium();
    return std::max(minWidth, std::round(f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, text.c_str()).x + 32 * scale()));
}

inline float footerButtonHeight() { return std::round(std::max(32 * scale(), ImGui::GetFontSize() + 14 * scale())); }

// Status badge with a leading dot.
inline void statusChip(const char* text, ImVec4 ink) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 size = drawBadge(p, text, ink, alpha(ink, 0.13f), true);
    ImGui::Dummy(size);
}

// Square checkbox with an accent fill and vertically centered label. Same layout and
// ID rules as ImGui::Checkbox so it can replace it in place.
inline bool checkbox(const char* label, bool* value) {
    const float s = scale();
    const Tokens& t = tok();
    const char* hash = strstr(label, "##");
    const std::string visible = hash ? std::string(label, hash) : std::string(label);
    const float height = std::max(ImGui::GetFrameHeight(), ImGui::GetFontSize() + 8 * s);
    const float box = std::round(std::clamp(ImGui::GetFontSize() + 2 * s, 14 * s, 17 * s));
    const ImVec2 textSize = ImGui::CalcTextSize(visible.c_str());
    const float gap = std::round(8 * s);
    const float width = box + (visible.empty() ? 0.0f : gap + textSize.x);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool disabled = itemDisabled();
    bool pressed = ImGui::InvisibleButton(label, ImVec2(width, height));
    if (pressed) *value = !*value;
    const bool hovered = ImGui::IsItemHovered() && !disabled;
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 a(std::round(p.x), std::round(p.y + (height - box) * 0.5f));
    const ImVec2 b(a.x + box, a.y + box);
    const float rounding = 3 * s;
    if (*value) {
        draw->AddRectFilled(a, b, col(hovered ? shade(t.accent, 0.10f) : t.accent), rounding);
        icon(Icon::Check, ImVec2(a.x + box * 0.12f, a.y + box * 0.12f), box * 0.76f, col(t.onAccent));
    } else {
        draw->AddRectFilled(a, b, col(t.field), rounding);
        draw->AddRect(a, b, col(hovered ? t.muted : t.borderStrong), rounding, 0, 1.0f);
    }
    if (!visible.empty())
        draw->AddText(ImVec2(std::round(a.x + box + gap), std::round(p.y + (height - ImGui::GetFontSize()) * 0.5f)),
            col(disabled ? t.disabled : t.text2), visible.c_str());
    return pressed;
}

// Combo box with a clean chevron instead of ImGui's square arrow button.
inline bool beginCombo(const char* label, const char* preview, ImGuiComboFlags flags = 0) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = ImGui::CalcItemWidth();
    const float height = ImGui::GetFrameHeight();
    const bool customArrow = (flags & ImGuiComboFlags_NoArrowButton) == 0;
    ImGui::PushStyleColor(ImGuiCol_FrameBg, tok().raised);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, tok().hover);
    ImGui::PushStyleColor(ImGuiCol_Border, tok().borderStrong);
    const bool open = ImGui::BeginCombo(label, preview, flags | ImGuiComboFlags_NoArrowButton);
    ImGui::PopStyleColor(3);
    if (customArrow) {
        const float size = std::round(std::min(13 * scale(), height * 0.5f));
        const ImU32 ink = col(open ? tok().accent : tok().dim);
        icon(open ? Icon::Up : Icon::Down, ImVec2(p.x + width - 9 * scale() - size, p.y + (height - size) * 0.5f), size, ink);
    }
    return open;
}

inline bool combo(const char* label, int* current, const char* const items[], int count) {
    const int index = std::clamp(*current, 0, std::max(0, count - 1));
    bool changed = false;
    if (beginCombo(label, count > 0 ? items[index] : "")) {
        for (int i = 0; i < count; ++i) {
            const bool selected = i == *current;
            if (ImGui::Selectable(items[i], selected) && !selected) { *current = i; changed = true; }
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}

// Small uppercase caption used above grouped content.
inline void sectionLabel(const char* text) {
    const float s = scale();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = drawCaption(p, text, col(tok().dim));
    ImGui::Dummy(ImVec2(std::max(1.0f, width), caption()->FontSize + 2 * s));
}

// Large clickable option with icon, title and description.
inline bool choiceCard(const char* id, Icon glyph, ImVec4 accent, const char* title, const char* description,
    float width = 0, const char* badge = nullptr) {
    const float s = scale();
    const Tokens& t = tok();
    if (width <= 0) width = ImGui::GetContentRegionAvail().x;
    const float pad = 14 * s;
    const float iconBox = std::round(34 * s);
    const float textX = pad + iconBox + 12 * s;
    const float textWidth = std::max(20 * s, width - textX - pad);
    ImFont* titleFont = semibold();
    const float fontSize = ImGui::GetFontSize();
    const float lineHeight = ImGui::GetTextLineHeight();
    const float descriptionHeight = description && *description
        ? ImGui::CalcTextSize(description, nullptr, false, textWidth).y : 0.0f;
    const float height = std::round(std::max(iconBox + pad * 2, pad * 2 + lineHeight + (descriptionHeight > 0 ? 3 * s + descriptionHeight : 0)));

    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 a(std::round(p.x), std::round(p.y)), b(std::round(p.x + width), std::round(p.y + height));
    draw->AddRectFilled(a, b, col(held ? t.pressed : hovered ? t.hover : t.raised), 6 * s);
    draw->AddRect(a, b, col(hovered ? alpha(accent, 0.75f) : (badge ? alpha(accent, 0.45f) : t.borderStrong)), 6 * s, 0, 1.0f);

    const ImVec2 iconPos(a.x + pad, std::round(a.y + (height - iconBox) * 0.5f));
    draw->AddRectFilled(iconPos, ImVec2(iconPos.x + iconBox, iconPos.y + iconBox), col(alpha(accent, 0.13f)), 5 * s);
    const float glyphSize = std::round(17 * s);
    icon(glyph, ImVec2(std::round(iconPos.x + (iconBox - glyphSize) * 0.5f), std::round(iconPos.y + (iconBox - glyphSize) * 0.5f)), glyphSize, col(accent));

    const float contentHeight = lineHeight + (descriptionHeight > 0 ? 3 * s + descriptionHeight : 0);
    const float textY = std::round(a.y + (height - contentHeight) * 0.5f);
    draw->AddText(titleFont, fontSize, ImVec2(a.x + textX, textY), col(t.text), title);
    if (badge) {
        const float titleWidth = titleFont->CalcTextSizeA(fontSize, FLT_MAX, 0, title).x;
        const ImVec2 size = badgeSize(badge);
        const ImVec2 badgePos(std::round(a.x + textX + titleWidth + 10 * s), std::round(textY + (lineHeight - size.y) * 0.5f));
        if (badgePos.x + size.x < b.x - pad) drawBadge(badgePos, badge, accent, alpha(accent, 0.14f));
    }
    if (descriptionHeight > 0)
        draw->AddText(ImGui::GetFont(), fontSize, ImVec2(a.x + textX, textY + lineHeight + 3 * s),
            col(t.muted), description, nullptr, textWidth);
    return pressed;
}

// Slim progress track. The fill uses the accent; from/to are kept for older call sites.
inline void progressTrack(ImVec2 p, float width, float height, float fraction, ImVec4 from, ImVec4) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    fraction = std::clamp(fraction, 0.0f, 1.0f);
    p = ImVec2(std::round(p.x), std::round(p.y));
    const float radius = std::min(2.0f * scale(), height * 0.5f);
    draw->AddRectFilled(p, ImVec2(p.x + width, p.y + height), col(tok().border), radius);
    if (fraction <= 0.0f) return;
    const float fillWidth = std::max(height, std::round(width * fraction));
    draw->AddRectFilled(p, ImVec2(p.x + fillWidth, p.y + height), col(from), radius);
}

// Header row for tables: uppercase captions, optional right alignment per column
// (bit i of rightAlignMask), a small chevron for the sorted column and a hairline below.
inline void tableHeaderRow(unsigned rightAlignMask = 0, float height = 0) {
    const float s = scale();
    const Tokens& t = tok();
    ImGuiTable* table = ImGui::GetCurrentTable();
    if (!table) return;
    if (height <= 0) height = std::round(std::max(28 * s, caption()->FontSize + 14 * s));
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers, height);
    const int columns = ImGui::TableGetColumnCount();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (int c = 0; c < columns; ++c) {
        if (!ImGui::TableSetColumnIndex(c)) continue;
        const char* rawName = ImGui::TableGetColumnName(c);
        // Text after "##" is an ID only, as with every ImGui label.
        std::string visibleName = rawName ? std::string(rawName, ImGui::FindRenderedTextEnd(rawName)) : std::string();
        const char* name = visibleName.c_str();
        ImGui::PushID(c);
        const ImVec2 cell = ImGui::GetCursorScreenPos();
        const float cellW = ImGui::GetContentRegionAvail().x;
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, t.hover);
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, t.pressed);
        ImGui::TableHeader("##header");
        ImGui::PopStyleColor(3);
        const bool hovered = ImGui::IsItemHovered();
        const ImGuiTableColumn& column = table->Columns[c];
        const bool sorted = column.SortOrder == 0;
        const float rowTop = table->RowPosY1;
        const float centerY = std::round(rowTop + height * 0.5f);
        const float textW = name && *name ? captionWidth(name) : 0;
        const float arrow = sorted ? std::round(11 * s) : 0;
        const bool right = (rightAlignMask >> c) & 1u;
        float x = right ? cell.x + cellW - textW - (arrow > 0 ? arrow + 2 * s : 0) : cell.x;
        const ImU32 ink = col(sorted || hovered ? t.text2 : t.dim);
        if (name && *name) drawCaption(ImVec2(x, centerY - caption()->FontSize * 0.5f), name, ink);
        if (sorted)
            icon(column.SortDirection == ImGuiSortDirection_Descending ? Icon::SortDown : Icon::SortUp,
                ImVec2(std::round(x + textW + 2 * s), std::round(centerY - arrow * 0.5f)), arrow, ink);
        const float lineY = std::round(rowTop + height) - 1;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(column.MinX, lineY), ImVec2(column.MaxX + 1, lineY), col(t.border));
        ImGui::PopID();
    }
    (void)draw;
}
}
