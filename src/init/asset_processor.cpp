#include "init/asset_processor.h"
#include <algorithm>
#include <cstring>

CropResult crop_aabb(const uint8_t* rgba, int w, int h) {
    CropResult result;
    if (w <= 0 || h <= 0) return result;

    int left = w, right = 0, top = h, bottom = 0;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            size_t idx = (static_cast<size_t>(y) * w + x) * 4;
            if (rgba[idx + 3] > 0) {  // alpha > 0
                if (x < left)  left  = x;
                if (x > right) right = x;
                if (y < top)   top   = y;
                if (y > bottom) bottom = y;
            }
        }
    }

    // Fully transparent image
    if (left > right || top > bottom) {
        result.w = 0;
        result.h = 0;
        return result;
    }

    int crop_w = right - left + 1;
    int crop_h = bottom - top + 1;
    result.w = crop_w;
    result.h = crop_h;
    result.offset_x = left;
    result.offset_y = top;
    result.rgba.resize(static_cast<size_t>(crop_w) * crop_h * 4);

    for (int y = 0; y < crop_h; ++y) {
        size_t src_row = (static_cast<size_t>(top + y) * w + left) * 4;
        size_t dst_row = static_cast<size_t>(y) * crop_w * 4;
        std::memcpy(&result.rgba[dst_row], &rgba[src_row], static_cast<size_t>(crop_w) * 4);
    }
    return result;
}

SplitResult center_split(const uint8_t* rgba, int w, int h) {
    int mid = w / 2;
    // Left half: [0, mid)
    CropResult left  = crop_aabb(rgba, mid, h);
    // Right half: [mid, w), adjust offset_x
    CropResult right = crop_aabb(rgba + static_cast<size_t>(mid) * 4, w - mid, h);
    right.offset_x += mid;
    return {std::move(left), std::move(right)};
}

int derive_mirror_offset_x(int center_x, int old_offset_x, int width) {
    // Mirror: new_x is symmetric about center_x
    // old_right_edge = old_offset_x + width
    // new_left_edge = center_x + (center_x - old_right_edge)
    //              = 2 * center_x - old_offset_x - width
    return 2 * center_x - old_offset_x - width;
}
