#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include "common/config_types.h"
#include "common/logger.h"

// Forward declarations (implementations linked via livepng_init / livepng_run)
int run_init(const InitArgs& args);
int run_run(const RunArgs& args);

static void print_help() {
    std::printf(
        "live-png — lightweight VTuber rendering tool\n\n"
        "USAGE:\n"
        "  live-png init <input.psd> [-o <output_dir>] [--scale <factor>]\n"
        "  live-png run  <asset_dir> [-p <port>]\n"
        "  live-png --version\n"
        "  live-png --help\n\n"
        "SUBCOMMANDS:\n"
        "  init   Preprocess a PSD into trimmed PNGs and config.json\n"
        "  run    Start the real-time rendering engine\n"
    );
}

static void print_version() {
    std::printf("live-png v0.1.0\n");
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        print_help();
        return 1;
    }

    std::string cmd = argv[1];

    if (cmd == "--help" || cmd == "-h") {
        print_help();
        return 0;
    }
    if (cmd == "--version" || cmd == "-v") {
        print_version();
        return 0;
    }

    if (cmd == "init") {
        if (argc < 3) {
            LOG_ERROR("init requires an input PSD file.");
            return 1;
        }
        InitArgs args;
        args.psd_path = argv[2];
        args.output_dir = args.psd_path + "_export";
        args.scale = 1.0f;

        for (int i = 3; i < argc; ++i) {
            std::string arg = argv[i];
            if (arg == "-o" && i + 1 < argc) {
                args.output_dir = argv[++i];
            } else if (arg == "--scale" && i + 1 < argc) {
                args.scale = std::atof(argv[++i]);
                if (args.scale <= 0.0f || args.scale > 4.0f) {
                    LOG_ERROR("Scale must be between 0.1 and 4.0");
                    return 1;
                }
            } else {
                LOG_ERROR("Unknown option: %s", arg.c_str());
                return 1;
            }
        }
        return run_init(args);
    }

    if (cmd == "run") {
        if (argc < 3) {
            LOG_ERROR("run requires an asset directory.");
            return 1;
        }
        RunArgs args;
        args.asset_dir = argv[2];
        args.port = 9000;

        for (int i = 3; i < argc; ++i) {
            std::string arg = argv[i];
            if (arg == "-p" && i + 1 < argc) {
                args.port = std::atoi(argv[++i]);
            } else {
                LOG_ERROR("Unknown option: %s", arg.c_str());
                return 1;
            }
        }
        return run_run(args);
    }

    LOG_ERROR("Unknown command: %s", cmd.c_str());
    print_help();
    return 1;
}
