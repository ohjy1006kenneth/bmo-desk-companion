/*
 * app_hw_device.c
 *
 * No-op stubs for the BLE event/GATT handlers' dev-kit hooks. The original
 * file blinked an LED on advertising state, watched a kit button to start
 * pairing, etc. Our project provides UI feedback elsewhere, so these stubs
 * keep the BLE handlers compiling and linking without dragging in
 * dev-kit-specific GPIO/PWM/timer setup.
 */

#include "app_hw_device.h"

bool pairing_mode = false;

void app_bt_led_blink(uint8_t num_of_blinks)
{
    (void)num_of_blinks;
}

void app_bt_timeout_ms(TimerHandle_t timer_handle)
{
    (void)timer_handle;
}

void app_bt_timeout_led_indicate(TimerHandle_t timer_handle)
{
    (void)timer_handle;
}

void app_bt_timeout_led_blink(TimerHandle_t timer_handle)
{
    (void)timer_handle;
}

void app_bt_interrupt_config(void)
{
}

void app_bt_gpio_interrupt_handler(void *handler_arg, cyhal_gpio_event_t event)
{
    (void)handler_arg;
    (void)event;
}

void app_bt_hw_init(void)
{
}

void button_task(void *arg)
{
    (void)arg;
}
