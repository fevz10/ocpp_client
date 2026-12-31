#ifndef PAYLOAD_H
#define PAYLOAD_H

#include <stdint.h>

#include "Evse.h"
#include "cJSON.h"

/*
 * Creates the payloads of the OCPP 1.6 requests. The caller releases them with cJSON_Delete().
 * The transactionId is not included, because it may not be known yet.
 */
cJSON *Payload_CreateBoot(const char *vendor, const char *model);
cJSON *Payload_CreateStatus(const char *status, uint8_t sessionResult);
cJSON *Payload_CreateStart(const char *idTag);
cJSON *Payload_CreateStop(double energy);
cJSON *Payload_CreateMeterValues(const EvseData_t *data);

#endif /* PAYLOAD_H */
