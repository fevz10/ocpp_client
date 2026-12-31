#include "Hmi.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "Clock.h"
#include "Log.h"

#ifndef HMI_FIFO
#define HMI_FIFO    "/tmp/myfifo"
#endif

#ifndef HMI_STATUS_FILE
#define HMI_STATUS_FILE "/tmp/ocpp_status"
#endif

#define HMI_STATUS_INTERVAL_S   2
#define HMI_STATUS_SIZE         40U

bool Hmi_Send(const char *command)
{
    bool isSent = false;
    /* O_NONBLOCK: a missing HMI must not stop the communication with the server. */
    const int32_t fifo = open(HMI_FIFO, O_WRONLY | O_NONBLOCK | O_CLOEXEC);

    if (fifo < 0)
    {
        LOG_ERROR("[HMI] Cannot open %s: %s", HMI_FIFO, strerror(errno));
    }
    else
    {
        const size_t length = strlen(command) + 1U;

        isSent = (write(fifo, command, length) == (ssize_t)length);
        (void)close(fifo);

        if (isSent)
        {
            LOG_INFO("[HMI] Sent %s", command);
        }
        else
        {
            LOG_ERROR("[HMI] Cannot send %s: %s", command, strerror(errno));
        }
    }

    return isSent;
}

void Hmi_PublishStatus(const char *status, bool isOnline)
{
    static char lastText[HMI_STATUS_SIZE];
    static int64_t nextWriteAt;
    const int64_t now = Clock_GetSeconds();
    char text[HMI_STATUS_SIZE];

    (void)snprintf(text, sizeof(text), "%s %s\n", status, isOnline ? "Online" : "Offline");

    if ((strcmp(text, lastText) != 0) || (now >= nextWriteAt))
    {
        FILE *file = fopen(HMI_STATUS_FILE ".new", "w");

        if (file != NULL)
        {
            const bool isWritten = (fputs(text, file) >= 0);

            /* The HMI never sees an incomplete file. */
            if ((fclose(file) == 0) && isWritten)
            {
                (void)rename(HMI_STATUS_FILE ".new", HMI_STATUS_FILE);
            }
        }
        (void)snprintf(lastText, sizeof(lastText), "%s", text);
        nextWriteAt = now + HMI_STATUS_INTERVAL_S;
    }
}
