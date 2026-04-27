/*
 * MLX90641_I2C_Driver.c  (PSoC6 / CYHAL implementation)
 *
 * Replaces the mbed-based driver in the GitHub repo.
 *
 * Requires:
 *  - i2c_init(MODULE_SITE_0) called once during startup
 *  - i2c_master_obj + Semaphore_I2C from your i2c.c
 */

#include "MLX90641_I2C_Driver.h"
#include "i2c.h"
#include "cyhal_system.h"
#include "FreeRTOS.h"
#include <string.h>

#ifndef MLX90641_I2C_MAX_WORDS_PER_CHUNK
#define MLX90641_I2C_MAX_WORDS_PER_CHUNK   (128u)   /* 128 words = 256 bytes */
#endif

/* Timeout for I2C transactions (ms). Prevents CLI hang when sensor is disconnected. */
#ifndef MLX90641_I2C_TIMEOUT_MS
#define MLX90641_I2C_TIMEOUT_MS   (200u)
#endif

static int mlx90641_read_words_no_lock(uint8_t slaveAddr,
                                      uint16_t startAddress,
                                      uint16_t nWords,
                                      uint16_t *data)
{
    cy_rslt_t rslt;
    uint8_t addr_buf[2];

    /* local byte buffer for one chunk */
    uint8_t rx_buf[2u * MLX90641_I2C_MAX_WORDS_PER_CHUNK];

    uint16_t remaining = nWords;
    uint16_t offset = 0;

    while (remaining > 0u)
    {
        uint16_t chunk = (remaining > MLX90641_I2C_MAX_WORDS_PER_CHUNK) ? MLX90641_I2C_MAX_WORDS_PER_CHUNK : remaining;
        uint16_t reg   = (uint16_t)(startAddress + offset);

        addr_buf[0] = (uint8_t)((reg >> 8) & 0xFF);
        addr_buf[1] = (uint8_t)(reg & 0xFF);

        /* Write register address (no STOP => repeated START) */
        rslt = cyhal_i2c_master_write(&i2c_master_obj,
                                      slaveAddr,
                                      addr_buf,
                                      2,
                                      MLX90641_I2C_TIMEOUT_MS,
                                      false);

        if (rslt != CY_RSLT_SUCCESS)
        {
            return -1;
        }

        /* Read 2*chunk bytes */
        rslt = cyhal_i2c_master_read(&i2c_master_obj,
                                     slaveAddr,
                                     rx_buf,
                                     (uint16_t)(2u * chunk),
                                     MLX90641_I2C_TIMEOUT_MS,
                                     true);

        if (rslt != CY_RSLT_SUCCESS)
        {
            return -1;
        }

        /* Convert big-endian bytes to 16-bit words */
        for (uint16_t i = 0; i < chunk; i++)
        {
            data[offset + i] = ((uint16_t)rx_buf[2u * i] << 8) | (uint16_t)rx_buf[2u * i + 1u];
        }

        remaining = (uint16_t)(remaining - chunk);
        offset    = (uint16_t)(offset + chunk);
    }

    return 0;
}

void MLX90641_I2CInit(void)
{
    /* No-op in your project:
     * You control I2C init via i2c_init(MODULE_SITE_0).
     */
}

int MLX90641_I2CGeneralReset(void)
{
    /* I2C general call reset: address 0x00, data 0x06 */
    cy_rslt_t rslt;
    uint8_t cmd = 0x06;

    xSemaphoreTake(Semaphore_I2C, portMAX_DELAY);

    cyhal_system_delay_us(5);

    rslt = cyhal_i2c_master_write(&i2c_master_obj,
                                  0x00,     /* general call address */
                                  &cmd,
                                  1,
                                  MLX90641_I2C_TIMEOUT_MS,
                                  true);

    xSemaphoreGive(Semaphore_I2C);

    cyhal_system_delay_us(50);

    return (rslt == CY_RSLT_SUCCESS) ? 0 : -1;
}

int MLX90641_I2CRead(uint8_t slaveAddr,
                     uint16_t startAddress,
                     uint16_t nMemAddressRead,
                     uint16_t *data)
{
    if ((data == NULL) || (nMemAddressRead == 0u))
    {
        return -1;
    }

    /* Use timed wait so CLI does not hang if another task holds I2C or bus is stuck */
    if (xSemaphoreTake(Semaphore_I2C, pdMS_TO_TICKS(MLX90641_I2C_TIMEOUT_MS + 100u)) != pdTRUE)
    {
        return -1;
    }

    cyhal_system_delay_us(5);

    int rc = mlx90641_read_words_no_lock(slaveAddr, startAddress, nMemAddressRead, data);

    xSemaphoreGive(Semaphore_I2C);

    return rc; /* 0 on success, -1 on failure */
}

int MLX90641_I2CWrite(uint8_t slaveAddr, uint16_t writeAddress, uint16_t data)
{
    cy_rslt_t rslt;
    uint8_t tx_buf[4];
    uint16_t verify = 0;

    tx_buf[0] = (uint8_t)((writeAddress >> 8) & 0xFF);
    tx_buf[1] = (uint8_t)(writeAddress & 0xFF);
    tx_buf[2] = (uint8_t)((data >> 8) & 0xFF);
    tx_buf[3] = (uint8_t)(data & 0xFF);

    xSemaphoreTake(Semaphore_I2C, portMAX_DELAY);
    cyhal_system_delay_us(5);

    rslt = cyhal_i2c_master_write(&i2c_master_obj, slaveAddr, tx_buf, 4, 0, true);

    xSemaphoreGive(Semaphore_I2C);

    if (rslt != CY_RSLT_SUCCESS)
    {
        return -1;
    }

    /* IMPORTANT: status register is “special” — don’t verify */
    if (writeAddress == 0x8000)
    {
        return 0;
    }

    /* Optional read-back verify for other registers */
    if (MLX90641_I2CRead(slaveAddr, writeAddress, 1, &verify) != 0)
    {
        return -1;
    }

    if (verify != data)
    {
        return -2;
    }

    return 0;
}

void MLX90641_I2CFreqSet(int freq)
{
    /* In the Melexis driver, freq is in kHz (they do 1000*freq). */
    if (freq <= 0)
    {
        return;
    }

    cyhal_i2c_cfg_t cfg =
    {
        .is_slave = false,
        .address  = 0,
        .frequencyhal_hz = (uint32_t)(1000u * (uint32_t)freq)
    };

    xSemaphoreTake(Semaphore_I2C, portMAX_DELAY);
    (void)cyhal_i2c_configure(&i2c_master_obj, &cfg);
    xSemaphoreGive(Semaphore_I2C);
}