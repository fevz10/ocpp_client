#ifndef CHARGING_H
#define CHARGING_H

#include <stdbool.h>
#include <stdint.h>

#include "Config.h"
#include "Profile.h"
#include "cJSON.h"

/*
 * Smart charging (OCPP 1.6, chapter 3.13): keeps the charging profiles, calculates the limit that
 * applies now and passes it to the station script. The profiles survive a restart.
 */
void Charging_Initialize(const Config_t *config);
void Charging_Destroy(void);
void Charging_Process(void);

/* Needs the station script and Max_Power_W in the configuration. */
bool Charging_IsSupported(void);

/* A transaction starts, or continues after a restart of the client. */
void Charging_BeginTransaction(bool isNew);
/* Forgets the profiles of the transaction, or of a remote start that nobody used. */
void Charging_EndTransaction(void);
/* Delivers no energy until the end of the transaction. */
void Charging_Suspend(void);
/* The station has been told to deliver no energy. */
bool Charging_IsSuspended(void);

/* The profile is the parsed form of the JSON object. Returns false when there is no space left. */
bool Charging_Install(int32_t connectorId, const Profile_t *profile, const cJSON *json);

/* Selects the profiles to clear. NULL: every value matches. */
typedef struct
{
    const int32_t          *id;             /* The others are ignored when it is given */
    const int32_t          *connectorId;
    const int32_t          *stackLevel;
    const ProfilePurpose_t *purpose;
} ChargingFilter_t;

/* Returns false when no profile matches. */
bool Charging_Clear(const ChargingFilter_t *filter);

/* Adds chargingSchedule and scheduleStart of GetCompositeSchedule.conf. */
void Charging_AddSchedule(int32_t duration, bool isInAmperes, cJSON *result);

#endif /* CHARGING_H */
