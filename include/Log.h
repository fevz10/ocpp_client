#ifndef LOG_H
#define LOG_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define LOG_COLOR_RX    "\x1B[32m"
#define LOG_COLOR_INFO  "\x1B[34m"
#define LOG_COLOR_ERROR "\x1B[31m"
#define LOG_COLOR_TX    "\x1B[35m"
#define LOG_COLOR_RESET "\x1B[0m"

/* Longer lines are printed completely, but kept only up to this length. */
#define LOG_LINE_SIZE   256U

/* The first argument must be a string literal. */
#define LOG_RX(...)     LOG_PRINT(LOG_COLOR_RX, __VA_ARGS__)
#define LOG_TX(...)     LOG_PRINT(LOG_COLOR_TX, __VA_ARGS__)
#define LOG_INFO(...)   LOG_PRINT(LOG_COLOR_INFO, __VA_ARGS__)
#define LOG_ERROR(...)  LOG_PRINT(LOG_COLOR_ERROR, __VA_ARGS__)

#define LOG_PRINT(color, ...)           \
    do                                  \
    {                                   \
        char logLine[LOG_LINE_SIZE];    \
        if (snprintf(logLine, sizeof(logLine), __VA_ARGS__) > 0) \
        {                               \
            Log_Keep(logLine);          \
        }                               \
        (void)printf("%s", (color));    \
        (void)printf(__VA_ARGS__);      \
        (void)printf(LOG_COLOR_RESET "\n"); \
    } while (false)

/* The latest lines are kept in memory for GetDiagnostics. */
void Log_Keep(const char *text);
void Log_Write(FILE *file, int64_t startTime, int64_t stopTime);

#endif /* LOG_H */
