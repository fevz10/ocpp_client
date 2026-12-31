#include "Charging.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#include "Clock.h"
#include "Json.h"
#include "Log.h"
#include "Process.h"
#include "Station.h"
#include "Storage.h"

#define CHARGING_FILE               "charging_profiles.json"
#define CHARGING_MAX_PROFILES       20U     /* Also reported by GetConfiguration, see src/Settings.c */
#define CHARGING_MAX_RESULT_PERIODS 100U
#define CHARGING_MAX_DURATION_S     604800  /* The longest repetition of a profile */
#define CHARGING_RETRY_S            10

/* OCPP 1.6, chapter 7.12: the voltage set for the area, not the measured one. */
#define CHARGING_LINE_VOLTAGE       230.0
#define CHARGING_ROUNDING           0.000001

#define CHARGING_UNKNOWN_LIMIT      (-1)

typedef struct
{
    int32_t   connectorId;
    Profile_t profile;
    cJSON    *json;
} ChargingEntry_t;

static const Config_t *chargingConfig;

static ChargingEntry_t entries[CHARGING_MAX_PROFILES];
static uint32_t entryCount;
static int64_t transactionStart;        /* UTC. 0: no transaction */
static bool isSuspended;

static Process_t limitProcess;
static int32_t requestedLimit = CHARGING_UNKNOWN_LIMIT;     /* W */
static int32_t appliedLimit = CHARGING_UNKNOWN_LIMIT;
static int64_t nextAttemptAt;

static void Charging_Load(void);
static void Charging_Save(void);
static void Charging_Remove(uint32_t index);
static void Charging_ApplyLimit(void);
static double Charging_GetLimit(int64_t utc, int64_t reference);
static bool Charging_GetPurposeLimit(ProfilePurpose_t purpose, int64_t utc, int64_t reference, double *limit);
static int64_t Charging_GetNextChange(int64_t utc, int64_t reference);
static double Charging_ToWatts(const Profile_t *profile, const ProfilePeriod_t *period);
static double Charging_ToAmperes(double watts);
static double Charging_RoundDown(double value);
static bool Charging_IsMatch(const ChargingEntry_t *entry, const ChargingFilter_t *filter);

/* ------------------------------------------------------------- Interface */

void Charging_Initialize(const Config_t *config)
{
    chargingConfig = config;

    if (Charging_IsSupported())
    {
        Charging_Load();
    }
}

void Charging_Destroy(void)
{
    Process_Kill(&limitProcess);
    while (entryCount > 0U)
    {
        Charging_Remove(entryCount - 1U);
    }
}

void Charging_Process(void)
{
    if (Charging_IsSupported())
    {
        const ProcessState_t state = Process_Poll(&limitProcess);

        if (state == PROCESS_SUCCEEDED)
        {
            appliedLimit = requestedLimit;
        }
        else if (state == PROCESS_FAILED)
        {
            LOG_ERROR("[CHARGING] The station did not accept the limit");
            Process_Kill(&limitProcess);
            appliedLimit = CHARGING_UNKNOWN_LIMIT;
            nextAttemptAt = Clock_GetSeconds() + CHARGING_RETRY_S;
        }
        else
        {
            /* The script is running, or was never started. */
        }

        if ((state != PROCESS_RUNNING) && (Clock_GetSeconds() >= nextAttemptAt))
        {
            Charging_ApplyLimit();
        }
    }
}

bool Charging_IsSupported(void)
{
    return Config_CanLimitPower(chargingConfig);
}

void Charging_BeginTransaction(bool isNew)
{
    if (isNew || (transactionStart == 0))
    {
        transactionStart = Clock_GetUtc();
        if (entryCount > 0U)
        {
            Charging_Save();
        }
    }
}

void Charging_EndTransaction(void)
{
    const ProfilePurpose_t purpose = PROFILE_TRANSACTION;
    const ChargingFilter_t filter = { NULL, NULL, NULL, &purpose };

    transactionStart = 0;
    isSuspended = false;
    (void)Charging_Clear(&filter);
}

void Charging_Suspend(void)
{
    isSuspended = true;
}

bool Charging_IsSuspended(void)
{
    return appliedLimit == 0;
}

bool Charging_Install(int32_t connectorId, const Profile_t *profile, const cJSON *json)
{
    const int64_t now = Clock_GetUtc();
    uint32_t index = 0U;
    bool isInstalled = false;

    /* The new profile replaces the one with the same id, or with the same place in the stack. */
    while (index < entryCount)
    {
        const ChargingEntry_t *entry = &entries[index];
        const bool isSamePlace = (entry->connectorId == connectorId) &&
                                 (entry->profile.purpose == profile->purpose) &&
                                 (entry->profile.stackLevel == profile->stackLevel);

        if ((entry->profile.id == profile->id) || isSamePlace || (entry->profile.validTo <= now))
        {
            Charging_Remove(index);
        }
        else
        {
            index++;
        }
    }

    if (entryCount < CHARGING_MAX_PROFILES)
    {
        entries[entryCount].connectorId = connectorId;
        entries[entryCount].profile = *profile;
        entries[entryCount].json = cJSON_Duplicate(json, 1);
        entryCount++;
        isInstalled = true;
    }

    /* Nothing was replaced when there is no space, only expired profiles can be gone. */
    Charging_Save();

    return isInstalled;
}

bool Charging_Clear(const ChargingFilter_t *filter)
{
    const uint32_t oldCount = entryCount;
    uint32_t index = 0U;

    while (index < entryCount)
    {
        if (Charging_IsMatch(&entries[index], filter))
        {
            Charging_Remove(index);
        }
        else
        {
            index++;
        }
    }

    if (entryCount != oldCount)
    {
        Charging_Save();
    }

    return entryCount != oldCount;
}

void Charging_AddSchedule(int32_t duration, bool isInAmperes, cJSON *result)
{
    const int64_t start = Clock_GetUtc();
    const int64_t reference = (transactionStart != 0) ? transactionStart : start;
    int64_t end = start + (int64_t)((duration < CHARGING_MAX_DURATION_S) ? duration : CHARGING_MAX_DURATION_S);
    int64_t time = start;
    double previous = -1.0;
    uint32_t count = 0U;
    char text[CLOCK_TEXT_SIZE];
    cJSON *schedule = cJSON_AddObjectToObject(result, "chargingSchedule");
    cJSON *periods = cJSON_AddArrayToObject(schedule, "chargingSchedulePeriod");

    while (time < end)
    {
        const double watts = Charging_GetLimit(time, reference);
        const double limit = isInAmperes ? Charging_ToAmperes(watts) : Charging_RoundDown(watts);

        if ((limit < previous) || (limit > previous))
        {
            if (count >= CHARGING_MAX_RESULT_PERIODS)
            {
                /* The schedule ends here. */
                end = time;
            }
            else
            {
                const int64_t offset = time - start;
                cJSON *period = cJSON_CreateObject();

                (void)cJSON_AddNumberToObject(period, "startPeriod", (double)offset);
                (void)cJSON_AddNumberToObject(period, "limit", limit);
                (void)cJSON_AddNumberToObject(period, "numberPhases", (double)chargingConfig->phaseCount);
                cJSON_AddItemToArray(periods, period);
                previous = limit;
                count++;
            }
        }
        time = Charging_GetNextChange(time, reference);
    }

    end -= start;
    (void)cJSON_AddNumberToObject(schedule, "duration", (double)end);
    (void)cJSON_AddStringToObject(schedule, "chargingRateUnit", isInAmperes ? "A" : "W");
    Clock_Format(start, text, sizeof(text));
    (void)cJSON_AddStringToObject(result, "scheduleStart", text);
}

/* -------------------------------------------------------------- Profiles */

static void Charging_Load(void)
{
    cJSON *file = Storage_Load(CHARGING_FILE);
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(file, "profiles");
    const cJSON *item = (list != NULL) ? list->child : NULL;

    (void)Json_GetTime(file, "transactionStart", &transactionStart);

    while ((item != NULL) && (entryCount < CHARGING_MAX_PROFILES))
    {
        ChargingEntry_t *entry = &entries[entryCount];
        const cJSON *json = cJSON_GetObjectItemCaseSensitive(item, "csChargingProfiles");

        if (Json_GetInteger(item, "connectorId", &entry->connectorId) &&
            (Profile_Parse(json, &entry->profile) == PROFILE_OK))
        {
            entry->json = cJSON_Duplicate(json, 1);
            entryCount++;
        }
        item = item->next;
    }
    cJSON_Delete(file);
}

static void Charging_Save(void)
{
    cJSON *file = cJSON_CreateObject();
    cJSON *list = cJSON_AddArrayToObject(file, "profiles");

    if (transactionStart != 0)
    {
        char text[CLOCK_TEXT_SIZE];

        Clock_Format(transactionStart, text, sizeof(text));
        (void)cJSON_AddStringToObject(file, "transactionStart", text);
    }
    for (uint32_t i = 0U; i < entryCount; i++)
    {
        cJSON *item = cJSON_CreateObject();

        (void)cJSON_AddNumberToObject(item, "connectorId", (double)entries[i].connectorId);
        cJSON_AddItemReferenceToObject(item, "csChargingProfiles", entries[i].json);
        cJSON_AddItemToArray(list, item);
    }

    (void)Storage_Save(CHARGING_FILE, file);
    cJSON_Delete(file);
}

static void Charging_Remove(uint32_t index)
{
    cJSON_Delete(entries[index].json);
    entryCount--;
    (void)memmove(&entries[index], &entries[index + 1U], (entryCount - index) * sizeof(entries[0]));
}

static bool Charging_IsMatch(const ChargingEntry_t *entry, const ChargingFilter_t *filter)
{
    bool isMatch;

    if (filter->id != NULL)
    {
        isMatch = (entry->profile.id == *filter->id);
    }
    else
    {
        isMatch = ((filter->connectorId == NULL) || (entry->connectorId == *filter->connectorId)) &&
                  ((filter->stackLevel == NULL) || (entry->profile.stackLevel == *filter->stackLevel)) &&
                  ((filter->purpose == NULL) || (entry->profile.purpose == *filter->purpose));
    }

    return isMatch;
}

/* ----------------------------------------------------------------- Limit */

static void Charging_ApplyLimit(void)
{
    const int64_t now = Clock_GetUtc();
    const double watts = Charging_GetLimit(now, (transactionStart != 0) ? transactionStart : now);
    const int32_t limit = (int32_t)(watts + CHARGING_ROUNDING);

    if (limit != appliedLimit)
    {
        requestedLimit = limit;
        (void)Station_StartLimit(&limitProcess, limit, (int32_t)Charging_ToAmperes((double)limit));
    }
}

/*
 * The lowest value of the station, of the ChargePointMaxProfile and of the TxProfile. Without a
 * TxProfile the TxDefaultProfile applies, also before the start of a transaction, so that the
 * transaction begins with the right limit.
 */
static double Charging_GetLimit(int64_t utc, int64_t reference)
{
    double lowest = (double)chargingConfig->maxPower;
    double limit = 0.0;

    if (Charging_GetPurposeLimit(PROFILE_STATION_MAXIMUM, utc, reference, &limit) && (limit < lowest))
    {
        lowest = limit;
    }
    if ((Charging_GetPurposeLimit(PROFILE_TRANSACTION, utc, reference, &limit) ||
         Charging_GetPurposeLimit(PROFILE_DEFAULT, utc, reference, &limit)) && (limit < lowest))
    {
        lowest = limit;
    }

    return isSuspended ? 0.0 : lowest;
}

/*
 * The profile with the highest stack level that has a limit for this time. On the same level, a
 * profile of the connector replaces the one of the station.
 */
static bool Charging_GetPurposeLimit(ProfilePurpose_t purpose, int64_t utc, int64_t reference, double *limit)
{
    const ChargingEntry_t *best = NULL;

    for (uint32_t i = 0U; i < entryCount; i++)
    {
        const ChargingEntry_t *entry = &entries[i];
        const ProfilePeriod_t *period = Profile_GetPeriod(&entry->profile, utc, reference);
        const bool isBetter = (best == NULL) || (entry->profile.stackLevel > best->profile.stackLevel) ||
                              ((entry->profile.stackLevel == best->profile.stackLevel) &&
                               (entry->connectorId > best->connectorId));

        if ((entry->profile.purpose == purpose) && (period != NULL) && isBetter)
        {
            best = entry;
            *limit = Charging_ToWatts(&entry->profile, period);
        }
    }

    return best != NULL;
}

static int64_t Charging_GetNextChange(int64_t utc, int64_t reference)
{
    int64_t next = INT64_MAX;

    for (uint32_t i = 0U; i < entryCount; i++)
    {
        const int64_t candidate = Profile_GetNextChange(&entries[i].profile, utc, reference);

        next = (candidate < next) ? candidate : next;
    }

    return next;
}

/* OCPP 1.6 errata 3.34: a limit in amperes applies to the phases that the station really has. */
static double Charging_ToWatts(const Profile_t *profile, const ProfilePeriod_t *period)
{
    double watts = period->limit;

    if (profile->isInAmperes)
    {
        const int32_t phaseCount = (period->phaseCount < chargingConfig->phaseCount) ? period->phaseCount
                                                                                     : chargingConfig->phaseCount;

        watts = period->limit * CHARGING_LINE_VOLTAGE * (double)phaseCount;
    }

    return watts;
}

static double Charging_ToAmperes(double watts)
{
    return Charging_RoundDown(watts / (CHARGING_LINE_VOLTAGE * (double)chargingConfig->phaseCount));
}

/* Limits have one digit after the decimal point in OCPP. */
static double Charging_RoundDown(double value)
{
    return floor((value * 10.0) + CHARGING_ROUNDING) / 10.0;
}
