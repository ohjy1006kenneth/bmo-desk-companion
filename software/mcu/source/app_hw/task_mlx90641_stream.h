#ifndef __TASK_MLX90641_STREAM_H__
#define __TASK_MLX90641_STREAM_H__

#include "main.h"
#include <stdint.h>
#include <stdbool.h>

void task_mlx90641_stream_init(void);
void mlxstream_start(uint32_t baud, uint32_t fps);
void mlxstream_stop(void);
bool mlxstream_is_running(void);

extern cyhal_uart_t console_uart_obj;

#endif