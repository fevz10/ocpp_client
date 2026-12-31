#include "Firmware.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "Clock.h"
#include "Connector.h"
#include "Json.h"
#include "Log.h"
#include "Ocpp.h"
#include "Process.h"
#include "Session.h"
#include "Station.h"
#include "Storage.h"
#include "Transfer.h"

#define FIRMWARE_REQUEST_FILE   "firmware.json"
#define FIRMWARE_IMAGE_FILE     "firmware.bin"

typedef enum
{
    FIRMWARE_IDLE,
    FIRMWARE_WAIT_DATE,
    FIRMWARE_DOWNLOADING,
    FIRMWARE_WAIT_SESSION,
    FIRMWARE_INSTALLING,
    FIRMWARE_STATE_COUNT
} FirmwareState_t;

static FirmwareState_t firmwareState;
static int64_t retrieveDate;
static Transfer_t download;
static Process_t installation;

static void Firmware_ProcessDownload(void);
static void Firmware_ProcessInstallation(void);
static void Firmware_Finish(const char *status);
static void Firmware_Send(const char *status);
static void Firmware_Save(void);

void Firmware_Initialize(void)
{
    FirmwareRequest_t request = { NULL, 0, 0, 0 };
    cJSON *file = Storage_Load(FIRMWARE_REQUEST_FILE);

    request.location = Json_GetString(file, "location");

    if ((request.location != NULL) && Json_GetTime(file, "retrieveDate", &request.retrieveDate) &&
        Json_GetInteger(file, "retries", &request.retries) &&
        Json_GetInteger(file, "retryInterval", &request.retryInterval))
    {
        Firmware_Request(&request);
    }
    cJSON_Delete(file);
}

void Firmware_Destroy(void)
{
    Process_Kill(&download.process);
    Process_Kill(&installation);
}

void Firmware_Process(void)
{
    switch (firmwareState)
    {
        case FIRMWARE_WAIT_DATE:
            /* The date can be compared only after the server has told the time. */
            if (Ocpp_IsAccepted() && (Clock_GetUtc() >= retrieveDate))
            {
                Firmware_Send("Downloading");
                Transfer_Start(&download);
                firmwareState = FIRMWARE_DOWNLOADING;
            }
            break;
        case FIRMWARE_DOWNLOADING:
            Firmware_ProcessDownload();
            break;
        case FIRMWARE_WAIT_SESSION:
            if (!Session_IsCharging())
            {
                /* A failed installation must not start again after every restart. */
                Storage_Remove(FIRMWARE_REQUEST_FILE);
                Firmware_Send("Installing");
                (void)Station_StartInstallation(&installation, download.path);
                firmwareState = FIRMWARE_INSTALLING;
            }
            break;
        case FIRMWARE_INSTALLING:
            Firmware_ProcessInstallation();
            break;
        case FIRMWARE_IDLE:
        case FIRMWARE_STATE_COUNT:
        default:
            /* Nothing to do. */
            break;
    }
}

bool Firmware_IsInstalling(void)
{
    return firmwareState == FIRMWARE_INSTALLING;
}

void Firmware_Request(const FirmwareRequest_t *request)
{
    Process_Kill(&download.process);
    Connector_SetBlocked(false);

    (void)snprintf(download.url, sizeof(download.url), "%s", request->location);
    Storage_GetPath(FIRMWARE_IMAGE_FILE, download.path, sizeof(download.path));
    download.isUpload = false;
    download.retries = request->retries;
    download.retryInterval = request->retryInterval;
    retrieveDate = request->retrieveDate;
    firmwareState = FIRMWARE_WAIT_DATE;
    Firmware_Save();
}

void Firmware_TriggerStatus(void)
{
    static const char *const names[FIRMWARE_STATE_COUNT] =
    {
        [FIRMWARE_IDLE] = "Idle", [FIRMWARE_WAIT_DATE] = "Idle", [FIRMWARE_DOWNLOADING] = "Downloading",
        [FIRMWARE_WAIT_SESSION] = "Downloaded", [FIRMWARE_INSTALLING] = "Installing"
    };
    cJSON *payload = cJSON_CreateObject();

    (void)cJSON_AddStringToObject(payload, "status", names[firmwareState]);
    Ocpp_Trigger(OCPP_ACTION_FIRMWARE, payload);
}

static void Firmware_ProcessDownload(void)
{
    const ProcessState_t state = Transfer_Poll(&download);

    if (state == PROCESS_SUCCEEDED)
    {
        Firmware_Send("Downloaded");
        /* No new session may start while the installation waits for the running one. */
        Connector_SetBlocked(true);
        firmwareState = FIRMWARE_WAIT_SESSION;
    }
    else if (state == PROCESS_FAILED)
    {
        Firmware_Finish("DownloadFailed");
    }
    else
    {
        /* Still running. */
    }
}

static void Firmware_ProcessInstallation(void)
{
    const ProcessState_t state = Process_Poll(&installation);

    if (state == PROCESS_SUCCEEDED)
    {
        Firmware_Finish("Installed");
        /* The status is delivered before the reset. */
        (void)Station_RequestReset(true);
    }
    else if (state == PROCESS_FAILED)
    {
        Firmware_Finish("InstallationFailed");
    }
    else
    {
        /* Still running. */
    }
}

static void Firmware_Finish(const char *status)
{
    LOG_INFO("[FIRMWARE] %s", status);
    Firmware_Send(status);
    Connector_SetBlocked(false);
    (void)unlink(download.path);
    Storage_Remove(FIRMWARE_REQUEST_FILE);
    firmwareState = FIRMWARE_IDLE;
}

static void Firmware_Send(const char *status)
{
    cJSON *payload = cJSON_CreateObject();

    (void)cJSON_AddStringToObject(payload, "status", status);
    Ocpp_QueueNotification(OCPP_ACTION_FIRMWARE, payload);
}

static void Firmware_Save(void)
{
    char date[CLOCK_TEXT_SIZE];
    cJSON *file = cJSON_CreateObject();

    Clock_Format(retrieveDate, date, sizeof(date));
    (void)cJSON_AddStringToObject(file, "location", download.url);
    (void)cJSON_AddStringToObject(file, "retrieveDate", date);
    (void)cJSON_AddNumberToObject(file, "retries", (double)download.retries);
    (void)cJSON_AddNumberToObject(file, "retryInterval", (double)download.retryInterval);
    (void)Storage_Save(FIRMWARE_REQUEST_FILE, file);
    cJSON_Delete(file);
}
