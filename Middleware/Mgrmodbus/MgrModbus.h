#ifndef MGRMODBUS_H
#define MGRMODBUS_H

#include "RtuSlave.h"

#ifdef __cplusplus
extern "C"
{
#endif

extern void MgrModbus_Init(void);

extern void MgrModbus_TimerHandler(void);

#ifdef __cplusplus
}
#endif

#endif
