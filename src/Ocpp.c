#include "Ocpp.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Auth.h"
#include "Calls.h"
#include "Clock.h"
#include "Json.h"
#include "Log.h"
#include "Session.h"
#include "Settings.h"
#include "Storage.h"
#include "Uuid.h"

#define OCPP_CALL                       2
#define OCPP_CALL_RESULT                3
#define OCPP_CALL_ERROR                 4

#define OCPP_QUEUE_LENGTH               256U
#define OCPP_REPLY_QUEUE_LENGTH         8U
#define OCPP_MAX_ATTEMPTS               3U
#define OCPP_MAX_SILENT_REQUESTS        2U
#define OCPP_DEFAULT_BOOT_RETRY_S       60
#define OCPP_QUEUE_FILE                 "transactions.json"

/* OCPP 1.6 errata 3.18: used when the server never confirmed the start of the transaction. */
#define OCPP_UNKNOWN_TRANSACTION        (-1)
#define OCPP_NO_TRANSACTION             0

typedef enum
{
    OCPP_REGISTRATION_NONE,
    OCPP_REGISTRATION_PENDING,
    OCPP_REGISTRATION_REJECTED,
    OCPP_REGISTRATION_ACCEPTED
} OcppRegistration_t;

typedef struct
{
    OcppAction_t action;
    cJSON       *payload;
    uint32_t     attempts;
    bool         isInTransaction;   /* Needs the transactionId */
    char         id[UUID_TEXT_SIZE];
} OcppRequest_t;

typedef struct
{
    OcppRequest_t requests[OCPP_QUEUE_LENGTH];
    uint32_t      count;
    int64_t       nextAt;
} OcppQueue_t;

typedef struct
{
    bool         isActive;
    OcppAction_t action;
    OcppQueue_t *queue;             /* Holds the request at index 0. NULL: not from a queue */
    char         id[UUID_TEXT_SIZE];
    int64_t      sentAt;
} OcppPending_t;

static const Config_t *ocppConfig;

static OcppQueue_t triggered;
static OcppQueue_t notifications;
static OcppQueue_t transactions;
static char *replies[OCPP_REPLY_QUEUE_LENGTH];
static uint32_t replyCount;

static OcppPending_t pending;
static uint32_t silentRequests;
static bool isConnected;
static OcppRegistration_t registration;
static int64_t nextBootAt;
static int64_t nextHeartbeatAt;

static int32_t transactionId;

static const char *Ocpp_GetActionName(OcppAction_t action);

static void Ocpp_Queue(OcppQueue_t *queue, OcppAction_t action, cJSON *payload, bool isInTransaction);
static bool Ocpp_MakeRoom(OcppQueue_t *queue);
static void Ocpp_RemoveRequest(OcppQueue_t *queue, uint32_t index);
static void Ocpp_RemoveOldStatus(int32_t connectorId);
static void Ocpp_FinishRequest(OcppQueue_t *queue, const cJSON *result);
static void Ocpp_RetryRequest(OcppQueue_t *queue);
static void Ocpp_LoadTransactions(void);
static void Ocpp_SaveTransactions(void);
static OcppAction_t Ocpp_GetLastTransition(void);

static char *Ocpp_CreateFrame(OcppAction_t action, const char *id, const cJSON *payload);
static char *Ocpp_CreateDirectFrame(OcppAction_t action, cJSON *payload);
static char *Ocpp_CreateQueuedFrame(OcppQueue_t *queue);
static char *Ocpp_CreateRequestFrame(int64_t now);
static void Ocpp_CheckTimeout(int64_t now);

static void Ocpp_HandleResult(const cJSON *payload);
static void Ocpp_HandleError(void);
static void Ocpp_HandleBootResult(const cJSON *payload);
static void Ocpp_HandleStartResult(const cJSON *request, const cJSON *result);
static void Ocpp_SetTime(const cJSON *payload);
static void Ocpp_HandleCall(const char *id, const char *action, const cJSON *payload);
static void Ocpp_QueueReply(cJSON *reply);
static void Ocpp_ClearReplies(void);

/* -------------------------------------------------------------- Lifetime */

void Ocpp_Initialize(const Config_t *config)
{
    ocppConfig = config;
    transactionId = Storage_LoadTransactionId();
    Ocpp_LoadTransactions();
}

void Ocpp_Destroy(void)
{
    while (triggered.count > 0U)
    {
        Ocpp_RemoveRequest(&triggered, triggered.count - 1U);
    }
    while (notifications.count > 0U)
    {
        Ocpp_RemoveRequest(&notifications, notifications.count - 1U);
    }
    while (transactions.count > 0U)
    {
        Ocpp_RemoveRequest(&transactions, transactions.count - 1U);
    }
    Ocpp_ClearReplies();
}

/* ----------------------------------------------- Requests of the station */

void Ocpp_QueueAuthorize(const char *idTag)
{
    cJSON *payload = cJSON_CreateObject();

    (void)cJSON_AddStringToObject(payload, "idTag", idTag);
    Ocpp_Queue(&notifications, OCPP_ACTION_AUTHORIZE, payload, false);
}

void Ocpp_QueueStatus(const PayloadStatus_t *status)
{
    if (!Ocpp_IsOnline())
    {
        /* The server wants to know the current status, not the history (chapter 4.9). */
        Ocpp_RemoveOldStatus(status->connectorId);
    }
    Ocpp_Queue(&notifications, OCPP_ACTION_STATUS, Payload_CreateStatus(status), false);
}

void Ocpp_QueueNotification(OcppAction_t action, cJSON *payload)
{
    Ocpp_Queue(&notifications, action, payload, false);
}

void Ocpp_QueueStart(const char *idTag, int32_t reservationId)
{
    Ocpp_Queue(&transactions, OCPP_ACTION_START, Payload_CreateStart(idTag, reservationId), false);
    Ocpp_SaveTransactions();
}

void Ocpp_QueueStop(double energy, const char *reason, cJSON *transactionData)
{
    Ocpp_Queue(&transactions, OCPP_ACTION_STOP, Payload_CreateStop(energy, reason, transactionData), true);
    Ocpp_SaveTransactions();
}

void Ocpp_QueueMeterValue(cJSON *meterValue, bool isInTransaction)
{
    Ocpp_Queue(isInTransaction ? &transactions : &notifications, OCPP_ACTION_METER,
               Payload_CreateMeterValues(meterValue), isInTransaction);
}

void Ocpp_Trigger(OcppAction_t action, cJSON *payload)
{
    Ocpp_Queue(&triggered, action, payload, false);
}

bool Ocpp_TriggerBoot(void)
{
    const bool isPossible = !Ocpp_IsAccepted();

    if (isPossible)
    {
        nextBootAt = 0;
    }

    return isPossible;
}

bool Ocpp_IsOnline(void)
{
    return isConnected && Ocpp_IsAccepted();
}

bool Ocpp_IsAccepted(void)
{
    return registration == OCPP_REGISTRATION_ACCEPTED;
}

bool Ocpp_IsIdle(void)
{
    return (!pending.isActive) && (replyCount == 0U) && (triggered.count == 0U) &&
           (notifications.count == 0U) && (transactions.count == 0U);
}

bool Ocpp_HasOpenTransaction(void)
{
    const OcppAction_t last = Ocpp_GetLastTransition();

    return (last == OCPP_ACTION_START) ||
           ((last != OCPP_ACTION_STOP) && (transactionId != OCPP_NO_TRANSACTION));
}

bool Ocpp_GetTransactionId(int32_t *id)
{
    const OcppAction_t last = Ocpp_GetLastTransition();

    *id = transactionId;

    return (last != OCPP_ACTION_START) && (last != OCPP_ACTION_STOP) && (transactionId != OCPP_NO_TRANSACTION);
}

void Ocpp_SendResult(const char *id, cJSON *payload)
{
    cJSON *reply = cJSON_CreateArray();

    cJSON_AddItemToArray(reply, cJSON_CreateNumber((double)OCPP_CALL_RESULT));
    cJSON_AddItemToArray(reply, cJSON_CreateString(id));
    cJSON_AddItemToArray(reply, payload);
    Ocpp_QueueReply(reply);
}

/* ------------------------------------------------------ WebSocket client */

void Ocpp_OnConnected(void)
{
    isConnected = true;
    silentRequests = 0U;
    nextBootAt = 0;
    triggered.nextAt = 0;
    notifications.nextAt = 0;
    transactions.nextAt = 0;
}

void Ocpp_OnDisconnected(void)
{
    uint32_t index = 0U;

    isConnected = false;
    pending.isActive = false;   /* A queued request stays in the queue and is sent again. */
    pending.queue = NULL;
    Ocpp_ClearReplies();

    /* Nobody waits for minutes in front of the card reader. */
    while (index < notifications.count)
    {
        if (notifications.requests[index].action == OCPP_ACTION_AUTHORIZE)
        {
            cJSON *payload = notifications.requests[index].payload;

            notifications.requests[index].payload = NULL;
            Ocpp_RemoveRequest(&notifications, index);
            Auth_OnAnswer(Json_GetString(payload, "idTag"), NULL);
            cJSON_Delete(payload);
        }
        else
        {
            index++;
        }
    }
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
    else if (!pending.isActive)
    {
        frame = Ocpp_CreateRequestFrame(now);
    }
    else
    {
        /* The server has to answer first. */
    }

    if (frame != NULL)
    {
        nextHeartbeatAt = now + Settings_GetInteger(SETTING_HEARTBEAT_INTERVAL);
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

/* -------------------------------------------------------- Request queues */

static void Ocpp_Queue(OcppQueue_t *queue, OcppAction_t action, cJSON *payload, bool isInTransaction)
{
    if (Ocpp_MakeRoom(queue))
    {
        OcppRequest_t *request = &queue->requests[queue->count];

        request->action = action;
        request->payload = payload;
        request->attempts = 0U;
        request->isInTransaction = isInTransaction;
        Uuid_Create(request->id);
        queue->count++;
    }
    else
    {
        LOG_ERROR("[OCPP] The queue is full, dropped %s", Ocpp_GetActionName(action));
        cJSON_Delete(payload);
    }
}

/* Drops the oldest request, but never the start or the stop of a transaction. */
static bool Ocpp_MakeRoom(OcppQueue_t *queue)
{
    if (queue->count >= OCPP_QUEUE_LENGTH)
    {
        /* The first request may be waiting for its answer. */
        uint32_t index = 1U;

        while ((index < queue->count) &&
               ((queue->requests[index].action == OCPP_ACTION_START) ||
                (queue->requests[index].action == OCPP_ACTION_STOP)))
        {
            index++;
        }

        if (index < queue->count)
        {
            LOG_ERROR("[OCPP] The queue is full, dropped the oldest %s",
                      Ocpp_GetActionName(queue->requests[index].action));
            Ocpp_RemoveRequest(queue, index);
        }
    }

    return queue->count < OCPP_QUEUE_LENGTH;
}

static void Ocpp_RemoveRequest(OcppQueue_t *queue, uint32_t index)
{
    cJSON_Delete(queue->requests[index].payload);
    queue->count--;
    (void)memmove(&queue->requests[index], &queue->requests[index + 1U],
                  (queue->count - index) * sizeof(queue->requests[0]));
}

static void Ocpp_RemoveOldStatus(int32_t connectorId)
{
    uint32_t index = 0U;

    while (index < notifications.count)
    {
        int32_t oldId = -1;
        const OcppRequest_t *request = &notifications.requests[index];
        const bool isSent = pending.isActive && (pending.queue == &notifications) && (index == 0U);

        if ((request->action == OCPP_ACTION_STATUS) && (!isSent) &&
            Json_GetInteger(request->payload, "connectorId", &oldId) && (oldId == connectorId))
        {
            Ocpp_RemoveRequest(&notifications, index);
        }
        else
        {
            index++;
        }
    }
}

/* The first request is done. The result is NULL when the server did not process it. */
static void Ocpp_FinishRequest(OcppQueue_t *queue, const cJSON *result)
{
    const OcppAction_t action = queue->requests[0].action;
    cJSON *payload = queue->requests[0].payload;

    /* The handlers can queue new requests, so this one leaves the queue first. */
    queue->requests[0].payload = NULL;
    Ocpp_RemoveRequest(queue, 0U);
    queue->nextAt = 0;

    if (action == OCPP_ACTION_START)
    {
        Ocpp_HandleStartResult(payload, result);
        Ocpp_SaveTransactions();
    }
    else if (action == OCPP_ACTION_STOP)
    {
        transactionId = OCPP_NO_TRANSACTION;
        (void)Storage_SaveTransactionId(transactionId);
        Ocpp_SaveTransactions();
    }
    else if (action == OCPP_ACTION_AUTHORIZE)
    {
        Auth_OnAnswer(Json_GetString(payload, "idTag"),
                      cJSON_GetObjectItemCaseSensitive(result, "idTagInfo"));
    }
    else
    {
        /* The answer has no content that matters. */
    }

    cJSON_Delete(payload);
}

static void Ocpp_RetryRequest(OcppQueue_t *queue)
{
    OcppRequest_t *request = &queue->requests[0];
    uint32_t limit = OCPP_MAX_ATTEMPTS;

    if (queue == &transactions)
    {
        limit = (uint32_t)Settings_GetInteger(SETTING_TRANSACTION_MESSAGE_ATTEMPTS);
    }
    else if (request->action == OCPP_ACTION_AUTHORIZE)
    {
        limit = 1U;
    }
    else
    {
        /* The default. */
    }

    request->attempts++;

    if (request->attempts >= limit)
    {
        LOG_ERROR("[OCPP] Gave up %s after %u attempts", Ocpp_GetActionName(request->action), request->attempts);
        Ocpp_FinishRequest(queue, NULL);
    }
    else
    {
        queue->nextAt = Clock_GetSeconds() +
                        ((int64_t)Settings_GetInteger(SETTING_TRANSACTION_MESSAGE_RETRY_INTERVAL) *
                         (int64_t)request->attempts);
    }
}

/* ----------------------------------------------- Transactions on the disk */

static void Ocpp_LoadTransactions(void)
{
    cJSON *file = Storage_Load(OCPP_QUEUE_FILE);
    const cJSON *entry = (file != NULL) ? file->child : NULL;

    while (entry != NULL)
    {
        const char *name = Json_GetString(entry, "action");
        const char *id = Json_GetString(entry, "id");
        const cJSON *payload = cJSON_GetObjectItemCaseSensitive(entry, "payload");
        OcppAction_t action = OCPP_ACTION_COUNT;

        for (uint32_t i = (uint32_t)OCPP_ACTION_START; i <= (uint32_t)OCPP_ACTION_STOP; i++)
        {
            if ((name != NULL) && (strcmp(name, Ocpp_GetActionName((OcppAction_t)i)) == 0))
            {
                action = (OcppAction_t)i;
            }
        }

        if ((action != OCPP_ACTION_COUNT) && (id != NULL) && (cJSON_IsObject(payload) != 0) &&
            (transactions.count < OCPP_QUEUE_LENGTH))
        {
            OcppRequest_t *request = &transactions.requests[transactions.count];

            Ocpp_Queue(&transactions, action, cJSON_Duplicate(payload, 1), action != OCPP_ACTION_START);
            /* The same id shows the server that this may be a repetition. */
            (void)snprintf(request->id, sizeof(request->id), "%s", id);
        }
        entry = entry->next;
    }

    if (transactions.count > 0U)
    {
        LOG_INFO("[OCPP] %u messages of earlier transactions are waiting", transactions.count);
    }
    cJSON_Delete(file);
}

/* Written only when a transaction starts or stops, to spare the flash memory. */
static void Ocpp_SaveTransactions(void)
{
    cJSON *file = cJSON_CreateArray();

    for (uint32_t i = 0U; i < transactions.count; i++)
    {
        OcppRequest_t *request = &transactions.requests[i];
        cJSON *entry = cJSON_CreateObject();

        (void)cJSON_AddStringToObject(entry, "action", Ocpp_GetActionName(request->action));
        (void)cJSON_AddStringToObject(entry, "id", request->id);
        cJSON_AddItemReferenceToObject(entry, "payload", request->payload);
        cJSON_AddItemToArray(file, entry);
    }

    (void)Storage_Save(OCPP_QUEUE_FILE, file);
    cJSON_Delete(file);
}

/* The newest queued start or stop, or OCPP_ACTION_COUNT when there is none. */
static OcppAction_t Ocpp_GetLastTransition(void)
{
    OcppAction_t last = OCPP_ACTION_COUNT;

    for (uint32_t i = 0U; i < transactions.count; i++)
    {
        if (transactions.requests[i].action != OCPP_ACTION_METER)
        {
            last = transactions.requests[i].action;
        }
    }

    return last;
}

/* ------------------------------------------------------- Outgoing frames */

static char *Ocpp_CreateRequestFrame(int64_t now)
{
    char *frame = NULL;

    if ((triggered.count > 0U) && (now >= triggered.nextAt) && (registration != OCPP_REGISTRATION_NONE))
    {
        frame = Ocpp_CreateQueuedFrame(&triggered);
    }
    else if (!Ocpp_IsAccepted())
    {
        if (now >= nextBootAt)
        {
            frame = Ocpp_CreateDirectFrame(OCPP_ACTION_BOOT, Payload_CreateBoot(ocppConfig));
        }
    }
    else if ((notifications.count > 0U) && (now >= notifications.nextAt))
    {
        frame = Ocpp_CreateQueuedFrame(&notifications);
    }
    else if ((transactions.count > 0U) && (now >= transactions.nextAt))
    {
        frame = Ocpp_CreateQueuedFrame(&transactions);
    }
    else if (now >= nextHeartbeatAt)
    {
        frame = Ocpp_CreateDirectFrame(OCPP_ACTION_HEARTBEAT, cJSON_CreateObject());
    }
    else
    {
        /* Nothing to send. */
    }

    return frame;
}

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
        pending.queue = NULL;
        pending.sentAt = Clock_GetSeconds();
        (void)snprintf(pending.id, sizeof(pending.id), "%s", id);
    }

    return frame;
}

/* A request that is not queued. Takes over the payload. */
static char *Ocpp_CreateDirectFrame(OcppAction_t action, cJSON *payload)
{
    char *frame;
    char id[UUID_TEXT_SIZE];

    Uuid_Create(id);
    frame = Ocpp_CreateFrame(action, id, payload);
    cJSON_Delete(payload);

    return frame;
}

/*
 * The transaction id is known only after the server answered StartTransaction. It is added here
 * and not when the request is queued, because a session can start while the connection is down.
 */
static char *Ocpp_CreateQueuedFrame(OcppQueue_t *queue)
{
    char *frame;
    OcppRequest_t *request = &queue->requests[0];

    if (request->isInTransaction)
    {
        const int32_t id = (transactionId != OCPP_NO_TRANSACTION) ? transactionId : OCPP_UNKNOWN_TRANSACTION;

        cJSON_DeleteItemFromObjectCaseSensitive(request->payload, "transactionId");
        (void)cJSON_AddNumberToObject(request->payload, "transactionId", (double)id);
    }

    frame = Ocpp_CreateFrame(request->action, request->id, request->payload);
    if (frame != NULL)
    {
        pending.queue = queue;
    }

    return frame;
}

static void Ocpp_CheckTimeout(int64_t now)
{
    if (pending.isActive && ((now - pending.sentAt) >= Settings_GetInteger(SETTING_MESSAGE_TIMEOUT)))
    {
        LOG_ERROR("[OCPP] No answer to %s", Ocpp_GetActionName(pending.action));
        pending.isActive = false;
        silentRequests++;

        if (pending.queue != NULL)
        {
            Ocpp_RetryRequest(pending.queue);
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
    else
    {
        if (pending.action == OCPP_ACTION_HEARTBEAT)
        {
            Ocpp_SetTime(payload);
        }
        if (pending.queue != NULL)
        {
            Ocpp_FinishRequest(pending.queue, payload);
        }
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
    else if (pending.queue == &transactions)
    {
        Ocpp_RetryRequest(pending.queue);
    }
    else if (pending.queue != NULL)
    {
        Ocpp_FinishRequest(pending.queue, NULL);
    }
    else
    {
        /* The next heartbeat follows after the interval. */
    }
}

static void Ocpp_HandleBootResult(const cJSON *payload)
{
    int32_t interval = 0;
    const char *status = Json_GetString(payload, "status");
    const bool hasInterval = Json_GetInteger(payload, "interval", &interval) && (interval > 0);

    Ocpp_SetTime(payload);

    if ((status != NULL) && (strcmp(status, "Accepted") == 0))
    {
        registration = OCPP_REGISTRATION_ACCEPTED;
        if (hasInterval)
        {
            Settings_SetHeartbeatInterval(interval);
        }
        LOG_INFO("[OCPP] Accepted by the server, heartbeat every %d s",
                 Settings_GetInteger(SETTING_HEARTBEAT_INTERVAL));
        Session_OnAccepted();
    }
    else
    {
        const int32_t delay = hasInterval ? interval : OCPP_DEFAULT_BOOT_RETRY_S;
        const bool isPending = (status != NULL) && (strcmp(status, "Pending") == 0);

        registration = isPending ? OCPP_REGISTRATION_PENDING : OCPP_REGISTRATION_REJECTED;
        nextBootAt = Clock_GetSeconds() + delay;
        LOG_ERROR("[OCPP] Not accepted by the server, next attempt in %d s", delay);
    }
}

/* The result is NULL when the server never confirmed the start. */
static void Ocpp_HandleStartResult(const cJSON *request, const cJSON *result)
{
    int32_t id = OCPP_UNKNOWN_TRANSACTION;
    const char *idTag = Json_GetString(request, "idTag");
    const cJSON *idTagInfo = cJSON_GetObjectItemCaseSensitive(result, "idTagInfo");

    if (Json_GetInteger(result, "transactionId", &id))
    {
        LOG_INFO("[OCPP] Transaction %d started", id);
    }
    else
    {
        LOG_ERROR("[OCPP] The server gave no transactionId, using %d", OCPP_UNKNOWN_TRANSACTION);
    }

    transactionId = id;
    (void)Storage_SaveTransactionId(transactionId);

    if ((idTag != NULL) && (idTagInfo != NULL))
    {
        Auth_Update(idTag, idTagInfo);

        /* The transaction can be over already when it took place without a connection. */
        if ((!Auth_IsAccepted(idTagInfo)) && Ocpp_HasOpenTransaction())
        {
            Session_OnStartRefused();
        }
    }
}

static void Ocpp_SetTime(const cJSON *payload)
{
    int64_t utc = 0;

    if (Json_GetTime(payload, "currentTime", &utc))
    {
        Clock_SetUtc(utc);
    }
}

/* ------------------------------------------------ Requests of the server */

static void Ocpp_HandleCall(const char *id, const char *action, const cJSON *payload)
{
    if (registration == OCPP_REGISTRATION_REJECTED)
    {
        LOG_ERROR("[OCPP] Ignored %s, the server has rejected this station", action);
    }
    else
    {
        cJSON *result = cJSON_CreateObject();
        const char *errorCode = NULL;
        const CallResult_t outcome = Calls_Handle(id, action, payload, result, &errorCode);

        if (outcome == CALL_ANSWERED)
        {
            Ocpp_SendResult(id, result);
        }
        else
        {
            cJSON_Delete(result);
        }

        if (outcome == CALL_FAILED)
        {
            cJSON *reply = cJSON_CreateArray();

            LOG_ERROR("[OCPP] %s failed: %s", action, errorCode);
            cJSON_AddItemToArray(reply, cJSON_CreateNumber((double)OCPP_CALL_ERROR));
            cJSON_AddItemToArray(reply, cJSON_CreateString(id));
            cJSON_AddItemToArray(reply, cJSON_CreateString(errorCode));
            cJSON_AddItemToArray(reply, cJSON_CreateString(""));
            cJSON_AddItemToArray(reply, cJSON_CreateObject());
            Ocpp_QueueReply(reply);
        }
    }
}

static void Ocpp_QueueReply(cJSON *reply)
{
    char *frame = cJSON_PrintUnformatted(reply);

    cJSON_Delete(reply);

    if (frame == NULL)
    {
        LOG_ERROR("[OCPP] Out of memory");
    }
    else if ((!isConnected) || (replyCount >= OCPP_REPLY_QUEUE_LENGTH))
    {
        LOG_ERROR("[OCPP] Dropped an answer");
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
    static const char *const names[OCPP_ACTION_COUNT] =
    {
        [OCPP_ACTION_BOOT]      = "BootNotification",
        [OCPP_ACTION_HEARTBEAT] = "Heartbeat",
        [OCPP_ACTION_STATUS]    = "StatusNotification",
        [OCPP_ACTION_AUTHORIZE] = "Authorize",
        [OCPP_ACTION_START]     = "StartTransaction",
        [OCPP_ACTION_METER]     = "MeterValues",
        [OCPP_ACTION_STOP]      = "StopTransaction",
        [OCPP_ACTION_FIRMWARE]  = "FirmwareStatusNotification",
        [OCPP_ACTION_DIAGNOSTICS] = "DiagnosticsStatusNotification"
    };

    return names[action];
}
