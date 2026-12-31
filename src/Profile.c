#include "Profile.h"

#include <stddef.h>
#include <string.h>

#include "Json.h"

#define PROFILE_SECONDS_PER_DAY     86400
#define PROFILE_SECONDS_PER_WEEK    604800
#define PROFILE_DEFAULT_PHASES      3

static bool Profile_ParseKind(const cJSON *json, Profile_t *profile);
static bool Profile_ParseUnit(const cJSON *schedule, Profile_t *profile);
static bool Profile_ParsePeriods(const cJSON *list, Profile_t *profile);
static int64_t Profile_GetCycleStart(const Profile_t *profile, int64_t utc, int64_t reference);
static int64_t Profile_GetEarlier(int64_t earliest, int64_t candidate, int64_t utc);

ProfileResult_t Profile_Parse(const cJSON *json, Profile_t *profile)
{
    ProfileResult_t result = PROFILE_INVALID;
    const cJSON *schedule = cJSON_GetObjectItemCaseSensitive(json, "chargingSchedule");
    const cJSON *periods = cJSON_GetObjectItemCaseSensitive(schedule, "chargingSchedulePeriod");
    const char *purpose = Json_GetString(json, "chargingProfilePurpose");

    (void)memset(profile, 0, sizeof(*profile));
    profile->transactionId = PROFILE_NO_TRANSACTION;
    profile->validTo = INT64_MAX;
    profile->duration = INT32_MAX;

    (void)Json_GetInteger(json, "transactionId", &profile->transactionId);
    (void)Json_GetTime(json, "validFrom", &profile->validFrom);
    (void)Json_GetTime(json, "validTo", &profile->validTo);
    (void)Json_GetInteger(schedule, "duration", &profile->duration);
    profile->isRelative = !Json_GetTime(schedule, "startSchedule", &profile->start);

    if (Json_GetInteger(json, "chargingProfileId", &profile->id) &&
        Json_GetInteger(json, "stackLevel", &profile->stackLevel) && (profile->stackLevel >= 0) &&
        (purpose != NULL) && Profile_ParsePurpose(purpose, &profile->purpose) &&
        Profile_ParseKind(json, profile) && Profile_ParseUnit(schedule, profile) && (profile->duration > 0))
    {
        if ((cJSON_GetArraySize(periods) > (int32_t)PROFILE_MAX_PERIODS) ||
            (profile->stackLevel > PROFILE_MAX_STACK_LEVEL))
        {
            result = PROFILE_TOO_LARGE;
        }
        else if (Profile_ParsePeriods(periods, profile))
        {
            result = PROFILE_OK;
        }
        else
        {
            /* The periods are not valid. */
        }
    }

    return result;
}

bool Profile_ParsePurpose(const char *name, ProfilePurpose_t *purpose)
{
    bool isKnown = true;

    if (strcmp(name, "ChargePointMaxProfile") == 0)
    {
        *purpose = PROFILE_STATION_MAXIMUM;
    }
    else if (strcmp(name, "TxDefaultProfile") == 0)
    {
        *purpose = PROFILE_DEFAULT;
    }
    else if (strcmp(name, "TxProfile") == 0)
    {
        *purpose = PROFILE_TRANSACTION;
    }
    else
    {
        isKnown = false;
    }

    return isKnown;
}

const ProfilePeriod_t *Profile_GetPeriod(const Profile_t *profile, int64_t utc, int64_t reference)
{
    const ProfilePeriod_t *period = NULL;
    const int64_t offset = utc - Profile_GetCycleStart(profile, utc, reference);

    if ((utc >= profile->validFrom) && (utc < profile->validTo) &&
        (offset >= 0) && (offset < (int64_t)profile->duration))
    {
        for (uint32_t i = 0U; i < profile->periodCount; i++)
        {
            if ((int64_t)profile->periods[i].start <= offset)
            {
                period = &profile->periods[i];
            }
        }
    }

    return period;
}

int64_t Profile_GetNextChange(const Profile_t *profile, int64_t utc, int64_t reference)
{
    const int64_t start = Profile_GetCycleStart(profile, utc, reference);
    int64_t next = Profile_GetEarlier(INT64_MAX, profile->validFrom, utc);

    next = Profile_GetEarlier(next, profile->validTo, utc);
    next = Profile_GetEarlier(next, start + (int64_t)profile->duration, utc);
    next = Profile_GetEarlier(next, start + (int64_t)profile->recurrence, utc);

    for (uint32_t i = 0U; i < profile->periodCount; i++)
    {
        next = Profile_GetEarlier(next, start + (int64_t)profile->periods[i].start, utc);
    }

    return next;
}

static bool Profile_ParseKind(const cJSON *json, Profile_t *profile)
{
    const char *kind = Json_GetString(json, "chargingProfileKind");
    const char *recurrency = Json_GetString(json, "recurrencyKind");
    bool isValid = (kind != NULL);

    if (isValid && (strcmp(kind, "Recurring") == 0))
    {
        if ((recurrency != NULL) && (strcmp(recurrency, "Daily") == 0))
        {
            profile->recurrence = PROFILE_SECONDS_PER_DAY;
        }
        else if ((recurrency != NULL) && (strcmp(recurrency, "Weekly") == 0))
        {
            profile->recurrence = PROFILE_SECONDS_PER_WEEK;
        }
        else
        {
            isValid = false;
        }
    }
    else if (isValid && (strcmp(kind, "Relative") == 0))
    {
        profile->isRelative = true;
    }
    else
    {
        /* Without startSchedule, an absolute schedule counts from the start of charging as well. */
        isValid = isValid && (strcmp(kind, "Absolute") == 0);
    }

    return isValid;
}

static bool Profile_ParseUnit(const cJSON *schedule, Profile_t *profile)
{
    const char *unit = Json_GetString(schedule, "chargingRateUnit");

    profile->isInAmperes = (unit != NULL) && (strcmp(unit, "A") == 0);

    return profile->isInAmperes || ((unit != NULL) && (strcmp(unit, "W") == 0));
}

/* The first period starts at 0 and the others follow in order. */
static bool Profile_ParsePeriods(const cJSON *list, Profile_t *profile)
{
    const cJSON *item = (cJSON_IsArray(list) != 0) ? list->child : NULL;
    bool isValid = (item != NULL);
    int32_t earliest = 0;

    while (isValid && (item != NULL))
    {
        ProfilePeriod_t *period = &profile->periods[profile->periodCount];

        period->phaseCount = PROFILE_DEFAULT_PHASES;
        (void)Json_GetInteger(item, "numberPhases", &period->phaseCount);

        isValid = Json_GetInteger(item, "startPeriod", &period->start) &&
                  Json_GetNumber(item, "limit", &period->limit) &&
                  (period->start >= earliest) && ((profile->periodCount > 0U) || (period->start == 0)) &&
                  (period->limit >= 0.0) && (period->phaseCount >= 1) &&
                  (period->phaseCount <= PROFILE_DEFAULT_PHASES);

        if (isValid && (period->start < INT32_MAX))
        {
            earliest = period->start + 1;
        }
        profile->periodCount++;
        item = item->next;
    }

    return isValid;
}

/* The start of the schedule, or of its repetition that contains the given time. */
static int64_t Profile_GetCycleStart(const Profile_t *profile, int64_t utc, int64_t reference)
{
    int64_t start = profile->isRelative ? reference : profile->start;

    if ((profile->recurrence > 0) && (utc > start))
    {
        start = utc - ((utc - start) % (int64_t)profile->recurrence);
    }

    return start;
}

static int64_t Profile_GetEarlier(int64_t earliest, int64_t candidate, int64_t utc)
{
    return ((candidate > utc) && (candidate < earliest)) ? candidate : earliest;
}
