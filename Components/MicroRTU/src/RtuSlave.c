/**
 * @file RTUSlave.c
 * @author xfp23
 * @brief Single-instance Modbus RTU slave implementation
 * @version 0.1
 * @date 2026-03-16
 *
 * - 使用静态单例 rtu_obj
 * - 接收回调只写入缓冲并标记 ready
 * - 定时处理函数解析并响应（调用弱 RTU_Transmit）
 */

#include "RtuSlave.h"
#include "stdlib.h"
#include "string.h"
// #include "MicroKVTable.h"

#define CHECK_CALLBACK_EX(x)               \
    do                                     \
    {                                      \
        RTU_ExceptionCode_t ret = x;       \
        if (ret != RTU_EX_NONE)            \
        {                                  \
            rtu_send_exception(func, ret); \
            return RTU_ExCEPT_ACTIVE;      \
        }                                  \
    } while (0)

#if RTU_ENABLE_BROADCAST_ADDRESS
#define CHECK_RESPONSE_ADDRESS(x)                     \
    do                                                \
    {                                                 \
        if (rtu_ptr->current_id != rtu_ptr->board_id) \
        {                                             \
            x;                                        \
        }                                             \
        else                                          \
        {                                             \
            RtuSlave_ClearBusy();                     \
        }                                             \
    } while (0)
#else
#define CHECK_RESPONSE_ADDRESS(x) x
#endif

/* Internal singleton */
static RTU_SlaveObj_t rtu_obj = {0};
static RTU_SlaveObj_t *const rtu_ptr = &rtu_obj;

static void RtuSlave_SetBusy(void);

/* --- CRC16 (Modbus) --- */
static uint16_t CRC16(const uint8_t *buf, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t pos = 0; pos < len; pos++)
    {
        crc ^= (uint16_t)buf[pos];
        for (int i = 0; i < 8; i++)
        {
            if (crc & 0x0001)
            {
                crc >>= 1;
                crc ^= 0xA001;
            }
            else
            {
                crc >>= 1;
            }
        }
    }
    return crc;
}

/* Free a linked list and set head pointer to NULL */
static void rtufree_register_list(RTU_Register_t **headp)
{
    if (headp == NULL || *headp == NULL)
        return;
#if !RTU_USE_MEM
    RTU_Register_t *node = *headp;
    while (node)
    {
        RTU_Register_t *next = node->next;
        free(node);
        node = next;
    }
#endif
    *headp = NULL;
}

/* Build a linked list from Map and set *headp to first node.
 * Returns 0 on success, -1 on failure.
 *
 * NOTE: node->value points to the original map[i].data (no deep copy).
 */
static int rtubuild_register_list(RTU_Register_t **headp, RTU_RegisterMap_t *map, size_t count)
{
    if (headp == NULL)
        return -1;

    *headp = NULL;

    if (map == NULL || count == 0)
        return 0; // nothing to build

    size_t i = 0;

    RTU_Register_t *prev = NULL;
    for (/*size_t i = 0*/; i < count; ++i)
    {
#if RTU_USE_MEM
    RTU_Register_t *node = (RTU_Register_t *)MicroMem_Alloc(1, sizeof(RTU_Register_t));
#else
        RTU_Register_t *node = (RTU_Register_t *)calloc(1, sizeof(RTU_Register_t));
#endif
        if (node == NULL)
        {
            /* free already allocated nodes */
            if (*headp)
                rtufree_register_list(headp);
            *headp = NULL;
            return -1;
        }

        node->address = map[i].addr;
        node->value = map[i].data;
        node->permiss = (uint8_t)map[i].permiss;
        node->next = NULL;
        node->callback = map[i].callback;

        if (prev)
            prev->next = node;
        else
            *headp = node;

        prev = node;
    }

    return 0;
}

/**
 * @brief 发送 Modbus 异常响应
 * @param func 原始请求的功能码
 * @param ex_code 异常码 (0x01 - 0x04)
 */
static void rtu_send_exception(uint8_t func, RTU_ExceptionCode_t ex_code)
{
    uint8_t *resp = (uint8_t *)rtu_ptr->buf; // 复用内部缓冲区
    uint16_t crc;

    resp[0] = rtu_ptr->id;
    resp[1] = func | 0x80;      // 功能码最高位置 1
    resp[2] = (uint8_t)ex_code; // 填充异常码

    // 计算这 3 个字节的 CRC
    crc = CRC16(resp, 3);
    resp[3] = (uint8_t)(crc & 0xFF);
    resp[4] = (uint8_t)(crc >> 8);

    // 异常帧长度固定为 5 字节
    CHECK_RESPONSE_ADDRESS(RTU_Transmit(resp, 5));
}

/* Initialize singleton */
RTU_Sta_t RTUSlave_Init(void)
{
    /* buf is static array; set buf_size accordingly */
    rtu_ptr->buf_size = (uint16_t)sizeof(rtu_ptr->buf);

    /* default id 1 */
    rtu_ptr->id = 1;
    rtu_ptr->board_id = 0;

    /* ensure heads are empty (they are zeroed by static init, but be explicit) */
    rtu_ptr->coils = NULL;
    rtu_ptr->holdingRegs = NULL;
    rtu_ptr->inputRegs = NULL;

    rtu_ptr->g_frame.ready = false;
    rtu_ptr->g_frame.len = 0;

    return RTU_OK;
}

#if !RTU_USE_MEM
/* Deinitialize, free everything allocated */
void RTUSlave_Deinit(void)
{
    if (rtu_ptr->coils)
        rtufree_register_list(&rtu_ptr->coils);
    if (rtu_ptr->holdingRegs)
        rtufree_register_list(&rtu_ptr->holdingRegs);
    if (rtu_ptr->inputRegs)
        rtufree_register_list(&rtu_ptr->inputRegs);

    rtu_ptr->g_frame.ready = false;
    rtu_ptr->g_frame.len = 0;
}
#endif

RTU_Sta_t RTUSlave_FillDataMap(RTU_RegisterMap_t *Map, uint16_t mapSize, uint16_t offset, uint16_t addr, RTUSlave_Func_t cb, uint8_t *data, uint16_t num)
{
    if (Map == NULL || data == NULL || num == 0)
    {
        return RTU_ERR;
    }

    if ((uint32_t)offset + num > mapSize)
    {
        return RTU_ERR;
    }

    if ((uint32_t)addr + num > 0x10000)
    {
        return RTU_ERR;
    }

    RTU_RegisterMap_t *p = &Map[offset];

    for (uint16_t i = 0; i < num; i++)
    {
        p[i].addr = addr + i;
        p[i].data = &data[i * 2];
        p[i].permiss = RTU_PERMISS_RW;
        p[i].callback = NULL;
    }

    p[num - 1].callback = cb;

    return RTU_OK;
}
/* Registration APIs */
RTU_Sta_t RTUSlave_RegisterCoils(RTU_RegisterMap_t *Map, size_t regNum)
{
    if (Map == NULL || regNum == 0 || regNum > RTU_MAX_COILS)
        return RTU_ERR;

    /* Free existing */
    if (rtu_ptr->coils)
#if RTU_USE_MEM
    return RTU_BUSY;
#else
        rtufree_register_list(&rtu_ptr->coils);
#endif

    if (rtubuild_register_list(&rtu_ptr->coils, Map, regNum) < 0)
        return RTU_ERR;

    return RTU_OK;
}

RTU_Sta_t RTUSlave_RegisterHoldReg(RTU_RegisterMap_t *Map, size_t regNum)
{
    if (Map == NULL || regNum == 0 || regNum > RTU_MAX_HOLD_REGS)
        return RTU_ERR;

    if (rtu_ptr->holdingRegs)
#if RTU_USE_MEM
     return RTU_BUSY;
#else
        rtufree_register_list(&rtu_ptr->holdingRegs);
#endif

    if (rtubuild_register_list(&rtu_ptr->holdingRegs, Map, regNum) < 0)
        return RTU_ERR;

    return RTU_OK;
}

RTU_Sta_t RTUSlave_RegisterInputReg(RTU_RegisterMap_t *Map, size_t regNum)
{
    if (Map == NULL || regNum == 0 || regNum > RTU_MAX_INPUT_REGS)
        return RTU_ERR;

    for (size_t i = 0; i < regNum; i++)
    {
        Map[i].permiss = RTU_PERMISS_OR; // only supply read permission
    }

    if (rtu_ptr->inputRegs)
#if RTU_USE_MEM
        return RTU_BUSY;
#else
        rtufree_register_list(&rtu_ptr->inputRegs);
#endif

    if (rtubuild_register_list(&rtu_ptr->inputRegs, Map, regNum) < 0)
        return RTU_ERR;

    return RTU_OK;
}

/* Receive callback: only copy bytes into internal buffer and mark ready.
 * IMPORTANT: rtu_ptr function does NOT parse or respond; parsing happens in TimerHandler().
 *
 * If incoming len > buf_size, the data is truncated and frame_ready becomes true.
 *
 * Concurrency note:
 * - Current implementation uses volatile g_frame flags. If ReceiveCallback is called
 *   from ISR and TimerHandler runs in task, it's acceptable in many embedded targets.
 * - For strict atomicity you may disable interrupts around ReceiveCallback or use
 *   a small mutex/critical section.
 */
void RTUSlave_ReceiveCallback(uint8_t *data, size_t len)
{
    if (data == NULL || len < 8 || len > RTU_DEFAULT_BUF_SIZE || RtuSlave_GetBusy())
        return;

    RtuSlave_SetBusy();

    size_t copy_len = len;
    if (copy_len > sizeof(rtu_ptr->buf))
        copy_len = sizeof(rtu_ptr->buf);

    memset((void *)rtu_ptr->buf, 0, sizeof(rtu_ptr->buf));
    /* copy first, then publish length+ready */
    memcpy((void *)rtu_ptr->buf, (void *)data, copy_len);

    rtu_ptr->g_frame.len = copy_len;
    rtu_ptr->g_frame.ready = true;
}

/* Helper: find node with address in list head (head is first-node pointer, or NULL) */
static RTU_Register_t *rtu_find_node(RTU_Register_t *head, uint16_t addr)
{
    RTU_Register_t *cur = head;
    while (cur)
    {
        if (cur->address == addr)
            return cur;
        cur = cur->next;
    }
    return NULL;
}

/* The periodic handler: when a frame is ready, process it. */
RTU_Sta_t RTUSlave_TimerHandler(void)
{
    if (!rtu_ptr->g_frame.ready || rtu_ptr->g_frame.len < 8 || !RtuSlave_GetBusy())
        return RTU_NOACTIVE;

    /* snapshot frame pointer and len, then clear ready to allow next receive */
    uint8_t frame[RTU_DEFAULT_BUF_SIZE] = {0};
    size_t size = rtu_ptr->g_frame.len;
    memcpy((void *)frame, (void *)rtu_ptr->buf, size);

    /* clear ready early so ReceiveCallback can overwrite buffer while we process */
    rtu_ptr->g_frame.ready = false;
    rtu_ptr->g_frame.len = 0;

    /* Basic validation */
    if (size < 8)
    {
        RtuSlave_ClearBusy();
        return RTU_ERR;
    }

#if RTU_ENABLE_BROADCAST_ADDRESS
    if (frame[0] != rtu_ptr->id && frame[0] != rtu_ptr->board_id)
    {
        RtuSlave_ClearBusy();
        return RTU_ERR;
    }
#else
    if (frame[0] != rtu_ptr->id)
    {
        RtuSlave_ClearBusy();
        return RTU_ERR;
    }
#endif

    rtu_ptr->current_id = frame[0];

    uint16_t recv_crc = (uint16_t)frame[size - 2] | ((uint16_t)frame[size - 1] << 8);
    if (recv_crc != CRC16(frame, size - 2))
    {
        RtuSlave_ClearBusy();
        return RTU_ERR;
    }

    uint8_t func = frame[1];
    uint16_t regAddr = ((uint16_t)frame[2] << 8) | frame[3];
    uint16_t reqNum = ((uint16_t)frame[4] << 8) | frame[5];
    RTU_Sta_t ret = RTU_ERR;

    size_t resp_len = 0;

    RTU_Ctx_t rtu_ctx = {0};
    switch (func)
    {
    case RTU_FUNC_READ_COILS: // read coils
    {
        if (reqNum == 0 || reqNum > 2000)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);
            return RTU_ERR;
        }

        size_t byte_count = (reqNum + 7) / 8;
        size_t needed = 1 + 1 + 1 + byte_count + 2;
        if (needed > sizeof(rtu_ptr->buf))
        {
            rtu_send_exception(func, RTU_EX_SLAVE_FAILURE);

            return RTU_ERR;
        }

        memset((void *)rtu_ptr->buf, 0, sizeof(rtu_ptr->buf));

        rtu_ptr->buf[0] = rtu_ptr->id;
        rtu_ptr->buf[1] = RTU_FUNC_READ_COILS;
        rtu_ptr->buf[2] = (uint8_t)byte_count;

        RTU_Register_t *head = rtu_find_node(rtu_ptr->coils, regAddr);
        if (head == NULL)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_ADDR);

            return RTU_ERR;
        }

        /* ---- Pass 1: 校验连续性 + 触发本组所有回调（传真实旧值） ---- */
        RTU_Register_t *scan = head;
        for (uint16_t i = 0; i < reqNum; ++i)
        {
            uint16_t expect_addr = regAddr + i;
            if (scan == NULL || scan->address != expect_addr)
            {
                rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

                return RTU_ERR;
            }
            if (scan->value == NULL)
            {
                rtu_send_exception(func, RTU_EX_SLAVE_FAILURE);

                return RTU_ERR;
            }

            if (scan->callback != NULL)
            {
                uint8_t old_bit = 0;
                memcpy(&old_bit, scan->value, sizeof(uint8_t));

                rtu_ctx.addr = scan->address;
                rtu_ctx.op = RTU_RW_READ;
                rtu_ctx.value = old_bit; // 真实旧值，而不是恒为0
                CHECK_CALLBACK_EX(scan->callback(&rtu_ctx));
            }

            scan = scan->next;
        }

        /* ---- Pass 2: 所有回调已执行完，统一打包最新bit ---- */
        RTU_Register_t *node = head;
        for (uint16_t i = 0; i < reqNum; ++i)
        {
            uint8_t bit = 0;
            memcpy(&bit, node->value, sizeof(uint8_t));
            bit = (bit != 0) ? 1u : 0u;

            size_t byte_index = 3 + (i >> 3);
            size_t bit_index = i & 0x07;
            rtu_ptr->buf[byte_index] |= (uint8_t)(bit << bit_index);

            node = node->next;
        }

        size_t crc_pos = 3 + byte_count;
        uint16_t crc = CRC16((uint8_t *)rtu_ptr->buf, crc_pos);
        rtu_ptr->buf[crc_pos + 0] = (uint8_t)(crc & 0x00FF);
        rtu_ptr->buf[crc_pos + 1] = (uint8_t)((crc >> 8) & 0x00FF);

        resp_len = crc_pos + 2;
        CHECK_RESPONSE_ADDRESS(RTU_Transmit((uint8_t *)rtu_ptr->buf, resp_len));

        ret = RTU_READ_COIL;
        break;
    }

    case RTU_FUNC_READ_HOLD_REGS: // 读取保持寄存器
    {
        if (reqNum == 0 || reqNum > 125)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

            return RTU_ERR;
        }

        size_t byte_count = reqNum * 2;
        size_t needed = 1 + 1 + 1 + byte_count + 2;
        if (needed > sizeof(rtu_ptr->buf))
        {

            return RTU_ERR;
        }

        memset((uint8_t *)rtu_ptr->buf, 0, sizeof(rtu_ptr->buf));

        rtu_ptr->buf[0] = rtu_ptr->id;
        rtu_ptr->buf[1] = RTU_FUNC_READ_HOLD_REGS;
        rtu_ptr->buf[2] = (uint8_t)byte_count;

        RTU_Register_t *head = rtu_find_node(rtu_ptr->holdingRegs, regAddr);
        if (head == NULL)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_ADDR);

            return RTU_ERR;
        }

        /* ---- Pass 1: 校验连续性 + 触发本组所有回调，先不打包 ---- */
        RTU_Register_t *scan = head;
        for (uint16_t i = 0; i < reqNum; ++i)
        {
            uint16_t expect_addr = regAddr + i;
            if (scan == NULL || scan->address != expect_addr)
            {
                rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

                return RTU_ERR;
            }
            if (scan->value == NULL)
            {
                rtu_send_exception(func, RTU_EX_SLAVE_FAILURE);

                return RTU_ERR;
            }

            if (scan->callback != NULL)
            {
                uint16_t old_val = 0;
                memcpy(&old_val, scan->value, sizeof(uint16_t));

                rtu_ctx.addr = scan->address;
                rtu_ctx.op = RTU_RW_READ;
                rtu_ctx.value = old_val;
                CHECK_CALLBACK_EX(scan->callback(&rtu_ctx));
                /* 回调内部随便更新几个字节/整个数组都行，这里不取值，
                   留到 Pass2 统一读，保证组内所有回调跑完后再打包帧 */
            }

            scan = scan->next;
        }

        /* ---- Pass 2: 所有回调已执行完，node->value 已是最新值，统一打包 ---- */
        RTU_Register_t *node = head;
        for (uint16_t i = 0; i < reqNum; ++i)
        {
            uint16_t val = 0;
            memcpy(&val, node->value, sizeof(uint16_t));
            //            val =*((uint16_t*)(node->value));

            size_t off = 3 + i * 2;
            rtu_ptr->buf[off + 0] = (uint8_t)((val >> 8) & 0xFF);
            rtu_ptr->buf[off + 1] = (uint8_t)(val & 0xFF);

            node = node->next;
        }

        size_t crc_pos = 3 + byte_count;
        uint16_t crc = CRC16((void *)rtu_ptr->buf, crc_pos);
        rtu_ptr->buf[crc_pos + 0] = (uint8_t)(crc & 0x00FF);
        rtu_ptr->buf[crc_pos + 1] = (uint8_t)((crc >> 8) & 0x00FF);

        resp_len = crc_pos + 2;
        CHECK_RESPONSE_ADDRESS(RTU_Transmit((void *)rtu_ptr->buf, resp_len));
        ret = RTU_READ_HOLD_REG;
        break;
    }

    case RTU_FUNC_WRITE_SINGLE_REG: // write single register
    {
        RTU_Register_t *node = rtu_find_node(rtu_ptr->holdingRegs, regAddr);
        if (node == NULL)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_ADDR);

            return RTU_ERR;
        }

        if (size < 8)
            return RTU_ERR;

        if (node->permiss == RTU_PERMISS_OR)
        {
            return RTU_PERMISS_ERR;
        }

        uint16_t value = ((uint16_t)frame[4] << 8) | frame[5];

        if (node->value)
        {
            // *((uint16_t *)node->value) = value;
            memcpy(node->value, (void *)&value, sizeof(uint16_t)); // 写入一个寄存器

            if (node->callback != NULL)
            {
                rtu_ctx.addr = node->address;
                rtu_ctx.op = RTU_RW_WRITE;
                rtu_ctx.value = value;
                CHECK_CALLBACK_EX(node->callback(&rtu_ctx));
            }
        }
        else
        {
            rtu_send_exception(func, RTU_EX_SLAVE_FAILURE);

            return RTU_ERR;
        }

        /* echo back request as response (per Modbus) */
        CHECK_RESPONSE_ADDRESS(RTU_Transmit(frame, size));
        resp_len = size;
        ret = RTU_WRITE_HOLD_REG;
        break;
    }

    case RTU_FUNC_MULTIPLE_WRITE_REG: // write mulitple hold register
    {
        RTU_Register_t *node = rtu_find_node(rtu_ptr->holdingRegs, regAddr);
        if (node == NULL)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_ADDR);

            return RTU_ERR;
        }

        if (size < 9)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

            return RTU_ERR;
        }

        if (size < (9 + (size_t)reqNum * 2))
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

            return RTU_ERR;
        }

        /* ---------- 第一阶段：校验连续性 + 权限检查 ---------- */
        RTU_Register_t *check = node;
        for (uint16_t i = 0; i < reqNum; i++)
        {
            uint16_t expect_addr = regAddr + i;

            if (check == NULL || check->address != expect_addr)
            {
                rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

                return RTU_ERR;
            }
            if (check->permiss == RTU_PERMISS_OR)
            {
                rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

                return RTU_PERMISS_ERR;
            }

            check = check->next;
        }

        /* ---------- 第二阶段：执行写入 ---------- */
        for (uint16_t i = 0; i < reqNum; ++i)
        {
            uint16_t value = ((uint16_t)frame[7 + i * 2] << 8) | frame[8 + i * 2];

            if (node->value)
            {
                memcpy(node->value, (void *)&value, sizeof(uint16_t));

                if (node->callback != NULL)
                {
                    rtu_ctx.addr = node->address;
                    rtu_ctx.op = RTU_RW_WRITE;
                    rtu_ctx.value = value;
                    CHECK_CALLBACK_EX(node->callback(&rtu_ctx));
                }
            }
            else
            {
                rtu_send_exception(func, RTU_EX_SLAVE_FAILURE);

                return RTU_ERR;
            }

            node = node->next;
        }

        /* build response: address + qty written (8 bytes total) */
        resp_len = 8;
        memset((void *)rtu_ptr->buf, 0, sizeof(rtu_ptr->buf));
        rtu_ptr->buf[0] = rtu_ptr->id;
        rtu_ptr->buf[1] = RTU_FUNC_MULTIPLE_WRITE_REG;
        rtu_ptr->buf[2] = (uint8_t)((regAddr & 0XFF00) >> 8);
        rtu_ptr->buf[3] = (uint8_t)(regAddr & 0x00FF);
        rtu_ptr->buf[4] = (uint8_t)((reqNum & 0XFF00) >> 8);
        rtu_ptr->buf[5] = (uint8_t)(reqNum & 0x00FF);
        uint16_t crc = CRC16((uint8_t *)rtu_ptr->buf, resp_len - 2);
        rtu_ptr->buf[6] = (uint8_t)(crc & 0x00FF);
        rtu_ptr->buf[7] = (uint8_t)((crc & 0XFF00) >> 8);
        CHECK_RESPONSE_ADDRESS(RTU_Transmit((uint8_t *)rtu_ptr->buf, resp_len));

        ret = RTU_WRITE_HOLD_REG;
        break;
    }

    case RTU_FUNC_MULTIPLE_WRITE_COILS:
    {
        /*
        请求帧结构：
        [id][func=0x0F][addr_hi][addr_lo][qty_hi][qty_lo][byte_count][data...][crc_lo][crc_hi]

        响应帧结构：
        [id][func=0x0F][addr_hi][addr_lo][qty_hi][qty_lo][crc_lo][crc_hi]
        */

        if (reqNum == 0 || reqNum > 1968) // Modbus标准最大1968 bits
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

            return RTU_ERR;
        }

        if (size < 9)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

            return RTU_ERR;
        }

        uint8_t byte_count = frame[6];
        if (byte_count != (reqNum + 7) / 8)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

            return RTU_ERR;
        }

        if (size < (size_t)(7 + byte_count + 2))
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

            return RTU_ERR;
        }

        RTU_Register_t *node = rtu_find_node(rtu_ptr->coils, regAddr);
        if (node == NULL)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_ADDR);

            return RTU_ERR;
        }

        /* ---------- 第一阶段：权限检查 ---------- */
        RTU_Register_t *check = node;
        for (uint16_t i = 0; i < reqNum; i++)
        {
            uint16_t expect_addr = regAddr + i;

            if (check == NULL || check->address != expect_addr)
            {
                rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

                return RTU_PERMISS_ERR;
            }

            if (check->permiss == RTU_PERMISS_OR)
            {
                rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

                return RTU_PERMISS_ERR;
            }

            check = check->next;
        }

        /* ---------- 第二阶段：执行写入 ---------- */
        for (uint16_t i = 0; i < reqNum; i++)
        {
            uint8_t byte_index = i >> 3;
            uint8_t bit_index = i & 0x07;

            uint8_t bit = (frame[7 + byte_index] >> bit_index) & 0x01;

            if (node->value)
            {
                // *((uint8_t *)node->value) = bit ? 1 : 0;
                memcpy(node->value, (void *)&bit, sizeof(uint8_t));

                if (node->callback != NULL)
                {
                    rtu_ctx.addr = node->address;
                    rtu_ctx.op = RTU_RW_WRITE;
                    rtu_ctx.value = bit;
                    CHECK_CALLBACK_EX(node->callback(&rtu_ctx));
                }
            }
            else
            {
                rtu_send_exception(func, RTU_EX_SLAVE_FAILURE);

                return RTU_ERR;
            }

            node = node->next;
        }

        /* ---------- 构造响应帧 ---------- */
        resp_len = 8;
        memset((void *)rtu_ptr->buf, 0, sizeof(rtu_ptr->buf));

        rtu_ptr->buf[0] = rtu_ptr->id;
        rtu_ptr->buf[1] = RTU_FUNC_MULTIPLE_WRITE_COILS;
        rtu_ptr->buf[2] = (uint8_t)(regAddr >> 8);
        rtu_ptr->buf[3] = (uint8_t)(regAddr & 0xFF);
        rtu_ptr->buf[4] = (uint8_t)(reqNum >> 8);
        rtu_ptr->buf[5] = (uint8_t)(reqNum & 0xFF);

        uint16_t crc = CRC16((uint8_t *)rtu_ptr->buf, 6);
        rtu_ptr->buf[6] = (uint8_t)(crc & 0xFF);
        rtu_ptr->buf[7] = (uint8_t)(crc >> 8);

        CHECK_RESPONSE_ADDRESS(RTU_Transmit((uint8_t *)rtu_ptr->buf, resp_len));

        ret = RTU_WRITE_COIL;
        break;
    }

    case RTU_FUNC_WRITE_SINGLE_COILS:
    {
        /*
        请求帧：
        [id][func=0x05][addr_hi][addr_lo][value_hi][value_lo][crc]

        value:
        0xFF00 = ON
        0x0000 = OFF

        响应帧：
        完全回显请求帧
        */

        if (size < 8)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

            return RTU_ERR;
        }

        RTU_Register_t *node = rtu_find_node(rtu_ptr->coils, regAddr);
        if (node == NULL)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_ADDR);

            return RTU_ERR;
        }

        if (node->permiss == RTU_PERMISS_OR)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

            return RTU_PERMISS_ERR;
        }

        uint16_t value = ((uint16_t)frame[4] << 8) | frame[5];

        uint8_t bit = (value == 0xFF00) ? 1 : 0;

        if (node->value)
        {
            // *((uint8_t *)node->value) = bit;
            memcpy(node->value, (void *)&bit, sizeof(uint8_t));

            if (node->callback != NULL)
            {
                rtu_ctx.addr = node->address;
                rtu_ctx.op = RTU_RW_WRITE;
                rtu_ctx.value = bit;
                CHECK_CALLBACK_EX(node->callback(&rtu_ctx));
            }
        }
        else
        {
            rtu_send_exception(func, RTU_EX_SLAVE_FAILURE);

            return RTU_ERR;
        }

        /* 回显 */
        CHECK_RESPONSE_ADDRESS(RTU_Transmit(frame, size));
        resp_len = size;

        ret = RTU_WRITE_COIL;
        break;
    }

    case RTU_FUNC_READ_INPUT_REG: // 读输入寄存器
    {
        if (reqNum == 0 || reqNum > 125)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

            return RTU_ERR;
        }

        size_t byte_count = reqNum * 2;
        size_t needed = 1 + 1 + 1 + byte_count + 2;

        if (needed > sizeof(rtu_ptr->buf))
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

            return RTU_ERR;
        }

        memset((void *)rtu_ptr->buf, 0, sizeof(rtu_ptr->buf));

        rtu_ptr->buf[0] = rtu_ptr->id;
        rtu_ptr->buf[1] = RTU_FUNC_READ_INPUT_REG;
        rtu_ptr->buf[2] = (uint8_t)byte_count;

        RTU_Register_t *head = rtu_find_node(rtu_ptr->inputRegs, regAddr);
        if (head == NULL)
        {
            rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

            return RTU_ERR;
        }

        /* ---- Pass 1: 校验连续性 + 触发本组所有回调 ---- */
        RTU_Register_t *scan = head;
        for (uint16_t i = 0; i < reqNum; ++i)
        {
            uint16_t expect_addr = regAddr + i;
            if (scan == NULL || scan->address != expect_addr)
            {
                rtu_send_exception(func, RTU_EX_ILLEGAL_VALUE);

                return RTU_ERR;
            }
            if (scan->value == NULL)
            {
                rtu_send_exception(func, RTU_EX_SLAVE_FAILURE);

                return RTU_ERR;
            }

            if (scan->callback != NULL)
            {
                uint16_t old_val = 0;
                memcpy(&old_val, scan->value, sizeof(uint16_t));

                rtu_ctx.addr = scan->address;
                rtu_ctx.op = RTU_RW_READ;
                rtu_ctx.value = old_val;
                CHECK_CALLBACK_EX(scan->callback(&rtu_ctx));
            }

            scan = scan->next;
        }

        /* ---- Pass 2: 所有回调已执行完，统一打包最新值 ---- */
        RTU_Register_t *node = head;
        for (uint16_t i = 0; i < reqNum; ++i)
        {
            uint16_t val = 0;
            memcpy(&val, node->value, sizeof(uint16_t));

            size_t off = 3 + i * 2;
            rtu_ptr->buf[off] = (uint8_t)(val >> 8);
            rtu_ptr->buf[off + 1] = (uint8_t)(val & 0xFF);

            node = node->next;
        }

        size_t crc_pos = 3 + byte_count;
        uint16_t crc = CRC16((uint8_t *)rtu_ptr->buf, crc_pos);

        rtu_ptr->buf[crc_pos] = (uint8_t)(crc & 0xFF);
        rtu_ptr->buf[crc_pos + 1] = (uint8_t)(crc >> 8);

        resp_len = crc_pos + 2;
        CHECK_RESPONSE_ADDRESS(RTU_Transmit((uint8_t *)rtu_ptr->buf, resp_len));

        ret = RTU_READ_INPUT_REG;
        break;
    }

    default:
        rtu_send_exception(func, RTU_EX_ILLEGAL_FUNC);
        // RtuSlave_ClearBusy();
        return RTU_ERR;
    }

    //    /* clear internal buffer after processing (optional) */
    //    memset((void*)rtu_ptr->buf, 0, sizeof(rtu_ptr->buf));

    RtuSlave_ClearBusy();

    return ret;
}

/* Modify id (single param) */
RTU_Sta_t RTUSlave_SetAddress(uint8_t id)
{
    if (id == 0 || id >= 0xFF)
        return RTU_ERR;

    rtu_ptr->id = id;
    return RTU_OK;
}

/* Default weak transmit function (user may override) */
int __attribute__((weak)) RTU_Transmit(uint8_t *data, size_t size)
{
    (void)data;
    (void)size;
    /* default: nothing (user should provide a strong implementation in their project) */
    return 0;
}

void RtuSlave_ClearBusy(void)
{
    rtu_obj.is_busy = false;
}

static void RtuSlave_SetBusy(void)
{
    rtu_obj.is_busy = true;
}

bool RtuSlave_GetBusy(void)
{
    return rtu_obj.is_busy;
}

void RtuSlave_SetBoardAddress(uint8_t addr)
{
    rtu_ptr->board_id = addr;
}
