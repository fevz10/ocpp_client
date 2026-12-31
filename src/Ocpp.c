#include "Ocpp.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Clock.h"
#include "Hmi.h"
#include "Log.h"
#include "Payload.h"
#include "Storage.h"
#include "Uuid.h"
#include "cJSON.h"

#define OCPP_CALL                       2
#define OCPP_CALL_RESULT                3
#define OCPP_CALL_ERROR                 4

#define OCPP_QUEUE_LENGTH               256U
#define OCPP_REPLY_QUEUE_LENGTH         8U
#define OCPP_MAX_ATTEMPTS               3U
#define OCPP_MAX_TRANSACTION_ATTEMPTS   10U
#define OCPP_MAX_SILENT_REQUESTS        2U
#define OCPP_DEFAULT_HEARTBEAT_S        120
#define OCPP_DEFAULT_BOOT_RETRY_S       60

/* The tests use shorter times. */
#ifndef OCPP_RESPONSE_TIMEOUT_S
#define OCPP_RESPONSE_TIMEOUT_S         30
#endif

#ifndef OCPP_RETRY_DELAY_S
#define OCPP_RETRY_DELAY_S              10
#endif

typedef enum
{
    OCPP_ACTION_BOOT,
    OCPP_ACTION_HEARTBEAT,
    OCPP_ACTION_STATUS,
    OCPP_ACTION_START,
    OCPP_ACTION_METER,
    OCPP_ACTION_STOP
} OcppAction_t;

typedef struct
{
    OcppAction_t action;
    cJSON       *payload;
    uint32_t     attempts;
    char         id[UUID_TEXT_SIZE];
} OcppRequest_t;

typedef struct
{
    bool         isActive;
    OcppAction_t action;
    char         id[UUID_TEXT_SIZE];
    int64_t      sentAt;
} OcppPending_t;

static const Config_t *ocppConfig;

static OcppRequest_t queue[OCPP_QUEUE_LENGTH];
static uint32_t queueCount;
static char *replies[OCPP_REPLY_QUEUE_LENGTH];
static uint32_t replyCount;

static OcppPending_t pending;
static uint32_t silentRequests;
static bool isConnected;
static bool isAccepted;
static int64_t nextBootAt;
static int64_t nextHeartbeatAt;
static int64_t nextRequestAt;
static int32_t heartbeatInterval = OCPP_DEFAULT_HEARTBEAT_S;

static int32_t activeTransactionId;
static char nextIdTag[CONFIG_ID_TAG_SIZE];
static bool isRemoteStartRequested;

static const char *Ocpp_GetActionName(OcppAction_t action);
static bool Ocpp_IsTransactionAction(OcppAction_t action);

static void Ocpp_Queue(OcppAction_t action, cJSON *payload);
static bool Ocpp_MakeRoom(void);
static void Ocpp_RemoveRequest(uint32_t index);
static void Ocpp_FinishRequest(void);
static void Ocpp_RetryRequest(void);

static char *Ocpp_CreateFrame(OcppAction_t action, const char *id, const cJSON *payload);
static char *Ocpp_CreateBootFrame(void);
static char *Ocpp_CreateHeartbeatFrame(void);
static char *Ocpp_CreateQueuedFrame(void);
static bool Ocpp_ApplyTransactionId(OcppRequest_t *request);
static void Ocpp_CheckTimeout(int64_t now);

static void Ocpp_HandleResult(const cJSON *payload);
static void Ocpp_HandleError(void);
static void Ocpp_HandleBootResult(const cJSON *payload);
static void Ocpp_HandleStartResult(const cJSON *payload);
static void Ocpp_HandleCall(const char *id, const char *action, const cJSON *payload);
static bool Ocpp_AcceptRemoteStart(const cJSON *payload);
static bool Ocpp_AcceptRemoteStop(const cJSON *payload);
static void Ocpp_ReplyStatus(const char *id, bool isRequestAccepted);
static void Ocpp_ReplyNotImplemented(const char *id, const char *action);
static void Ocpp_QueueReply(cJSON *reply);
static void Ocpp_ClearReplies(void);

/* -------------------------------------------------------------- Lifetime */

void Ocpp_Initialize(const Config_t *config)
{
    ocppConfig = config;
    (void)snprintf(nextIdTag, sizeof(nextIdTag), "%s", config->idTag);
}

void Ocpp_Destroy(void)
{
    while (queueCount > 0U)
    {
        Ocpp_RemoveRequest(queueCount - 1U);
    }
    Ocpp_ClearReplies();
}

/* --------------------------------------------------------- Session logic */

void Ocpp_QueueStatus(const char *status, uint8_t sessionResult)
{
    Ocpp_Queue(OCPP_ACTION_STATUS, Payload_CreateStatus(status, sessionResult));
}

void Ocpp_QueueStartTransaction(void)
{
    Ocpp_Queue(OCPP_ACTION_START, Payload_CreateStart(nextIdTag));
    Ocpp_ClearRemoteStart();
}

void Ocpp_QueueStopTransaction(double energy)
{
    Ocpp_Queue(OCPP_ACTION_STOP, Payload_CreateStop(energy));
}

void Ocpp_QueueMeterValues(const EvseData_t *data)
{
    Ocpp_Queue(OCPP_ACTION_METER, Payload_CreateMeterValues(data));
}

void Ocpp_RestoreTransaction(int32_t transactionId)
{
    activeTransactionId = transactionId;
}

bool Ocpp_IsAccepted(void)
{
    return isAccepted;
}

void Ocpp_ClearRemoteStart(void)
{
    isRemoteStartRequested = false;
    (void)snprintf(nextIdTag, sizeof(nextIdTag), "%s", ocppConfig->idTag);
}

bool Ocpp_TakeRemoteStart(void)
{
    const bool result = isRemoteStartRequested;

    isRemoteStartRequested = false;

    return result;
}

/* ------------------------------------------------------ WebSocket client */

void Ocpp_OnConnected(void)
{
    isConnected = true;
    silentRequests = 0U;
    nextBootAt = 0;
    nextRequestAt = 0;
}

void Ocpp_OnDisconnected(void)
{
    isConnected = false;
    pending.isActive = false;   /* A queued request stays in the queue and is sent again. */
    Ocpp_ClearReplies();
}

bool Ocpp_IsServerSilent(void)
{
    return silentRequests >= OCPP_MAX_SILENT_REQUESTS;
}

char *Ocpp_TakeFrame(void)
{
    char *frame = NULL;
    const int64_t now = Clock_GetSeconds();

    Ocpp_CheckTimeout(now);

    if (!isConnected)
    {
        /* Everything waits for the connection. */
    }
    else if (replyCount > 0U)
    {
        frame = replies[0];
        replyCount--;
        (void)memmove(&replies[0], &replies[1], replyCount * sizeof(replies[0]));
    }
    else if (pending.isActive)
    {
        /* The server has to answer first. */
    }
    else if (!isAccepted)
    {
        if (now >= nextBootAt)
        {
            frame = Ocpp_CreateBootFrame();
        }
    }
    else if ((queueCount > 0U) && (now >= nextRequestAt))
    {
        frame = Ocpp_CreateQueuedFrame();
    }
    else if (now >= nextHeartbeatAt)
    {
        frame = Ocpp_CreateHeartbeatFrame();
    }
    else
    {
        /* Nothing to send. */
    }

    if (pending.isActive && (pending.sentAt == 0))
    {
        pending.sentAt = now;
        nextHeartbeatAt = now + heartbeatInterval;
    }

    return frame;
}

void Ocpp_OnMessage(const char *text)
{
    cJSON *message = cJSON_Parse(text);
    const cJSON *type = cJSON_GetArrayItem(message, 0);
    const cJSON *id = cJSON_GetArrayItem(message, 1);
    const cJSON *third = cJSON_GetArrayItem(message, 2);

    if ((cJSON_IsArray(message) == 0) || (cJSON_IsNumber(type) == 0) || (cJSON_IsString(id) == 0))
    {
        LOG_ERROR("[OCPP] Ignored a message that is not OCPP-J");
    }
    else if (type->valueint == OCPP_CALL)
    {
        if (cJSON_IsString(third) != 0)
        {
            Ocpp_HandleCall(id->valuestring, third->valuestring, cJSON_GetArrayItem(message, 3));
        }
    }
    else if ((!pending.isActive) || (strcmp(id->valuestring, pending.id) != 0))
    {
        LOG_ERROR("[OCPP] Ignored an answer to an unknown request");
    }
    else if (type->valueint == OCPP_CALL_RESULT)
    {
        silentRequests = 0U;
        Ocpp_HandleResult(third);
    }
    else if (type->valueint == OCPP_CALL_ERROR)
    {
        silentRequests = 0U;
        Ocpp_HandleError();
    }
    else
    {
        LOG_ERROR("[OCPP] Ignored an unknown message type");
    }

    cJSON_Delete(message);
}

/* --------------------------------------------------------- Request queue */

static void Ocpp_Queue(OcppAction_t action, cJSON *payload)
{
    if (Ocpp_MakeRoom())
    {
        OcppRequest_t *request = &queue[queueCount];

        request->action = action;
        request->payload = payload;
        request->attempts = 0U;
        Uuid_Create(request->id);
        queueCount++;
    }
    else
    {
        LOG_ERROR("[OCPP] The queue is full, dropped %s", Ocpp_GetActionName(action));
        cJSON_Delete(payload);
    }
}

/* Drops the oldest status or meter value, never the start or the stop of a transaction. */
static bool Ocpp_MakeRoom(void)
{
    if (queueCount >= OCPP_QUEUE_LENGTH)
    {
        /* The first request may be waiting for its answer. */
        uint32_t index = 1U;

        while ((index < queueCount) && Ocpp_IsTransactionAction(queue[index].action))
        {
            index++;
        }

        if (index < queueCount)
        {
            LOG_ERROR("[OCPP] The queue is full, dropped the oldest %s", Ocpp_GetActionName(queue[index].action));
            Ocpp_RemoveRequest(index);
        }
    }

    return queueCount < OCPP_QUEUE_LENGTH;
}

static void Ocpp_RemoveRequest(uint32_t index)
{
    cJSON_Delete(queue[index].payload);
    queueCount--;
    (void)memmove(&queue[index], &queue[index + 1U], (queueCount - index) * sizeof(queue[0]));
}

/* The first request is done, whether it was answered or given up. */
static void Ocpp_FinishRequest(void)
{
    const OcppAction_t action = queue[0].action;

    if (action == OCPP_ACTION_STOP)
    {
        activeTransactionId = 0;
        (void)Storage_SaveTransactionId(0);
    }
    Ocpp_RemoveRequest(0U);
}

static void Ocpp_RetryRequest(void)
{
    const OcppAction_t action = queue[0].action;
    const uint32_t limit = Ocpp_IsTransactionAction(action) ? OCPP_MAX_TRANSACTION_ATTEMPTS : OCPP_MAX_ATTEMPTS;

    queue[0].attempts++;

    if (queue[0].attempts >= limit)
    {
        LOG_ERROR("[OCPP] Gave up %s after %u attempts", Ocpp_GetActionName(action), limit);
        Ocpp_FinishRequest();
    }
    else
    {
        nextRequestAt = Clock_GetSeconds() + OCPP_RETRY_DELAY_S;
    }
}

/* ------------------------------------------------------- Outgoing frames */

static char *Ocpp_CreateFrame(OcppAction_t action, const char *id, const cJSON *payload)
{
    char *frame;
    cJSON *message = cJSON_CreateArray();

    cJSON_AddItemToArray(message, cJSON_CreateNumber((double)OCPP_CALL));
    cJSON_AddItemToArray(message, cJSON_CreateString(id));
    cJSON_AddItemToArray(message, cJSON_CreateString(Ocpp_GetActionName(action)));
    cJSON_AddItemToArray(message, cJSON_Duplicate(payload, 1));
    frame = cJSON_PrintUnformatted(message);
    cJSON_Delete(message);

    if (frame != NULL)
    {
        pending.isActive = true;
        pending.action = action;
        pending.sentAt = 0;     /* Set by Ocpp_TakeFrame() */
        (void)snprintf(pending.id, sizeof(pending.id), "%s", id);
    }

    return frame;
}

static char *Ocpp_CreateBootFrame(void)
{
    char *frame;
    char id[UUID_TEXT_SIZE];
    cJSON *payload = Payload_CreateBoot(ocppConfig->vendor, ocppConfig->model);

    Uuid_Create(id);
    frame = Ocpp_CreateFrame(OCPP_ACTION_BOOT, id, payload);
    cJSON_Delete(payload);

    return frame;
}

static char *Ocpp_CreateHeartbeatFrame(void)
{
    char *frame;
    char id[UUID_TEXT_SIZE];
    cJSON *payload = cJSON_CreateObject();

    Uuid_Create(id);
    frame = Ocpp_CreateFrame(OCPP_ACTION_HEARTBEAT, id, payload);
    cJSON_Delete(payload);

    return frame;
}

static char *Ocpp_CreateQueuedFrame(void)
{
    char *frame = NULL;

    if (Ocpp_ApplyTransactionId(&queue[0]))
    {
        frame = Ocpp_CreateFrame(queue[0].action, queue[0].id, queue[0].payload);
    }
    else
    {
        LOG_ERROR("[OCPP] Dropped StopTransaction: the server never confirmed the start");
        Ocpp_FinishRequest();
    }

    return frame;
}

/*
 * The transaction id is known only after the server answered StartTransaction. It is added here
 * and not when the request is queued, because a session can start while the connection is down.
 */
static bool Ocpp_ApplyTransactionId(OcppRequest_t *request)
{
    bool isUsable = true;

    if ((request->action == OCPP_ACTION_METER) || (request->action == OCPP_ACTION_STOP))
    {
        cJSON_DeleteItemFromObjectCaseSensitive(request->payload, "transactionId");

        if (activeTransactionId != 0)
        {
            (void)cJSON_AddNumberToObject(request->payload, "transactionId", (double)activeTransactionId);
        }
        else
        {
            isUsable = (request->action != OCPP_ACTION_STOP);
        }
    }

    return isUsable;
}

static void Ocpp_CheckTimeout(int64_t now)
{
    if (pending.isActive && ((now - pending.sentAt) >= OCPP_RESPONSE_TIMEOUT_S))
    {
        LOG_ERROR("[OCPP] No answer to %s", Ocpp_GetActionName(pending.action));
        pending.isActive = false;
        silentRequests++;

        if ((pending.action != OCPP_ACTION_BOOT) && (pending.action != OCPP_ACTION_HEARTBEAT))
        {
            Ocpp_RetryRequest();
        }
    }
}

/* ------------------------------------------------- Answers of the server */

static void Ocpp_HandleResult(const cJSON *payload)
{
    pending.isActive = false;

    if (pending.action == OCPP_ACTION_BOOT)
    {
        Ocpp_HandleBootResult(payload);
    }
    else if (pending.action != OCPP_ACTION_HEARTBEAT)
    {
        if (pending.action == OCPP_ACTION_START)
        {
            Ocpp_HandleStartResult(payload);
        }
        Ocpp_FinishRequest();
    }
    else
    {
        /* The answer to a heartbeat needs no action. */
    }
}

static void Ocpp_HandleError(void)
{
    LOG_ERROR("[OCPP] The server refused %s", Ocpp_GetActionName(pending.action));
    pending.isActive = false;

    if (pending.action == OCPP_ACTION_BOOT)
    {
        nextBootAt = Clock_GetSeconds() + OCPP_DEFAULT_BOOT_RETRY_S;
    }
    else if (Ocpp_IsTransactionAction(pending.action))
    {
        Ocpp_RetryRequest();
    }
    else if (pending.action != OCPP_ACTION_HEARTBEAT)
    {
        Ocpp_FinishRequest();
    }
    else
    {
        /* The next heartbeat follows after the interval. */
    }
}

static void Ocpp_HandleBootResult(const cJSON *payload)
{
    const cJSON *status = cJSON_GetObjectItemCaseSensitive(payload, "status");
    const cJSON *interval = cJSON_GetObjectItemCaseSensitive(payload, "interval");
    const bool hasInterval = (cJSON_IsNumber(interval) != 0) && (interval->valueint > 0);
    const int64_t now = Clock_GetSeconds();

    isAccepted = (cJSON_IsString(status) != 0) && (strcmp(status->valuestring, "Accepted") == 0);

    if (isAccepted)
    {
        heartbeatInterval = hasInterval ? interval->valueint : OCPP_DEFAULT_HEARTBEAT_S;
        nextHeartbeatAt = now + heartbeatInterval;
        LOG_INFO("[OCPP] Accepted by the server, heartbeat every %d s", heartbeatInterval);
    }
    else
    {
        const int32_t delay = hasInterval ? interval->valueint : OCPP_DEFAULT_BOOT_RETRY_S;

        nextBootAt = now + delay;
        LOG_ERROR("[OCPP] Not accepted by the server, next attempt in %d s", delay);
    }
}

static void Ocpp_HandleStartResult(const cJSON *payload)
{
    const cJSON *transactionId = cJSON_GetObjectItemCaseSensitive(payload, "transactionId");

    if (cJSON_IsNumber(transactionId) != 0)
    {
        activeTransactionId = transactionId->valueint;
        (void)Storage_SaveTransactionId(activeTransactionId);
        LOG_INFO("[OCPP] Transaction %d started", activeTransactionId);
    }
    else
    {
        activeTransactionId = 0;
        LOG_ERROR("[OCPP] StartTransaction was answered without a transactionId");
    }
}

/* ------------------------------------------------ Requests of the server */

static void Ocpp_HandleCall(const char *id, const char *action, const cJSON *payload)
{
    if (strcmp(action, "RemoteStartTransaction") == 0)
    {
        Ocpp_ReplyStatus(id, Ocpp_AcceptRemoteStart(payload));
    }
    else if (strcmp(action, "RemoteStopTransaction") == 0)
    {
        Ocpp_ReplyStatus(id, Ocpp_AcceptRemoteStop(payload));
    }
    else
    {
        Ocpp_ReplyNotImplemented(id, action);
    }
}

static bool Ocpp_AcceptRemoteStart(const cJSON *payload)
{
    bool isRequestAccepted = false;
    EvseData_t data;
    const cJSON *idTag = cJSON_GetObjectItemCaseSensitive(payload, "idTag");

    Evse_GetData(&data);

    if ((cJSON_IsString(idTag) != 0) && (strlen(idTag->valuestring) < sizeof(nextIdTag)) &&
        (data.plugState == EVSE_PLUG_DISCONNECTED) &&
        (data.chargeState != EVSE_STATE_REMOTE_BUSY) && (data.chargeState != EVSE_STATE_CHARGING))
    {
        isRequestAccepted = Hmi_Send(HMI_REMOTE_START);
    }

    if (isRequestAccepted)
    {
        (void)snprintf(nextIdTag, sizeof(nextIdTag), "%s", idTag->valuestring);
        isRemoteStartRequested = true;
    }

    return isRequestAccepted;
}

static bool Ocpp_AcceptRemoteStop(const cJSON *payload)
{
    bool isRequestAccepted = false;
    EvseData_t data;
    const cJSON *transactionId = cJSON_GetObjectItemCaseSensitive(payload, "transactionId");

    Evse_GetData(&data);

    if ((cJSON_IsNumber(transactionId) != 0) && (activeTransactionId != 0) &&
        (transactionId->valueint == activeTransactionId) && (data.chargeState == EVSE_STATE_CHARGING))
    {
        isRequestAccepted = Hmi_Send(HMI_REMOTE_STOP);
    }

    return isRequestAccepted;
}

static void Ocpp_ReplyStatus(const char *id, bool isRequestAccepted)
{
    cJSON *reply = cJSON_CreateArray();
    cJSON *payload = cJSON_CreateObject();

    (void)cJSON_AddStringToObject(payload, "status", isRequestAccepted ? "Accepted" : "Rejected");
    cJSON_AddItemToArray(reply, cJSON_CreateNumber((double)OCPP_CALL_RESULT));
    cJSON_AddItemToArray(reply, cJSON_CreateString(id));
    cJSON_AddItemToArray(reply, payload);
    Ocpp_QueueReply(reply);
}

static void Ocpp_ReplyNotImplemented(const char *id, const char *action)
{
    cJSON *reply = cJSON_CreateArray();

    LOG_ERROR("[OCPP] %s is not implemented", action);
    cJSON_AddItemToArray(reply, cJSON_CreateNumber((double)OCPP_CALL_ERROR));
    cJSON_AddItemToArray(reply, cJSON_CreateString(id));
    cJSON_AddItemToArray(reply, cJSON_CreateString("NotImplemented"));
    cJSON_AddItemToArray(reply, cJSON_CreateString("Requested action is not known by this charge point"));
    cJSON_AddItemToArray(reply, cJSON_CreateObject());
    Ocpp_QueueReply(reply);
}

static void Ocpp_QueueReply(cJSON *reply)
{
    char *frame = cJSON_PrintUnformatted(reply);

    cJSON_Delete(reply);

    if (frame == NULL)
    {
        LOG_ERROR("[OCPP] Out of memory");
    }
    else if (replyCount >= OCPP_REPLY_QUEUE_LENGTH)
    {
        LOG_ERROR("[OCPP] Too many requests from the server, dropped an answer");
        free(frame);
    }
    else
    {
        replies[replyCount] = frame;
        replyCount++;
    }
}

static void Ocpp_ClearReplies(void)
{
    while (replyCount > 0U)
    {
        replyCount--;
        free(replies[replyCount]);
        replies[replyCount] = NULL;
    }
}

/* --------------------------------------------------------------- Helpers */

static const char *Ocpp_GetActionName(OcppAction_t action)
{
    static const char *const names[] =
    {
        "BootNotification", "Heartbeat", "StatusNotification",
        "StartTransaction", "MeterValues", "StopTransaction"
    };

    return names[action];
}

static bool Ocpp_IsTransactionAction(OcppAction_t action)
{
    return (action == OCPP_ACTION_START) || (action == OCPP_ACTION_STOP);
}
