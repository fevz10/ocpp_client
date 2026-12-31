#ifndef CALLS_H
#define CALLS_H

#include "cJSON.h"

typedef enum
{
    CALL_ANSWERED,      /* The result is complete */
    CALL_DEFERRED,      /* The answer follows later through Ocpp_SendResult() */
    CALL_FAILED         /* The error code is set */
} CallResult_t;

/* Checks and carries out a request of the OCPP server. */
CallResult_t Calls_Handle(const char *id, const char *action, const cJSON *request,
                          cJSON *result, const char **errorCode);

#endif /* CALLS_H */
