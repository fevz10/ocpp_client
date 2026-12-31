#ifndef PROFILE_H
#define PROFILE_H

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"

/* Also reported by GetConfiguration, see src/Settings.c. */
#define PROFILE_MAX_PERIODS     24U
#define PROFILE_MAX_STACK_LEVEL 10

#define PROFILE_NO_TRANSACTION  0

typedef enum
{
    PROFILE_STATION_MAXIMUM,    /* ChargePointMaxProfile */
    PROFILE_DEFAULT,            /* TxDefaultProfile */
    PROFILE_TRANSACTION         /* TxProfile */
} ProfilePurpose_t;

typedef struct
{
    int32_t start;              /* s, from the start of the schedule */
    double  limit;              /* W, or A for each phase */
    int32_t phaseCount;
} ProfilePeriod_t;

/* A ChargingProfile of OCPP 1.6, chapter 7.8. */
typedef struct
{
    int32_t          id;
    int32_t          transactionId;     /* PROFILE_NO_TRANSACTION: not given */
    int32_t          stackLevel;
    ProfilePurpose_t purpose;
    int64_t          validFrom;         /* UTC */
    int64_t          validTo;
    bool             isRelative;        /* To the start of the transaction */
    int64_t          start;             /* UTC. Only when it is not relative */
    int32_t          recurrence;        /* s. 0: does not repeat */
    int32_t          duration;          /* s */
    bool             isInAmperes;
    uint32_t         periodCount;
    ProfilePeriod_t  periods[PROFILE_MAX_PERIODS];
} Profile_t;

typedef enum
{
    PROFILE_OK,
    PROFILE_INVALID,            /* A value is not allowed by OCPP */
    PROFILE_TOO_LARGE           /* Too many periods or a too high stack level for this client */
} ProfileResult_t;

ProfileResult_t Profile_Parse(const cJSON *json, Profile_t *profile);

/* Returns false for an unknown name. */
bool Profile_ParsePurpose(const char *name, ProfilePurpose_t *purpose);

/*
 * The period that applies at the given time, or NULL when the profile sets no limit then. Relative
 * profiles count from the reference, which is the start of the transaction.
 */
const ProfilePeriod_t *Profile_GetPeriod(const Profile_t *profile, int64_t utc, int64_t reference);

/* The next time after utc when another period can apply, or INT64_MAX. */
int64_t Profile_GetNextChange(const Profile_t *profile, int64_t utc, int64_t reference);

#endif /* PROFILE_H */
