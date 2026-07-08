#pragma once
#include <string>
#include <vector>
#include <cstdint>

struct RawLayer {
    std::string name;
    std::vector<uint8_t> rgba;  // RGBA8888, top-left origin, layer-native resolution
    int width = 0;
    int height = 0;
    int pos_x = 0;
    int pos_y = 0;
    bool visible = true;
};

struct RawLayerTree {
    std::vector<RawLayer> layers;  // flattened, top-to-bottom (first = topmost in PSD)
    int canvas_width = 0;
    int canvas_height = 0;
};

RawLayerTree extract_layers(const std::string& psd_path);
