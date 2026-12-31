#ifndef CLIENT_H
#define CLIENT_H

#include <libwebsockets.h>
#include "Utils.h"
#include "cJSON.h"
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <time.h>


#define FULLCHAIN_PEM_FILE "ca_certificate.crt"
#define CACERT_FILE "cacert.pem"

int32_t callback(struct lws *wsi, enum lws_callback_reasons reason, void *user, void *in, size_t len);

void* ocpp_stateMachine(void * param);
void* meterValues_thread(void * param);
void* heartbeat_thread(void * param);
void getTimestamp(void);
void generate_random_uuid(char *uuid_str);

int32_t sendOCPPFrame(int operation,const char *action, cJSON* jsonData);
int32_t sendOCPPRemoteFrame(int operation, char* uuid, cJSON* jsonData);

int8_t Client_Initialize(void);
void Client_IsAwake(void);
void Client_Reconnect(void);
void Client_Destroy(void);

void sendOCPPMeterValues(double voltage, double current, double power, double energy, uint8_t SoC, int TransactionID, const char *timestamp);
void sendOCPPHeartBeat(void);
void sendOCPPStatusNotification(uint8_t ConnectorID, const char * CPStatus, uint8_t EVSESession);
void sendOCPPBootNotification(const char *ChargePointModel, const char *ChargePointVendor);
void sendOCPPStartTransaction(uint8_t ConnectorID, const char * IDTag, double meterStart, const char * timestamp);
void sendOCPPStopTransaction(uint8_t ConnectorID, int TransactionID, double meterStop, const char * timestamp);
void sendOCPPRemoteStartTransaction(const char * CPStatus);
void sendOCPPRemoteStopTransaction(const char * CPStatus);

const char* getErrorCodeForSession(int code);
const char* getDetailedErrorCodeForSession(int code);
const char* rawMessage2cJSON(const char* input);
int isReceivedRemoteMessage(const char *receivedStr);
int writeFIFO(const char * msg);
int GetTransactionID(const char * jsonStr);
double mapValue(double value, double inMin, double inMax, double outMin, double outMax);

#endif // CLIENT_H
