/**
 * @file rotary_encoder.c
 * @brief Rotary Encoder Driver Implementation
 * @details Driver for PEC11R Series 12mm Incremental Encoder on Module Site 1
 * @version 1.0
 * @date 2026-02-18
 * 
 */

#include "rotary_encoder.h"
#include "ece453_pins.h"
#include "task_console.h"

#define ENCODER_INT_PRIORITY    3

/**
 * @brief Module 1 Encoder Pins
 * Using new pin assignments per schematic
 */
#define ENCODER_PIN_SW      P6_2    /* P6_2 - Switch/Button */
#define ENCODER_PIN_A       P9_4    /* P9_4 - Channel A */
#define ENCODER_PIN_B       P9_5    /* P9_5 - Channel B */

/**
 * @brief Static encoder state
 */
static encoder_state_t encoder_state = {
    .position = 0,
    .direction = ENCODER_DIR_STOPPED,
    .pulse_count = 0,
    .button_pressed = false
};

/**
 * @brief Previous GPIO states for debouncing and edge detection
 */
static volatile uint8_t encoder_prev_a = 0;
static volatile uint8_t encoder_prev_b = 0;

/**
 * @brief GPIO interrupt handlers
 */
static cyhal_gpio_callback_data_t encoder_a_callback;
static cyhal_gpio_callback_data_t encoder_b_callback;
static cyhal_gpio_callback_data_t encoder_sw_callback;

/**
 * @brief Event queue for encoder events
 */
static QueueHandle_t encoder_event_queue = NULL;

/**
 * @brief ISR handler for Encoder Channel A
 */
static void encoder_a_isr_handler(void *callback_arg, cyhal_gpio_event_t event)
{
    uint8_t pin_a = cyhal_gpio_read(ENCODER_PIN_A);
    uint8_t pin_b = cyhal_gpio_read(ENCODER_PIN_B);
    
    /* Debounce: check if state actually changed */
    if (pin_a == encoder_prev_a)
    {
        return;
    }
    
    encoder_prev_a = pin_a;
    
    /* Determine direction based on quadrature state
     * A changed, check B to determine direction
     */
    if (pin_a == pin_b)
    {
        encoder_state.direction = ENCODER_DIR_CLOCKWISE;
        encoder_state.position++;
    }
    else
    {
        encoder_state.direction = ENCODER_DIR_COUNTER_CLOCKWISE;
        encoder_state.position--;
    }
    
    encoder_state.pulse_count++;
    
    /* Send event to queue if created */
    if (encoder_event_queue != NULL)
    {
        encoder_event_t event_data;
        event_data.type = ENCODER_EVENT_ROTATION;
        event_data.position = encoder_state.position;
        event_data.direction = encoder_state.direction;
        
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        xQueueSendFromISR(encoder_event_queue, &event_data, &xHigherPriorityTaskWoken);
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
    }
}

/**
 * @brief ISR handler for Encoder Channel B
 */
static void encoder_b_isr_handler(void *callback_arg, cyhal_gpio_event_t event)
{
    uint8_t pin_a = cyhal_gpio_read(ENCODER_PIN_A);
    uint8_t pin_b = cyhal_gpio_read(ENCODER_PIN_B);
    
    /* Debounce: check if state actually changed */
    if (pin_b == encoder_prev_b)
    {
        return;
    }
    
    encoder_prev_b = pin_b;
    
    /* Determine direction based on quadrature state
     * B changed, check A to determine direction
     */
    if (pin_a != pin_b)
    {
        encoder_state.direction = ENCODER_DIR_CLOCKWISE;
        encoder_state.position++;
    }
    else
    {
        encoder_state.direction = ENCODER_DIR_COUNTER_CLOCKWISE;
        encoder_state.position--;
    }
    
    encoder_state.pulse_count++;
    
    /* Send event to queue if created */
    if (encoder_event_queue != NULL)
    {
        encoder_event_t event_data;
        event_data.type = ENCODER_EVENT_ROTATION;
        event_data.position = encoder_state.position;
        event_data.direction = encoder_state.direction;
        
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        xQueueSendFromISR(encoder_event_queue, &event_data, &xHigherPriorityTaskWoken);
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
    }
}

/**
 * @brief ISR handler for Encoder Button/Switch
 */
static void encoder_sw_isr_handler(void *callback_arg, cyhal_gpio_event_t event)
{
    uint8_t button_state = cyhal_gpio_read(ENCODER_PIN_SW);
    
    /* Update button state */
    encoder_state.button_pressed = (button_state == 0);  /* Active low */
    
    /* Send event to queue if created */
    if (encoder_event_queue != NULL)
    {
        encoder_event_t event_data;
        if (encoder_state.button_pressed)
        {
            event_data.type = ENCODER_EVENT_BUTTON_PRESS;
        }
        else
        {
            event_data.type = ENCODER_EVENT_BUTTON_RELEASE;
        }
        event_data.position = encoder_state.position;
        event_data.direction = encoder_state.direction;
        
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        xQueueSendFromISR(encoder_event_queue, &event_data, &xHigherPriorityTaskWoken);
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
    }
}

/**
 * @brief Initialize the rotary encoder
 */
cy_rslt_t rotary_encoder_init(void)
{
    cy_rslt_t rslt;
    
    /* Initialize encoder event queue (size 32 events) */
    encoder_event_queue = xQueueCreate(32, sizeof(encoder_event_t));
    if (encoder_event_queue == NULL)
    {
        return CY_RSLT_TYPE_ERROR;
    }
    
    /* Initialize GPIO for Channel A (P9_1) */
    rslt = cyhal_gpio_init(ENCODER_PIN_A, CYHAL_GPIO_DIR_INPUT, 
                           CYHAL_GPIO_DRIVE_NONE, 0);
    if (rslt != CY_RSLT_SUCCESS)
    {
        return rslt;
    }
    
    /* Initialize GPIO for Channel B (P9_2) */
    rslt = cyhal_gpio_init(ENCODER_PIN_B, CYHAL_GPIO_DIR_INPUT, 
                           CYHAL_GPIO_DRIVE_NONE, 0);
    if (rslt != CY_RSLT_SUCCESS)
    {
        return rslt;
    }
    
    /* Initialize GPIO for Switch/Button (P9_0) */
    rslt = cyhal_gpio_init(ENCODER_PIN_SW, CYHAL_GPIO_DIR_INPUT, 
                           CYHAL_GPIO_DRIVE_NONE, 0);
    if (rslt != CY_RSLT_SUCCESS)
    {
        return rslt;
    }
    /* Initialize callback data for Channel A */
    encoder_a_callback.pin = ENCODER_PIN_A;
    encoder_a_callback.callback = encoder_a_isr_handler;
    encoder_a_callback.callback_arg = NULL;
    
    /* Register ISR for Channel A - both edges */
    cyhal_gpio_register_callback(ENCODER_PIN_A, &encoder_a_callback);
    
    /* Initialize callback data for Channel B */
    encoder_b_callback.pin = ENCODER_PIN_B;
    encoder_b_callback.callback = encoder_b_isr_handler;
    encoder_b_callback.callback_arg = NULL;
    
    /* Register ISR for Channel B - both edges */
    cyhal_gpio_register_callback(ENCODER_PIN_B, &encoder_b_callback);
    
    /* Initialize callback data for Button/Switch */
    encoder_sw_callback.pin = ENCODER_PIN_SW;
    encoder_sw_callback.callback = encoder_sw_isr_handler;
    encoder_sw_callback.callback_arg = NULL;
    
    /* Register ISR for Button/Switch - both edges */
    cyhal_gpio_register_callback(ENCODER_PIN_SW, &encoder_sw_callback);
    
    /* Enable interrupts for all inputs */
    cyhal_gpio_enable_event(ENCODER_PIN_A, CYHAL_GPIO_IRQ_BOTH, 
                            ENCODER_INT_PRIORITY, true);
    cyhal_gpio_enable_event(ENCODER_PIN_B, CYHAL_GPIO_IRQ_BOTH, 
                            ENCODER_INT_PRIORITY, true);
    cyhal_gpio_enable_event(ENCODER_PIN_SW, CYHAL_GPIO_IRQ_BOTH, 
                            ENCODER_INT_PRIORITY, true);
    
    /* Read initial state */
    encoder_prev_a = cyhal_gpio_read(ENCODER_PIN_A);
    encoder_prev_b = cyhal_gpio_read(ENCODER_PIN_B);
    encoder_state.button_pressed = (cyhal_gpio_read(ENCODER_PIN_SW) == 0);  /* Active low */
    
    return CY_RSLT_SUCCESS;
}

/**
 * @brief Get current encoder state
 */
cy_rslt_t rotary_encoder_get_state(encoder_state_t *state)
{
    if (state == NULL)
    {
        return CY_RSLT_TYPE_ERROR;
    }
    
    /* Copy current state - divide by 4 to convert raw counts to detent clicks
     * (both edges of both A and B fire per detent = 4 counts per click) */
    state->position = encoder_state.position / 4;
    state->direction = encoder_state.direction;
    state->pulse_count = encoder_state.pulse_count;
    state->button_pressed = encoder_state.button_pressed;
    
    return CY_RSLT_SUCCESS;
}

/**
 * @brief Reset encoder position counter
 */
cy_rslt_t rotary_encoder_reset_position(void)
{
    encoder_state.position = 0;
    encoder_state.pulse_count = 0;
    encoder_state.direction = ENCODER_DIR_STOPPED;
    return CY_RSLT_SUCCESS;
}

/**
 * @brief Get encoder event queue handle
 */
QueueHandle_t rotary_encoder_get_event_queue(void)
{
    return encoder_event_queue;
}

/**
 * @brief Enable encoder interrupt
 */
cy_rslt_t rotary_encoder_enable_interrupt(void)
{
    cyhal_gpio_enable_event(ENCODER_PIN_A, CYHAL_GPIO_IRQ_BOTH, 
                            ENCODER_INT_PRIORITY, true);
    cyhal_gpio_enable_event(ENCODER_PIN_B, CYHAL_GPIO_IRQ_BOTH, 
                            ENCODER_INT_PRIORITY, true);
    cyhal_gpio_enable_event(ENCODER_PIN_SW, CYHAL_GPIO_IRQ_BOTH, 
                            ENCODER_INT_PRIORITY, true);
    return CY_RSLT_SUCCESS;
}

/**
 * @brief Disable encoder interrupt
 */
cy_rslt_t rotary_encoder_disable_interrupt(void)
{
    cyhal_gpio_enable_event(ENCODER_PIN_A, CYHAL_GPIO_IRQ_BOTH, 
                            ENCODER_INT_PRIORITY, false);
    cyhal_gpio_enable_event(ENCODER_PIN_B, CYHAL_GPIO_IRQ_BOTH, 
                            ENCODER_INT_PRIORITY, false);
    cyhal_gpio_enable_event(ENCODER_PIN_SW, CYHAL_GPIO_IRQ_BOTH, 
                            ENCODER_INT_PRIORITY, false);
    return CY_RSLT_SUCCESS;
}
