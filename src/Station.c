#include "Station.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "Clock.h"
#include "Log.h"
#include "Ocpp.h"
#include "Session.h"
#include "Settings.h"
#include "cJSON.h"

#define STATION_CALL_ID_SIZE        64U
#define STATION_NUMBER_SIZE         12U
#define STATION_SCRIPT_TIMEOUT_S    20
#define STATION_INSTALL_TIMEOUT_S   1800
/* Time to stop the transaction and to deliver the last messages. */
#define STATION_STOP_TIMEOUT_S      30
/* The script "reset" has returned, the station should go down. */
#define STATION_REBOOT_TIMEOUT_S    60

typedef enum
{
    STATION_RESET_NONE,
    STATION_RESET_STOPPING,
    STATION_RESET_SCRIPT,
    STATION_RESET_REBOOTING,
    STATION_RESET_RESTART       /* Only the client restarts */
} StationReset_t;

static const Config_t *stationConfig;

static StationReset_t resetState;
static bool isHardReset;
static int32_t resetAttempts;
static int64_t resetDeadline;
static Process_t resetProcess;

static bool isUnlockWanted;
static char unlockCallId[STATION_CALL_ID_SIZE];
static int64_t unlockDeadline;
static Process_t unlockProcess;

static bool Station_HasScript(void);
static bool Station_RunScript(Process_t *process, const char *action);
static void Station_ProcessReset(void);
static void Station_RunReset(void);
static void Station_ProcessUnlock(void);
static void Station_FinishUnlock(bool isUnlocked);

void Station_Initialize(const Config_t *config)
{
    stationConfig = config;
}

void Station_Destroy(void)
{
    Process_Kill(&resetProcess);
    Process_Kill(&unlockProcess);
}

void Station_Process(void)
{
    Station_ProcessReset();
    Station_ProcessUnlock();
}

bool Station_RequestReset(bool isHard)
{
    const bool isPossible = (resetState == STATION_RESET_NONE) && ((!isHard) || Station_HasScript());

    if (isPossible)
    {
        LOG_INFO("[STATION] %s reset", isHard ? "Hard" : "Soft");
        isHardReset = isHard;
        resetAttempts = 0;
        resetState = STATION_RESET_STOPPING;
        resetDeadline = Clock_GetSeconds() + STATION_STOP_TIMEOUT_S;
        Session_RequestStop(isHard ? "HardReset" : "SoftReset");
    }

    return isPossible;
}

bool Station_RequestUnlock(const char *callId)
{
    const bool isPossible = Station_HasScript();

    if (isPossible)
    {
        if (isUnlockWanted)
        {
            Station_FinishUnlock(false);
        }
        isUnlockWanted = true;
        (void)snprintf(unlockCallId, sizeof(unlockCallId), "%s", callId);
        unlockDeadline = Clock_GetSeconds() + STATION_STOP_TIMEOUT_S;
        Session_RequestStop("UnlockCommand");
    }

    return isPossible;
}

bool Station_CanInstall(void)
{
    return Station_HasScript();
}

bool Station_StartInstallation(Process_t *process, const char *path)
{
    const char *const arguments[] = { stationConfig->stationScript, "install", path, NULL };

    LOG_INFO("[STATION] Running %s install %s", stationConfig->stationScript, path);

    return Process_Start(process, arguments, STATION_INSTALL_TIMEOUT_S);
}

bool Station_StartLimit(Process_t *process, int32_t watts, int32_t amperes)
{
    char wattsText[STATION_NUMBER_SIZE];
    char amperesText[STATION_NUMBER_SIZE];
    const char *const arguments[] = { stationConfig->stationScript, "limit", wattsText, amperesText, NULL };

    (void)snprintf(wattsText, sizeof(wattsText), "%d", watts);
    (void)snprintf(amperesText, sizeof(amperesText), "%d", amperes);
    LOG_INFO("[STATION] Running %s limit %s %s", stationConfig->stationScript, wattsText, amperesText);

    return Process_Start(process, arguments, STATION_SCRIPT_TIMEOUT_S);
}

bool Station_IsRestartWanted(void)
{
    return resetState == STATION_RESET_RESTART;
}

static bool Station_HasScript(void)
{
    return stationConfig->stationScript[0] != '\0';
}

static bool Station_RunScript(Process_t *process, const char *action)
{
    const char *const arguments[] = { stationConfig->stationScript, action, NULL };

    LOG_INFO("[STATION] Running %s %s", stationConfig->stationScript, action);

    return Process_Start(process, arguments, STATION_SCRIPT_TIMEOUT_S);
}

static void Station_ProcessReset(void)
{
    const int64_t now = Clock_GetSeconds();

    switch (resetState)
    {
        case STATION_RESET_STOPPING:
            /* Messages that cannot be sent now stay on the disk. */
            if (((!Session_IsCharging()) && Ocpp_IsIdle()) || (now >= resetDeadline))
            {
                Station_RunReset();
            }
            break;
        case STATION_RESET_SCRIPT:
            if (Process_Poll(&resetProcess) == PROCESS_SUCCEEDED)
            {
                resetState = STATION_RESET_REBOOTING;
                resetDeadline = now + STATION_REBOOT_TIMEOUT_S;
            }
            else if (Process_Poll(&resetProcess) == PROCESS_FAILED)
            {
                Station_RunReset();
            }
            else
            {
                /* Still running. */
            }
            break;
        case STATION_RESET_REBOOTING:
            if (now >= resetDeadline)
            {
                LOG_ERROR("[STATION] The station did not go down, restarting the client");
                resetState = STATION_RESET_RESTART;
            }
            break;
        case STATION_RESET_NONE:
        case STATION_RESET_RESTART:
        default:
            /* Nothing to do. */
            break;
    }
}

static void Station_RunReset(void)
{
    if (isHardReset && (resetAttempts <= Settings_GetInteger(SETTING_RESET_RETRIES)))
    {
        resetAttempts++;
        resetState = STATION_RESET_SCRIPT;
        (void)Station_RunScript(&resetProcess, "reset");
    }
    else
    {
        /* A soft reset, or the best that is left when the script fails. */
        resetState = STATION_RESET_RESTART;
    }
}

static void Station_ProcessUnlock(void)
{
    if (isUnlockWanted)
    {
        const ProcessState_t state = Process_Poll(&unlockProcess);

        if (state == PROCESS_IDLE)
        {
            if (!Session_IsCharging())
            {
                (void)Station_RunScript(&unlockProcess, "unlock");
            }
            else if (Clock_GetSeconds() >= unlockDeadline)
            {
                LOG_ERROR("[STATION] The transaction did not stop, the connector stays locked");
                Station_FinishUnlock(false);
            }
            else
            {
                /* Waits for the end of the transaction. */
            }
        }
        else if (state != PROCESS_RUNNING)
        {
            Station_FinishUnlock(state == PROCESS_SUCCEEDED);
        }
        else
        {
            /* Still running. */
        }
    }
}

static void Station_FinishUnlock(bool isUnlocked)
{
    cJSON *result = cJSON_CreateObject();

    (void)cJSON_AddStringToObject(result, "status", isUnlocked ? "Unlocked" : "UnlockFailed");
    Ocpp_SendResult(unlockCallId, result);
    Process_Kill(&unlockProcess);
    isUnlockWanted = false;
}
