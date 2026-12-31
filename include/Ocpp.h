#ifndef OCPP_H
#define OCPP_H

#include <stdbool.h>
#include <stdint.h>

#include "Config.h"
#include "Payload.h"
#include "cJSON.h"

/*
 * OCPP 1.6J messages and their order of transmission.
 *
 * Requests are sent one at a time: the next one leaves only after the server answered the
 * previous one. BootNotification always comes first. The messages of a transaction wait in a
 * queue of their own, stay in order and survive a restart. Other requests overtake them.
 *
 * The module has no locks: call it only from the main thread.
 */

typedef enum
{
    OCPP_ACTION_BOOT,
    OCPP_ACTION_HEARTBEAT,
    OCPP_ACTION_STATUS,
    OCPP_ACTION_AUTHORIZE,
    OCPP_ACTION_START,
    OCPP_ACTION_METER,
    OCPP_ACTION_STOP,
    OCPP_ACTION_FIRMWARE,
    OCPP_ACTION_DIAGNOSTICS,
    OCPP_ACTION_COUNT
} OcppAction_t;

void Ocpp_Initialize(const Config_t *config);
void Ocpp_Destroy(void);

/* Requests of the station. */
void Ocpp_QueueAuthorize(const char *idTag);
void Ocpp_QueueStatus(const PayloadStatus_t *status);
/* A request without a special meaning for this module. Takes over the payload. */
void Ocpp_QueueNotification(OcppAction_t action, cJSON *payload);
void Ocpp_QueueStart(const char *idTag, int32_t reservationId);
void Ocpp_QueueStop(double energy, const char *reason, cJSON *transactionData);
void Ocpp_QueueMeterValue(cJSON *meterValue, bool isInTransaction);

/*
 * TriggerMessage: requests that overtake all others and are sent even while the registration is
 * pending. Takes over the payload, which has to be complete.
 */
void Ocpp_Trigger(OcppAction_t action, cJSON *payload);
/* Returns false when the server has already accepted the station. */
bool Ocpp_TriggerBoot(void);

/* The server has accepted the station and can be reached. */
bool Ocpp_IsOnline(void);
/* The server has accepted the station since the client was started. */
bool Ocpp_IsAccepted(void);
/* Nothing waits for transmission or for an answer. */
bool Ocpp_IsIdle(void);
/* A transaction was started and its stop is not queued yet. */
bool Ocpp_HasOpenTransaction(void);
/* Id of the open transaction. Returns false while the server has not confirmed the start. */
bool Ocpp_GetTransactionId(int32_t *transactionId);

/* Answers a request of the server later. Takes over the payload. */
void Ocpp_SendResult(const char *id, cJSON *payload);

/* Used by the WebSocket client. The caller releases the returned frame with free(). */
void Ocpp_OnConnected(void);
void Ocpp_OnDisconnected(void);
void Ocpp_OnMessage(const char *text);
char *Ocpp_TakeFrame(void);
bool Ocpp_IsServerSilent(void);

#endif /* OCPP_H */
