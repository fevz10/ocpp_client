#include "Clock.h"

#include <stdatomic.h>
#include <stdio.h>
#include <time.h>

#define CLOCK_SECONDS_PER_DAY       86400
#define CLOCK_SECONDS_PER_HOUR      3600
#define CLOCK_SECONDS_PER_MINUTE    60
#define CLOCK_YEARS_PER_ERA         400
#define CLOCK_DAYS_PER_ERA          146097
#define CLOCK_DAYS_TO_1970          719468

/* Difference between the server and the system clock. The system clock itself is not changed. */
static atomic_llong clockOffset;

static int64_t Clock_GetDays(int32_t year, int32_t month, int32_t day);
static bool Clock_ParseZone(const char *text, int64_t *offset);

int64_t Clock_GetSeconds(void)
{
    struct timespec now = { 0 };

    (void)clock_gettime(CLOCK_MONOTONIC, &now);

    return (int64_t)now.tv_sec;
}

int64_t Clock_GetUtc(void)
{
    return (int64_t)time(NULL) + (int64_t)atomic_load(&clockOffset);
}

void Clock_SetUtc(int64_t utc)
{
    atomic_store(&clockOffset, utc - (int64_t)time(NULL));
}

void Clock_Format(int64_t utc, char *text, size_t size)
{
    struct tm parts = { 0 };
    const time_t value = (time_t)utc;

    (void)gmtime_r(&value, &parts);
    (void)strftime(text, size, "%Y-%m-%dT%H:%M:%S.000Z", &parts);
}

bool Clock_Parse(const char *text, int64_t *utc)
{
    int32_t year = 0;
    int32_t month = 0;
    int32_t day = 0;
    int32_t hour = 0;
    int32_t minute = 0;
    int32_t second = 0;
    int32_t used = 0;
    int64_t offset = 0;
    bool isValid = (sscanf(text, "%4d-%2d-%2dT%2d:%2d:%2d%n", &year, &month, &day,
                           &hour, &minute, &second, &used) == 6);

    isValid = isValid && (year >= 1970) && (month >= 1) && (month <= 12) && (day >= 1) && (day <= 31) &&
              (hour >= 0) && (hour <= 24) && (minute >= 0) && (minute <= 59) && (second >= 0) && (second <= 60);
    isValid = isValid && Clock_ParseZone(&text[used], &offset);

    if (isValid)
    {
        const int32_t secondOfDay = (hour * CLOCK_SECONDS_PER_HOUR) + (minute * CLOCK_SECONDS_PER_MINUTE) + second;

        *utc = ((Clock_GetDays(year, month, day) * CLOCK_SECONDS_PER_DAY) + (int64_t)secondOfDay) - offset;
    }

    return isValid;
}

/* Days since 1970 in the Gregorian calendar. The year starts in March, so a leap day comes last. */
static int64_t Clock_GetDays(int32_t year, int32_t month, int32_t day)
{
    const int32_t shiftedYear = (month <= 2) ? (year - 1) : year;
    const int32_t shiftedMonth = (month <= 2) ? (month + 9) : (month - 3);
    const int32_t era = shiftedYear / CLOCK_YEARS_PER_ERA;
    const int32_t yearOfEra = shiftedYear - (era * CLOCK_YEARS_PER_ERA);
    const int32_t dayOfYear = (((153 * shiftedMonth) + 2) / 5) + (day - 1);
    const int32_t dayOfEra = (((yearOfEra * 365) + (yearOfEra / 4)) - (yearOfEra / 100)) + dayOfYear;

    return (((int64_t)era * CLOCK_DAYS_PER_ERA) + (int64_t)dayOfEra) - CLOCK_DAYS_TO_1970;
}

/* Reads ".123Z", "Z", "+03:00" or nothing. */
static bool Clock_ParseZone(const char *text, int64_t *offset)
{
    size_t index = 0U;
    bool isValid = true;

    *offset = 0;

    if (text[index] == '.')
    {
        index++;
        while ((text[index] >= '0') && (text[index] <= '9'))
        {
            index++;
        }
    }

    if ((text[index] == '+') || (text[index] == '-'))
    {
        int32_t hours = 0;
        int32_t minutes = 0;
        int32_t seconds;

        isValid = (sscanf(&text[index + 1U], "%2d:%2d", &hours, &minutes) == 2) &&
                  (hours >= 0) && (hours <= 14) && (minutes >= 0) && (minutes <= 59);
        seconds = (hours * CLOCK_SECONDS_PER_HOUR) + (minutes * CLOCK_SECONDS_PER_MINUTE);
        seconds = (text[index] == '-') ? -seconds : seconds;
        *offset = seconds;
    }
    else
    {
        isValid = (text[index] == '\0') || (text[index] == 'Z');
    }

    return isValid;
}
