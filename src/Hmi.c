#include "Hmi.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include "Log.h"

#ifndef HMI_FIFO
#define HMI_FIFO    "/tmp/myfifo"
#endif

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
