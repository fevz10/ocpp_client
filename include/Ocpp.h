#ifndef OCPP_H
#define OCPP_H

#include <stdbool.h>
#include <stdint.h>

#include "Config.h"
#include "Evse.h"

/*
 * OCPP 1.6J messages and their order of transmission.
 *
 * Requests wait in one queue and are sent one at a time: the next one leaves only after the
 * server answered the previous one. BootNotification always comes first. The queue also holds
 * the messages of a session while the connection is down.
 *
 * The module has no locks: call it only from the main thread.
 */

void Ocpp_Initialize(const Config_t *config);
void Ocpp_Destroy(void);

/* Used by the session logic. */
void Ocpp_QueueStatus(const char *status, uint8_t sessionResult);
void Ocpp_QueueStartTransaction(void);
void Ocpp_QueueStopTransaction(double energy);
void Ocpp_QueueMeterValues(const EvseData_t *data);
void Ocpp_RestoreTransaction(int32_t transactionId);
bool Ocpp_IsAccepted(void);
bool Ocpp_TakeRemoteStart(void);
void Ocpp_ClearRemoteStart(void);

/* Used by the WebSocket client. The caller releases the returned frame with free(). */
void Ocpp_OnConnected(void);
void Ocpp_OnDisconnected(void);
void Ocpp_OnMessage(const char *text);
char *Ocpp_TakeFrame(void);
bool Ocpp_IsServerSilent(void);

#endif /* OCPP_H */
