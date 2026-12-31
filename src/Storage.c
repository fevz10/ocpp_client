#include "Storage.h"

#include <inttypes.h>
#include <stddef.h>
#include <stdio.h>

#include "Log.h"

#ifndef TRANSACTION_FILE
#define TRANSACTION_FILE    "/root/transaction_id.txt"
#endif

#define TRANSACTION_TEMP_FILE   TRANSACTION_FILE ".tmp"

int32_t Storage_LoadTransactionId(void)
{
    int32_t transactionId = 0;
    FILE *file = fopen(TRANSACTION_FILE, "r");

    if (file != NULL)
    {
        if (fscanf(file, "%" SCNd32, &transactionId) != 1)
        {
            transactionId = 0;
        }
        (void)fclose(file);
    }

    return transactionId;
}

bool Storage_SaveTransactionId(int32_t transactionId)
{
    bool isSaved = false;
    FILE *file = fopen(TRANSACTION_TEMP_FILE, "w");

    if (file != NULL)
    {
        const bool isWritten = (fprintf(file, "%" PRId32, transactionId) > 0);
        const bool isClosed = (fclose(file) == 0);

        /* rename() replaces the file in one step, so a power cut cannot leave half a number. */
        isSaved = isWritten && isClosed && (rename(TRANSACTION_TEMP_FILE, TRANSACTION_FILE) == 0);
    }

    if (!isSaved)
    {
        LOG_ERROR("[STORAGE] Cannot write %s", TRANSACTION_FILE);
    }

    return isSaved;
}
