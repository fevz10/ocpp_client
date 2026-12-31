#include "Log.h"

#include <pthread.h>
#include <stddef.h>
#include <string.h>

#include "Clock.h"

#define LOG_LINE_COUNT  500U

typedef struct
{
    int64_t time;               /* UTC */
    char    text[LOG_LINE_SIZE];
} LogLine_t;

/* The CAN thread writes into the log as well. */
static pthread_mutex_t logMutex = PTHREAD_MUTEX_INITIALIZER;
static LogLine_t logLines[LOG_LINE_COUNT];
static size_t logNext;
static size_t logCount;

void Log_Keep(const char *text)
{
    (void)pthread_mutex_lock(&logMutex);

    logLines[logNext].time = Clock_GetUtc();
    (void)snprintf(logLines[logNext].text, LOG_LINE_SIZE, "%s", text);
    logNext = (logNext + 1U) % LOG_LINE_COUNT;
    if (logCount < LOG_LINE_COUNT)
    {
        logCount++;
    }

    (void)pthread_mutex_unlock(&logMutex);
}

void Log_Write(FILE *file, int64_t startTime, int64_t stopTime)
{
    (void)pthread_mutex_lock(&logMutex);

    for (size_t i = 0U; i < logCount; i++)
    {
        const LogLine_t *line = &logLines[(logNext + LOG_LINE_COUNT - logCount + i) % LOG_LINE_COUNT];

        if ((line->time >= startTime) && (line->time <= stopTime))
        {
            char time[CLOCK_TEXT_SIZE];

            Clock_Format(line->time, time, sizeof(time));
            (void)fprintf(file, "%s %s\n", time, line->text);
        }
    }

    (void)pthread_mutex_unlock(&logMutex);
}
