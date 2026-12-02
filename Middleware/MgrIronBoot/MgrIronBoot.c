#include "MgrIronBoot.h"

static const IronBoot_Conf_t boot_conf = {
    0
};

void MgrIronBoot_Init(void)
{
    IronBoot_Init(&boot_conf);
}

void MgrIronBoot_TickHandler(void)
{

}

void MgrIronBoot_TimerHandler(void)
{
    IronBoot_TimerHandler();
}
