#pragma once
#include <cstdio>

#define LOG_ERROR(fmt, ...) \
    do { std::fprintf(stderr, "[ERROR] " fmt "\n", ##__VA_ARGS__); std::fflush(stderr); } while(0)
#define LOG_WARN(fmt, ...) \
    do { std::fprintf(stderr, "[WARN]  " fmt "\n", ##__VA_ARGS__); std::fflush(stderr); } while(0)
#define LOG_INFO(fmt, ...) \
    do { std::fprintf(stdout, "[INFO]  " fmt "\n", ##__VA_ARGS__); std::fflush(stdout); } while(0)
#ifdef NDEBUG
#define LOG_DEBUG(fmt, ...) ((void)0)
#else
#define LOG_DEBUG(fmt, ...) \
    std::fprintf(stdout, "[DEBUG] " fmt "\n", ##__VA_ARGS__)
#endif
