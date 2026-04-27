#ifndef RC522_H__
#define RC522_H__

#include "main.h"
#include <stdint.h>
#include <stdbool.h>

typedef enum
{
    RC522_STATUS_OK = 0,
    RC522_STATUS_NO_CARD,
    RC522_STATUS_TIMEOUT,
    RC522_STATUS_COLLISION,
    RC522_STATUS_CRC_ERROR,
    RC522_STATUS_PROTOCOL_ERROR,
    RC522_STATUS_BUS_ERROR,
    RC522_STATUS_INVALID_ARG,
    RC522_STATUS_NOT_INITIALIZED
} rc522_status_t;

typedef struct
{
    uint8_t uid[10];
    uint8_t uid_len;
    uint8_t sak;
} rc522_uid_t;

cy_rslt_t rc522_init(void);

rc522_status_t rc522_card_present(bool *present);

rc522_status_t rc522_read_uid(rc522_uid_t *uid);

/** Fills buf with Version/TxControl/Mode reads (call after successful rc522_init). */
void rc522_probe_snprint(char *buf, size_t len);

/** One-shot REQA→…→SELECT trace (irq/err/fifo/bytes per stage). */
void rc522_trace_snprint(char *buf, size_t len);

#endif
