#ifndef CLIENT_H
#define CLIENT_H

#include <stdbool.h>

#include "Config.h"

/* The configuration must stay valid until Client_Destroy(). */
bool Client_Initialize(const Config_t *config);

/* Handles the connection until the next network event, 100 ms at most. */
void Client_Process(void);
void Client_Destroy(void);

#endif /* CLIENT_H */
