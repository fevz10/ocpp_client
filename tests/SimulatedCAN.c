/* Replaces src/CAN.c in ocpp_client_sim. Reads "<charge state> <plug state> <energy>" lines from stdin. */
#include "CAN.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

#include "Evse.h"

static pthread_t simulatorThread;

static void *CAN_SimulatorThread(void *param)
{
    char line[64];

    (void)param;

    while (fgets(line, sizeof(line), stdin) != NULL)
    {
        unsigned int chargeState;
        unsigned int plugState;
        double energy;

        if (sscanf(line, "%u %u %lf", &chargeState, &plugState, &energy) == 3)
        {
            const EvseData_t data =
            {
                .isValid = true,
                .chargeState = (uint8_t)chargeState,
                .plugState = (uint8_t)plugState,
                .stateOfCharge = 55U,
                .voltage = 400.0,
                .current = 125.0,
                .power = 50000.0,
                .energy = energy
            };
            Evse_SetData(&data);
        }
    }

    return NULL;
}

bool CAN_Initialize(void)
{
    return pthread_create(&simulatorThread, NULL, CAN_SimulatorThread, NULL) == 0;
}

void CAN_Stop(void)
{
    (void)pthread_join(simulatorThread, NULL);
}
