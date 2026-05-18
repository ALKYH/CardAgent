#include "UiPrimitives.h"

void MarqueeText::reset(const std::string& text, int viewCells)
{
    text_      = text;
    viewCells_ = viewCells;
    seed_      = millis();
}

int MarqueeText::offsetFor(uint32_t nowMs) const
{
    if (viewCells_ <= 0) {
        return 0;
    }

    const int extra = static_cast<int>(text_.size()) - viewCells_;
    if (extra <= 0) {
        return 0;
    }

    const uint32_t elapsed = nowMs - seed_;
    const uint32_t holdMs  = 700;
    const uint32_t stepMs  = 160;
    if (elapsed < holdMs) {
        return 0;
    }

    const uint32_t phase = (elapsed - holdMs) / stepMs;
    const int cycle      = extra + 4;
    return static_cast<int>(phase % cycle);
}
