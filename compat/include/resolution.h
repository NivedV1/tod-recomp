#pragma once
#include <cstdint>

struct Resolution
{
    uint32_t width, height;
};

inline Resolution requestedMode{};
