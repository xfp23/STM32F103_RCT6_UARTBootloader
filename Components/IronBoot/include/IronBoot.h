/**
 * @file IronBoot.h
 * @author xfp23
 * @brief 
 * @version 0.1
 * @date 2026-03-12
 * 
 * @copyright Copyright (c) 2026
 * 
 */
#ifndef IRONBOOT_H
#define IRONBOOT_H

#include "IronBoot_conf.h"
#include "IronBoot_types.h"

#ifdef __cplusplus
extern "C"
{
#endif

/**
 * @brief Init IronBoot
 * 
 * @param conf config IronBoot
 * @return IronBoot_Status_t 
 */
extern IronBoot_Status_t IronBoot_Init(const IronBoot_Conf_t *conf);

extern void IronBoot_ReceiveCallback(const uint8_t *data, size_t len);

extern void IronBoot_TimerHandler(void);


#ifdef __cplusplus
}
#endif

#endif
