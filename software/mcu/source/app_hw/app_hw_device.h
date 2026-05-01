/*
 * app_hw_device.h
 *
 * Stub interface for the BLE handler files that originally targeted the
 * CY8CPROTO-063-BLE dev-kit's user button and LED. Our project handles
 * UI feedback via the Raspberry Pi GUI/face animations, so the LED/button
 * helpers below are intentionally no-ops. `pairing_mode` is a real global
 * because the BLE event/GATT handlers consult it.
 */

#ifndef SOURCE_APP_HW_APP_HW_DEVICE_H_
#define SOURCE_APP_HW_APP_HW_DEVICE_H_

#include "FreeRTOS.h"
#include "timers.h"
#include "cyhal_gpio.h"
#include "wiced_bt_gatt.h"

extern bool pairing_mode;

void app_bt_led_blink(uint8_t num_of_blinks);
void app_bt_timeout_ms(TimerHandle_t timer_handle);
void app_bt_timeout_led_indicate(TimerHandle_t timer_handle);
void app_bt_timeout_led_blink(TimerHandle_t timer_handle);
void app_bt_interrupt_config(void);
void app_bt_gpio_interrupt_handler(void *handler_arg, cyhal_gpio_event_t event);
void app_bt_hw_init(void);
void button_task(void *arg);

#endif /* SOURCE_APP_HW_APP_HW_DEVICE_H_ */
