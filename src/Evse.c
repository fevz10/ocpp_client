#include "Evse.h"

#include <pthread.h>
#include <stddef.h>

typedef struct
{
    const char *code;       /* OCPP 1.6 ChargePointErrorCode */
    const char *detail;     /* Sent as vendorErrorCode */
} EvseResult_t;

/* Indexed by the session result of CAN message 0x600. */
static const EvseResult_t evseResults[] =
{
    { "NoError",              "No Result" },
    { "OtherError",           "EV Terminated Session" },
    { "OtherError",           "EV is not Ready" },
    { "NoError",              "EV stops the charge with CP" },
    { "NoError",              "Evse stopped by button" },
    { "NoError",              "Evse stopped by emergency" },
    { "EVCommunicationError", "CP State Fault" },
    { "EVCommunicationError", "Event Timeout" },
    { "GroundFailure",        "Isolation Fault" },
    { "OverCurrentFailure",   "Over Current Fault" },
    { "OverVoltage",          "Over Voltage Fault" },
    { "InternalError",        "Hardware Fault(Check power modules)" },
    { "EVCommunicationError", "PLC Communication Fault" }
};

static pthread_mutex_t evseMutex = PTHREAD_MUTEX_INITIALIZER;
static EvseData_t evseData;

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

static const EvseResult_t *Evse_FindResult(uint8_t sessionResult)
{
    const size_t count = sizeof(evseResults) / sizeof(evseResults[0]);
    const size_t index = ((size_t)sessionResult < count) ? (size_t)sessionResult : 0U;

    return &evseResults[index];
}
