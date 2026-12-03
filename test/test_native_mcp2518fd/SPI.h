#pragma once

#include <cstdint>

extern uint32_t fakeMillis;
extern uint32_t fakeDelayMs;

inline uint32_t millis()
{
    return fakeMillis;
}

inline void delay(uint32_t ms)
{
    fakeDelayMs += ms;
    fakeMillis += ms;
}
