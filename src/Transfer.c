#include "Transfer.h"

#include <stddef.h>
#include <string.h>

#include "Clock.h"
#include "Log.h"

#define TRANSFER_TIMEOUT_S  3600

static void Transfer_Run(Transfer_t *transfer);

bool Transfer_IsSupported(const char *url)
{
    static const char *const schemes[] = { "http://", "https://", "ftp://", "ftps://" };
    bool isSupported = false;

    for (size_t i = 0U; i < (sizeof(schemes) / sizeof(schemes[0])); i++)
    {
        isSupported = isSupported || (strncmp(url, schemes[i], strlen(schemes[i])) == 0);
    }

    return isSupported && (strlen(url) < TRANSFER_URL_SIZE);
}

void Transfer_Start(Transfer_t *transfer)
{
    transfer->retryAt = 0;
    Transfer_Run(transfer);
}

ProcessState_t Transfer_Poll(Transfer_t *transfer)
{
    ProcessState_t state = PROCESS_RUNNING;

    if (transfer->retryAt == 0)
    {
        state = Process_Poll(&transfer->process);

        if ((state == PROCESS_FAILED) && (transfer->retries > 0))
        {
            LOG_ERROR("[TRANSFER] Failed, next attempt in %d s", transfer->retryInterval);
            transfer->retries--;
            transfer->retryAt = Clock_GetSeconds() + transfer->retryInterval;
            state = PROCESS_RUNNING;
        }
    }
    else if (Clock_GetSeconds() >= transfer->retryAt)
    {
        transfer->retryAt = 0;
        Transfer_Run(transfer);
    }
    else
    {
        /* Waits for the next attempt. */
    }

    return state;
}

/*
 * No shell is involved and curl reads no .curlrc, so nothing in the address can start another
 * command. Files of the station cannot be read either, because file:// is not allowed.
 */
static void Transfer_Run(Transfer_t *transfer)
{
    const char *const arguments[] =
    {
        "curl", "--disable", "--silent", "--show-error", "--fail", "--globoff",
        "--proto", "=http,https,ftp,ftps", "--location", "--proto-redir", "=https",
        "--connect-timeout", "30", "--max-filesize", "536870912",
        transfer->isUpload ? "--upload-file" : "--output", transfer->path,
        "--url", transfer->url, NULL
    };

    (void)Process_Start(&transfer->process, arguments, TRANSFER_TIMEOUT_S);
}
