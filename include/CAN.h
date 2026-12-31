#ifndef CAN_H
#define CAN_H

#include <stdbool.h>

/* Opens can0 and starts the receive thread. */
bool CAN_Initialize(void);
void CAN_Stop(void);

#endif /* CAN_H */
