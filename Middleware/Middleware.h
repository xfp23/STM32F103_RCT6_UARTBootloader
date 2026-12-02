#ifndef MIDDLEWARE_H
#define MIDDLEWARE_H

#include "MgrIronBoot.h"
#include "MicroMem.h"
#include "MgrModbus.h"

#ifdef __cplusplus
extern "C"
{
#endif

extern void Middleware_Init(void);

extern void Middleware_TickHandler(void);

extern void Middleware_TimerHandler(void);

#ifdef __cplusplus
}
#endif

#endif
