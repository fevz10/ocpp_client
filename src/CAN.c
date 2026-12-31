#include "CAN.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "Evse.h"
#include "Log.h"

#define CAN_INTERFACE           "can0"
#define CAN_READ_TIMEOUT_S      1

#define CAN_ID_CARD             0x001U      /* The same message as in wallboxHMI */
#define CAN_ID_STATUS           0x600U
#define CAN_ID_POWER            0x601U
#define CAN_ID_ENERGY           0x602U
#define CAN_ID_STATE_OF_CHARGE  (CAN_EFF_FLAG | 0x15110007U)

#define CAN_CARD_LENGTH         5U
#define CAN_STATUS_LENGTH       4U
#define CAN_POWER_LENGTH        4U
#define CAN_ENERGY_LENGTH       8U
#define CAN_SOC_LENGTH          3U

#define CAN_PLUG_STATE_MASK     0x38U
#define CAN_PLUG_STATE_SHIFT    3U
#define CAN_VOLTAGE_SCALE       0.1
#define CAN_CURRENT_SCALE       0.1
#define CAN_CURRENT_OFFSET      1000.0
#define CAN_ENERGY_SCALE        0.001

static int32_t canSocket = -1;
static pthread_t canThread;
static atomic_bool canIsRunning;

static bool CAN_Open(void);
static void *CAN_ReceiveThread(void *param);
static void CAN_Decode(const struct can_frame *frame, EvseData_t *data);
static void CAN_DecodeCard(const uint8_t *bytes);
static uint16_t CAN_ReadU16(const uint8_t *bytes);
static uint32_t CAN_ReadU32(const uint8_t *bytes);

bool CAN_Initialize(void)
{
    bool isReady = CAN_Open();

    if (isReady)
    {
        atomic_store(&canIsRunning, true);
        isReady = (pthread_create(&canThread, NULL, CAN_ReceiveThread, NULL) == 0);

        if (isReady)
        {
            LOG_INFO("[CAN] Receiving from %s", CAN_INTERFACE);
        }
        else
        {
            LOG_ERROR("[CAN] Cannot start the receive thread");
        }
    }

    if ((!isReady) && (canSocket >= 0))
    {
        (void)close(canSocket);
        canSocket = -1;
    }

    return isReady;
}

void CAN_Stop(void)
{
    atomic_store(&canIsRunning, false);
    (void)pthread_join(canThread, NULL);
    (void)close(canSocket);
    canSocket = -1;
}

static bool CAN_Open(void)
{
    bool isOpen = false;
    struct ifreq request;
    struct sockaddr_can address;
    const struct timeval timeout = { .tv_sec = CAN_READ_TIMEOUT_S, .tv_usec = 0 };

    (void)memset(&request, 0, sizeof(request));
    (void)memset(&address, 0, sizeof(address));
    (void)snprintf(request.ifr_name, sizeof(request.ifr_name), "%s", CAN_INTERFACE);

    canSocket = socket(PF_CAN, SOCK_RAW | SOCK_CLOEXEC, CAN_RAW);

    if (canSocket < 0)
    {
        LOG_ERROR("[CAN] Cannot create the socket: %s", strerror(errno));
    }
    else if (ioctl(canSocket, SIOCGIFINDEX, &request) < 0)
    {
        LOG_ERROR("[CAN] Cannot find %s: %s", CAN_INTERFACE, strerror(errno));
    }
    else if (setsockopt(canSocket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0)
    {
        LOG_ERROR("[CAN] Cannot set the read timeout: %s", strerror(errno));
    }
    else
    {
        address.can_family = AF_CAN;
        address.can_ifindex = request.ifr_ifindex;
        isOpen = (bind(canSocket, (const struct sockaddr *)&address, sizeof(address)) == 0);

        if (!isOpen)
        {
            LOG_ERROR("[CAN] Cannot bind to %s: %s", CAN_INTERFACE, strerror(errno));
        }
    }

    return isOpen;
}

static void *CAN_ReceiveThread(void *param)
{
    bool hasError = false;

    (void)param;

    while (atomic_load(&canIsRunning))
    {
        struct can_frame frame;
        const ssize_t length = read(canSocket, &frame, sizeof(frame));

        if (length == (ssize_t)sizeof(frame))
        {
            EvseData_t data;

            Evse_GetData(&data);
            CAN_Decode(&frame, &data);
            Evse_SetData(&data);
            hasError = false;
        }
        else if ((length < 0) && ((errno == EAGAIN) || (errno == EINTR)))
        {
            /* Nothing was received before the timeout. */
        }
        else
        {
            if (!hasError)
            {
                LOG_ERROR("[CAN] Read failed: %s", strerror(errno));
            }
            hasError = true;
            (void)sleep(1U);
        }
    }

    return NULL;
}

static void CAN_Decode(const struct can_frame *frame, EvseData_t *data)
{
    const uint8_t length = frame->can_dlc;

    if ((frame->can_id == CAN_ID_STATUS) && (length >= CAN_STATUS_LENGTH))
    {
        data->isValid = true;
        data->chargeState = frame->data[0];
        data->sessionResult = frame->data[1];
        data->plugState = (uint8_t)((frame->data[3] & CAN_PLUG_STATE_MASK) >> CAN_PLUG_STATE_SHIFT);
    }
    else if ((frame->can_id == CAN_ID_POWER) && (length >= CAN_POWER_LENGTH))
    {
        data->voltage = (double)CAN_ReadU16(&frame->data[0]) * CAN_VOLTAGE_SCALE;
        data->current = ((double)CAN_ReadU16(&frame->data[2]) * CAN_CURRENT_SCALE) - CAN_CURRENT_OFFSET;
        data->power = data->voltage * data->current;
    }
    else if ((frame->can_id == CAN_ID_ENERGY) && (length >= CAN_ENERGY_LENGTH))
    {
        data->energy = (double)CAN_ReadU32(&frame->data[4]) * CAN_ENERGY_SCALE;
    }
    else if ((frame->can_id == CAN_ID_STATE_OF_CHARGE) && (length >= CAN_SOC_LENGTH))
    {
        data->stateOfCharge = frame->data[2];
    }
    else if ((frame->can_id == CAN_ID_CARD) && (length >= CAN_CARD_LENGTH))
    {
        CAN_DecodeCard(frame->data);
    }
    else
    {
        /* Not used by this client. */
    }
}

static void CAN_DecodeCard(const uint8_t *bytes)
{
    char tag[EVSE_TAG_SIZE];

    (void)snprintf(tag, sizeof(tag), "%02X%02X%02X%02X%02X", (uint32_t)bytes[0], (uint32_t)bytes[1],
                   (uint32_t)bytes[2], (uint32_t)bytes[3], (uint32_t)bytes[4]);

    if (strcmp(tag, "0000000000") != 0)
    {
        Evse_PresentTag(tag);
    }
}

static uint16_t CAN_ReadU16(const uint8_t *bytes)
{
    return (uint16_t)((uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U));
}

static uint32_t CAN_ReadU32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
           ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
}
