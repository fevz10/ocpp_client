#ifndef PAYLOAD_H
#define PAYLOAD_H

#include <stdbool.h>
#include <stdint.h>

#include "Config.h"
#include "Evse.h"
#include "cJSON.h"

/* No reservationId is sent. The server can use every other number. */
#define PAYLOAD_NO_RESERVATION  ((int32_t)INT32_MIN)

typedef struct
{
    int32_t     connectorId;
    const char *status;
    const char *errorCode;
    const char *errorDetail;        /* NULL: not sent */
} PayloadStatus_t;

/*
 * Creates the payloads of the OCPP 1.6 requests. The caller releases them with cJSON_Delete().
 * The transactionId is not included, because it may not be known yet.
 */
cJSON *Payload_CreateBoot(const Config_t *config);
cJSON *Payload_CreateStatus(const PayloadStatus_t *status);
cJSON *Payload_CreateStart(const char *idTag, int32_t reservationId);

/* Takes over the transaction data. The reason and the data can be NULL. */
cJSON *Payload_CreateStop(double energy, const char *reason, cJSON *transactionData);

/* One MeterValue with the measurands of a comma separated list. */
cJSON *Payload_CreateMeterValue(const EvseData_t *data, const char *measurands, const char *context);
bool Payload_IsMeasurand(const char *name);

/* MeterValues.req. Takes over the MeterValue. */
cJSON *Payload_CreateMeterValues(cJSON *meterValue);

#endif /* PAYLOAD_H */
