#include "Session.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "Auth.h"
#include "Charging.h"
#include "Clock.h"
#include "Connector.h"
#include "Evse.h"
#include "Hmi.h"
#include "Json.h"
#include "Log.h"
#include "Meter.h"
#include "Ocpp.h"
#include "Payload.h"
#include "Settings.h"

#define SESSION_CONNECTOR_ID    1
#define SESSION_STATION_ID      0

/* The HMI may miss a command while it changes its page. */
#define SESSION_STOP_RETRY_S    10

typedef enum
{
    SESSION_STARTUP,
    SESSION_WAIT_PLUG,
    SESSION_WAIT_CHARGING,
    SESSION_CHARGING,
    SESSION_WAIT_UNPLUG
} SessionState_t;

typedef enum
{
    TAG_NONE,           /* The default tag of the configuration is used */
    TAG_CHECKING,
    TAG_ACCEPTED,
    TAG_REFUSED
} TagState_t;

static const Config_t *sessionConfig;
static SessionState_t sessionState = SESSION_STARTUP;
static const char *pluggedStatus = "Preparing";

static TagState_t tagState;
static char tag[CONFIG_ID_TAG_SIZE];
static char parentTag[CONFIG_ID_TAG_SIZE];     /* Empty: not known */
static bool isRemoteTag;
static int64_t tagDeadline;
static bool isWaitingForPlug;

static const char *stopReason;          /* NULL: nobody asked for a stop */
static int64_t nextStopAt;

static const char *stationStatus;       /* The last reported ones. NULL: not reported yet */
static const char *connectorStatus;

static SessionState_t Session_Startup(const EvseData_t *data);
static SessionState_t Session_WaitPlug(const EvseData_t *data);
static SessionState_t Session_WaitCharging(const EvseData_t *data);
static SessionState_t Session_Charging(const EvseData_t *data);
static SessionState_t Session_WaitUnplug(const EvseData_t *data);

static void Session_Begin(const EvseData_t *data);
static void Session_End(const EvseData_t *data, const char *reason);
static void Session_ReadCard(void);
static void Session_SetTag(const char *idTag, TagState_t state, bool isRemote);
static void Session_ClearTag(void);
static bool Session_StartRemote(void);
static const char *Session_GetStatus(void);
static void Session_GetFullStatus(int32_t connectorId, const EvseData_t *data, PayloadStatus_t *status);
static void Session_PublishStatus(const EvseData_t *data);

/* ------------------------------------------------------------- Interface */

void Session_Initialize(const Config_t *config)
{
    sessionConfig = config;
}

void Session_Destroy(void)
{
    Meter_Destroy();
}

void Session_Process(void)
{
    EvseData_t data;

    Evse_GetData(&data);

    if (sessionConfig->useCardId)
    {
        Session_ReadCard();
    }

    switch (sessionState)
    {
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
        case SESSION_STARTUP:
        default:
            sessionState = Session_Startup(&data);
            break;
    }

    if (sessionState != SESSION_CHARGING)
    {
        Connector_Process();
    }
    if (data.isValid)
    {
        Meter_Process(&data, sessionState == SESSION_CHARGING);
    }
    Session_PublishStatus(&data);
    Hmi_PublishStatus(Session_GetStatus(), Ocpp_IsOnline());
}

bool Session_IsCharging(void)
{
    return sessionState == SESSION_CHARGING;
}

bool Session_IsFree(void)
{
    return sessionState == SESSION_WAIT_PLUG;
}

bool Session_RemoteStart(const char *idTag)
{
    bool isPossible;
    EvseData_t data;

    Evse_GetData(&data);
    isPossible = Ocpp_IsAccepted() && Connector_IsAvailable() && (sessionState == SESSION_WAIT_PLUG) &&
                 (data.plugState == EVSE_PLUG_DISCONNECTED) &&
                 (data.chargeState != EVSE_STATE_REMOTE_BUSY) && (data.chargeState != EVSE_STATE_CHARGING);

    if (isPossible)
    {
        const bool isAllowed = Connector_IsAllowed(idTag, "");

        if ((!isAllowed) && (!Connector_IsParentNeeded()))
        {
            LOG_ERROR("[SESSION] The connector is reserved for another tag");
            isPossible = false;
        }
        else if ((!isAllowed) || Settings_GetBool(SETTING_AUTHORIZE_REMOTE_TX_REQUESTS))
        {
            /* Continues in Session_OnAuthorized(). */
            Session_SetTag(idTag, TAG_CHECKING, true);
            Auth_Begin(tag);
        }
        else
        {
            Session_SetTag(idTag, TAG_ACCEPTED, true);
            isPossible = Session_StartRemote();
        }
    }

    return isPossible;
}

bool Session_RemoteStop(int32_t transactionId)
{
    int32_t currentId = 0;
    bool isStopping = Session_IsCharging() && Ocpp_GetTransactionId(&currentId) && (currentId == transactionId);

    isStopping = isStopping && Hmi_Send(HMI_REMOTE_STOP);

    if (isStopping)
    {
        stopReason = "Remote";
        nextStopAt = Clock_GetSeconds() + SESSION_STOP_RETRY_S;
    }

    return isStopping;
}

void Session_RequestStop(const char *reason)
{
    if (Session_IsCharging())
    {
        LOG_INFO("[SESSION] Stopping, reason: %s", reason);
        stopReason = reason;
        nextStopAt = 0;
    }
}

void Session_OnAccepted(void)
{
    /* OCPP 1.6 errata 3.22: report the status of the station and of the connector. */
    stationStatus = NULL;
    connectorStatus = NULL;
}

void Session_OnAuthorized(const char *idTag, const cJSON *idTagInfo, bool isAccepted)
{
    const char *parent = Json_GetString(idTagInfo, "parentIdTag");

    if ((tagState != TAG_CHECKING) || (strcmp(idTag, tag) != 0))
    {
        LOG_INFO("[SESSION] The authorization came too late");
    }
    else if (isAccepted && Connector_IsAllowed(tag, (parent != NULL) ? parent : ""))
    {
        tagState = TAG_ACCEPTED;
        (void)snprintf(parentTag, sizeof(parentTag), "%s", (parent != NULL) ? parent : "");

        if (sessionState == SESSION_CHARGING)
        {
            /* The charging began before the answer. */
            (void)Connector_UseReservation();
        }
        else
        {
            /* The HMI starts the charging, or waits for the cable. It does the same for a card. */
            const bool isPlugged = (sessionState != SESSION_WAIT_PLUG);
            const bool isStarting = Hmi_Send(HMI_REMOTE_START);

            if (isPlugged)
            {
                /* The state stays the same. */
            }
            else if (isStarting || (!isRemoteTag))
            {
                isWaitingForPlug = true;
                sessionState = SESSION_WAIT_CHARGING;
            }
            else
            {
                Session_ClearTag();
            }
        }
    }
    else
    {
        LOG_ERROR("[SESSION] The tag is refused, or the connector is reserved for another one");
        tagState = TAG_REFUSED;
        if (!isRemoteTag)
        {
            (void)Hmi_Send(HMI_CARD_REFUSED);
        }
        Session_RequestStop("DeAuthorized");
    }
}

void Session_OnStartRefused(void)
{
    if (Settings_GetBool(SETTING_STOP_TRANSACTION_ON_INVALID_ID))
    {
        Session_RequestStop("DeAuthorized");
    }
    else
    {
        LOG_ERROR("[SESSION] The server refuses the tag, the transaction continues without energy if possible");
        Charging_Suspend();
    }
}

void Session_ReportListConflict(void)
{
    const PayloadStatus_t status =
    {
        SESSION_STATION_ID, Connector_IsAvailable() ? "Available" : "Unavailable", "LocalListConflict", NULL
    };

    Ocpp_QueueStatus(&status);
}

bool Session_TriggerStatus(int32_t connectorId)
{
    const bool isKnown = (connectorId == SESSION_STATION_ID) || (sessionState != SESSION_STARTUP);

    if (isKnown)
    {
        PayloadStatus_t status;
        EvseData_t data;

        Evse_GetData(&data);
        Session_GetFullStatus(connectorId, &data, &status);
        Ocpp_Trigger(OCPP_ACTION_STATUS, Payload_CreateStatus(&status));
    }

    return isKnown;
}

bool Session_TriggerMeterValues(void)
{
    EvseData_t data;

    Evse_GetData(&data);

    return data.isValid && Meter_Trigger(&data);
}

/* ---------------------------------------------------------------- States */

/* Continues or closes the session that was open when the client stopped. */
static SessionState_t Session_Startup(const EvseData_t *data)
{
    SessionState_t next = SESSION_STARTUP;

    if (data->isValid)
    {
        if (data->chargeState != EVSE_STATE_CHARGING)
        {
            if (Ocpp_HasOpenTransaction())
            {
                Ocpp_QueueStop(data->energy, "Reboot", NULL);
            }
            Charging_EndTransaction();
            next = SESSION_WAIT_PLUG;
        }
        else if (Ocpp_HasOpenTransaction())
        {
            Meter_Begin(data, false);
            Charging_BeginTransaction(false);
            next = SESSION_CHARGING;
        }
        else
        {
            next = SESSION_WAIT_CHARGING;
        }
    }

    return next;
}

static SessionState_t Session_WaitPlug(const EvseData_t *data)
{
    SessionState_t next = SESSION_WAIT_PLUG;

    if (Evse_IsPlugged(data))
    {
        pluggedStatus = "Finishing";
        next = Session_WaitCharging(data);
    }
    else if ((tagState != TAG_NONE) && (Clock_GetSeconds() >= tagDeadline))
    {
        Session_ClearTag();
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
        Session_Begin(data);
        next = SESSION_CHARGING;
    }
    else if (Evse_IsPlugged(data))
    {
        isWaitingForPlug = false;
        if (Evse_IsPreparing(data) || (tagState == TAG_ACCEPTED))
        {
            pluggedStatus = "Preparing";
        }
    }
    else if ((!isWaitingForPlug) || (Clock_GetSeconds() >= tagDeadline))
    {
        if (isWaitingForPlug)
        {
            /* The HMI forgets the start as well. */
            (void)Hmi_Send(HMI_REMOTE_STOP);
        }
        /* Removed before charging started, or never plugged in. The next driver must not
           charge on the tag of this one. */
        Session_ClearTag();
        next = SESSION_WAIT_PLUG;
    }
    else
    {
        /* The driver has not plugged in yet. */
    }

    return next;
}

static SessionState_t Session_Charging(const EvseData_t *data)
{
    SessionState_t next = SESSION_CHARGING;

    if (data->chargeState != EVSE_STATE_CHARGING)
    {
        const char *evseReason = Evse_IsPlugged(data) ? Evse_GetStopReason(data->sessionResult) : "EVDisconnected";

        Session_End(data, (stopReason != NULL) ? stopReason : evseReason);
        next = SESSION_WAIT_UNPLUG;
    }
    else if ((stopReason != NULL) && (Clock_GetSeconds() >= nextStopAt))
    {
        (void)Hmi_Send(HMI_REMOTE_STOP);
        nextStopAt = Clock_GetSeconds() + SESSION_STOP_RETRY_S;
    }
    else
    {
        /* The meter values are sent by Meter_Process(). */
    }

    return next;
}

static SessionState_t Session_WaitUnplug(const EvseData_t *data)
{
    return Evse_IsPlugged(data) ? SESSION_WAIT_UNPLUG : SESSION_WAIT_PLUG;
}

/* ----------------------------------------------------------- Transaction */

static void Session_Begin(const EvseData_t *data)
{
    const char *idTag = (tagState == TAG_NONE) ? sessionConfig->idTag : tag;
    const bool isAllowed = Connector_IsAllowed(idTag, parentTag);
    int32_t reservationId = PAYLOAD_NO_RESERVATION;

    stopReason = NULL;
    isWaitingForPlug = false;
    if (isAllowed && (tagState != TAG_REFUSED))
    {
        reservationId = Connector_UseReservation();
    }
    Ocpp_QueueStart(idTag, reservationId);
    Meter_Begin(data, true);
    Charging_BeginTransaction(true);

    /* The charge controller has started without asking, so the only way out is to stop it. */
    if ((tagState == TAG_REFUSED) || ((!isAllowed) && (tagState != TAG_CHECKING)))
    {
        stopReason = "DeAuthorized";
    }
    else if (!Connector_IsAvailable())
    {
        stopReason = "Other";
    }
    else
    {
        /* The session is allowed, or the server has not answered yet. */
    }
    nextStopAt = 0;
}

static void Session_End(const EvseData_t *data, const char *reason)
{
    Ocpp_QueueStop(data->energy, reason, Meter_End(data));
    stopReason = NULL;
    Session_ClearTag();
}

/* ------------------------------------------------------------------ Tags */

static void Session_ReadCard(void)
{
    char card[EVSE_TAG_SIZE];

    if (!Evse_TakeTag(card))
    {
        /* Nobody uses the reader. */
    }
    else if (sessionState == SESSION_CHARGING)
    {
        /* Only the card that started the transaction can stop it. */
        if ((tagState == TAG_ACCEPTED) && Json_IsSameText(card, tag))
        {
            Session_RequestStop("Local");
        }
        else
        {
            (void)Hmi_Send(HMI_CARD_REFUSED);
        }
    }
    else if ((sessionState != SESSION_WAIT_PLUG) && (sessionState != SESSION_WAIT_CHARGING))
    {
        /* The last session is not over yet. */
    }
    else if (!Connector_IsAvailable())
    {
        (void)Hmi_Send(HMI_CARD_REFUSED);
    }
    else
    {
        Session_SetTag(card, TAG_CHECKING, false);
        Auth_Begin(tag);
    }
}

static void Session_SetTag(const char *idTag, TagState_t state, bool isRemote)
{
    /* The profile of an earlier remote start does not belong to this tag. */
    Charging_EndTransaction();
    (void)snprintf(tag, sizeof(tag), "%s", idTag);
    parentTag[0] = '\0';
    tagState = state;
    isRemoteTag = isRemote;
    tagDeadline = Clock_GetSeconds() + Settings_GetInteger(SETTING_CONNECTION_TIME_OUT);
}

static void Session_ClearTag(void)
{
    Charging_EndTransaction();
    tagState = TAG_NONE;
    parentTag[0] = '\0';
    isWaitingForPlug = false;
}

/* The HMI shows the driver what to do and starts the charge controller. */
static bool Session_StartRemote(void)
{
    const bool isStarting = Hmi_Send(HMI_REMOTE_START);

    if (isStarting)
    {
        isWaitingForPlug = true;
        sessionState = SESSION_WAIT_CHARGING;
    }
    else
    {
        Session_ClearTag();
    }

    return isStarting;
}

/* ---------------------------------------------------------------- Status */

static const char *Session_GetStatus(void)
{
    const char *status;

    switch (sessionState)
    {
        case SESSION_WAIT_CHARGING:
            status = isWaitingForPlug ? "Preparing" : pluggedStatus;
            break;
        case SESSION_CHARGING:
            status = Charging_IsSuspended() ? "SuspendedEVSE" : "Charging";
            break;
        case SESSION_WAIT_UNPLUG:
            status = "Finishing";
            break;
        case SESSION_WAIT_PLUG:
        case SESSION_STARTUP:
        default:
            status = Connector_IsReserved() ? "Reserved" : "Available";
            break;
    }

    return ((sessionState == SESSION_CHARGING) || Connector_IsAvailable()) ? status : "Unavailable";
}

static void Session_GetFullStatus(int32_t connectorId, const EvseData_t *data, PayloadStatus_t *status)
{
    status->connectorId = connectorId;

    if (connectorId == SESSION_STATION_ID)
    {
        status->status = Connector_IsAvailable() ? "Available" : "Unavailable";
        status->errorCode = "NoError";
        status->errorDetail = NULL;
    }
    else
    {
        status->status = Session_GetStatus();
        status->errorCode = Evse_GetErrorCode(data->sessionResult);
        status->errorDetail = Evse_GetErrorDetail(data->sessionResult);
    }
}

/* Reports the status when it has changed. */
static void Session_PublishStatus(const EvseData_t *data)
{
    if (Ocpp_IsAccepted())
    {
        PayloadStatus_t status;

        Session_GetFullStatus(SESSION_STATION_ID, data, &status);
        if ((stationStatus == NULL) || (strcmp(stationStatus, status.status) != 0))
        {
            stationStatus = status.status;
            Ocpp_QueueStatus(&status);
        }

        Session_GetFullStatus(SESSION_CONNECTOR_ID, data, &status);
        if ((sessionState != SESSION_STARTUP) &&
            ((connectorStatus == NULL) || (strcmp(connectorStatus, status.status) != 0)))
        {
            connectorStatus = status.status;
            Ocpp_QueueStatus(&status);
        }
    }
}
