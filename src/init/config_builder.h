#pragma once
#include "common/config_types.h"
#include "init/psd_extractor.h"
#include <string>

struct BuildResult {
    ConfigData config;
};

BuildResult build_and_export(const RawLayerTree& tree, float scale, const std::string& output_dir);
