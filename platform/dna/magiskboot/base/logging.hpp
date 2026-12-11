#pragma once
#include <sys/syscall.h>
#include <unistd.h>

#define LOG(fmt, args...) fprintf(stderr, fmt, ##args)
#define LOGE(fmt, args...) { \
        LOG("Error: " fmt, ##args); \
        exit(errno); \
   }
#define PLOGE(fmt, args...) LOGE(fmt " failed with %d: %s\n", ##args, errno, std::strerror(errno))
#define LOGW(fmt, args...) LOG("Warning: " fmt, ##args)
#define LOGD(fmt, args...) LOG("Debug: " fmt, ##args)
