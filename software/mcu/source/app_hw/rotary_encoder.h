/**
 * @file rotary_encoder.h
 * @brief Rotary Encoder Driver for PEC11R Series - 12mm Incremental Encoder
 * @details Supports quadrature output (2-bit) with optional push button switch
 * @version 1.0
 * @date 2026-02-18
 * 
 * @copyright Copyright (c) 2026
 * 
 */

#ifndef __ROTARY_ENCODER_H__
#define __ROTARY_ENCODER_H__

#include "cy_pdl.h"
#include "cyhal.h"
#include "cybsp.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

/**
 * @brief Encoder rotation direction
 */
typedef enum
{
    ENCODER_DIR_STOPPED = 0,
    ENCODER_DIR_CLOCKWISE,
    ENCODER_DIR_COUNTER_CLOCKWISE
} encoder_direction_t;

/**
 * @brief Encoder state structure
 */
typedef struct
{
    volatile int32_t position;      /**< Current encoder position (in pulses) */
    volatile encoder_direction_t direction;  /**< Current rotation direction */
    volatile uint32_t pulse_count;  /**< Total number of pulses detected */
    volatile bool button_pressed;   /**< Button state (if available) */
} encoder_state_t;

/**
 * @brief Encoder event type for queue
 */
typedef enum
{
    ENCODER_EVENT_ROTATION,
    ENCODER_EVENT_BUTTON_PRESS,
    ENCODER_EVENT_BUTTON_RELEASE
} encoder_event_type_t;

/**
 * @brief Encoder event structure
 */
typedef struct
{
    encoder_event_type_t type;
    int32_t position;
    encoder_direction_t direction;
} encoder_event_t;

/**
 * @brief Initialize the rotary encoder on module site 1
 * @details Sets up GPIO pins for quadrature signals (A, B channels)
 *          and optional button input. Configures interrupt handlers.
 * @return cy_rslt_t CY_RSLT_SUCCESS if successful, error code otherwise
 */
cy_rslt_t rotary_encoder_init(void);

/**
 * @brief Get current encoder state
 * @param state Pointer to encoder_state_t structure to fill
 * @return cy_rslt_t CY_RSLT_SUCCESS if successful
 */
cy_rslt_t rotary_encoder_get_state(encoder_state_t *state);

/**
 * @brief Reset encoder position counter
 * @return cy_rslt_t CY_RSLT_SUCCESS if successful
 */
cy_rslt_t rotary_encoder_reset_position(void);

/**
 * @brief Get encoder event queue handle
 * @details Returns the FreeRTOS queue that encoder events are posted to
 * @return QueueHandle_t Queue handle for encoder events, NULL if not initialized
 */
QueueHandle_t rotary_encoder_get_event_queue(void);

/**
 * @brief Enable encoder interrupt
 * @return cy_rslt_t CY_RSLT_SUCCESS if successful
 */
cy_rslt_t rotary_encoder_enable_interrupt(void);

/**
 * @brief Disable encoder interrupt
 * @return cy_rslt_t CY_RSLT_SUCCESS if successful
 */
cy_rslt_t rotary_encoder_disable_interrupt(void);

#endif /* __ROTARY_ENCODER_H__ */
