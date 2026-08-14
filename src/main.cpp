#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include <sys/stat.h>
#ifdef _WIN32
    #include <windows.h>
#else
    #include <dirent.h>
#endif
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
        "  live-png run  [<asset_dir>] [-p <port>] [--vts-ip <iphone_ip>]\n"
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
        InitArgs args;
        args.scale = 1.0f;

        // Determine psd_path: explicit arg, or scan directory
        const char* path_arg = (argc >= 3 && argv[2][0] != '-') ? argv[2] : nullptr;
        int opt_start = path_arg ? 3 : 2;

        // Parse options
        for (int i = opt_start; i < argc; ++i) {
            std::string arg = argv[i];
            if (arg == "-o" && i + 1 < argc) {
                args.output_dir = argv[++i];
            } else if (arg == "--scale" && i + 1 < argc) {
                args.scale = std::atof(argv[++i]);
                if (args.scale <= 0.0f || args.scale > 4.0f) {
                    LOG_ERROR("Scale must be between 0.0 and 4.0");
                    return 1;
                }
            } else {
                LOG_ERROR("Unknown option: %s", arg.c_str());
                return 1;
            }
        }

        if (path_arg) {
            args.psd_path = path_arg;
        } else {
            args.psd_path = ".";  // scan current directory
        }

        // If psd_path is a directory, scan for PSDs
        struct stat st;
        if (stat(args.psd_path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            std::vector<std::string> psds;
#ifdef _WIN32
            std::string pattern = args.psd_path + "\\*";
            WIN32_FIND_DATAA fd;
            HANDLE hFind = FindFirstFileA(pattern.c_str(), &fd);
            if (hFind != INVALID_HANDLE_VALUE) {
                do {
                    const char* name = fd.cFileName;
                    size_t len = std::strlen(name);
                    if (len > 4
                        && name[len-4] == '.'
                        && (name[len-3] == 'p' || name[len-3] == 'P')
                        && (name[len-2] == 's' || name[len-2] == 'S')
                        && (name[len-1] == 'd' || name[len-1] == 'D')) {
                        psds.push_back(args.psd_path + "/" + name);
                    }
                } while (FindNextFileA(hFind, &fd));
                FindClose(hFind);
            }
#else
            DIR* dir = opendir(args.psd_path.c_str());
            if (dir) {
                struct dirent* ent;
                while ((ent = readdir(dir)) != nullptr) {
                    const char* name = ent->d_name;
                    size_t len = std::strlen(name);
                    if (len > 4
                        && name[len-4] == '.'
                        && (name[len-3] == 'p' || name[len-3] == 'P')
                        && (name[len-2] == 's' || name[len-2] == 'S')
                        && (name[len-1] == 'd' || name[len-1] == 'D')) {
                        psds.push_back(args.psd_path + "/" + name);
                    }
                }
                closedir(dir);
            }
#endif
            if (psds.size() == 0) {
                LOG_ERROR("No .psd file found in '%s'", args.psd_path.c_str());
                return 1;
            }
            if (psds.size() > 1) {
                LOG_ERROR("Multiple PSDs found in '%s', please specify one:", args.psd_path.c_str());
                for (const auto& p : psds) {
                    std::fprintf(stderr, "  %s\n", p.c_str());
                }
                return 1;
            }
            args.psd_path = psds[0];
        }

        // Default output dir: current directory
        if (args.output_dir.empty()) {
            args.output_dir = ".";
        }

        return run_init(args);
    }

    if (cmd == "run") {
        RunArgs args;
        args.asset_dir = ".";   // default: current directory
        args.port = 21413;

        // Optional positional argument: asset directory
        const char* dir_arg = (argc >= 3 && argv[2][0] != '-') ? argv[2] : nullptr;
        int opt_start = dir_arg ? 3 : 2;
        if (dir_arg) args.asset_dir = dir_arg;

        for (int i = opt_start; i < argc; ++i) {
            std::string arg = argv[i];
            if (arg == "-p" && i + 1 < argc) {
                args.port = std::atoi(argv[++i]);
            } else if (arg == "--vts-ip" && i + 1 < argc) {
                args.vts_ip = argv[++i];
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
