#include "UiPrimitives.h"

#include <algorithm>

namespace UiText {

size_t utf8CharLength(uint8_t lead)
{
    if ((lead & 0x80) == 0) {
        return 1;
    }
    if ((lead & 0xE0) == 0xC0) {
        return 2;
    }
    if ((lead & 0xF0) == 0xE0) {
        return 3;
    }
    if ((lead & 0xF8) == 0xF0) {
        return 4;
    }
    return 1;
}

int displayCells(const std::string& text)
{
    int cells = 0;
    for (size_t i = 0; i < text.size();) {
        const uint8_t lead = static_cast<uint8_t>(text[i]);
        cells += lead < 0x80 ? 1 : 2;
        i += utf8CharLength(lead);
    }
    return cells;
}

std::string trimToCells(const std::string& text, int maxCells, char ellipsis)
{
    if (maxCells <= 0) {
        return "";
    }
    if (displayCells(text) <= maxCells) {
        return text;
    }

    std::string result;
    int cells = 0;
    for (size_t i = 0; i < text.size();) {
        const uint8_t lead = static_cast<uint8_t>(text[i]);
        const size_t len = utf8CharLength(lead);
        const int charCells = lead < 0x80 ? 1 : 2;
        if (cells + charCells > maxCells - 1) {
            break;
        }
        result.append(text.substr(i, len));
        cells += charCells;
        i += len;
    }
    result.push_back(ellipsis);
    return result;
}

std::string trimWithOffset(const std::string& text, int startCell, int maxCells)
{
    if (maxCells <= 0) {
        return "";
    }

    std::string result;
    int skippedCells = 0;
    int writtenCells = 0;

    for (size_t i = 0; i < text.size();) {
        const uint8_t lead = static_cast<uint8_t>(text[i]);
        const size_t len = utf8CharLength(lead);
        const int charCells = lead < 0x80 ? 1 : 2;

        if (skippedCells + charCells <= startCell) {
            skippedCells += charCells;
            i += len;
            continue;
        }
        if (writtenCells + charCells > maxCells) {
            break;
        }

        result.append(text.substr(i, len));
        writtenCells += charCells;
        i += len;
    }
    return result;
}

int marqueeOffsetForText(const std::string& text, int viewCells, uint32_t nowMs, uint32_t seedMs)
{
    if (viewCells <= 0) {
        return 0;
    }

    const int extra = UiText::displayCells(text) - viewCells;
    if (extra <= 0) {
        return 0;
    }

    const uint32_t elapsed = nowMs - seedMs;
    const uint32_t holdMs = 700;
    const uint32_t stepMs = 160;
    if (elapsed < holdMs) {
        return 0;
    }

    const uint32_t phase = (elapsed - holdMs) / stepMs;
    const int cycle = extra + 4;
    const int step = static_cast<int>(phase % cycle);
    return step > extra ? extra : step;
}

std::vector<std::string> wrapToCells(const std::string& text, int maxCells)
{
    std::vector<std::string> lines;
    if (maxCells <= 0) {
        return lines;
    }

    if (text.empty()) {
        lines.push_back("");
        return lines;
    }

    std::string current;
    int currentCells = 0;
    for (size_t i = 0; i < text.size();) {
        const uint8_t lead = static_cast<uint8_t>(text[i]);
        const size_t len = utf8CharLength(lead);
        const int charCells = lead < 0x80 ? 1 : 2;

        if (lead == '\n') {
            lines.push_back(current);
            current.clear();
            currentCells = 0;
            ++i;
            continue;
        }

        if (currentCells > 0 && currentCells + charCells > maxCells) {
            lines.push_back(current);
            current.clear();
            currentCells = 0;
        }

        current.append(text.substr(i, len));
        currentCells += charCells;
        i += len;
    }

    lines.push_back(current);
    return lines;
}

void popBack(std::string& text)
{
    if (text.empty()) {
        return;
    }

    size_t index = text.size() - 1;
    while (index > 0 && (static_cast<uint8_t>(text[index]) & 0xC0) == 0x80) {
        --index;
    }
    text.erase(index);
}

}  // namespace UiText

void MarqueeText::reset(const std::string& text, int viewCells)
{
    text_ = text;
    viewCells_ = viewCells;
    seed_ = millis();
}

int MarqueeText::offsetFor(uint32_t nowMs) const
{
    return UiText::marqueeOffsetForText(text_, viewCells_, nowMs, seed_);
}

uint16_t CardAgentUi::lerp565(uint16_t a, uint16_t b, float t)
{
    if (t < 0.0f) {
        t = 0.0f;
    } else if (t > 1.0f) {
        t = 1.0f;
    }
    const int ar = (a >> 11) & 0x1F;
    const int ag = (a >> 5) & 0x3F;
    const int ab = a & 0x1F;
    const int br = (b >> 11) & 0x1F;
    const int bg = (b >> 5) & 0x3F;
    const int bb = b & 0x1F;

    const int rr = ar + static_cast<int>((br - ar) * t);
    const int rg = ag + static_cast<int>((bg - ag) * t);
    const int rb = ab + static_cast<int>((bb - ab) * t);
    return static_cast<uint16_t>((rr << 11) | (rg << 5) | rb);
}

float CardAgentUi::activeBlend(float pageOffset, int panelIndex) const
{
    const float distance = fabsf(pageOffset - static_cast<float>(panelIndex));
    return std::max(0.0f, 1.0f - std::min(1.0f, distance));
}

int CardAgentUi::panelLift(float blend) const
{
    return static_cast<int>(blend * 4.0f);
}

void CardAgentUi::drawBadge(int x, int y, int w, const char* label, uint16_t fg, uint16_t bg)
{
    canvas_.fillRoundRect(x, y, w, 10, 4, bg);
    canvas_.setTextColor(fg, bg);
    canvas_.setCursor(x + 4, y);
    canvas_.print(label);
}

void CardAgentUi::drawStatusBar(const char* title, const UiStatusBarState& state)
{
    uint16_t barBg = theme_.statusBar;
    uint16_t bleColor = theme_.muted;

    if (state.bleConnected) {
        bleColor = lerp565(0x03E0, 0x07FF, state.blePulse * 0.45f);
        barBg = lerp565(0x0120, 0x0450, state.blePulse * 0.25f);
    } else if (state.advertisingEnabled && state.bleEnabled) {
        bleColor = lerp565(0x0410, 0x07FF, state.blePulse * 0.35f);
        barBg = lerp565(theme_.statusBar, 0x01E8, state.blePulse * 0.20f);
    }
    if (state.bleRecentTraffic) {
        bleColor = lerp565(bleColor, TFT_ORANGE, 0.55f);
        barBg = lerp565(barBg, 0xA300, 0.40f);
    }

    canvas_.fillRect(0, 0, canvas_.width(), metrics_.statusBarHeight, barBg);
    canvas_.setTextColor(TFT_WHITE, barBg);
    canvas_.setCursor(4, 1);
    canvas_.print(title);

    drawBadge(82, 1, 30, "WiFi", state.wifiEnabled ? TFT_CYAN : theme_.muted, barBg);
    drawBadge(120, 1, 22, "SD", state.sdMounted ? TFT_ORANGE : theme_.muted, barBg);
    drawBadge(150, 1, 28, "BLE", bleColor, barBg);
    drawBadge(182, 1, 22, "TX", state.audioTxActive ? TFT_YELLOW : theme_.muted, barBg);
    drawBadge(206, 1, 22, "RX", state.audioRxActive ? TFT_GREENYELLOW : theme_.muted, barBg);
}

void CardAgentUi::drawPageFrame(const std::string& title, const std::string& footerText)
{
    canvas_.fillRect(
        0,
        metrics_.statusBarHeight,
        canvas_.width(),
        canvas_.height() - metrics_.statusBarHeight,
        theme_.surface);
    canvas_.fillRect(0, metrics_.statusBarHeight, canvas_.width(), metrics_.headerHeight, theme_.accent);
    canvas_.drawFastHLine(0, metrics_.statusBarHeight + metrics_.headerHeight, canvas_.width(), theme_.borderStrong);
    canvas_.setTextColor(TFT_BLACK, theme_.accent);
    canvas_.setCursor(4, metrics_.statusBarHeight + 2);
    canvas_.print(UiText::trimToCells(title, 24).c_str());

    canvas_.fillRect(
        0,
        canvas_.height() - metrics_.footerHeight,
        canvas_.width(),
        metrics_.footerHeight,
        theme_.footer);
    canvas_.setTextColor(TFT_WHITE, theme_.footer);
    canvas_.setCursor(4, canvas_.height() - metrics_.footerHeight + 1);
    canvas_.print(UiText::trimToCells(footerText, 28).c_str());
}

void CardAgentUi::drawListRow(int y, const std::string& label, const std::string& value, bool selected, uint32_t now)
{
    const uint16_t rowBg = selected ? theme_.accent : theme_.surface;
    const uint16_t fg = selected ? TFT_BLACK : TFT_WHITE;
    const uint16_t secondary = selected ? 0x2104 : theme_.muted;
    const int labelCells = 15;
    const int valueCells = 11;
    canvas_.fillRoundRect(
        metrics_.pageInset,
        y - 2,
        canvas_.width() - metrics_.pageInset * 2,
        metrics_.rowHeight,
        4,
        rowBg);
    if (!selected) {
        canvas_.drawRoundRect(
            metrics_.pageInset,
            y - 2,
            canvas_.width() - metrics_.pageInset * 2,
            metrics_.rowHeight,
            4,
            theme_.border);
    }
    canvas_.setTextColor(fg, rowBg);
    canvas_.setCursor(8, y);
    const int labelOffset = selected ? UiText::marqueeOffsetForText(label, labelCells, now) : 0;
    canvas_.print(UiText::trimWithOffset(label, labelOffset, labelCells).c_str());
    canvas_.setTextColor(selected ? fg : secondary, rowBg);
    canvas_.setCursor(136, y);
    const int valueOffset = selected ? UiText::marqueeOffsetForText(value, valueCells, now, 240) : 0;
    canvas_.print(UiText::trimWithOffset(value, valueOffset, valueCells).c_str());
}

void CardAgentUi::drawMetricLine(
    int y,
    const std::string& label,
    const std::string& value,
    bool focused,
    uint32_t now)
{
    const uint16_t rowBg = focused ? theme_.surfaceAlt : theme_.surface;
    const uint16_t rowBorder = focused ? theme_.accent : theme_.border;
    const uint16_t labelColor = focused ? TFT_CYAN : TFT_WHITE;
    const uint16_t valueColor = focused ? TFT_WHITE : theme_.muted;
    const int labelCells = 8;
    const int valueCells = 17;

    canvas_.fillRoundRect(metrics_.pageInset, y - 2, canvas_.width() - metrics_.pageInset * 2, metrics_.rowHeight, 4, rowBg);
    canvas_.drawRoundRect(metrics_.pageInset, y - 2, canvas_.width() - metrics_.pageInset * 2, metrics_.rowHeight, 4, rowBorder);

    canvas_.setTextColor(labelColor, rowBg);
    canvas_.setCursor(8, y);
    const int labelOffset = focused ? UiText::marqueeOffsetForText(label, labelCells, now) : 0;
    canvas_.print(UiText::trimWithOffset(label, labelOffset, labelCells).c_str());
    canvas_.setTextColor(valueColor, rowBg);
    canvas_.setCursor(72, y);
    const int valueOffset = focused ? UiText::marqueeOffsetForText(value, valueCells, now, 240) : 0;
    canvas_.print(UiText::trimWithOffset(value, valueOffset, valueCells).c_str());
}

void CardAgentUi::drawOverlayNotice(const std::string& text)
{
    const int boxW = 176;
    const int boxH = 24;
    const int boxX = (canvas_.width() - boxW) / 2;
    const int boxY = (canvas_.height() - boxH) / 2 + 12;
    canvas_.fillRoundRect(boxX + 2, boxY + 2, boxW, boxH, 6, 0x0000);
    canvas_.fillRoundRect(boxX, boxY, boxW, boxH, 6, theme_.accentSoft);
    canvas_.drawRoundRect(boxX, boxY, boxW, boxH, 6, theme_.accent);
    canvas_.setTextColor(TFT_WHITE, theme_.accentSoft);
    canvas_.setCursor(boxX + 8, boxY + 5);
    canvas_.print(UiText::trimToCells(text, 20).c_str());
}

void CardAgentUi::drawScrollingText(
    int x,
    int y,
    int w,
    uint32_t now,
    const std::string& text,
    const MarqueeText& marquee,
    uint16_t color,
    uint16_t bg)
{
    const int viewCells = std::max(1, w / 8);
    const int offset = marquee.offsetFor(now);
    canvas_.setTextColor(color, bg);
    canvas_.setCursor(x, y);
    canvas_.print(UiText::trimWithOffset(text, offset, viewCells).c_str());
}

void CardAgentUi::drawHomePanelFrame(
    int panelIndex, int x, int y, int w, int h, const std::string& title, float pageOffset)
{
    const float blend = activeBlend(pageOffset, panelIndex);
    const uint16_t panelFill = lerp565(theme_.surface, theme_.surfaceAlt, 0.35f + blend * 0.4f);
    const uint16_t border = lerp565(theme_.border, theme_.accent, blend);
    const uint16_t headerFill = lerp565(theme_.accentSoft, theme_.accent, blend);
    const uint16_t headerText = blend > 0.55f ? TFT_BLACK : TFT_WHITE;
    const uint16_t shadow = lerp565(0x0000, theme_.surfaceSoft, blend * 0.45f);

    canvas_.fillRoundRect(x + 2, y + 3, w, h, 6, shadow);
    canvas_.fillRoundRect(x, y, w, h, 6, panelFill);
    canvas_.drawRoundRect(x, y, w, h, 6, border);
    canvas_.fillRoundRect(x + 1, y + 1, w - 2, 16, 5, headerFill);
    canvas_.setTextColor(headerText, headerFill);
    canvas_.setCursor(x + 6, y);
    canvas_.print(UiText::trimToCells(title, 14).c_str());

    canvas_.setTextColor(theme_.muted, panelFill);
    canvas_.setCursor(x + w - 18, y + 3);
    canvas_.print(panelIndex + 1);
}

void CardAgentUi::drawPanelIndicators(int count, float pageOffset, int y)
{
    const int indicatorBaseX = 98;
    for (int i = 0; i < count; ++i) {
        const float blend = activeBlend(pageOffset, i);
        const int dotW = 8 + static_cast<int>(blend * 8.0f);
        const int dotX = indicatorBaseX + i * 16 - dotW / 2;
        const uint16_t dotColor = lerp565(theme_.muted, theme_.accent, blend);
        canvas_.fillRoundRect(dotX, y, dotW, 4, 2, dotColor);
    }
}

void CardAgentUi::drawInsetCard(
    int x,
    int y,
    int w,
    int h,
    const std::string& title,
    const std::string& line1,
    const std::string& line2,
    const std::string& footnote)
{
    canvas_.fillRoundRect(x, y, w, h, 8, 0x0C62);
    canvas_.drawRoundRect(x, y, w, h, 8, theme_.border);
    canvas_.setTextColor(TFT_CYAN, 0x0C62);
    canvas_.setCursor(x + 12, y + 12);
    canvas_.print(UiText::trimToCells(title, 18).c_str());
    canvas_.setTextColor(TFT_WHITE, 0x0C62);
    canvas_.setCursor(x + 12, y + 34);
    canvas_.print(UiText::trimToCells(line1, 20).c_str());
    canvas_.setCursor(x + 12, y + 50);
    canvas_.print(UiText::trimToCells(line2, 20).c_str());
    canvas_.setTextColor(theme_.muted, 0x0C62);
    canvas_.setCursor(x + 12, y + h - 18);
    canvas_.print(UiText::trimToCells(footnote, 20).c_str());
}

void CardAgentUi::drawSelectionGlow(int x, int y, int w, int h)
{
    canvas_.fillRoundRect(x - 2, y - 2, w + 4, h + 4, 4, theme_.accentGlow);
    canvas_.fillRoundRect(x, y, w, h, 4, theme_.accent);
}

void CardAgentUi::drawSplash(
    uint32_t now,
    uint32_t startedMs,
    const std::string& title,
    const std::string& subtitle)
{
    canvas_.fillScreen(theme_.background);
    const int phase = ((now - startedMs) / 80) % 12;
    for (int i = 0; i < 12; ++i) {
        const int y = 24 + i * 10;
        const uint16_t color = (i <= phase) ? 0x03EF : theme_.surface;
        canvas_.fillRect(18, y, 204 - i * 6, 4, color);
    }

    canvas_.setTextColor(TFT_WHITE, theme_.background);
    canvas_.setCursor(44, 54);
    canvas_.print(UiText::trimToCells(title, 14).c_str());
    canvas_.setTextColor(TFT_CYAN, theme_.background);
    canvas_.setCursor(34, 76);
    canvas_.print(UiText::trimToCells(subtitle, 22).c_str());

    const int progress = std::min<int>(200, ((now - startedMs) * 200) / 1600);
    canvas_.drawRoundRect(20, 112, 200, 12, 4, theme_.border);
    canvas_.fillRoundRect(22, 114, progress - 4 > 0 ? progress - 4 : 0, 8, 3, TFT_GREENYELLOW);
    canvas_.setTextColor(theme_.muted, theme_.background);
    canvas_.setCursor(54, 130);
    canvas_.print("boot sequence engaged");
}
