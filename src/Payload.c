#include "Payload.h"

#include <stddef.h>
#include <stdio.h>
#include <time.h>

#define PAYLOAD_CONNECTOR_ID    1.0
#define PAYLOAD_TIMESTAMP_SIZE  30U
#define PAYLOAD_VALUE_SIZE      32U
#define PAYLOAD_WH_PER_KWH      1000.0

typedef struct
{
    const char *value;
    const char *measurand;
    const char *location;
    const char *unit;
} Sample_t;

static void Payload_GetTimestamp(char *text, size_t size);
static void Payload_AddSample(cJSON *samples, const Sample_t *sample);

cJSON *Payload_CreateBoot(const char *vendor, const char *model)
{
    cJSON *payload = cJSON_CreateObject();

    (void)cJSON_AddStringToObject(payload, "chargePointVendor", vendor);
    (void)cJSON_AddStringToObject(payload, "chargePointModel", model);

    return payload;
}

cJSON *Payload_CreateStatus(const char *status, uint8_t sessionResult)
{
    cJSON *payload = cJSON_CreateObject();

    (void)cJSON_AddNumberToObject(payload, "connectorId", PAYLOAD_CONNECTOR_ID);
    (void)cJSON_AddStringToObject(payload, "status", status);
    (void)cJSON_AddStringToObject(payload, "errorCode", Evse_GetErrorCode(sessionResult));
    (void)cJSON_AddStringToObject(payload, "vendorErrorCode", Evse_GetErrorDetail(sessionResult));

    return payload;
}

cJSON *Payload_CreateStart(const char *idTag)
{
    char timestamp[PAYLOAD_TIMESTAMP_SIZE];
    cJSON *payload = cJSON_CreateObject();

    Payload_GetTimestamp(timestamp, sizeof(timestamp));
    (void)cJSON_AddNumberToObject(payload, "connectorId", PAYLOAD_CONNECTOR_ID);
    (void)cJSON_AddStringToObject(payload, "idTag", idTag);
    (void)cJSON_AddNumberToObject(payload, "meterStart", 0.0);
    (void)cJSON_AddStringToObject(payload, "timestamp", timestamp);

    return payload;
}

cJSON *Payload_CreateStop(double energy)
{
    char timestamp[PAYLOAD_TIMESTAMP_SIZE];
    const int32_t meterStop = (int32_t)(energy * PAYLOAD_WH_PER_KWH);
    cJSON *payload = cJSON_CreateObject();

    Payload_GetTimestamp(timestamp, sizeof(timestamp));
    (void)cJSON_AddNumberToObject(payload, "meterStop", (double)meterStop);
    (void)cJSON_AddStringToObject(payload, "timestamp", timestamp);

    return payload;
}

cJSON *Payload_CreateMeterValues(const EvseData_t *data)
{
    char timestamp[PAYLOAD_TIMESTAMP_SIZE];
    char voltage[PAYLOAD_VALUE_SIZE];
    char current[PAYLOAD_VALUE_SIZE];
    char power[PAYLOAD_VALUE_SIZE];
    char energy[PAYLOAD_VALUE_SIZE];
    char stateOfCharge[PAYLOAD_VALUE_SIZE];
    const Sample_t samples[] =
    {
        { voltage,       "Voltage",                       "Inlet",  "V" },
        { current,       "Current.Import",                "Outlet", "A" },
        { power,         "Power.Active.Import",           "Outlet", "W" },
        { energy,        "Energy.Active.Import.Register", "Outlet", "kWh" },
        { stateOfCharge, "SoC",                           "EV",     "Percent" }
    };
    cJSON *payload = cJSON_CreateObject();
    cJSON *meterValues = cJSON_AddArrayToObject(payload, "meterValue");
    cJSON *meterValue = cJSON_CreateObject();
    cJSON *sampledValues = cJSON_AddArrayToObject(meterValue, "sampledValue");

    Payload_GetTimestamp(timestamp, sizeof(timestamp));
    (void)snprintf(voltage, sizeof(voltage), "%.2f", data->voltage);
    (void)snprintf(current, sizeof(current), "%.2f", data->current);
    (void)snprintf(power, sizeof(power), "%.2f", data->power);
    (void)snprintf(energy, sizeof(energy), "%.3f", data->energy);
    (void)snprintf(stateOfCharge, sizeof(stateOfCharge), "%u", (uint32_t)data->stateOfCharge);

    for (size_t i = 0U; i < (sizeof(samples) / sizeof(samples[0])); i++)
    {
        Payload_AddSample(sampledValues, &samples[i]);
    }

    (void)cJSON_AddStringToObject(meterValue, "timestamp", timestamp);
    cJSON_AddItemToArray(meterValues, meterValue);
    (void)cJSON_AddNumberToObject(payload, "connectorId", PAYLOAD_CONNECTOR_ID);

    return payload;
}

static void Payload_AddSample(cJSON *samples, const Sample_t *sample)
{
    cJSON *item = cJSON_CreateObject();

    (void)cJSON_AddStringToObject(item, "value", sample->value);
    (void)cJSON_AddStringToObject(item, "context", "Sample.Periodic");
    (void)cJSON_AddStringToObject(item, "format", "Raw");
    (void)cJSON_AddStringToObject(item, "measurand", sample->measurand);
    (void)cJSON_AddStringToObject(item, "location", sample->location);
    (void)cJSON_AddStringToObject(item, "unit", sample->unit);
    cJSON_AddItemToArray(samples, item);
}

static void Payload_GetTimestamp(char *text, size_t size)
{
    struct tm utc;
    const time_t now = time(NULL);

    (void)gmtime_r(&now, &utc);
    (void)strftime(text, size, "%Y-%m-%dT%H:%M:%S.000Z", &utc);
}
