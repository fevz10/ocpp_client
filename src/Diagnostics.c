#include "Diagnostics.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "Clock.h"
#include "Evse.h"
#include "Log.h"
#include "Ocpp.h"
#include "Storage.h"
#include "Transfer.h"

#define DIAGNOSTICS_FILE        "diagnostics.txt"
#define DIAGNOSTICS_NAME_SIZE   (CONFIG_NAME_SIZE + 48U)

static const Config_t *diagnosticsConfig;
static bool isUploading;
static Transfer_t upload;
static char fileName[DIAGNOSTICS_NAME_SIZE];

static bool Diagnostics_Write(const DiagnosticsRequest_t *request);
static void Diagnostics_CreateName(void);
static void Diagnostics_Send(const char *status);

void Diagnostics_Initialize(const Config_t *config)
{
    diagnosticsConfig = config;
}

void Diagnostics_Destroy(void)
{
    Process_Kill(&upload.process);
}

void Diagnostics_Process(void)
{
    if (isUploading)
    {
        const ProcessState_t state = Transfer_Poll(&upload);

        if (state != PROCESS_RUNNING)
        {
            isUploading = false;
            (void)unlink(upload.path);
            Diagnostics_Send((state == PROCESS_SUCCEEDED) ? "Uploaded" : "UploadFailed");
        }
    }
}

const char *Diagnostics_Request(const DiagnosticsRequest_t *request)
{
    const char *name = NULL;

    Process_Kill(&upload.process);
    isUploading = false;
    Storage_GetPath(DIAGNOSTICS_FILE, upload.path, sizeof(upload.path));

    if (Diagnostics_Write(request))
    {
        const size_t length = strlen(request->location);
        int32_t used;

        Diagnostics_CreateName();

        if (strchr(request->location, '?') != NULL)
        {
            /* A prepared address for exactly one file, for example of a cloud storage. */
            used = snprintf(upload.url, sizeof(upload.url), "%s", request->location);
        }
        else
        {
            used = snprintf(upload.url, sizeof(upload.url), "%s%s%s", request->location,
                            (request->location[length - 1U] == '/') ? "" : "/", fileName);
        }

        if ((used > 0) && ((size_t)used < sizeof(upload.url)))
        {
            upload.isUpload = true;
            upload.retries = request->retries;
            upload.retryInterval = request->retryInterval;
            Transfer_Start(&upload);
            Diagnostics_Send("Uploading");
            isUploading = true;
            name = fileName;
        }
    }

    return name;
}

void Diagnostics_TriggerStatus(void)
{
    cJSON *payload = cJSON_CreateObject();

    (void)cJSON_AddStringToObject(payload, "status", isUploading ? "Uploading" : "Idle");
    Ocpp_Trigger(OCPP_ACTION_DIAGNOSTICS, payload);
}

static bool Diagnostics_Write(const DiagnosticsRequest_t *request)
{
    bool isWritten = false;
    char now[CLOCK_TEXT_SIZE];
    EvseData_t data;
    FILE *file = fopen(upload.path, "w");

    Clock_Format(Clock_GetUtc(), now, sizeof(now));
    Evse_GetData(&data);

    if (file != NULL)
    {
        (void)fprintf(file, "Time: %s\nCharge point: %s\nVendor: %s\nModel: %s\nSerial number: %s\nFirmware: %s\n",
                      now, diagnosticsConfig->chargePointId, diagnosticsConfig->vendor, diagnosticsConfig->model,
                      diagnosticsConfig->serialNumber, diagnosticsConfig->firmwareVersion);
        (void)fprintf(file, "Charge state: %u\nPlug state: %u\nSession result: %u (%s)\n",
                      (uint32_t)data.chargeState, (uint32_t)data.plugState, (uint32_t)data.sessionResult,
                      Evse_GetErrorDetail(data.sessionResult));
        (void)fprintf(file, "Voltage: %.1f V\nCurrent: %.1f A\nEnergy: %.3f kWh\n\n",
                      data.voltage, data.current, data.energy);
        Log_Write(file, request->startTime, request->stopTime);
        isWritten = (ferror(file) == 0);
        isWritten = (fclose(file) == 0) && isWritten;
    }

    if (!isWritten)
    {
        LOG_ERROR("[DIAGNOSTICS] Cannot write %s", upload.path);
    }

    return isWritten;
}

/* For example diagnostics_CP001_20270101T120000Z.txt */
static void Diagnostics_CreateName(void)
{
    char id[CONFIG_NAME_SIZE];
    char now[CLOCK_TEXT_SIZE];
    size_t used = 0U;

    (void)snprintf(id, sizeof(id), "%s", diagnosticsConfig->chargePointId);
    for (size_t i = 0U; id[i] != '\0'; i++)
    {
        if (isalnum((int)(uint8_t)id[i]) == 0)
        {
            id[i] = '_';
        }
    }

    /* 2027-01-01T12:00:00.000Z without the separators and the fraction. */
    Clock_Format(Clock_GetUtc(), now, sizeof(now));
    for (size_t i = 0U; (now[i] != '\0') && (now[i] != '.'); i++)
    {
        if ((now[i] != '-') && (now[i] != ':'))
        {
            now[used] = now[i];
            used++;
        }
    }
    now[used] = '\0';

    (void)snprintf(fileName, sizeof(fileName), "diagnostics_%s_%sZ.txt", id, now);
}

static void Diagnostics_Send(const char *status)
{
    cJSON *payload = cJSON_CreateObject();

    LOG_INFO("[DIAGNOSTICS] %s", status);
    (void)cJSON_AddStringToObject(payload, "status", status);
    Ocpp_QueueNotification(OCPP_ACTION_DIAGNOSTICS, payload);
}
