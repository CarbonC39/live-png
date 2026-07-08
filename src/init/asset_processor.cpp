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
SplitResult center_split(const uint8_t* rgba, int w, int h, int layer_x, int canvas_center_x) {
    int split_x = canvas_center_x - layer_x;

    if (split_x < 0) split_x = 0;
    if (split_x > w) split_x = w;

    int left_w = split_x;
    int right_w = w - split_x;

    CropResult left, right;
    if (left_w > 0) {
        std::vector<uint8_t> left_rgba(left_w * h * 4, 0);
        for (int y = 0; y < h; ++y) {
            std::memcpy(&left_rgba[y * left_w * 4], &rgba[y * w * 4], left_w * 4);
        }
        left = crop_aabb(left_rgba.data(), left_w, h);
    }
    if (right_w > 0) {
        std::vector<uint8_t> right_rgba(right_w * h * 4, 0);
        for (int y = 0; y < h; ++y) {
            std::memcpy(&right_rgba[y * right_w * 4], &rgba[y * w * 4 + split_x * 4], right_w * 4);
        }
        right = crop_aabb(right_rgba.data(), right_w, h);
        right.offset_x += split_x;
    }
    fprintf(stderr, "[DEBUG] center_split: w=%d h=%d layer_x=%d center=%d split_x=%d -> left(%d,%d) right(%d,%d)\n",
            w, h, layer_x, canvas_center_x, split_x,
            left.w, left.h, right.w, right.h);
    return {std::move(left), std::move(right)};
}

int derive_mirror_offset_x(int center_x, int old_offset_x, int width) {
    // Mirror: new_x is symmetric about center_x
    // old_right_edge = old_offset_x + width
    // new_left_edge = center_x + (center_x - old_right_edge)
    //              = 2 * center_x - old_offset_x - width
    return 2 * center_x - old_offset_x - width;
}

#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "deprecated/stb_image_resize.h"
#include "stb_image_write.h"

CropResult scale_layer(const CropResult& in, float scale) {
    if (scale <= 0.0f || scale == 1.0f || in.w <= 0 || in.h <= 0) return in;

    CropResult out;
    out.w = static_cast<int>(in.w * scale);
    out.h = static_cast<int>(in.h * scale);
    out.offset_x = static_cast<int>(in.offset_x * scale);
    out.offset_y = static_cast<int>(in.offset_y * scale);
    out.rgba.resize(static_cast<size_t>(out.w) * out.h * 4);

    stbir_resize_uint8(in.rgba.data(), in.w, in.h, 0,
                       out.rgba.data(), out.w, out.h, 0, 4);
    return out;
}

bool export_png(const std::string& path, const uint8_t* rgba, int w, int h) {
    if (w <= 0 || h <= 0) return false;
    return stbi_write_png(path.c_str(), w, h, 4, rgba, w * 4) != 0;
}
