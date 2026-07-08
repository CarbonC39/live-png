#include "run/run_command.h"
#include "common/logger.h"

int run_run(const RunArgs& args) {
    LOG_INFO("Run engine — not yet implemented. Asset dir: %s, port: %d",
             args.asset_dir.c_str(), args.port);
    return 0;
}
