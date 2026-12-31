#include "Clock.h"

#include <time.h>

int64_t Clock_GetSeconds(void)
{
    struct timespec now = { 0 };

    (void)clock_gettime(CLOCK_MONOTONIC, &now);

    return (int64_t)now.tv_sec;
}
