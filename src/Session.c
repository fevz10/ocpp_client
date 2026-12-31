#include "Session.h"

#include <stdbool.h>
#include <stdint.h>

#include "Clock.h"
#include "Evse.h"
#include "Ocpp.h"
#include "Storage.h"

/* Meter values are sent quickly at the start of a session and once a minute later. */
#define SESSION_FAST_METER_COUNT        6U
#define SESSION_FAST_METER_INTERVAL_S   10
#define SESSION_SLOW_METER_INTERVAL_S   60

/* Time to plug in after a remote start. The tests use a shorter time. */
#ifndef SESSION_PLUG_TIMEOUT_S
#define SESSION_PLUG_TIMEOUT_S          120
#endif

typedef enum
{
    SESSION_STARTUP,
    SESSION_WAIT_PLUG,
    SESSION_WAIT_CHARGING,
    SESSION_CHARGING,
    SESSION_WAIT_UNPLUG
} SessionState_t;

static SessionState_t sessionState = SESSION_STARTUP;
static bool isWaitingForRemotePlug;
static int64_t plugDeadline;
static uint32_t meterCount;
static int64_t nextMeterAt;

static SessionState_t Session_Startup(const EvseData_t *data);
static SessionState_t Session_WaitPlug(const EvseData_t *data);
static SessionState_t Session_WaitCharging(const EvseData_t *data);
static SessionState_t Session_Charging(const EvseData_t *data);
static SessionState_t Session_WaitUnplug(const EvseData_t *data);
static void Session_StartMeter(void);
static void Session_ProcessMeter(const EvseData_t *data);

void Session_Process(void)
{
    EvseData_t data;

    Evse_GetData(&data);

    switch (sessionState)
    {
        case SESSION_STARTUP:
            sessionState = Session_Startup(&data);
            break;
        case SESSION_WAIT_PLUG:
            sessionState = Session_WaitPlug(&data);
            break;
        case SESSION_WAIT_CHARGING:
            sessionState = Session_WaitCharging(&data);
            break;
        case SESSION_CHARGING:
            sessionState = Session_Charging(&data);
            break;
        case SESSION_WAIT_UNPLUG:
            sessionState = Session_WaitUnplug(&data);
            break;
        default:
            sessionState = SESSION_STARTUP;
            break;
    }
}

/* Continues or closes the session that was open when the client stopped. */
static SessionState_t Session_Startup(const EvseData_t *data)
{
    SessionState_t next = SESSION_STARTUP;

    if (Ocpp_IsAccepted() && data->isValid)
    {
        const int32_t transactionId = Storage_LoadTransactionId();

        Ocpp_RestoreTransaction(transactionId);

        if (data->chargeState == EVSE_STATE_CHARGING)
        {
            if (transactionId != 0)
            {
                Ocpp_QueueStatus("Charging", data->sessionResult);
                Session_StartMeter();
                next = SESSION_CHARGING;
            }
            else
            {
                next = SESSION_WAIT_CHARGING;
            }
        }
        else
        {
            if (transactionId != 0)
            {
                Ocpp_QueueStopTransaction(data->energy);
            }
            if (data->plugState == EVSE_PLUG_DISCONNECTED)
            {
                Ocpp_QueueStatus("Available", data->sessionResult);
            }
            next = SESSION_WAIT_PLUG;
        }
    }

    return next;
}

static SessionState_t Session_WaitPlug(const EvseData_t *data)
{
    SessionState_t next = SESSION_WAIT_PLUG;

    if (Evse_IsPlugged(data))
    {
        Ocpp_QueueStatus(Evse_IsPreparing(data) ? "Preparing" : "Finishing", data->sessionResult);
        next = SESSION_WAIT_CHARGING;
    }
    else if (Ocpp_TakeRemoteStart())
    {
        isWaitingForRemotePlug = true;
        plugDeadline = Clock_GetSeconds() + SESSION_PLUG_TIMEOUT_S;
        next = SESSION_WAIT_CHARGING;
    }
    else
    {
        /* Nobody uses the station. */
    }

    return next;
}

static SessionState_t Session_WaitCharging(const EvseData_t *data)
{
    SessionState_t next = SESSION_WAIT_CHARGING;

    if (data->chargeState == EVSE_STATE_CHARGING)
    {
        Ocpp_QueueStatus("Charging", data->sessionResult);
        Ocpp_QueueStartTransaction();
        Session_StartMeter();
        isWaitingForRemotePlug = false;
        next = SESSION_CHARGING;
    }
    else if (Evse_IsPlugged(data))
    {
        isWaitingForRemotePlug = false;
    }
    else if ((!isWaitingForRemotePlug) || (Clock_GetSeconds() >= plugDeadline))
    {
        /* Removed before charging started, or never plugged in. The next driver must not
           charge on the tag of a remote start. */
        isWaitingForRemotePlug = false;
        Ocpp_ClearRemoteStart();
        Ocpp_QueueStatus("Available", data->sessionResult);
        next = SESSION_WAIT_PLUG;
    }
    else
    {
        /* Started by the server, the driver has not plugged in yet. */
    }

    return next;
}

static SessionState_t Session_Charging(const EvseData_t *data)
{
    SessionState_t next = SESSION_CHARGING;

    if (data->chargeState == EVSE_STATE_CHARGING)
    {
        Session_ProcessMeter(data);
    }
    else
    {
        Ocpp_QueueStatus("Finishing", data->sessionResult);
        Ocpp_QueueStopTransaction(data->energy);
        next = SESSION_WAIT_UNPLUG;
    }

    return next;
}

static SessionState_t Session_WaitUnplug(const EvseData_t *data)
{
    SessionState_t next = SESSION_WAIT_UNPLUG;

    if (!Evse_IsPlugged(data))
    {
        Ocpp_QueueStatus("Available", data->sessionResult);
        next = SESSION_WAIT_PLUG;
    }

    return next;
}

static void Session_StartMeter(void)
{
    meterCount = 0U;
    nextMeterAt = 0;
}

static void Session_ProcessMeter(const EvseData_t *data)
{
    const int64_t now = Clock_GetSeconds();

    if (now >= nextMeterAt)
    {
        Ocpp_QueueMeterValues(data);

        if (meterCount < SESSION_FAST_METER_COUNT)
        {
            meterCount++;
            nextMeterAt = now + SESSION_FAST_METER_INTERVAL_S;
        }
        else
        {
            nextMeterAt = now + SESSION_SLOW_METER_INTERVAL_S;
        }
    }
}
