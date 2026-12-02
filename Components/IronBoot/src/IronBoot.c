#include "IronBoot.h"
#include <string.h>

#define IRONBOOT (&IronBoot)
#define EFFICI_MAGICVALUE     0xA3
#define EFFICI_SECURITYVALUE  0x00
#define SLAVE_TIMEOUT_MS      10000 // 10秒超时回到IDLE

static IronBoot_Obj_t IronBoot = {0};
static volatile bool g_NewFrameFlag = false; // 新数据包标志
static uint8_t g_FrameType = 0;    // 0:None, 1:Cmd, 2:Data

static uint16_t CRC16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++)
    {
        crc ^= (uint16_t)data[i] << 8;
        for (uint8_t j = 0; j < 8; j++)
        {
            if (crc & 0x8000)
                crc = (crc << 1) ^ 0x1021;
            else
                crc <<= 1;
        }
    }
    return crc;
}

void IronBoot_TickHandler(void)
{
    IRONBOOT->TickBootStep++;
}

IronBoot_Status_t IronBoot_Init(const IronBoot_Conf_t *conf)
{
    if (conf == NULL) return IRONBOOT_ERR;
    memset(IRONBOOT, 0, sizeof(IronBoot_Obj_t));
    IRONBOOT->conf = (*conf);
    IRONBOOT->step = IRONBOOT_STEP_IDLE;

    IRONBOOT->conf.ReadMagic(&IRONBOOT->magic);
    
    // 开机发送复位帧，同步上位机
    Protocol_PackCmdFrame(&IRONBOOT->CF, PROTOCOL_CMD_RESET);
    IRONBOOT->conf.Trans(IRONBOOT->CF.data, sizeof(Protocol_CmdFrame_t));
    
    return IRONBOOT_SUCC;
}

// 接收回调：只解析，不执行耗时操作
void IronBoot_ReceiveCallback(const uint8_t *data, size_t len)
{
//	IRONBOOT->conf.Trans((uint8_t*)"Mcu",3);
//		IRONBOOT->conf.Trans(data,len);
//	IRONBOOT->conf.Trans((uint8_t*)"\n",2);
    // 如果当前正在处理逻辑，可以暂存或简单忽略（靠上位机重发）
    if (g_NewFrameFlag) return; 

    if (Protocol_UnPackCmdFrame(&IRONBOOT->RCF, (uint8_t*)data, len)) {
        g_FrameType = 1;
        g_NewFrameFlag = true;
    } 
    else if (Protocol_UnPackDataFrame(&IRONBOOT->RDF, (uint8_t*)data, len)) {
        g_FrameType = 2;
        g_NewFrameFlag = true;
    }
}

// 状态机核心：处理耗时操作和回传
void IronBoot_TimerHandler()
{
    // 1. 超时处理
    if (IRONBOOT->step != IRONBOOT_STEP_IDLE) {
        if (++IRONBOOT->TickBootStep >= SLAVE_TIMEOUT_MS) {
            IRONBOOT->step = IRONBOOT_STEP_IDLE;
            IRONBOOT->TickBootStep = 0;
            // 超时后如果Magic有效则尝试跳转
            if(IRONBOOT->magic.byte.Magic == EFFICI_MAGICVALUE && IRONBOOT->magic.byte.security == EFFICI_SECURITYVALUE)
            IRONBOOT->conf.JumpToApp();
        }
    }

    // 2. 消息处理逻辑
    if (g_NewFrameFlag) {
        g_NewFrameFlag = false;
        IRONBOOT->TickBootStep = 0; // 收到包，重置超时计数

        if (g_FrameType == 1) { // 命令帧处理
            switch (IRONBOOT->RCF.byte.Cmd) {
                case PROTOCOL_CMD_STARTBL:
                    // 回应解锁密码，上位机识别 BlUnlock
                    Protocol_PackAckFrame(&IRONBOOT->AF, 0xE0F6); 
                    IRONBOOT->conf.Trans(IRONBOOT->AF.data, sizeof(Protocol_AckFrame_t));
                    break;

                case PROTOCOL_CMD_EARSE:
                    IRONBOOT->conf.ClearMagic(&IRONBOOT->magic);
                    if (IRONBOOT->conf.Earse_App()) {
                        Protocol_PackAckFrame(&IRONBOOT->AF, PROTOCOL_CMD_EARSE);
                    } else {
                        Protocol_PackAckFrame(&IRONBOOT->AF, PROTOCOL_ACK_REFUSE);
                    }
                    IRONBOOT->conf.Trans(IRONBOOT->AF.data, sizeof(Protocol_AckFrame_t));
                    break;

                case PROTOCOL_CMD_BIN:
                    // 准备好接收BIN
                    Protocol_PackAckFrame(&IRONBOOT->AF, PROTOCOL_CMD_BIN);
                    IRONBOOT->conf.Trans(IRONBOOT->AF.data, sizeof(Protocol_AckFrame_t));
                    break;

                case PROTOCOL_CMD_CHECKBIN:
                    // 执行CRC校验并返回结果
                    uint32_t crc_res = IRONBOOT->conf.CheckProgram();
                    Protocol_PackAckFrame(&IRONBOOT->AF, crc_res);
                    IRONBOOT->conf.Trans(IRONBOOT->AF.data, sizeof(Protocol_AckFrame_t));
                    break;

                case PROTOCOL_CMD_SUCC:
                    // 上位机确认成功，写魔术字
                    IRONBOOT->conf.SetMagic(&IRONBOOT->magic);
                    IRONBOOT->step = IRONBOOT_STEP_JUMPAPP;
                    break;
                
                case PROTOCOL_CMD_FAIL:
                    IRONBOOT->step = IRONBOOT_STEP_IDLE;
                    break;
                case PROTOCOL_CMD_RESET:
                    IRONBOOT->conf.Reset(); // 复位
                break;
            }
        } 
        else if (g_FrameType == 2) { // 数据帧处理
            // 写入Flash
            if (IRONBOOT->conf.WRFlash(IRONBOOT->RDF.byte.Seq, IRONBOOT->RDF.byte.Bin, IRONBOOT->RDF.byte.Len)) {
							// 重要：上位机要求返回上一帧数据CRC
							uint16_t crc16 = CRC16(&IRONBOOT->RDF.data[2],sizeof(Protocol_DataFrame_t) - 4);
							Protocol_PackAckFrame(&IRONBOOT->AF,crc16);
                IRONBOOT->conf.Trans(IRONBOOT->AF.data, sizeof(Protocol_AckFrame_t));
            } else {
                // 写入失败可以不回传或发错误包，触发上位机重发
            }
        }
        g_FrameType = 0;
    }

    // 3. 自动跳转逻辑
    if (IRONBOOT->step == IRONBOOT_STEP_IDLE) {
        if (IRONBOOT->TickBootStep++ >= IRONBOOT->conf.BootWait_TickCnt) {
            if (IRONBOOT->magic.byte.Magic == EFFICI_MAGICVALUE && 
                IRONBOOT->magic.byte.security == EFFICI_SECURITYVALUE) {
                IRONBOOT->step = IRONBOOT_STEP_JUMPAPP;
            }
        }
    }

    // 4. 跳转执行
    if (IRONBOOT->step == IRONBOOT_STEP_JUMPAPP) {
        IRONBOOT->conf.JumpToApp();
    }
}
