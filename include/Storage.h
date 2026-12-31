#ifndef STORAGE_H
#define STORAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

/* Creates the state directory when it is missing. */
bool Storage_Initialize(void);

/* Keeps the open transaction over a restart. 0 means that no transaction is open. */
int32_t Storage_LoadTransactionId(void);
bool Storage_SaveTransactionId(int32_t transactionId);

/* JSON files in the state directory. Load returns NULL when there is no valid file. */
cJSON *Storage_Load(const char *name);
bool Storage_Save(const char *name, const cJSON *json);

void Storage_Remove(const char *name);

/* Path of a file in the state directory. */
void Storage_GetPath(const char *name, char *path, size_t size);

#endif /* STORAGE_H */
