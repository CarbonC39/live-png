#pragma once
#include "common/config_types.h"
#include <string>

ConfigData load_config_json(const std::string& path);
MappingOverride load_mapping_json(const std::string& path);
