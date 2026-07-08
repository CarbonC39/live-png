#pragma once
#include <string>
#include <vector>
#include <cstdint>

struct CropResult {
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    int offset_x = 0;  // top-left of crop relative to original
    int offset_y = 0;
};

CropResult crop_aabb(const uint8_t* rgba, int w, int h);

struct SplitResult {
    CropResult left;
    CropResult right;
};

SplitResult center_split(const uint8_t* rgba, int w, int h, int layer_x, int canvas_center_x);
int derive_mirror_offset_x(int center_x, int old_offset_x, int width);

CropResult scale_layer(const CropResult& in, float scale);
bool export_png(const std::string& path, const uint8_t* rgba, int w, int h);
