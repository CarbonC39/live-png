#pragma once
#include <vector>
#include <cstdint>

struct CropResult {
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    int offset_x = 0;  // top-left of crop relative to original
    int offset_y = 0;
};

CropResult crop_aabb(const uint8_t* rgba, int w, int h);
