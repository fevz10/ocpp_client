#include "Storage.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "Log.h"

#ifndef TRANSACTION_FILE
#define TRANSACTION_FILE        "/root/transaction_id.txt"
#endif

#ifndef STORAGE_DIRECTORY
#define STORAGE_DIRECTORY       "/root/ocpp_state"
#endif

#define STORAGE_PATH_SIZE       256U
#define STORAGE_MAX_FILE_SIZE   4194304L
#define STORAGE_DIRECTORY_MODE  0700U
#define STORAGE_FILE_MODE       0600U

static bool Storage_Write(const char *path, const char *text);
static char *Storage_Read(const char *path);

bool Storage_Initialize(void)
{
    const bool isReady = (mkdir(STORAGE_DIRECTORY, STORAGE_DIRECTORY_MODE) == 0) || (errno == EEXIST);

    if (!isReady)
    {
        LOG_ERROR("[STORAGE] Cannot create %s: %s", STORAGE_DIRECTORY, strerror(errno));
    }

    return isReady;
}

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
    char text[16];

    (void)snprintf(text, sizeof(text), "%" PRId32, transactionId);

    return Storage_Write(TRANSACTION_FILE, text);
}

cJSON *Storage_Load(const char *name)
{
    char path[STORAGE_PATH_SIZE];
    char *text;
    cJSON *json = NULL;

    Storage_GetPath(name, path, sizeof(path));
    text = Storage_Read(path);

    if (text != NULL)
    {
        json = cJSON_Parse(text);
        free(text);

        if (json == NULL)
        {
            LOG_ERROR("[STORAGE] Ignored %s, it is not valid JSON", path);
        }
    }

    return json;
}

bool Storage_Save(const char *name, const cJSON *json)
{
    bool isSaved = false;
    char path[STORAGE_PATH_SIZE];
    char *text = cJSON_PrintUnformatted(json);

    Storage_GetPath(name, path, sizeof(path));

    if (text != NULL)
    {
        isSaved = Storage_Write(path, text);
        free(text);
    }

    return isSaved;
}

void Storage_Remove(const char *name)
{
    char path[STORAGE_PATH_SIZE];

    Storage_GetPath(name, path, sizeof(path));
    (void)unlink(path);
}

void Storage_GetPath(const char *name, char *path, size_t size)
{
    (void)snprintf(path, size, "%s/%s", STORAGE_DIRECTORY, name);
}

/* rename() replaces the file in one step, so a power cut leaves the old or the new content. */
static bool Storage_Write(const char *path, const char *text)
{
    bool isSaved = false;
    char temporaryPath[STORAGE_PATH_SIZE + 8U];
    const size_t length = strlen(text);
    int32_t file;

    (void)snprintf(temporaryPath, sizeof(temporaryPath), "%s.tmp", path);
    file = open(temporaryPath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, STORAGE_FILE_MODE);

    if (file >= 0)
    {
        const bool isWritten = (write(file, text, length) == (ssize_t)length) && (fsync(file) == 0);
        const bool isClosed = (close(file) == 0);

        isSaved = isWritten && isClosed && (rename(temporaryPath, path) == 0);
    }

    if (!isSaved)
    {
        LOG_ERROR("[STORAGE] Cannot write %s: %s", path, strerror(errno));
    }

    return isSaved;
}

/* The caller releases the text with free(). */
static char *Storage_Read(const char *path)
{
    char *text = NULL;
    struct stat information;
    FILE *file = fopen(path, "r");

    if (file != NULL)
    {
        if ((fstat(fileno(file), &information) == 0) && (information.st_size < STORAGE_MAX_FILE_SIZE))
        {
            const size_t size = (size_t)information.st_size;

            text = malloc(size + 1U);

            if (text != NULL)
            {
                const size_t length = fread(text, 1U, size, file);

                text[length] = '\0';
            }
        }
        (void)fclose(file);
    }

    return text;
}
