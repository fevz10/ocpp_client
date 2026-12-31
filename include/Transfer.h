#ifndef TRANSFER_H
#define TRANSFER_H

#include <stdbool.h>
#include <stdint.h>

#include "Process.h"

#define TRANSFER_URL_SIZE   2048U
#define TRANSFER_PATH_SIZE  256U

#define TRANSFER_DEFAULT_RETRIES    2
#define TRANSFER_DEFAULT_INTERVAL_S 60

/* Copies one file from or to a server with curl and repeats it when it fails. */
typedef struct
{
    char      url[TRANSFER_URL_SIZE];
    char      path[TRANSFER_PATH_SIZE];
    bool      isUpload;
    int32_t   retries;              /* The ones that are left */
    int32_t   retryInterval;        /* s */
    int64_t   retryAt;              /* 0: no retry is planned */
    Process_t process;
} Transfer_t;

/* http, https, ftp and ftps, as reported in SupportedFileTransferProtocols. */
bool Transfer_IsSupported(const char *url);

/* The other members are set by the caller. */
void Transfer_Start(Transfer_t *transfer);
ProcessState_t Transfer_Poll(Transfer_t *transfer);

#endif /* TRANSFER_H */
