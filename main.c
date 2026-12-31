#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <unistd.h>

#include "Auth.h"
#include "CAN.h"
#include "Charging.h"
#include "Client.h"
#include "Config.h"
#include "Connector.h"
#include "Diagnostics.h"
#include "Firmware.h"
#include "Log.h"
#include "Ocpp.h"
#include "Session.h"
#include "Settings.h"
#include "Station.h"
#include "Storage.h"

#define CONFIG_FILE         "config.json"
#define MAIN_PATH_SIZE      1024U

static volatile sig_atomic_t isRunning = 1;

static void Main_OnSignal(int signalNumber)
{
    (void)signalNumber;
    isRunning = 0;
}

static void Main_Run(void)
{
    while ((isRunning != 0) && (!Station_IsRestartWanted()))
    {
        Client_Process();
        Session_Process();
        Charging_Process();
        Station_Process();
        Firmware_Process();
        Diagnostics_Process();
    }
}

static void Main_Initialize(const Config_t *config)
{
    (void)Storage_Initialize();
    Settings_Initialize(config);
    Auth_Initialize();
    Connector_Initialize();
    Charging_Initialize(config);
    Session_Initialize(config);
    Station_Initialize(config);
    Ocpp_Initialize(config);
    Firmware_Initialize();
    Diagnostics_Initialize(config);
}

static void Main_Destroy(void)
{
    Diagnostics_Destroy();
    Firmware_Destroy();
    Station_Destroy();
    Session_Destroy();
    Charging_Destroy();
    Auth_Destroy();
    Ocpp_Destroy();
}

/* Replaces this process by a new one. The path is read before an update can replace the file. */
static void Main_Restart(const char *path, char *arguments[])
{
    LOG_INFO("[MAIN] Restarting %s", path);
    (void)execv(path, arguments);
    LOG_ERROR("[MAIN] Cannot restart");
}

int main(int argc, char *argv[])
{
    static Config_t config;
    char path[MAIN_PATH_SIZE] = { 0 };
    int exitCode = EXIT_FAILURE;

    (void)argc;
    (void)signal(SIGINT, Main_OnSignal);
    (void)signal(SIGTERM, Main_OnSignal);
    (void)signal(SIGPIPE, SIG_IGN);     /* The HMI can close the FIFO at any time. */

    if (readlink("/proc/self/exe", path, sizeof(path) - 1U) < 0)
    {
        LOG_ERROR("[MAIN] Cannot find the path of the program");
    }

    if (Config_Load(CONFIG_FILE, &config) && CAN_Initialize())
    {
        Main_Initialize(&config);

        if (Client_Initialize(&config))
        {
            Main_Run();
            Client_Destroy();
            exitCode = EXIT_SUCCESS;
        }

        Main_Destroy();
        CAN_Stop();

        if ((isRunning != 0) && Station_IsRestartWanted())
        {
            Main_Restart(path, argv);
            exitCode = EXIT_FAILURE;
        }
    }

    return exitCode;
}
