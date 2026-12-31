#ifndef LOG_H
#define LOG_H

#include <stdbool.h>
#include <stdio.h>

#define LOG_COLOR_RX    "\x1B[32m"
#define LOG_COLOR_INFO  "\x1B[34m"
#define LOG_COLOR_ERROR "\x1B[31m"
#define LOG_COLOR_TX    "\x1B[35m"
#define LOG_COLOR_RESET "\x1B[0m"

/* The first argument must be a string literal. */
#define LOG_RX(...)     LOG_PRINT(LOG_COLOR_RX, __VA_ARGS__)
#define LOG_TX(...)     LOG_PRINT(LOG_COLOR_TX, __VA_ARGS__)
#define LOG_INFO(...)   LOG_PRINT(LOG_COLOR_INFO, __VA_ARGS__)
#define LOG_ERROR(...)  LOG_PRINT(LOG_COLOR_ERROR, __VA_ARGS__)

#define LOG_PRINT(color, ...)           \
    do                                  \
    {                                   \
        (void)printf("%s", (color));    \
        (void)printf(__VA_ARGS__);      \
        (void)printf(LOG_COLOR_RESET "\n"); \
    } while (false)

#endif /* LOG_H */
