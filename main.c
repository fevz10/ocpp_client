#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>

#include "CAN.h"
#include "Client.h"
#include "Config.h"
#include "Ocpp.h"
#include "Session.h"

#define CONFIG_FILE "config.json"

static volatile sig_atomic_t isRunning = 1;

static void Main_OnSignal(int signalNumber)
{
    (void)signalNumber;
    isRunning = 0;
}

static void Main_Run(void)
{
    while (isRunning != 0)
    {
        Client_Process();
        Session_Process();
    }
}

int main(void)
{
    static Config_t config;
    int exitCode = EXIT_FAILURE;

    (void)signal(SIGINT, Main_OnSignal);
    (void)signal(SIGTERM, Main_OnSignal);
    (void)signal(SIGPIPE, SIG_IGN);     /* The HMI can close the FIFO at any time. */

    if (Config_Load(CONFIG_FILE, &config) && CAN_Initialize())
    {
        Ocpp_Initialize(&config);

        if (Client_Initialize(&config))
        {
            Main_Run();
            Client_Destroy();
            exitCode = EXIT_SUCCESS;
        }

        Ocpp_Destroy();
        CAN_Stop();
    }

    return exitCode;
}
