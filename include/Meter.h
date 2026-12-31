#ifndef METER_H
#define METER_H

#include <stdbool.h>

#include "Evse.h"
#include "cJSON.h"

/*
 * Meter values: every MeterValueSampleInterval of a transaction and, independent of it, at the
 * multiples of ClockAlignedDataInterval since midnight (OCPP 1.6, chapter 3.16).
 */

/* A transaction starts, or continues after a restart of the client. */
void Meter_Begin(const EvseData_t *data, bool isNew);
void Meter_Process(const EvseData_t *data, bool isInTransaction);
/* TriggerMessage. Returns false when MeterValuesSampledData is empty. */
bool Meter_Trigger(const EvseData_t *data);
/* Returns the transactionData of StopTransaction.req, or NULL. The caller takes it over. */
cJSON *Meter_End(const EvseData_t *data);
void Meter_Destroy(void);

#endif /* METER_H */
