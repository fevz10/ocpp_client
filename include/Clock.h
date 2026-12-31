#ifndef CLOCK_H
#define CLOCK_H

#include <stdint.h>

/* Seconds of the monotonic clock, which does not jump when the wall clock is set. */
int64_t Clock_GetSeconds(void);

#endif /* CLOCK_H */
