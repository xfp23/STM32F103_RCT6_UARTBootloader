#ifndef USERAPP_H
#define USERAPP_H

#include "main.h"
#include "Middleware.h"
#include "OSAL.h"

#ifdef __cplusplus
extern "C"
{
#endif

extern void UserApp_Init(void);

extern void UserApp_TimerHandler(void);

#ifdef __cplusplus
}
#endif

#endif
