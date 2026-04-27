#include "rc522.h"

#include "ece453_pins.h"
#include "spi.h"

#include "FreeRTOS.h"
#include "task.h"
#include "cyhal_system.h"

#include <stdio.h>
#include <string.h>

#define RC522_SPI_WAIT_MS            (20u)
#define RC522_CMD_WAIT_LOOPS         (120u)
#define RC522_FIFO_MAX               (64u)
#define RC522_UID_READ_RETRIES       (6u)
#define RC522_RETRY_DELAY_MS         (2u)
#define RC522_STAGE_DELAY_MS         (3u)

/* MFRC522 analog receiver config. Arduino library leaves this at reset default. */
#define RC522_REG_RF_CFG             (0x26u)
#define RC522_REG_VERSION            (0x37u)

typedef enum
{
    RC522_REG_COMMAND      = 0x01,
    RC522_REG_COM_I_EN     = 0x02,
    RC522_REG_DIV_I_EN     = 0x03,
    RC522_REG_COM_IRQ      = 0x04,
    RC522_REG_DIV_IRQ      = 0x05,
    RC522_REG_ERROR        = 0x06,
    RC522_REG_STATUS1      = 0x07,
    RC522_REG_STATUS2      = 0x08,
    RC522_REG_FIFO_DATA    = 0x09,
    RC522_REG_FIFO_LEVEL   = 0x0A,
    RC522_REG_CONTROL      = 0x0C,
    RC522_REG_BIT_FRAMING  = 0x0D,
    RC522_REG_MODE         = 0x11,
    RC522_REG_TX_MODE      = 0x12,
    RC522_REG_RX_MODE      = 0x13,
    RC522_REG_TX_CONTROL   = 0x14,
    RC522_REG_TX_ASK       = 0x15,
    RC522_REG_CRC_RESULT_H = 0x21,
    RC522_REG_CRC_RESULT_L = 0x22,
    RC522_REG_MOD_WIDTH    = 0x24,
    RC522_REG_T_MODE       = 0x2A,
    RC522_REG_T_PRESCALER  = 0x2B,
    RC522_REG_T_RELOAD_H   = 0x2C,
    RC522_REG_T_RELOAD_L   = 0x2D,
    RC522_REG_COLL         = 0x0Eu
} rc522_reg_t;

#define RC522_COM_IRQ_TIMER    (0x01u)
#define RC522_COM_IRQ_ERR_IRQ   (0x02u)
#define RC522_COM_IRQ_RX_IDLE   (0x30u) /* RxIRq | IdleIRq */

#define RC522_ERROR_COLL_ERR    (0x08u)
#define RC522_ERROR_FATAL_MASK  (0x13u) /* BufferOvfl | ParityErr | ProtocolErr */

/* Last MFRC522 exchange (for rc522trace). */
static uint8_t s_xchg_irq = 0u;
static uint8_t s_xchg_err = 0u;
static uint8_t s_xchg_fifolen = 0u;
static uint8_t s_xchg_vbits = 0u;
static uint8_t s_xchg_data[RC522_FIFO_MAX];

typedef enum
{
    RC522_PCD_IDLE       = 0x00,
    RC522_PCD_TRANSCEIVE = 0x0C,
    RC522_PCD_CALC_CRC   = 0x03
} rc522_pcd_cmd_t;

typedef enum
{
    RC522_PICC_CMD_REQA      = 0x26,
    RC522_PICC_CMD_WUPA      = 0x52,
    RC522_PICC_CMD_SEL_CL1   = 0x93,
    RC522_PICC_CMD_SEL_CL2   = 0x95,
    RC522_PICC_CMD_SEL_CL3   = 0x97,
    RC522_PICC_CT_CASCADE    = 0x88u
} rc522_picc_cmd_t;

typedef struct
{
    uint8_t data[RC522_FIFO_MAX];
    uint8_t len;
    uint8_t valid_bits;
} rc522_frame_t;

static bool s_rc522_initialized = false;
static bool s_cs_initialized = false;

static inline void rc522_cs_low(void)
{
    cyhal_gpio_write(MOD_1_PIN_SPI_CS_N, false);
}

static inline void rc522_cs_high(void)
{
    cyhal_gpio_write(MOD_1_PIN_SPI_CS_N, true);
}

static bool rc522_take_spi(void)
{
    TickType_t wait_ticks = 0u;

    if (Semaphore_SPI == NULL)
    {
        return false;
    }

    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    {
        wait_ticks = pdMS_TO_TICKS(RC522_SPI_WAIT_MS);
    }

    return (xSemaphoreTake(Semaphore_SPI, wait_ticks) == pdTRUE);
}

static void rc522_give_spi(void)
{
    (void)xSemaphoreGive(Semaphore_SPI);
}

static void rc522_delay_1ms(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    {
        vTaskDelay(pdMS_TO_TICKS(1u));
    }
    else
    {
        cyhal_system_delay_ms(1u);
    }
}

static void rc522_delay_ms(uint32_t ms)
{
    if (ms == 0u)
    {
        return;
    }
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    {
        vTaskDelay(pdMS_TO_TICKS(ms));
    }
    else
    {
        cyhal_system_delay_ms(ms);
    }
}

static bool rc522_uid_transient_failure(rc522_status_t st)
{
    return (st == RC522_STATUS_CRC_ERROR) || (st == RC522_STATUS_PROTOCOL_ERROR) ||
           (st == RC522_STATUS_COLLISION);
}

static rc522_status_t rc522_status_from_error_reg(uint8_t err)
{
    if ((err & RC522_ERROR_FATAL_MASK) != 0u)
    {
        return RC522_STATUS_PROTOCOL_ERROR;
    }
    return RC522_STATUS_OK;
}

static void rc522_xchg_note(uint8_t irq, uint8_t err, uint8_t fifo_len, uint8_t vbits,
                            const uint8_t *data)
{
    s_xchg_irq = irq;
    s_xchg_err = err;
    s_xchg_fifolen = fifo_len;
    s_xchg_vbits = vbits;
    memset(s_xchg_data, 0, sizeof(s_xchg_data));
    if ((data != NULL) && (fifo_len > 0u))
    {
        uint8_t copy_len = (fifo_len > RC522_FIFO_MAX) ? RC522_FIFO_MAX : fifo_len;
        memcpy(s_xchg_data, data, copy_len);
    }
}

static cy_rslt_t rc522_spi_xfer_bytes(const uint8_t *tx, uint8_t *rx, size_t len)
{
    if ((tx == NULL) || (len == 0u))
    {
        return CY_RSLT_TYPE_ERROR;
    }

    /*
     * HAL waits on SPI ISR completion; some builds mis-handle tx-only transfers when
     * rx_length is 0. Clock full-duplex frames with a scratch RX buffer (same length).
     */
    if (rx == NULL)
    {
        uint8_t rx_scratch[RC522_FIFO_MAX + 4u];

        if (len > sizeof(rx_scratch))
        {
            return CY_RSLT_TYPE_ERROR;
        }

        memset(rx_scratch, 0, sizeof(rx_scratch));
        return cyhal_spi_transfer(&mSPI, tx, len, rx_scratch, len, 0xFFu);
    }

    return cyhal_spi_transfer(&mSPI, tx, len, rx, len, 0xFFu);
}

static cy_rslt_t rc522_write_reg(uint8_t reg, uint8_t value)
{
    uint8_t tx[2];
    tx[0] = (uint8_t)((reg << 1) & 0x7Eu);
    tx[1] = value;

    if (!rc522_take_spi())
    {
        return CY_RSLT_MODULE_DRIVER_SCB;
    }

    rc522_cs_low();
    cy_rslt_t rslt = rc522_spi_xfer_bytes(tx, NULL, sizeof(tx));
    rc522_cs_high();
    rc522_give_spi();

    return rslt;
}

static cy_rslt_t rc522_read_reg(uint8_t reg, uint8_t *value)
{
    if (value == NULL)
    {
        return CY_RSLT_TYPE_ERROR;
    }

    uint8_t tx[2];
    uint8_t rx[2];
    tx[0] = (uint8_t)(((reg << 1) & 0x7Eu) | 0x80u);
    tx[1] = 0x00u;

    if (!rc522_take_spi())
    {
        return CY_RSLT_MODULE_DRIVER_SCB;
    }

    rc522_cs_low();
    cy_rslt_t rslt = rc522_spi_xfer_bytes(tx, rx, sizeof(tx));
    rc522_cs_high();
    rc522_give_spi();

    if (rslt == CY_RSLT_SUCCESS)
    {
        *value = rx[1];
    }

    return rslt;
}

static cy_rslt_t rc522_write_fifo(const uint8_t *data, uint8_t len)
{
    if ((data == NULL) || (len == 0u) || (len > RC522_FIFO_MAX))
    {
        return CY_RSLT_TYPE_ERROR;
    }

    uint8_t tx[1 + RC522_FIFO_MAX];
    tx[0] = (uint8_t)((RC522_REG_FIFO_DATA << 1) & 0x7Eu);
    memcpy(&tx[1], data, len);

    if (!rc522_take_spi())
    {
        return CY_RSLT_MODULE_DRIVER_SCB;
    }

    rc522_cs_low();
    cy_rslt_t rslt = rc522_spi_xfer_bytes(tx, NULL, (size_t)len + 1u);
    rc522_cs_high();
    rc522_give_spi();

    return rslt;
}

static cy_rslt_t rc522_read_fifo_aligned(uint8_t *data, uint8_t len, uint8_t rx_align);

static cy_rslt_t rc522_read_fifo_aligned(uint8_t *data, uint8_t len, uint8_t rx_align)
{
    if ((data == NULL) || (len == 0u) || (len > RC522_FIFO_MAX))
    {
        return CY_RSLT_TYPE_ERROR;
    }

    uint8_t tx[1 + RC522_FIFO_MAX];
    uint8_t rx[1 + RC522_FIFO_MAX];
    memset(tx, 0, sizeof(tx));
    uint8_t address = (uint8_t)(((RC522_REG_FIFO_DATA << 1) & 0x7Eu) | 0x80u);
    tx[0] = address;
    for (uint8_t i = 1u; i < len; i++)
    {
        tx[i] = address;
    }
    tx[len] = 0x00u;

    if (!rc522_take_spi())
    {
        return CY_RSLT_MODULE_DRIVER_SCB;
    }

    rc522_cs_low();
    cy_rslt_t rslt = rc522_spi_xfer_bytes(tx, rx, (size_t)len + 1u);
    rc522_cs_high();
    rc522_give_spi();

    if (rslt == CY_RSLT_SUCCESS)
    {
        uint8_t index = 0u;
        if (rx_align != 0u)
        {
            uint8_t mask = (uint8_t)(0xFFu << (rx_align & 0x07u));
            data[0] = (uint8_t)((data[0] & (uint8_t)~mask) | (rx[1] & mask));
            index = 1u;
        }

        for (; index < len; index++)
        {
            data[index] = rx[(size_t)index + 1u];
        }
    }

    return rslt;
}

static cy_rslt_t rc522_set_bit_mask(uint8_t reg, uint8_t mask)
{
    uint8_t v = 0u;
    cy_rslt_t rslt = rc522_read_reg(reg, &v);
    if (rslt != CY_RSLT_SUCCESS)
    {
        return rslt;
    }
    return rc522_write_reg(reg, (uint8_t)(v | mask));
}

static cy_rslt_t rc522_clear_bit_mask(uint8_t reg, uint8_t mask)
{
    uint8_t v = 0u;
    cy_rslt_t rslt = rc522_read_reg(reg, &v);
    if (rslt != CY_RSLT_SUCCESS)
    {
        return rslt;
    }
    return rc522_write_reg(reg, (uint8_t)(v & (uint8_t)~mask));
}

static cy_rslt_t rc522_prepare_type_a(void)
{
    /*
     * Mirror the Arduino library before REQA/select: 106 kbps Type-A defaults,
     * reset modulation width, and clear ValuesAfterColl in CollReg.
     */
    if ((rc522_write_reg(RC522_REG_TX_MODE, 0x00u) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_RX_MODE, 0x00u) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_MOD_WIDTH, 0x26u) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_BIT_FRAMING, 0x00u) != CY_RSLT_SUCCESS) ||
        (rc522_clear_bit_mask(RC522_REG_COLL, 0x80u) != CY_RSLT_SUCCESS))
    {
        return CY_RSLT_MODULE_DRIVER_SCB;
    }

    return CY_RSLT_SUCCESS;
}

static rc522_status_t rc522_calc_crc(const uint8_t *data, uint8_t len, uint8_t *crc_l, uint8_t *crc_h)
{
    if ((data == NULL) || (len == 0u) || (crc_l == NULL) || (crc_h == NULL))
    {
        return RC522_STATUS_INVALID_ARG;
    }

    if ((rc522_write_reg(RC522_REG_COMMAND, RC522_PCD_IDLE) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_DIV_IRQ, 0x04u) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_FIFO_LEVEL, 0x80u) != CY_RSLT_SUCCESS) ||
        (rc522_write_fifo(data, len) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_COMMAND, RC522_PCD_CALC_CRC) != CY_RSLT_SUCCESS))
    {
        return RC522_STATUS_BUS_ERROR;
    }

    for (uint32_t i = 0; i < RC522_CMD_WAIT_LOOPS; i++)
    {
        uint8_t n = 0u;
        if (rc522_read_reg(RC522_REG_DIV_IRQ, &n) != CY_RSLT_SUCCESS)
        {
            return RC522_STATUS_BUS_ERROR;
        }
        if ((n & 0x04u) != 0u)
        {
            if ((rc522_read_reg(RC522_REG_CRC_RESULT_L, crc_l) != CY_RSLT_SUCCESS) ||
                (rc522_read_reg(RC522_REG_CRC_RESULT_H, crc_h) != CY_RSLT_SUCCESS))
            {
                return RC522_STATUS_BUS_ERROR;
            }
            return RC522_STATUS_OK;
        }
        rc522_delay_1ms();
    }

    return RC522_STATUS_TIMEOUT;
}

static rc522_status_t rc522_pcd_transceive_data(const uint8_t *tx, uint8_t tx_len,
                                                uint8_t *rx, uint8_t *rx_len,
                                                uint8_t *valid_bits, uint8_t rx_align,
                                                bool check_crc)
{
    if ((tx == NULL) || (tx_len == 0u))
    {
        return RC522_STATUS_INVALID_ARG;
    }

    uint8_t tx_last_bits = (valid_bits != NULL) ? (uint8_t)(*valid_bits & 0x07u) : 0u;
    uint8_t bit_framing = (uint8_t)(((rx_align & 0x07u) << 4) | tx_last_bits);

    if ((rc522_write_reg(RC522_REG_COMMAND, RC522_PCD_IDLE) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_COM_IRQ, 0x7Fu) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_FIFO_LEVEL, 0x80u) != CY_RSLT_SUCCESS) ||
        (rc522_write_fifo(tx, tx_len) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_BIT_FRAMING, bit_framing) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_COMMAND, RC522_PCD_TRANSCEIVE) != CY_RSLT_SUCCESS) ||
        (rc522_set_bit_mask(RC522_REG_BIT_FRAMING, 0x80u) != CY_RSLT_SUCCESS))
    {
        return RC522_STATUS_BUS_ERROR;
    }

    uint8_t irq = 0u;
    bool done = false;

    for (uint32_t i = 0; i < RC522_CMD_WAIT_LOOPS; i++)
    {
        if (rc522_read_reg(RC522_REG_COM_IRQ, &irq) != CY_RSLT_SUCCESS)
        {
            return RC522_STATUS_BUS_ERROR;
        }

        if ((irq & RC522_COM_IRQ_RX_IDLE) != 0u)
        {
            done = true;
            break;
        }
        if ((irq & RC522_COM_IRQ_TIMER) != 0u)
        {
            break;
        }

        rc522_delay_1ms();
    }

    uint8_t err = 0u;
    if (rc522_read_reg(RC522_REG_ERROR, &err) != CY_RSLT_SUCCESS)
    {
        return RC522_STATUS_BUS_ERROR;
    }

    uint8_t fifo_len = 0u;
    if (rc522_read_reg(RC522_REG_FIFO_LEVEL, &fifo_len) != CY_RSLT_SUCCESS)
    {
        return RC522_STATUS_BUS_ERROR;
    }

    if (fifo_len > RC522_FIFO_MAX)
    {
        fifo_len = RC522_FIFO_MAX;
    }

    if ((rx != NULL) && (rx_len != NULL))
    {
        if (fifo_len > *rx_len)
        {
            rc522_xchg_note(irq, err, fifo_len, 0u, NULL);
            return RC522_STATUS_PROTOCOL_ERROR;
        }

        if (fifo_len > 0u)
        {
            if (rc522_read_fifo_aligned(rx, fifo_len, rx_align) != CY_RSLT_SUCCESS)
            {
                return RC522_STATUS_BUS_ERROR;
            }
        }

        *rx_len = fifo_len;
    }
    else if (rx_len != NULL)
    {
        *rx_len = 0u;
    }

    uint8_t control = 0u;
    if (rc522_read_reg(RC522_REG_CONTROL, &control) != CY_RSLT_SUCCESS)
    {
        return RC522_STATUS_BUS_ERROR;
    }

    uint8_t rx_valid_bits = (uint8_t)(control & 0x07u);
    if (valid_bits != NULL)
    {
        *valid_bits = rx_valid_bits;
    }

    rc522_xchg_note(irq, err, fifo_len, rx_valid_bits, rx);

    if (!done)
    {
        return RC522_STATUS_TIMEOUT;
    }

    rc522_status_t est = rc522_status_from_error_reg(err);
    if (est != RC522_STATUS_OK)
    {
        return est;
    }

    if ((err & RC522_ERROR_COLL_ERR) != 0u)
    {
        return RC522_STATUS_COLLISION;
    }

    if (check_crc)
    {
        if ((rx == NULL) || (rx_len == NULL))
        {
            return RC522_STATUS_INVALID_ARG;
        }

        if ((*rx_len < 2u) || (rx_valid_bits != 0u))
        {
            return RC522_STATUS_CRC_ERROR;
        }

        uint8_t crc_l = 0u;
        uint8_t crc_h = 0u;
        rc522_status_t st = rc522_calc_crc(rx, (uint8_t)(*rx_len - 2u), &crc_l, &crc_h);
        if (st != RC522_STATUS_OK)
        {
            return st;
        }
        if ((rx[*rx_len - 2u] != crc_l) || (rx[*rx_len - 1u] != crc_h))
        {
            return RC522_STATUS_CRC_ERROR;
        }
    }

    return RC522_STATUS_OK;
}

static rc522_status_t rc522_transceive(const uint8_t *tx, uint8_t tx_len, uint8_t tx_valid_bits, rc522_frame_t *rx_frame)
{
    if ((rx_frame == NULL) || (tx == NULL) || (tx_len == 0u))
    {
        return RC522_STATUS_INVALID_ARG;
    }

    memset(rx_frame, 0, sizeof(*rx_frame));

    uint8_t rx_len = RC522_FIFO_MAX;
    uint8_t valid_bits = (uint8_t)(tx_valid_bits & 0x07u);
    rc522_status_t st = rc522_pcd_transceive_data(tx, tx_len, rx_frame->data, &rx_len,
                                                  &valid_bits, 0u, false);
    rx_frame->len = rx_len;
    rx_frame->valid_bits = valid_bits;
    return st;
}

static bool rc522_atqa_valid(const rc522_frame_t *resp)
{
    return (resp != NULL) && (resp->len == 2u) && (resp->valid_bits == 0u);
}

/** REQA then WUPA if idle (ISO14443-3). */
static rc522_status_t rc522_picca_wake(void)
{
    if (rc522_prepare_type_a() != CY_RSLT_SUCCESS)
    {
        return RC522_STATUS_BUS_ERROR;
    }

    uint8_t cmd = RC522_PICC_CMD_REQA;
    rc522_frame_t resp;
    rc522_status_t st = rc522_transceive(&cmd, 1u, 7u, &resp);

    if ((st == RC522_STATUS_OK) && rc522_atqa_valid(&resp))
    {
        return RC522_STATUS_OK;
    }

    if ((st != RC522_STATUS_OK) && (st != RC522_STATUS_TIMEOUT))
    {
        return st;
    }

    if (rc522_clear_bit_mask(RC522_REG_COLL, 0x80u) != CY_RSLT_SUCCESS)
    {
        return RC522_STATUS_BUS_ERROR;
    }

    cmd = RC522_PICC_CMD_WUPA;
    st = rc522_transceive(&cmd, 1u, 7u, &resp);
    if (st != RC522_STATUS_OK)
    {
        return (st == RC522_STATUS_TIMEOUT) ? RC522_STATUS_NO_CARD : st;
    }

    if (!rc522_atqa_valid(&resp))
    {
        return RC522_STATUS_PROTOCOL_ERROR;
    }
    return RC522_STATUS_OK;
}

static rc522_status_t rc522_anticollision(uint8_t sel_cmd, uint8_t uid4[4], uint8_t *bcc)
{
    uint8_t mbuf[2] = {sel_cmd, 0x20u};
    rc522_frame_t resp;

    if (rc522_clear_bit_mask(RC522_REG_COLL, 0x80u) != CY_RSLT_SUCCESS)
    {
        return RC522_STATUS_BUS_ERROR;
    }

    rc522_status_t st = rc522_transceive(mbuf, 2u, 0u, &resp);
    if (st != RC522_STATUS_OK)
    {
        return st;
    }

    if ((resp.len != 5u) || (resp.valid_bits != 0u))
    {
        return RC522_STATUS_PROTOCOL_ERROR;
    }

    memcpy(uid4, resp.data, 4u);
    *bcc = resp.data[4];

    uint8_t calc = (uint8_t)(uid4[0] ^ uid4[1] ^ uid4[2] ^ uid4[3]);
    if (calc != *bcc)
    {
        return RC522_STATUS_CRC_ERROR;
    }

    return RC522_STATUS_OK;
}

/**
 * CL1/CL2 select: PICC may return SAK only (1 B) if RxCRCEn strips CRC, or SAK+CRC_A (3 B).
 * With Tx/Rx CRC disabled in Mode regs, 3-byte response is typical — verify CRC manually.
 */
static rc522_status_t rc522_select_level(uint8_t sel_cmd, const uint8_t uid4[4], uint8_t bcc, uint8_t *sak)
{
    uint8_t frame[9];
    frame[0] = sel_cmd;
    frame[1] = 0x70u;
    frame[2] = uid4[0];
    frame[3] = uid4[1];
    frame[4] = uid4[2];
    frame[5] = uid4[3];
    frame[6] = bcc;

    if (rc522_clear_bit_mask(RC522_REG_COLL, 0x80u) != CY_RSLT_SUCCESS)
    {
        return RC522_STATUS_BUS_ERROR;
    }

    uint8_t crc_l = 0u;
    uint8_t crc_h = 0u;
    rc522_status_t st = rc522_calc_crc(frame, 7u, &crc_l, &crc_h);
    if (st != RC522_STATUS_OK)
    {
        return st;
    }
    frame[7] = crc_l;
    frame[8] = crc_h;

    rc522_frame_t resp;
    st = rc522_transceive(frame, 9u, 0u, &resp);
    if (st != RC522_STATUS_OK)
    {
        return st;
    }

    if (resp.valid_bits != 0u)
    {
        return RC522_STATUS_PROTOCOL_ERROR;
    }

    if (resp.len == 3u)
    {
        uint8_t cl = 0u;
        uint8_t ch = 0u;
        st = rc522_calc_crc(resp.data, 1u, &cl, &ch);
        if (st != RC522_STATUS_OK)
        {
            return st;
        }
        if ((resp.data[1] != cl) || (resp.data[2] != ch))
        {
            return RC522_STATUS_CRC_ERROR;
        }
        *sak = resp.data[0];
        return RC522_STATUS_OK;
    }

    if (resp.len == 1u)
    {
        *sak = resp.data[0];
        return RC522_STATUS_OK;
    }

    return RC522_STATUS_PROTOCOL_ERROR;
}

static rc522_status_t rc522_select_cl1(const uint8_t uid4[4], uint8_t bcc, uint8_t *sak)
{
    return rc522_select_level(RC522_PICC_CMD_SEL_CL1, uid4, bcc, sak);
}

static rc522_status_t rc522_select_cl2(const uint8_t uid4[4], uint8_t bcc, uint8_t *sak)
{
    return rc522_select_level(RC522_PICC_CMD_SEL_CL2, uid4, bcc, sak);
}

static rc522_status_t rc522_picc_select(rc522_uid_t *uid, uint8_t valid_bits)
{
    if ((uid == NULL) || (valid_bits > 80u))
    {
        return RC522_STATUS_INVALID_ARG;
    }

    bool uid_complete = false;
    uint8_t cascade_level = 1u;
    uint8_t buffer[9] = {0};

    if (rc522_clear_bit_mask(RC522_REG_COLL, 0x80u) != CY_RSLT_SUCCESS)
    {
        return RC522_STATUS_BUS_ERROR;
    }

    while (!uid_complete)
    {
        uint8_t uid_index = 0u;
        bool use_cascade_tag = false;

        switch (cascade_level)
        {
            case 1u:
                buffer[0] = RC522_PICC_CMD_SEL_CL1;
                uid_index = 0u;
                use_cascade_tag = (valid_bits != 0u) && (uid->uid_len > 4u);
                break;
            case 2u:
                buffer[0] = RC522_PICC_CMD_SEL_CL2;
                uid_index = 3u;
                use_cascade_tag = (valid_bits != 0u) && (uid->uid_len > 7u);
                break;
            case 3u:
                buffer[0] = RC522_PICC_CMD_SEL_CL3;
                uid_index = 6u;
                use_cascade_tag = false;
                break;
            default:
                return RC522_STATUS_PROTOCOL_ERROR;
        }

        int16_t current_level_known_bits = (int16_t)valid_bits - (int16_t)(8u * uid_index);
        if (current_level_known_bits < 0)
        {
            current_level_known_bits = 0;
        }

        uint8_t index = 2u;
        if (use_cascade_tag)
        {
            buffer[index++] = RC522_PICC_CT_CASCADE;
        }

        uint8_t bytes_to_copy = (uint8_t)(current_level_known_bits / 8);
        if ((current_level_known_bits % 8) != 0)
        {
            bytes_to_copy++;
        }
        if (bytes_to_copy != 0u)
        {
            uint8_t max_bytes = use_cascade_tag ? 3u : 4u;
            if (bytes_to_copy > max_bytes)
            {
                bytes_to_copy = max_bytes;
            }
            for (uint8_t i = 0u; i < bytes_to_copy; i++)
            {
                buffer[index++] = uid->uid[uid_index + i];
            }
        }

        if (use_cascade_tag)
        {
            current_level_known_bits += 8;
        }

        bool select_done = false;
        uint8_t tx_last_bits = 0u;
        uint8_t response_length = 0u;
        uint8_t *response_buffer = NULL;

        while (!select_done)
        {
            uint8_t buffer_used = 0u;
            uint8_t rx_align = 0u;

            if (current_level_known_bits >= 32)
            {
                buffer[1] = 0x70u;
                buffer[6] = (uint8_t)(buffer[2] ^ buffer[3] ^ buffer[4] ^ buffer[5]);

                uint8_t crc_l = 0u;
                uint8_t crc_h = 0u;
                rc522_status_t st = rc522_calc_crc(buffer, 7u, &crc_l, &crc_h);
                if (st != RC522_STATUS_OK)
                {
                    return st;
                }

                buffer[7] = crc_l;
                buffer[8] = crc_h;
                tx_last_bits = 0u;
                buffer_used = 9u;
                response_buffer = &buffer[6];
                response_length = 3u;
            }
            else
            {
                tx_last_bits = (uint8_t)(current_level_known_bits % 8);
                uint8_t count = (uint8_t)(current_level_known_bits / 8);
                index = (uint8_t)(2u + count);
                buffer[1] = (uint8_t)((index << 4) | tx_last_bits);
                buffer_used = (uint8_t)(index + ((tx_last_bits != 0u) ? 1u : 0u));
                response_buffer = &buffer[index];
                response_length = (uint8_t)(sizeof(buffer) - index);
            }

            rx_align = tx_last_bits;
            rc522_status_t result = rc522_pcd_transceive_data(buffer, buffer_used,
                                                              response_buffer,
                                                              &response_length,
                                                              &tx_last_bits,
                                                              rx_align,
                                                              false);

            if (result == RC522_STATUS_COLLISION)
            {
                uint8_t coll_reg = 0u;
                if (rc522_read_reg(RC522_REG_COLL, &coll_reg) != CY_RSLT_SUCCESS)
                {
                    return RC522_STATUS_BUS_ERROR;
                }
                if ((coll_reg & 0x20u) != 0u)
                {
                    return RC522_STATUS_COLLISION;
                }

                uint8_t collision_pos = (uint8_t)(coll_reg & 0x1Fu);
                if (collision_pos == 0u)
                {
                    collision_pos = 32u;
                }
                if (collision_pos <= current_level_known_bits)
                {
                    return RC522_STATUS_PROTOCOL_ERROR;
                }

                current_level_known_bits = collision_pos;
                uint8_t count = (uint8_t)(current_level_known_bits % 8);
                uint8_t check_bit = (uint8_t)((current_level_known_bits - 1) % 8);
                index = (uint8_t)(1u + (current_level_known_bits / 8) + ((count != 0u) ? 1u : 0u));
                buffer[index] = (uint8_t)(buffer[index] | (uint8_t)(1u << check_bit));
            }
            else if (result != RC522_STATUS_OK)
            {
                return result;
            }
            else if (current_level_known_bits >= 32)
            {
                select_done = true;
            }
            else
            {
                current_level_known_bits = 32;
            }
        }

        index = (buffer[2] == RC522_PICC_CT_CASCADE) ? 3u : 2u;
        bytes_to_copy = (buffer[2] == RC522_PICC_CT_CASCADE) ? 3u : 4u;
        for (uint8_t i = 0u; i < bytes_to_copy; i++)
        {
            uid->uid[uid_index + i] = buffer[index++];
        }

        if ((response_length != 3u) || (tx_last_bits != 0u))
        {
            return RC522_STATUS_PROTOCOL_ERROR;
        }

        uint8_t sak_crc_l = 0u;
        uint8_t sak_crc_h = 0u;
        rc522_status_t st = rc522_calc_crc(response_buffer, 1u, &sak_crc_l, &sak_crc_h);
        if (st != RC522_STATUS_OK)
        {
            return st;
        }
        if ((response_buffer[1] != sak_crc_l) || (response_buffer[2] != sak_crc_h))
        {
            return RC522_STATUS_CRC_ERROR;
        }

        if ((response_buffer[0] & 0x04u) != 0u)
        {
            cascade_level++;
        }
        else
        {
            uid_complete = true;
            uid->sak = response_buffer[0];
        }
    }

    uid->uid_len = (uint8_t)(3u * cascade_level + 1u);
    return RC522_STATUS_OK;
}

cy_rslt_t rc522_init(void)
{
    cy_rslt_t rslt;

    /* SPI bus is expected to be initialized during startup before module init. */
    if (Semaphore_SPI == NULL)
    {
        return CY_RSLT_MODULE_DRIVER_SCB;
    }

    if (!s_cs_initialized)
    {
        rslt = cyhal_gpio_init(MOD_1_PIN_SPI_CS_N, CYHAL_GPIO_DIR_OUTPUT, CYHAL_GPIO_DRIVE_STRONG, true);
        if (rslt != CY_RSLT_SUCCESS)
        {
            return rslt;
        }
        s_cs_initialized = true;
    }

    /* Soft reset so the chip leaves power-down / unknown state; wait for oscillator. */
    if (rc522_write_reg(RC522_REG_COMMAND, 0x0Fu) != CY_RSLT_SUCCESS)
    {
        s_rc522_initialized = false;
        return CY_RSLT_MODULE_DRIVER_SCB;
    }

    for (uint8_t i = 0u; i < 3u; i++)
    {
        uint8_t cmd = 0u;
        rc522_delay_ms(50u);
        if (rc522_read_reg(RC522_REG_COMMAND, &cmd) != CY_RSLT_SUCCESS)
        {
            s_rc522_initialized = false;
            return CY_RSLT_MODULE_DRIVER_SCB;
        }
        if ((cmd & 0x10u) == 0u)
        {
            break;
        }
    }

    if (rc522_prepare_type_a() != CY_RSLT_SUCCESS)
    {
        s_rc522_initialized = false;
        return CY_RSLT_MODULE_DRIVER_SCB;
    }

    /* Timer settings for ~25ms timeout window while polling for response. */
    if ((rc522_write_reg(RC522_REG_T_MODE, 0x80u) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_T_PRESCALER, 0xA9u) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_T_RELOAD_H, 0x03u) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_T_RELOAD_L, 0xE8u) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_TX_ASK, 0x40u) != CY_RSLT_SUCCESS) ||
        (rc522_write_reg(RC522_REG_MODE, 0x3Du) != CY_RSLT_SUCCESS) ||
        (rc522_set_bit_mask(RC522_REG_TX_CONTROL, 0x03u) != CY_RSLT_SUCCESS))
    {
        s_rc522_initialized = false;
        return CY_RSLT_MODULE_DRIVER_SCB;
    }

    s_rc522_initialized = true;
    return CY_RSLT_SUCCESS;
}

rc522_status_t rc522_card_present(bool *present)
{
    if (present == NULL)
    {
        return RC522_STATUS_INVALID_ARG;
    }

    if (!s_rc522_initialized)
    {
        return RC522_STATUS_NOT_INITIALIZED;
    }

    rc522_status_t st = rc522_picca_wake();
    if (st == RC522_STATUS_OK)
    {
        *present = true;
        return RC522_STATUS_OK;
    }

    if (st == RC522_STATUS_NO_CARD)
    {
        *present = false;
        return RC522_STATUS_OK;
    }

    *present = false;
    return st;
}

rc522_status_t rc522_read_uid(rc522_uid_t *uid)
{
    if (uid == NULL)
    {
        return RC522_STATUS_INVALID_ARG;
    }

    if (!s_rc522_initialized)
    {
        return RC522_STATUS_NOT_INITIALIZED;
    }

    memset(uid, 0, sizeof(*uid));

    for (uint32_t attempt = 0u; attempt < RC522_UID_READ_RETRIES; attempt++)
    {
        rc522_status_t st = rc522_picca_wake();
        if (st != RC522_STATUS_OK)
        {
            if ((st != RC522_STATUS_NO_CARD) && rc522_uid_transient_failure(st) &&
                ((attempt + 1u) < RC522_UID_READ_RETRIES))
            {
                rc522_delay_ms(RC522_RETRY_DELAY_MS);
                continue;
            }
            return st;
        }
        rc522_delay_ms(RC522_STAGE_DELAY_MS);

        st = rc522_picc_select(uid, 0u);
        if (st != RC522_STATUS_OK)
        {
            if (rc522_uid_transient_failure(st) && ((attempt + 1u) < RC522_UID_READ_RETRIES))
            {
                rc522_delay_ms(RC522_RETRY_DELAY_MS);
                continue;
            }
            return st;
        }
        return RC522_STATUS_OK;
    }

    return RC522_STATUS_CRC_ERROR;
}

static size_t rc522_trace_stage_snprint(char *buf, size_t len, size_t n,
                                        const char *stage, rc522_status_t st)
{
    if ((buf == NULL) || (stage == NULL) || (n >= len))
    {
        return (len > 0u) ? (len - 1u) : 0u;
    }

    n += (size_t)snprintf(buf + n, len - n,
                          "%s: st=%d irq=0x%02X err=0x%02X fl=%u vb=%u raw=",
                          stage, (int)st, s_xchg_irq, s_xchg_err,
                          (unsigned)s_xchg_fifolen, (unsigned)s_xchg_vbits);

    if (n >= len)
    {
        return len - 1u;
    }

    if (s_xchg_fifolen == 0u)
    {
        n += (size_t)snprintf(buf + n, len - n, "<none>\r\n");
        return n;
    }

    uint8_t print_len = (s_xchg_fifolen > RC522_FIFO_MAX) ? RC522_FIFO_MAX : s_xchg_fifolen;
    for (uint8_t i = 0u; (i < print_len) && (n < len); i++)
    {
        n += (size_t)snprintf(buf + n, len - n, "%s%02X", (i == 0u) ? "" : " ", s_xchg_data[i]);
    }

    if (n < len)
    {
        n += (size_t)snprintf(buf + n, len - n, "\r\n");
    }

    return (n < len) ? n : (len - 1u);
}

void rc522_trace_snprint(char *buf, size_t len)
{
    if ((buf == NULL) || (len < 120u))
    {
        return;
    }

    if (!s_rc522_initialized)
    {
        (void)snprintf(buf, len, "\r\nrc522 trace: not initialized\r\n");
        return;
    }

    size_t n = 0u;
    rc522_frame_t resp;
    n += (size_t)snprintf(buf + n, len - n, "\r\n");

    if (rc522_prepare_type_a() != CY_RSLT_SUCCESS)
    {
        (void)snprintf(buf + n, len - n, "REQA: bus error preparing Type-A defaults\r\n");
        return;
    }

    uint8_t cmd = RC522_PICC_CMD_REQA;
    rc522_status_t st = rc522_transceive(&cmd, 1u, 7u, &resp);
    n = rc522_trace_stage_snprint(buf, len, n, "REQA", st);

    if ((st == RC522_STATUS_TIMEOUT) || ((st == RC522_STATUS_OK) && !rc522_atqa_valid(&resp)))
    {
        if (rc522_clear_bit_mask(RC522_REG_COLL, 0x80u) != CY_RSLT_SUCCESS)
        {
            (void)snprintf(buf + n, len - n, "WUPA: bus error clearing CollReg\r\n");
            return;
        }
        cmd = RC522_PICC_CMD_WUPA;
        st = rc522_transceive(&cmd, 1u, 7u, &resp);
        n = rc522_trace_stage_snprint(buf, len, n, "WUPA", st);
    }

    if ((st != RC522_STATUS_OK) || !rc522_atqa_valid(&resp))
    {
        (void)snprintf(buf + n, len - n, "halt: no valid ATQA\r\n");
        return;
    }

    uint8_t uid4[4];
    uint8_t bcc = 0u;
    memset(uid4, 0, sizeof(uid4));
    st = rc522_anticollision(RC522_PICC_CMD_SEL_CL1, uid4, &bcc);
    n = rc522_trace_stage_snprint(buf, len, n, "ANTICOLL1", st);
    if (st == RC522_STATUS_OK)
    {
        n += (size_t)snprintf(buf + n, len - n, "ANTICOLL1 UID=");
        for (uint8_t i = 0u; (i < 4u) && (n < len); i++)
        {
            n += (size_t)snprintf(buf + n, len - n, "%s%02X", (i == 0u) ? "" : ":", uid4[i]);
        }
        n += (size_t)snprintf(buf + n, len - n, " bcc=0x%02X\r\n", bcc);
    }
    else
    {
        n += (size_t)snprintf(buf + n, len - n, "halt: anticollision failed\r\n");
    }

    if (st != RC522_STATUS_OK)
    {
        return;
    }

    uint8_t sak = 0u;
    st = rc522_select_cl1(uid4, bcc, &sak);
    n = rc522_trace_stage_snprint(buf, len, n, "SELECT1", st);
    if (st == RC522_STATUS_OK)
    {
        n += (size_t)snprintf(buf + n, len - n, "SELECT1 SAK=0x%02X\r\n", (unsigned)sak);
    }

    if ((st != RC522_STATUS_OK) || (uid4[0] != RC522_PICC_CT_CASCADE))
    {
        return;
    }

    uint8_t uid2[4];
    uint8_t bcc2 = 0u;
    memset(uid2, 0, sizeof(uid2));
    st = rc522_anticollision(RC522_PICC_CMD_SEL_CL2, uid2, &bcc2);
    n = rc522_trace_stage_snprint(buf, len, n, "ANTICOLL2", st);
    if (st == RC522_STATUS_OK)
    {
        n += (size_t)snprintf(buf + n, len - n, "ANTICOLL2 UID=");
        for (uint8_t i = 0u; (i < 4u) && (n < len); i++)
        {
            n += (size_t)snprintf(buf + n, len - n, "%s%02X", (i == 0u) ? "" : ":", uid2[i]);
        }
        n += (size_t)snprintf(buf + n, len - n, " bcc=0x%02X\r\n", bcc2);
    }
    else
    {
        n += (size_t)snprintf(buf + n, len - n, "halt: cascade anticollision failed\r\n");
    }

    if (st != RC522_STATUS_OK)
    {
        return;
    }

    st = rc522_select_cl2(uid2, bcc2, &sak);
    n = rc522_trace_stage_snprint(buf, len, n, "SELECT2", st);
    if (st == RC522_STATUS_OK)
    {
        (void)snprintf(buf + n, len - n, "SELECT2 SAK=0x%02X\r\n", (unsigned)sak);
    }
}

void rc522_probe_snprint(char *buf, size_t len)
{
    if ((buf == NULL) || (len < 8u))
    {
        return;
    }

    if (!s_rc522_initialized)
    {
        (void)snprintf(buf, len, "\r\nrc522 probe: not initialized (run rc522scan after fix)\r\n");
        return;
    }

    uint8_t ver = 0u;
    uint8_t txc = 0u;
    uint8_t mode = 0u;
    uint8_t modw = 0u;
    uint8_t coll = 0u;
    uint8_t rf_cfg = 0u;
    uint8_t tx_ask = 0u;
    uint8_t tx_mode = 0u;
    uint8_t rx_mode = 0u;
    uint8_t bit_framing = 0u;
    uint8_t fifo_level = 0u;
    uint8_t error = 0u;
    uint8_t irq = 0u;
    uint8_t command = 0u;
    uint8_t status2 = 0u;
    cy_rslt_t rv = rc522_read_reg(RC522_REG_VERSION, &ver);
    cy_rslt_t rtx = rc522_read_reg(RC522_REG_TX_CONTROL, &txc);
    cy_rslt_t rmd = rc522_read_reg(RC522_REG_MODE, &mode);
    cy_rslt_t rmw = rc522_read_reg(RC522_REG_MOD_WIDTH, &modw);
    cy_rslt_t rco = rc522_read_reg(RC522_REG_COLL, &coll);
    (void)rc522_read_reg(RC522_REG_RF_CFG, &rf_cfg);
    (void)rc522_read_reg(RC522_REG_TX_ASK, &tx_ask);
    (void)rc522_read_reg(RC522_REG_TX_MODE, &tx_mode);
    (void)rc522_read_reg(RC522_REG_RX_MODE, &rx_mode);
    (void)rc522_read_reg(RC522_REG_BIT_FRAMING, &bit_framing);
    (void)rc522_read_reg(RC522_REG_FIFO_LEVEL, &fifo_level);
    (void)rc522_read_reg(RC522_REG_ERROR, &error);
    (void)rc522_read_reg(RC522_REG_COM_IRQ, &irq);
    (void)rc522_read_reg(RC522_REG_COMMAND, &command);
    (void)rc522_read_reg(RC522_REG_STATUS2, &status2);

    (void)snprintf(
        buf,
        len,
        "\r\nrc522 probe (SPI alive if VersionReg is not 0x00/0xFF):\r\n"
        "  VersionReg(0x37)=0x%02X  read %s  (typ. 0x91/0x92; clones vary)\r\n"
        "  TxControl(0x14)=0x%02X  read %s  (bits0-1=RF on; need 0x03 masked)\r\n"
        "  Mode(0x11)=0x%02X  read %s\r\n"
        "  ModWidth(0x24)=0x%02X  read %s  (Arduino init uses 0x26)\r\n"
        "  CollReg(0x0E)=0x%02X  read %s  (bit7 should be 0 before REQA/select)\r\n"
        "  RFCfg(0x26)=0x%02X TxASK(0x15)=0x%02X TxMode(0x12)=0x%02X RxMode(0x13)=0x%02X\r\n"
        "  BitFraming(0x0D)=0x%02X FIFOLevel(0x0A)=0x%02X Error(0x06)=0x%02X IRQ(0x04)=0x%02X\r\n"
        "  Command(0x01)=0x%02X Status2(0x08)=0x%02X\r\n",
        ver,
        (rv == CY_RSLT_SUCCESS) ? "ok" : "FAIL",
        txc,
        (rtx == CY_RSLT_SUCCESS) ? "ok" : "FAIL",
        mode,
        (rmd == CY_RSLT_SUCCESS) ? "ok" : "FAIL",
        modw,
        (rmw == CY_RSLT_SUCCESS) ? "ok" : "FAIL",
        coll,
        (rco == CY_RSLT_SUCCESS) ? "ok" : "FAIL",
        rf_cfg,
        tx_ask,
        tx_mode,
        rx_mode,
        bit_framing,
        fifo_level,
        error,
        irq,
        command,
        status2);
}
