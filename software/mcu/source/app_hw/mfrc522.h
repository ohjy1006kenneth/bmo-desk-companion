/**
 * @file mfrc522.h
 * @brief MFRC522 RFID reader/writer driver for PSoC6 HAL.
 *
 * Supports ISO/IEC 14443 A (MIFARE) card detection and UID reading.
 * Uses a dedicated SPI bus on Module Site 1 pins (P9_0–P9_4).
 * The reset pin is optional; if unused, tie MFRC522 RST high on the module.
 */

#ifndef __MFRC522_H__
#define __MFRC522_H__

#include "main.h"

/******************************************************************************
 * Pin Mapping — edit to match your wiring
 ******************************************************************************/
#define MFRC522_PIN_SPI_MOSI    P9_0
#define MFRC522_PIN_SPI_MISO    P9_1
#define MFRC522_PIN_SPI_SCLK    P9_2
#define MFRC522_PIN_CS          P9_3   /* Active LOW chip select (GPIO) */
#define MFRC522_PIN_RST         P9_4   /* Active LOW reset / power-down  */

/* Set to 0 if MFRC522 RST is hard-wired high and not controlled by the MCU. */
#define MFRC522_USE_RST_PIN     1u

#define MFRC522_SPI_FREQ_HZ     4000000u

/******************************************************************************
 * Register Addresses (raw 6-bit address; shifted in read/write helpers)
 ******************************************************************************/
/* Page 0 – Command & Status */
#define MFRC522_REG_COMMAND         0x01u
#define MFRC522_REG_COM_I_EN        0x02u
#define MFRC522_REG_DIV_I_EN        0x03u
#define MFRC522_REG_COM_IRQ         0x04u
#define MFRC522_REG_DIV_IRQ         0x05u
#define MFRC522_REG_ERROR           0x06u
#define MFRC522_REG_STATUS1         0x07u
#define MFRC522_REG_STATUS2         0x08u
#define MFRC522_REG_FIFO_DATA       0x09u
#define MFRC522_REG_FIFO_LEVEL      0x0Au
#define MFRC522_REG_WATER_LEVEL     0x0Bu
#define MFRC522_REG_CONTROL         0x0Cu
#define MFRC522_REG_BIT_FRAMING     0x0Du
#define MFRC522_REG_COLL            0x0Eu

/* Page 1 – Communication */
#define MFRC522_REG_MODE            0x11u
#define MFRC522_REG_TX_MODE         0x12u
#define MFRC522_REG_RX_MODE         0x13u
#define MFRC522_REG_TX_CONTROL      0x14u
#define MFRC522_REG_TX_ASK          0x15u

/* Page 2 – Configuration */
#define MFRC522_REG_CRC_RESULT_H    0x21u
#define MFRC522_REG_CRC_RESULT_L    0x22u
#define MFRC522_REG_T_MODE          0x2Au
#define MFRC522_REG_T_PRESCALER     0x2Bu
#define MFRC522_REG_T_RELOAD_H      0x2Cu
#define MFRC522_REG_T_RELOAD_L      0x2Du

/* Page 2 – Modulation width */
#define MFRC522_REG_MOD_WIDTH       0x24u

/* Page 3 – Test */
#define MFRC522_REG_VERSION         0x37u

/******************************************************************************
 * Commands
 ******************************************************************************/
#define MFRC522_CMD_IDLE            0x00u
#define MFRC522_CMD_CALC_CRC        0x03u
#define MFRC522_CMD_TRANSMIT        0x04u
#define MFRC522_CMD_RECEIVE         0x08u
#define MFRC522_CMD_TRANSCEIVE      0x0Cu
#define MFRC522_CMD_MF_AUTHENT      0x0Eu
#define MFRC522_CMD_SOFT_RESET      0x0Fu

/******************************************************************************
 * ISO 14443A constants
 ******************************************************************************/
#define PICC_REQA                   0x26u   /* Request A (7-bit) */
#define PICC_WUPA                   0x52u   /* Wake-UP A (7-bit) */
#define PICC_ANTICOLL1              0x93u   /* Anticollision / Select cascade 1 */
#define PICC_ANTICOLL2              0x95u   /* Anticollision / Select cascade 2 */
#define PICC_ANTICOLL3              0x97u   /* Anticollision / Select cascade 3 */

/******************************************************************************
 * MIFARE authentication keys
 ******************************************************************************/
#define MIFARE_AUTH_KEY_A           0x60u
#define MIFARE_AUTH_KEY_B           0x61u

/******************************************************************************
 * Return-status type
 ******************************************************************************/
typedef enum
{
    MFRC522_OK          = 0,
    MFRC522_NOTAGERR,       /* No card / tag in field */
    MFRC522_ERR,            /* Communication error */
    MFRC522_TIMEOUT,        /* Timeout waiting for response */
    MFRC522_COLLISION,      /* Collision detected */
} mfrc522_status_t;

/******************************************************************************
 * UID structure (up to 10 bytes for triple-size UIDs)
 ******************************************************************************/
typedef struct
{
    uint8_t  size;          /* Number of valid UID bytes (4, 7, or 10) */
    uint8_t  uid_byte[10];
    uint8_t  sak;           /* Select Acknowledge byte */
} mfrc522_uid_t;

/******************************************************************************
 * Public API
 ******************************************************************************/

/**
 * @brief Initialise the MFRC522: configure SPI, reset the IC, set up timer
 *        and antenna.
 * @return MFRC522_OK on success.
 */
mfrc522_status_t mfrc522_init(void);

/**
 * @brief Read the MFRC522 hardware version register.
 * @return Version byte (0x91 or 0x92 for genuine MFRC522).
 */
uint8_t mfrc522_get_version(void);

/**
 * @brief Check whether a card is in the RF field.
 * @return MFRC522_OK if a card responded to REQA, MFRC522_NOTAGERR otherwise.
 */
mfrc522_status_t mfrc522_is_card_present(void);

/**
 * @brief Run the full anticollision + select sequence and populate uid.
 * @param[out] uid  Pointer to a mfrc522_uid_t structure to fill.
 * @return MFRC522_OK on success.
 */
mfrc522_status_t mfrc522_read_card_uid(mfrc522_uid_t *uid);

/**
 * @brief Authenticate a MIFARE block using Key A or Key B.
 * @param auth_cmd  MIFARE_AUTH_KEY_A or MIFARE_AUTH_KEY_B.
 * @param block     Block number to authenticate.
 * @param key       Pointer to 6-byte key.
 * @param uid       Card UID (must have been read first).
 * @return MFRC522_OK on success.
 */
mfrc522_status_t mfrc522_authenticate(uint8_t auth_cmd, uint8_t block,
                                      const uint8_t *key,
                                      const mfrc522_uid_t *uid);

/**
 * @brief Stop the crypto1 engine (must call after authentication session).
 */
void mfrc522_stop_crypto(void);

#endif /* __MFRC522_H__ */
