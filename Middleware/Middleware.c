#include "Middleware.h"

void Middleware_Init(void)
{
    MicroMem_Init();
    MgrIronBoot_Init();
    MgrModbus_Init();
}

void Middleware_TickHandler(void)
{
    MgrIronBoot_TickHandler();
}

void Middleware_TimerHandler(void)
{
    MgrIronBoot_TimerHandler();
    MgrModbus_TimerHandler();
}
