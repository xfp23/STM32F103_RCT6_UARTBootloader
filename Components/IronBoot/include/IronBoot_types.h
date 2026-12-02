/**
 * @file IronBoot_types.h
 * @author xfp23
 * @brief IronBoot類型定義
 * @version 0.1
 * @date 2026-03-12
 * 
 * @copyright Copyright (c) 2026
 * 
 */
#ifndef IRONBOOT_TYPES_H
#define IRONBOOT_TYPES_H

#include "stdint.h"
#include "Protocol.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum
{
    IRONBOOT_SUCC,
    IRONBOOT_BUSY,
    IRONBOOT_TIMEOUT,
    IRONBOOT_ERR,
}IronBoot_Status_t; 

typedef enum {
    IRONBOOT_STEP_IDLE,         // 等待起始/复位
    IRONBOOT_STEP_WAIT_CMD,    // 统一等待命令解析后的处理状态
    IRONBOOT_STEP_DO_EARSE,    // 执行擦除
    IRONBOOT_STEP_DO_WRITE,    // 执行写入
    IRONBOOT_STEP_DO_CHECK,    // 执行校验
    IRONBOOT_STEP_JUMPAPP,
    IRONBOOT_STEP_FAIL,
    IRONBOOT_STEP_SUCC
} IronBoot_Step_t;

typedef union {
    struct {
        uint8_t security; // 安全值，这个值为有效时，表示写成功
        uint8_t Magic;
    }byte;

    uint8_t data;
}IronBoot_MagicValue_t;

typedef int (*IronBoot_TransmitFunc_t)(const uint8_t *data,size_t len);
typedef void (*IronBoot_Func_t)(void);
typedef bool (*IronBoot_ResultFunc_t)(void);
typedef bool (*IronBoot_WriteFlash_t)(uint16_t req,uint8_t *data,size_t len);
typedef bool (*IronBoot_MagicFunc_t)(IronBoot_MagicValue_t *magic);
typedef uint32_t (*CheckProgramFunc_t)(); // 编程完整性检查

typedef struct 
{
    uint32_t BootWait_TickCnt; // boot等待跳转周期次数
    IronBoot_Func_t JumpToApp; // 跳转APP
    IronBoot_TransmitFunc_t Trans; // 发送函数
    IronBoot_ResultFunc_t Earse_App;
    IronBoot_WriteFlash_t WRFlash;
    IronBoot_MagicFunc_t SetMagic; // 设置
    IronBoot_MagicFunc_t ClearMagic;
    IronBoot_MagicFunc_t ReadMagic;
    CheckProgramFunc_t CheckProgram;
    IronBoot_Func_t Reset;
    
}IronBoot_Conf_t;




typedef struct 
{
    IronBoot_Conf_t conf;
    IronBoot_Step_t step; // 升级步骤
    Protocol_CmdFrame_t CF; // 命令帧
    Protocol_DataFrame_t DF; // 数据帧
    Protocol_AckFrame_t AF; // 应答帧
    Protocol_CmdFrame_t RCF; // 命令帧
    Protocol_DataFrame_t RDF; // 数据帧
    Protocol_AckFrame_t RAF; // 应答帧
    volatile uint32_t TickBootStep;
    IronBoot_MagicValue_t magic; // 魔术


}IronBoot_Obj_t;
 
#ifdef __cplusplus
}
#endif
#endif
