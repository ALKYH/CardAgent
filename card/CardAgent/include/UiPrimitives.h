#pragma once

#include <Arduino.h>

#include <string>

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
