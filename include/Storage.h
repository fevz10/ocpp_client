#ifndef STORAGE_H
#define STORAGE_H

#include <stdbool.h>
#include <stdint.h>

/* Keeps the open transaction over a restart. 0 means that no transaction is open. */
int32_t Storage_LoadTransactionId(void);
bool Storage_SaveTransactionId(int32_t transactionId);

#endif /* STORAGE_H */
