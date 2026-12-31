#include "Meter.h"

#include <stddef.h>
#include <stdint.h>

#include "Clock.h"
#include "Ocpp.h"
#include "Payload.h"
#include "Settings.h"

#define METER_SECONDS_PER_DAY   86400

#define METER_CONTEXT_BEGIN     "Transaction.Begin"
#define METER_CONTEXT_END       "Transaction.End"
#define METER_CONTEXT_PERIODIC  "Sample.Periodic"
#define METER_CONTEXT_CLOCK     "Sample.Clock"
#define METER_CONTEXT_TRIGGER   "Trigger"

static cJSON *transactionData;
static int64_t nextSampleAt;
static int64_t alignedSlot = -1;

static void Meter_Send(const EvseData_t *data, Setting_t measurands, const char *context, bool isInTransaction);
static void Meter_Keep(const EvseData_t *data, Setting_t measurands, const char *context);
static void Meter_DropIntermediate(void);
static bool Meter_IsAlignedNow(void);

void Meter_Begin(const EvseData_t *data, bool isNew)
{
    Meter_Destroy();
    nextSampleAt = 0;

    if (isNew)
    {
        Meter_Keep(data, SETTING_STOP_TXN_SAMPLED_DATA, METER_CONTEXT_BEGIN);
    }
}

void Meter_Process(const EvseData_t *data, bool isInTransaction)
{
    const int64_t now = Clock_GetSeconds();
    const int32_t interval = Settings_GetInteger(SETTING_METER_VALUE_SAMPLE_INTERVAL);

    if (isInTransaction && (interval > 0) && (now >= nextSampleAt))
    {
        Meter_Send(data, SETTING_METER_VALUES_SAMPLED_DATA, METER_CONTEXT_PERIODIC, true);
        if (nextSampleAt != 0)
        {
            /* The first sample is already kept as the begin of the transaction. */
            Meter_Keep(data, SETTING_STOP_TXN_SAMPLED_DATA, METER_CONTEXT_PERIODIC);
        }
        nextSampleAt = now + interval;
    }

    if (Meter_IsAlignedNow())
    {
        Meter_Send(data, SETTING_METER_VALUES_ALIGNED_DATA, METER_CONTEXT_CLOCK, isInTransaction);
        if (isInTransaction)
        {
            Meter_Keep(data, SETTING_STOP_TXN_ALIGNED_DATA, METER_CONTEXT_CLOCK);
        }
    }
}

bool Meter_Trigger(const EvseData_t *data)
{
    const char *list = Settings_GetText(SETTING_METER_VALUES_SAMPLED_DATA);
    const bool isPossible = (list[0] != '\0');

    if (isPossible)
    {
        int32_t transactionId = 0;
        cJSON *payload = Payload_CreateMeterValues(Payload_CreateMeterValue(data, list, METER_CONTEXT_TRIGGER));

        if (Ocpp_GetTransactionId(&transactionId))
        {
            (void)cJSON_AddNumberToObject(payload, "transactionId", (double)transactionId);
        }
        Ocpp_Trigger(OCPP_ACTION_METER, payload);
    }

    return isPossible;
}

cJSON *Meter_End(const EvseData_t *data)
{
    cJSON *result;

    Meter_Keep(data, SETTING_STOP_TXN_SAMPLED_DATA, METER_CONTEXT_END);
    result = transactionData;
    transactionData = NULL;

    return result;
}

void Meter_Destroy(void)
{
    cJSON_Delete(transactionData);
    transactionData = NULL;
}

static void Meter_Send(const EvseData_t *data, Setting_t measurands, const char *context, bool isInTransaction)
{
    const char *list = Settings_GetText(measurands);

    if (list[0] != '\0')
    {
        Ocpp_QueueMeterValue(Payload_CreateMeterValue(data, list, context), isInTransaction);
    }
}

static void Meter_Keep(const EvseData_t *data, Setting_t measurands, const char *context)
{
    const char *list = Settings_GetText(measurands);

    if (list[0] != '\0')
    {
        if (transactionData == NULL)
        {
            transactionData = cJSON_CreateArray();
        }
        if (cJSON_GetArraySize(transactionData) >=
            (Settings_GetInteger(SETTING_STOP_TRANSACTION_MAX_METER_VALUES) - 1))
        {
            Meter_DropIntermediate();
        }
        cJSON_AddItemToArray(transactionData, Payload_CreateMeterValue(data, list, context));
    }
}

/* Drops every second value and keeps the first one (OCPP 1.6 errata 3.91). */
static void Meter_DropIntermediate(void)
{
    for (int32_t i = cJSON_GetArraySize(transactionData) - 1; i > 0; i--)
    {
        if ((i % 2) == 1)
        {
            cJSON_DeleteItemFromArray(transactionData, i);
        }
    }
}

/* True once in every interval, also when the clock was corrected. */
static bool Meter_IsAlignedNow(void)
{
    bool isNow = false;
    const int32_t interval = Settings_GetInteger(SETTING_CLOCK_ALIGNED_DATA_INTERVAL);

    if (interval > 0)
    {
        const int64_t utc = Clock_GetUtc();
        const int64_t secondOfDay = utc % METER_SECONDS_PER_DAY;
        const int64_t slot = utc - (secondOfDay % interval);

        isNow = (slot > alignedSlot) && (alignedSlot >= 0);
        alignedSlot = slot;
    }
    else
    {
        alignedSlot = -1;
    }

    return isNow;
}
