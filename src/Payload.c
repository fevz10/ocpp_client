#include "Payload.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "Clock.h"

#define PAYLOAD_CONNECTOR_ID    1.0
#define PAYLOAD_VALUE_SIZE      32U
#define PAYLOAD_WH_PER_KWH      1000.0

enum
{
    PAYLOAD_VOLTAGE,
    PAYLOAD_CURRENT,
    PAYLOAD_POWER,
    PAYLOAD_ENERGY,
    PAYLOAD_STATE_OF_CHARGE,
    PAYLOAD_MEASURAND_COUNT
};

typedef struct
{
    const char *name;
    const char *location;
    const char *unit;
} PayloadMeasurandInfo_t;

static const PayloadMeasurandInfo_t measurandInfos[PAYLOAD_MEASURAND_COUNT] =
{
    [PAYLOAD_VOLTAGE]         = { "Voltage",                       "Inlet",  "V" },
    [PAYLOAD_CURRENT]         = { "Current.Import",                "Outlet", "A" },
    [PAYLOAD_POWER]           = { "Power.Active.Import",           "Outlet", "W" },
    [PAYLOAD_ENERGY]          = { "Energy.Active.Import.Register", "Outlet", "kWh" },
    [PAYLOAD_STATE_OF_CHARGE] = { "SoC",                           "EV",     "Percent" }
};

static bool Payload_IsInList(const char *list, const char *name);
static void Payload_AddTimestamp(cJSON *payload);
static void Payload_AddOptional(cJSON *payload, const char *key, const char *value);

cJSON *Payload_CreateBoot(const Config_t *config)
{
    cJSON *payload = cJSON_CreateObject();

    (void)cJSON_AddStringToObject(payload, "chargePointVendor", config->vendor);
    (void)cJSON_AddStringToObject(payload, "chargePointModel", config->model);
    Payload_AddOptional(payload, "chargePointSerialNumber", config->serialNumber);
    Payload_AddOptional(payload, "firmwareVersion", config->firmwareVersion);

    return payload;
}

cJSON *Payload_CreateStatus(const PayloadStatus_t *status)
{
    cJSON *payload = cJSON_CreateObject();

    (void)cJSON_AddNumberToObject(payload, "connectorId", (double)status->connectorId);
    (void)cJSON_AddStringToObject(payload, "status", status->status);
    (void)cJSON_AddStringToObject(payload, "errorCode", status->errorCode);
    if (status->errorDetail != NULL)
    {
        (void)cJSON_AddStringToObject(payload, "vendorErrorCode", status->errorDetail);
    }
    Payload_AddTimestamp(payload);

    return payload;
}

cJSON *Payload_CreateStart(const char *idTag, int32_t reservationId)
{
    cJSON *payload = cJSON_CreateObject();

    (void)cJSON_AddNumberToObject(payload, "connectorId", PAYLOAD_CONNECTOR_ID);
    (void)cJSON_AddStringToObject(payload, "idTag", idTag);
    (void)cJSON_AddNumberToObject(payload, "meterStart", 0.0);
    if (reservationId != PAYLOAD_NO_RESERVATION)
    {
        (void)cJSON_AddNumberToObject(payload, "reservationId", (double)reservationId);
    }
    Payload_AddTimestamp(payload);

    return payload;
}

cJSON *Payload_CreateStop(double energy, const char *reason, cJSON *transactionData)
{
    const double meterStop = floor((energy * PAYLOAD_WH_PER_KWH) + 0.5);
    cJSON *payload = cJSON_CreateObject();

    (void)cJSON_AddNumberToObject(payload, "meterStop", meterStop);
    Payload_AddOptional(payload, "reason", (reason != NULL) ? reason : "");
    if (transactionData != NULL)
    {
        cJSON_AddItemToObject(payload, "transactionData", transactionData);
    }
    Payload_AddTimestamp(payload);

    return payload;
}

cJSON *Payload_CreateMeterValue(const EvseData_t *data, const char *measurands, const char *context)
{
    char texts[PAYLOAD_MEASURAND_COUNT][PAYLOAD_VALUE_SIZE];
    cJSON *meterValue = cJSON_CreateObject();
    cJSON *samples = cJSON_AddArrayToObject(meterValue, "sampledValue");

    (void)snprintf(texts[PAYLOAD_VOLTAGE], PAYLOAD_VALUE_SIZE, "%.2f", data->voltage);
    (void)snprintf(texts[PAYLOAD_CURRENT], PAYLOAD_VALUE_SIZE, "%.2f", data->current);
    (void)snprintf(texts[PAYLOAD_POWER], PAYLOAD_VALUE_SIZE, "%.2f", data->power);
    (void)snprintf(texts[PAYLOAD_ENERGY], PAYLOAD_VALUE_SIZE, "%.3f", data->energy);
    (void)snprintf(texts[PAYLOAD_STATE_OF_CHARGE], PAYLOAD_VALUE_SIZE, "%u", (uint32_t)data->stateOfCharge);

    for (size_t i = 0U; i < (size_t)PAYLOAD_MEASURAND_COUNT; i++)
    {
        if (Payload_IsInList(measurands, measurandInfos[i].name))
        {
            cJSON *sample = cJSON_CreateObject();

            (void)cJSON_AddStringToObject(sample, "value", texts[i]);
            (void)cJSON_AddStringToObject(sample, "context", context);
            (void)cJSON_AddStringToObject(sample, "format", "Raw");
            (void)cJSON_AddStringToObject(sample, "measurand", measurandInfos[i].name);
            (void)cJSON_AddStringToObject(sample, "location", measurandInfos[i].location);
            (void)cJSON_AddStringToObject(sample, "unit", measurandInfos[i].unit);
            cJSON_AddItemToArray(samples, sample);
        }
    }

    Payload_AddTimestamp(meterValue);

    return meterValue;
}

bool Payload_IsMeasurand(const char *name)
{
    bool isKnown = false;

    for (size_t i = 0U; i < (size_t)PAYLOAD_MEASURAND_COUNT; i++)
    {
        isKnown = isKnown || (strcmp(name, measurandInfos[i].name) == 0);
    }

    return isKnown;
}

cJSON *Payload_CreateMeterValues(cJSON *meterValue)
{
    cJSON *payload = cJSON_CreateObject();
    cJSON *meterValues = cJSON_AddArrayToObject(payload, "meterValue");

    cJSON_AddItemToArray(meterValues, meterValue);
    (void)cJSON_AddNumberToObject(payload, "connectorId", PAYLOAD_CONNECTOR_ID);

    return payload;
}

/* No measurand is a part of another one, so searching the text is enough. */
static bool Payload_IsInList(const char *list, const char *name)
{
    return strstr(list, name) != NULL;
}

static void Payload_AddTimestamp(cJSON *payload)
{
    char timestamp[CLOCK_TEXT_SIZE];

    Clock_Format(Clock_GetUtc(), timestamp, sizeof(timestamp));
    (void)cJSON_AddStringToObject(payload, "timestamp", timestamp);
}

static void Payload_AddOptional(cJSON *payload, const char *key, const char *value)
{
    if (value[0] != '\0')
    {
        (void)cJSON_AddStringToObject(payload, key, value);
    }
}
