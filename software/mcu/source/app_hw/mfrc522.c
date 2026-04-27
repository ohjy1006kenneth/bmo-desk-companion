/**
 * @file mfrc522.c
 * @brief MFRC522 RFID reader/writer driver — PSoC6 HAL implementation.
 *
 * SPI address byte format (MFRC522 datasheet §8.1.2.3):
 *   Bit 7   : 1 = read, 0 = write
 *   Bits 6:1: register address
 *   Bit 0   : always 0
 *
 * CS is driven manually as a GPIO (not via the HAL SPI CS pin).
 * A FreeRTOS binary semaphore serialises SPI bus access.
 */

#include "mfrc522.h"
#include <string.h>

/******************************************************************************
 * Private SPI objects — not shared with other drivers
 ******************************************************************************/
static cyhal_spi_t       s_spi;
static SemaphoreHandle_t s_spi_sem;

/******************************************************************************
 * Low-level SPI helpers
 ******************************************************************************/

static inline uint8_t spi_addr_write(uint8_t reg)
{
    return (uint8_t)((reg << 1u) & 0x7Eu);
}

static inline uint8_t spi_addr_read(uint8_t reg)
{
    return (uint8_t)(((reg << 1u) & 0x7Eu) | 0x80u);
}

/**
 * Write one byte to a register.
 * Full duplex: [addr_byte, data_byte] TX, RX discarded.
 */
static void mfrc522_write_register(uint8_t reg, uint8_t value)
{
    uint8_t tx[2] = { spi_addr_write(reg), value };

    xSemaphoreTake(s_spi_sem, portMAX_DELAY);
    cyhal_gpio_write(MFRC522_PIN_CS, 0u);
    cyhal_spi_transfer(&s_spi, tx, sizeof(tx), NULL, 0u, 0x00u);
    cyhal_gpio_write(MFRC522_PIN_CS, 1u);
    xSemaphoreGive(s_spi_sem);
}

/**
 * Read one byte from a register.
 * Full duplex: [addr_byte, 0x00] TX → [garbage, data] RX; return RX[1].
 */
static uint8_t mfrc522_read_register(uint8_t reg)
{
    uint8_t tx[2] = { spi_addr_read(reg), 0x00u };
    uint8_t rx[2] = { 0u, 0u };

    xSemaphoreTake(s_spi_sem, portMAX_DELAY);
    cyhal_gpio_write(MFRC522_PIN_CS, 0u);
    cyhal_spi_transfer(&s_spi, tx, sizeof(tx), rx, sizeof(rx), 0x00u);
    cyhal_gpio_write(MFRC522_PIN_CS, 1u);
    xSemaphoreGive(s_spi_sem);

    return rx[1];
}

static void mfrc522_set_bit(uint8_t reg, uint8_t mask)
{
    mfrc522_write_register(reg, mfrc522_read_register(reg) | mask);
}

static void mfrc522_clear_bit(uint8_t reg, uint8_t mask)
{
    mfrc522_write_register(reg, mfrc522_read_register(reg) & (uint8_t)(~mask));
}

/******************************************************************************
 * Internal helpers
 ******************************************************************************/

static void mfrc522_soft_reset(void)
{
    mfrc522_write_register(MFRC522_REG_COMMAND, MFRC522_CMD_SOFT_RESET);
    /* Wait until PowerDown bit (bit 4) in CommandReg clears */
    uint32_t retries = 50u;
    do {
        vTaskDelay(pdMS_TO_TICKS(1));
        retries--;
    } while ((mfrc522_read_register(MFRC522_REG_COMMAND) & 0x10u) && retries);
}

static void mfrc522_antenna_on(void)
{
    uint8_t val = mfrc522_read_register(MFRC522_REG_TX_CONTROL);
    if ((val & 0x03u) != 0x03u)
    {
        mfrc522_set_bit(MFRC522_REG_TX_CONTROL, 0x03u);
    }
}

/**
 * @brief Execute a Transceive command.
 *
 * @param tx_buf       Bytes to send into FIFO.
 * @param tx_len       Number of TX bytes.
 * @param tx_last_bits Valid bits in the last TX byte (0 → all 8 valid).
 * @param rx_buf       Buffer for received bytes (may be NULL).
 * @param rx_len       In: buffer capacity; Out: bytes received.
 * @param rx_last_bits Out: valid bits in last received byte (may be NULL).
 * @return Status code.
 */
static mfrc522_status_t mfrc522_transceive(
    const uint8_t *tx_buf, uint8_t tx_len, uint8_t tx_last_bits,
    uint8_t       *rx_buf, uint8_t *rx_len, uint8_t *rx_last_bits)
{
    const uint8_t WAIT_IRQ = 0x30u; /* RxIRq | IdleIRq */

    mfrc522_write_register(MFRC522_REG_COMMAND,   MFRC522_CMD_IDLE);
    mfrc522_write_register(MFRC522_REG_COM_IRQ,   0x7Fu); /* clear all IRQs */
    mfrc522_set_bit(MFRC522_REG_FIFO_LEVEL,       0x80u); /* flush FIFO */

    for (uint8_t i = 0u; i < tx_len; i++)
    {
        mfrc522_write_register(MFRC522_REG_FIFO_DATA, tx_buf[i]);
    }

    /* Bit-framing: lower 3 bits = TxLastBits */
    mfrc522_write_register(MFRC522_REG_BIT_FRAMING, tx_last_bits & 0x07u);

    /* Start command then set StartSend bit */
    mfrc522_write_register(MFRC522_REG_COMMAND, MFRC522_CMD_TRANSCEIVE);
    mfrc522_set_bit(MFRC522_REG_BIT_FRAMING,    0x80u);

    /* Poll for completion (~36 ms maximum) */
    uint16_t i = 2000u;
    uint8_t  irq;
    do {
        irq = mfrc522_read_register(MFRC522_REG_COM_IRQ);
        i--;
    } while (i && !(irq & 0x01u) && !(irq & WAIT_IRQ));

    mfrc522_clear_bit(MFRC522_REG_BIT_FRAMING, 0x80u); /* clear StartSend */

    if (i == 0u)
    {
        return MFRC522_TIMEOUT;
    }

    uint8_t err = mfrc522_read_register(MFRC522_REG_ERROR);
    if (err & 0x13u) /* BufferOvfl | ParityErr | ProtocolErr */
    {
        return MFRC522_ERR;
    }
    if (err & 0x08u) /* CollErr */
    {
        return MFRC522_COLLISION;
    }

    if (rx_buf && rx_len)
    {
        uint8_t n = mfrc522_read_register(MFRC522_REG_FIFO_LEVEL);
        if (n > *rx_len)
        {
            n = *rx_len;
        }
        *rx_len = n;

        for (uint8_t j = 0u; j < n; j++)
        {
            rx_buf[j] = mfrc522_read_register(MFRC522_REG_FIFO_DATA);
        }

        if (rx_last_bits)
        {
            *rx_last_bits = mfrc522_read_register(MFRC522_REG_CONTROL) & 0x07u;
        }
    }

    return MFRC522_OK;
}

/**
 * @brief Calculate CRC_A using the MFRC522 hardware coprocessor.
 *
 * @param data    Input bytes.
 * @param len     Number of input bytes.
 * @param result  2-byte buffer for the CRC result [LSB, MSB].
 * @return MFRC522_OK or MFRC522_TIMEOUT.
 */
static mfrc522_status_t mfrc522_calc_crc(const uint8_t *data, uint8_t len,
                                          uint8_t *result)
{
    mfrc522_write_register(MFRC522_REG_COMMAND,    MFRC522_CMD_IDLE);
    mfrc522_write_register(MFRC522_REG_DIV_IRQ,   0x04u); /* clear CRCIRq */
    mfrc522_set_bit(MFRC522_REG_FIFO_LEVEL,        0x80u);

    for (uint8_t i = 0u; i < len; i++)
    {
        mfrc522_write_register(MFRC522_REG_FIFO_DATA, data[i]);
    }
    mfrc522_write_register(MFRC522_REG_COMMAND, MFRC522_CMD_CALC_CRC);

    uint16_t timeout = 5000u;
    do {
        uint8_t irq = mfrc522_read_register(MFRC522_REG_DIV_IRQ);
        if (irq & 0x04u) /* CRCIRq set */
        {
            mfrc522_write_register(MFRC522_REG_COMMAND, MFRC522_CMD_IDLE);
            result[0] = mfrc522_read_register(MFRC522_REG_CRC_RESULT_L);
            result[1] = mfrc522_read_register(MFRC522_REG_CRC_RESULT_H);
            return MFRC522_OK;
        }
        timeout--;
    } while (timeout);

    return MFRC522_TIMEOUT;
}

/******************************************************************************
 * Public API
 ******************************************************************************/

mfrc522_status_t mfrc522_init(void)
{
    cy_rslt_t rslt;

    /* ---- SPI ------------------------------------------------------------ */
    rslt = cyhal_spi_init(
        &s_spi,
        MFRC522_PIN_SPI_MOSI,
        MFRC522_PIN_SPI_MISO,
        MFRC522_PIN_SPI_SCLK,
        NC,                     /* CS managed manually */
        NULL,                   /* allocate new clock */
        8u,                     /* bits per frame */
        CYHAL_SPI_MODE_00_MSB,  /* CPOL=0, CPHA=0, MSB first */
        false                   /* master mode */
    );
    if (rslt != CY_RSLT_SUCCESS) { return MFRC522_ERR; }

    rslt = cyhal_spi_set_frequency(&s_spi, MFRC522_SPI_FREQ_HZ);
    if (rslt != CY_RSLT_SUCCESS) { return MFRC522_ERR; }

    /* ---- GPIO: CS ------------------------------------------------------- */
    rslt = cyhal_gpio_configure(MFRC522_PIN_CS,
                                CYHAL_GPIO_DIR_OUTPUT,
                                CYHAL_GPIO_DRIVE_STRONG);
    if (rslt != CY_RSLT_SUCCESS) { return MFRC522_ERR; }
    cyhal_gpio_write(MFRC522_PIN_CS, 1u); /* deassert */

    /* ---- GPIO: RST (optional) ----------------------------------------- */
#if MFRC522_USE_RST_PIN
    rslt = cyhal_gpio_configure(MFRC522_PIN_RST,
                                CYHAL_GPIO_DIR_OUTPUT,
                                CYHAL_GPIO_DRIVE_STRONG);
    if (rslt != CY_RSLT_SUCCESS) { return MFRC522_ERR; }
    /* Hard reset: pull low then release */
    cyhal_gpio_write(MFRC522_PIN_RST, 0u);
    vTaskDelay(pdMS_TO_TICKS(10));
    cyhal_gpio_write(MFRC522_PIN_RST, 1u);
    vTaskDelay(pdMS_TO_TICKS(50));
#else
    /* No dedicated reset pin wired; rely on the SPI soft reset below. */
    vTaskDelay(pdMS_TO_TICKS(50));
#endif

    /* ---- Semaphore ------------------------------------------------------ */
    s_spi_sem = xSemaphoreCreateBinary();
    if (s_spi_sem == NULL) { return MFRC522_ERR; }
    xSemaphoreGive(s_spi_sem);

    /* ---- Soft reset ----------------------------------------------------- */
    mfrc522_soft_reset();

    /* ---- Timer: auto-timeout ~15 ms ------------------------------------ */
    /* TModeReg: TAuto=1, TPrescaler[11:8]=0x0D  */
    mfrc522_write_register(MFRC522_REG_T_MODE,      0x8Du);
    /* TPrescalerReg: TPrescaler[7:0]=0x3E → prescaler = 0xD3E = 3390 */
    mfrc522_write_register(MFRC522_REG_T_PRESCALER, 0x3Eu);
    mfrc522_write_register(MFRC522_REG_T_RELOAD_H,  0x00u);
    mfrc522_write_register(MFRC522_REG_T_RELOAD_L,  0x1Eu); /* reload = 30 */

    /* 100% ASK modulation */
    mfrc522_write_register(MFRC522_REG_TX_ASK, 0x40u);

    /* CRC preset = 0x6363 (ISO 14443-3 compliant) */
    mfrc522_write_register(MFRC522_REG_MODE, 0x3Du);

    mfrc522_antenna_on();

    return MFRC522_OK;
}

uint8_t mfrc522_get_version(void)
{
    return mfrc522_read_register(MFRC522_REG_VERSION);
}

mfrc522_status_t mfrc522_is_card_present(void)
{
    uint8_t reqa    = PICC_REQA;
    uint8_t atqa[2];
    uint8_t rx_len  = sizeof(atqa);
    uint8_t rx_bits = 0u;

    /* Reset modulation width and framing from any previous exchange */
    mfrc522_write_register(MFRC522_REG_TX_MODE,   0x00u);
    mfrc522_write_register(MFRC522_REG_RX_MODE,   0x00u);
    mfrc522_write_register(MFRC522_REG_MOD_WIDTH, 0x26u);

    mfrc522_status_t st = mfrc522_transceive(&reqa, 1u, 7u,
                                              atqa, &rx_len, &rx_bits);
    if (st != MFRC522_OK)           { return MFRC522_NOTAGERR; }
    if (rx_len != 2u || rx_bits != 0u) { return MFRC522_ERR;   }
    return MFRC522_OK;
}

mfrc522_status_t mfrc522_read_card_uid(mfrc522_uid_t *uid)
{
    if (uid == NULL) { return MFRC522_ERR; }

    mfrc522_status_t st;
    uint8_t rx_len;
    uint8_t rx_bits;

    /* ---- REQA ----------------------------------------------------------- */
    {
        uint8_t reqa = PICC_REQA;
        uint8_t atqa[2];
        rx_len = sizeof(atqa);
        mfrc522_write_register(MFRC522_REG_TX_MODE,   0x00u);
        mfrc522_write_register(MFRC522_REG_RX_MODE,   0x00u);
        mfrc522_write_register(MFRC522_REG_MOD_WIDTH, 0x26u);
        st = mfrc522_transceive(&reqa, 1u, 7u, atqa, &rx_len, &rx_bits);
        if (st != MFRC522_OK || rx_len != 2u) { return MFRC522_NOTAGERR; }
    }

    /* ---- Anticollision CL1 (SEL = 0x93, NVB = 0x20) ------------------- */
    uint8_t ac_buf[7]; /* [SEL, NVB, UID0..3, BCC] returned from transceive */
    {
        uint8_t cmd[2] = { PICC_ANTICOLL1, 0x20u };
        rx_len = 5u;
        st = mfrc522_transceive(cmd, sizeof(cmd), 0u,
                                ac_buf, &rx_len, &rx_bits);
        if (st != MFRC522_OK || rx_len < 5u) { return st; }

        /* Verify Block Check Character (BCC = UID0 ^ UID1 ^ UID2 ^ UID3) */
        uint8_t bcc = ac_buf[0] ^ ac_buf[1] ^ ac_buf[2] ^ ac_buf[3];
        if (bcc != ac_buf[4]) { return MFRC522_ERR; }
    }

    /* ---- Select CL1 ----------------------------------------------------- */
    {
        uint8_t sel[9];
        sel[0] = PICC_ANTICOLL1;
        sel[1] = 0x70u; /* NVB: 7 bytes, 0 bits */
        sel[2] = ac_buf[0]; /* UID byte 0 */
        sel[3] = ac_buf[1]; /* UID byte 1 */
        sel[4] = ac_buf[2]; /* UID byte 2 */
        sel[5] = ac_buf[3]; /* UID byte 3 */
        sel[6] = ac_buf[4]; /* BCC         */

        uint8_t crc[2];
        st = mfrc522_calc_crc(sel, 7u, crc);
        if (st != MFRC522_OK) { return st; }
        sel[7] = crc[0];
        sel[8] = crc[1];

        uint8_t sak_buf[3];
        rx_len = sizeof(sak_buf);
        st = mfrc522_transceive(sel, sizeof(sel), 0u,
                                sak_buf, &rx_len, &rx_bits);
        if (st != MFRC522_OK || rx_len < 1u) { return st; }

        uid->sak = sak_buf[0];
    }

    uid->size       = 4u;
    uid->uid_byte[0] = ac_buf[0];
    uid->uid_byte[1] = ac_buf[1];
    uid->uid_byte[2] = ac_buf[2];
    uid->uid_byte[3] = ac_buf[3];

    return MFRC522_OK;
}

mfrc522_status_t mfrc522_authenticate(uint8_t auth_cmd, uint8_t block,
                                       const uint8_t *key,
                                       const mfrc522_uid_t *uid)
{
    if (key == NULL || uid == NULL) { return MFRC522_ERR; }

    /* 12-byte command: [auth_cmd, block, key(6), uid(4)] */
    uint8_t buf[12];
    buf[0] = auth_cmd;
    buf[1] = block;
    for (uint8_t i = 0u; i < 6u; i++) { buf[2u + i] = key[i]; }
    for (uint8_t i = 0u; i < 4u; i++) { buf[8u + i] = uid->uid_byte[i]; }

    mfrc522_write_register(MFRC522_REG_COMMAND, MFRC522_CMD_IDLE);
    mfrc522_set_bit(MFRC522_REG_FIFO_LEVEL, 0x80u);
    for (uint8_t i = 0u; i < sizeof(buf); i++)
    {
        mfrc522_write_register(MFRC522_REG_FIFO_DATA, buf[i]);
    }
    mfrc522_write_register(MFRC522_REG_COMMAND, MFRC522_CMD_MF_AUTHENT);

    /* Poll until MFCrypto1On (Status2Reg bit 3) is set */
    uint16_t timeout = 2000u;
    do {
        if (mfrc522_read_register(MFRC522_REG_STATUS2) & 0x08u)
        {
            return MFRC522_OK;
        }
        timeout--;
    } while (timeout);

    return MFRC522_TIMEOUT;
}

void mfrc522_stop_crypto(void)
{
    /* Clear MFCrypto1On bit to end the authenticated session */
    mfrc522_clear_bit(MFRC522_REG_STATUS2, 0x08u);
}
