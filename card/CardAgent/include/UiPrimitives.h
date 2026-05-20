#pragma once

#include <Arduino.h>
#include "M5Cardputer.h"

#include <string>
#include <vector>

namespace UiText {

size_t utf8CharLength(uint8_t lead);
int displayCells(const std::string& text);
std::string trimToCells(const std::string& text, int maxCells, char ellipsis = '~');
std::string trimWithOffset(const std::string& text, int startCell, int maxCells);
int marqueeOffsetForText(const std::string& text, int viewCells, uint32_t nowMs, uint32_t seedMs = 0);
std::vector<std::string> wrapToCells(const std::string& text, int maxCells);
void popBack(std::string& text);

}  // namespace UiText

class SmoothValue {
public:
    explicit SmoothValue(float value = 0.0f) : current_(value), target_(value)
    {
    }

    void setImmediate(float value)
    {
        current_ = value;
        target_  = value;
    }

    void setTarget(float value)
    {
        target_ = value;
    }

    void update(float factor = 0.22f)
    {
        current_ += (target_ - current_) * factor;
        if (fabsf(target_ - current_) < 0.01f) {
            current_ = target_;
        }
    }

    float value() const
    {
        return current_;
    }

    float target() const
    {
        return target_;
    }

private:
    float current_;
    float target_;
};

class MarqueeText {
public:
    void reset(const std::string& text, int viewCells);
    int offsetFor(uint32_t nowMs) const;

private:
    std::string text_;
    int viewCells_ = 0;
    uint32_t seed_ = 0;
};

struct UiStatusBarState {
    bool wifiEnabled       = false;
    bool sdMounted         = false;
    bool bleEnabled        = false;
    bool advertisingEnabled = false;
    bool bleConnected      = false;
    bool bleRecentTraffic  = false;
    bool audioTxActive     = false;
    bool audioRxActive     = false;
    float blePulse         = 0.0f;
};

class CardAgentUi {
public:
    struct Theme {
        uint16_t background   = 0x0000;
        uint16_t surface      = 0x0841;
        uint16_t surfaceAlt   = 0x1082;
        uint16_t surfaceSoft  = 0x18C3;
        uint16_t accent       = 0x1C9F;
        uint16_t accentSoft   = 0x18A3;
        uint16_t accentGlow   = 0x7D7F;
        uint16_t border       = 0x39E7;
        uint16_t borderStrong = 0x6B4D;
        uint16_t muted        = 0x7BEF;
        uint16_t footer       = 0x10A2;
        uint16_t statusBar    = 0x0020;
        uint16_t terminal     = 0x0600;
        uint16_t ok           = 0x07E0;
        uint16_t warn         = 0xFD20;
    };

    struct Metrics {
        int statusBarHeight = 18;
        int headerHeight    = 20;
        int footerHeight    = 12;
        int panelGap        = 10;
        int panelPadding    = 8;
        int pageInset       = 4;
        int rowHeight       = 17;
        int rowSpacing      = 18;
    };

    explicit CardAgentUi(LGFX_Sprite& canvas) : canvas_(canvas)
    {
    }

    const Theme& theme() const
    {
        return theme_;
    }

    const Metrics& metrics() const
    {
        return metrics_;
    }

    static uint16_t lerp565(uint16_t a, uint16_t b, float t);

    float activeBlend(float pageOffset, int panelIndex) const;
    int panelLift(float activeBlend) const;

    void drawStatusBar(const char* title, const UiStatusBarState& state);
    void drawPageFrame(const std::string& title, const std::string& footerText);
    void drawListRow(int y, const std::string& label, const std::string& value, bool selected, uint32_t now = 0);
    void drawMetricLine(
        int y,
        const std::string& label,
        const std::string& value,
        bool focused = false,
        uint32_t now = 0);
    void drawOverlayNotice(const std::string& text);
    void drawScrollingText(
        int x,
        int y,
        int w,
        uint32_t now,
        const std::string& text,
        const MarqueeText& marquee,
        uint16_t color,
        uint16_t bg);
    void drawHomePanelFrame(
        int panelIndex, int x, int y, int w, int h, const std::string& title, float pageOffset);
    void drawPanelIndicators(int count, float pageOffset, int y);
    void drawInsetCard(
        int x,
        int y,
        int w,
        int h,
        const std::string& title,
        const std::string& line1,
        const std::string& line2,
        const std::string& footnote);
    void drawSelectionGlow(int x, int y, int w, int h);
    void drawSplash(
        uint32_t now,
        uint32_t startedMs,
        const std::string& title,
        const std::string& subtitle);

private:
    void drawBadge(int x, int y, int w, const char* label, uint16_t fg, uint16_t bg);

    LGFX_Sprite& canvas_;
    Theme theme_;
    Metrics metrics_;
};
