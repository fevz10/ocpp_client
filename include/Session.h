#ifndef SESSION_H
#define SESSION_H

#include <stdbool.h>
#include <stdint.h>

#include "Config.h"
#include "cJSON.h"

/*
 * Follows the charge controller, decides who may charge and reports to the OCPP server.
 *
 * The charge controller and wallboxHMI start and stop the charging. This client can only ask the
 * HMI for it. A session that is not allowed is therefore stopped right after its start.
 */
void Session_Initialize(const Config_t *config);
void Session_Destroy(void);
void Session_Process(void);

bool Session_IsCharging(void);
/* Nobody uses the connector. */
bool Session_IsFree(void);

/* Requests of the server. Return false when they cannot be carried out. */
bool Session_RemoteStart(const char *idTag);
bool Session_RemoteStop(int32_t transactionId);

/* Stops the running session, if there is one. The reason is a StopTransaction reason. */
void Session_RequestStop(const char *reason);

/* TriggerMessage. Return false when the value is not known. Connector 0 is the station. */
bool Session_TriggerStatus(int32_t connectorId);
bool Session_TriggerMeterValues(void);

/* Answers of the server. */
void Session_OnAccepted(void);
void Session_OnAuthorized(const char *idTag, const cJSON *idTagInfo, bool isAccepted);
void Session_OnStartRefused(void);

/* The local authorization list contradicts the server. */
void Session_ReportListConflict(void);

#endif /* SESSION_H */
