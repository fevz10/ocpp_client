#include "Evse.h"

#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "Clock.h"

/* The reader repeats the id while the card is held in front of it. */
#define EVSE_TAG_REPEAT_S   5

typedef struct
{
    const char *code;       /* OCPP 1.6 ChargePointErrorCode */
    const char *detail;     /* Sent as vendorErrorCode */
    const char *reason;     /* Reason of StopTransaction. NULL: ended normally by the driver */
} EvseResult_t;

/* Indexed by the session result of CAN message 0x600. */
static const EvseResult_t evseResults[] =
{
    { "NoError",              "No Result", NULL },
    { "OtherError",           "EV Terminated Session", "Other" },
    { "OtherError",           "EV is not Ready", "Other" },
    { "NoError",              "EV stops the charge with CP", "Other" },
    { "NoError",              "Evse stopped by button", NULL },
    { "NoError",              "Evse stopped by emergency", "EmergencyStop" },
    { "EVCommunicationError", "CP State Fault", "Other" },
    { "EVCommunicationError", "Event Timeout", "Other" },
    { "GroundFailure",        "Isolation Fault", "Other" },
    { "OverCurrentFailure",   "Over Current Fault", "Other" },
    { "OverVoltage",          "Over Voltage Fault", "Other" },
    { "InternalError",        "Hardware Fault(Check power modules)", "Other" },
    { "EVCommunicationError", "PLC Communication Fault", "Other" }
};

static pthread_mutex_t evseMutex = PTHREAD_MUTEX_INITIALIZER;
static EvseData_t evseData;
static char evseTag[EVSE_TAG_SIZE];
static bool hasNewTag;
static int64_t lastTagAt;

static const EvseResult_t *Evse_FindResult(uint8_t sessionResult);

void Evse_GetData(EvseData_t *data)
{
    (void)pthread_mutex_lock(&evseMutex);
    *data = evseData;
    (void)pthread_mutex_unlock(&evseMutex);
}

void Evse_SetData(const EvseData_t *data)
{
    (void)pthread_mutex_lock(&evseMutex);
    evseData = *data;
    (void)pthread_mutex_unlock(&evseMutex);
}

void Evse_PresentTag(const char *tag)
{
    const int64_t now = Clock_GetSeconds();

    (void)pthread_mutex_lock(&evseMutex);

    if ((strcmp(tag, evseTag) != 0) || ((now - lastTagAt) > EVSE_TAG_REPEAT_S))
    {
        (void)snprintf(evseTag, sizeof(evseTag), "%s", tag);
        hasNewTag = true;
    }
    lastTagAt = now;

    (void)pthread_mutex_unlock(&evseMutex);
}

bool Evse_TakeTag(char tag[EVSE_TAG_SIZE])
{
    bool isTaken;

    (void)pthread_mutex_lock(&evseMutex);
    isTaken = hasNewTag;
    hasNewTag = false;
    (void)memcpy(tag, evseTag, sizeof(evseTag));
    (void)pthread_mutex_unlock(&evseMutex);

    return isTaken;
}

bool Evse_IsPlugged(const EvseData_t *data)
{
    return (data->plugState == EVSE_PLUG_CONNECTED) || (data->plugState == EVSE_PLUG_READY);
}

bool Evse_IsPreparing(const EvseData_t *data)
{
    return (data->chargeState >= EVSE_STATE_PREPARING_FIRST) && (data->chargeState < EVSE_STATE_CHARGING);
}

const char *Evse_GetErrorCode(uint8_t sessionResult)
{
    return Evse_FindResult(sessionResult)->code;
}

const char *Evse_GetErrorDetail(uint8_t sessionResult)
{
    return Evse_FindResult(sessionResult)->detail;
}

const char *Evse_GetStopReason(uint8_t sessionResult)
{
    return Evse_FindResult(sessionResult)->reason;
}

static const EvseResult_t *Evse_FindResult(uint8_t sessionResult)
{
    const size_t count = sizeof(evseResults) / sizeof(evseResults[0]);
    const size_t index = ((size_t)sessionResult < count) ? (size_t)sessionResult : 0U;

    return &evseResults[index];
}
