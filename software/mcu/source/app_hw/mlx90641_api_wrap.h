#ifndef MLX90641_API_WRAP_H
#define MLX90641_API_WRAP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int mlx90641_api_init(void);
int mlx90641_api_set_refresh_rate(uint8_t rr_code);

/* temps in centi-degC (°C * 100), 192 elements */
int mlx90641_api_read_temps_centiC(int16_t *outTemps192, int16_t *outTaCenti, uint8_t *outSubpage);

#ifdef __cplusplus
}
#endif

#endif