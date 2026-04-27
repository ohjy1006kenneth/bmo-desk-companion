#ifndef __TASK_MLX90641_CAPTURE_H__
#define __TASK_MLX90641_CAPTURE_H__

#include "main.h"
#include <stdint.h>
#include <stdbool.h>

#define MLX_W 16
#define MLX_H 12
#define MLX_PIXELS (MLX_W * MLX_H)

typedef struct
{
    uint32_t frame_count;
    uint32_t err_count;
    int16_t  ta_centiC;
    int16_t  pixels_centiC[MLX_PIXELS];
    uint8_t  subpage;
    bool     valid;
} mlx_frame_t;

typedef struct
{
    bool valid_frame;
    bool human_present;
    bool chest_pass;
    bool face_pass;
    float avgC;
    uint16_t warm_cells;
    uint8_t best_r;
    uint8_t best_c;
    uint8_t best_warm;
    uint8_t best_cold;
} mlx_human_debug_t;

void task_mlx90641_capture_init(void);
bool mlx_get_latest_frame(mlx_frame_t *out);
float mlx_frame_get_average_temp_C(const mlx_frame_t *frame);
bool mlx_get_human_debug(mlx_human_debug_t *out);
void mlx_enable_sampling(bool enable);
void mlx_enable_watch_mode(bool enable);
bool mlx_is_human_detected(void);
void mlx_init_thermal_monitor(void);

#endif