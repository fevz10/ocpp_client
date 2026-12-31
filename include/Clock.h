#ifndef CLOCK_H
#define CLOCK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CLOCK_TEXT_SIZE 30U

/* Seconds of the monotonic clock, which does not jump when the wall clock is set. */
int64_t Clock_GetSeconds(void);

/* UTC in seconds since 1970. Follows the time of the OCPP server once it is known. */
int64_t Clock_GetUtc(void);
void Clock_SetUtc(int64_t utc);

/* ISO 8601, for example 2027-01-01T12:00:00.000Z. A time without a zone is read as UTC. */
void Clock_Format(int64_t utc, char *text, size_t size);
bool Clock_Parse(const char *text, int64_t *utc);

#endif /* CLOCK_H */
