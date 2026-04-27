#include "mlx90641_api_wrap.h"

#include "MLX90641_API.h"          // Melexis API (C++ compilation unit)
#include "MLX90641_I2C_Driver.h"   // Your CYHAL I2C driver functions

#include <limits.h>

static uint8_t g_mlx_addr = 0x33;

static bool g_inited = false;
static paramsMLX90641 g_params;
static uint16_t g_eeData[832];
static uint16_t g_frameData[242];
static float g_to[192];

static int mlx90641_try_init_addr(uint8_t addr)
{
    int rc = MLX90641_DumpEE(addr, g_eeData);
    if (rc != 0) return rc;

    rc = MLX90641_ExtractParameters(g_eeData, &g_params);
    if (rc != 0) return rc;

    // Optional: set refresh rate here (0..7 codes). Leave as-is for now.
    rc = MLX90641_SetRefreshRate(addr, 3);
    if (rc != 0) return rc;

    g_mlx_addr = addr;
    g_inited = true;
    return 0;
}

int mlx90641_api_init(void)
{
    int rc = mlx90641_try_init_addr(0x33u);
    if (rc == 0) return 0;

    // Some stacks use an 8-bit I2C address convention; try that as fallback.
    rc = mlx90641_try_init_addr(0x66u);
    if (rc == 0) return 0;

    return rc;
}

int mlx90641_api_read_temps(float *outTemps192, float *outTaC, uint8_t *outSubpage)
{
    if (!g_inited)
    {
        int rc = mlx90641_api_init();
        if (rc != 0) return rc;
    }

    int rc = MLX90641_GetFrameData(g_mlx_addr, g_frameData);
    if (rc < 0) return rc;          // ✅ only negative is error
    float ta = MLX90641_GetTa(g_frameData, &g_params);

    // Good default assumptions to start:
    const float emiss = 0.95f;
    const float tr = ta;  // reflected temp estimate

    MLX90641_CalculateTo(g_frameData, &g_params, emiss, tr, g_to);

    // Fix known broken pixel (if any)
    if (g_params.brokenPixel != 0)
    {
        MLX90641_BadPixelsCorrection(g_params.brokenPixel, g_to);
    }

    if (outTemps192)
    {
        for (int i = 0; i < 192; i++) outTemps192[i] = g_to[i];
    }
    if (outTaC) *outTaC = ta;
    if (outSubpage) *outSubpage = (uint8_t)MLX90641_GetSubPageNumber(g_frameData);

    return 0;
}

static inline int16_t clamp_centi(float tC)
{
    float x = tC * 100.0f;
    x += (x >= 0.0f) ? 0.5f : -0.5f;           // round
    if (x > 32767.0f) return 32767;
    if (x < -32768.0f) return -32768;
    return (int16_t)x;
}

int mlx90641_api_set_refresh_rate(uint8_t rr_code)
{
    if (!g_inited)
    {
        int rc = mlx90641_api_init();
        if (rc != 0) return rc;
    }
    return MLX90641_SetRefreshRate(g_mlx_addr, rr_code);
}

int mlx90641_api_read_temps_centiC(int16_t *outTemps192, int16_t *outTaCenti, uint8_t *outSubpage)
{
    if (!g_inited)
    {
        int rc = mlx90641_api_init();
        if (rc != 0) return rc;
    }

    int rc = MLX90641_GetFrameData(g_mlx_addr, g_frameData);
    if (rc < 0) return rc;                // IMPORTANT: rc==0/1 are subpages (success)

    uint8_t sp = (uint8_t)rc;

    float ta = MLX90641_GetTa(g_frameData, &g_params);
    const float emiss = 0.95f;
    const float tr = ta;

    MLX90641_CalculateTo(g_frameData, &g_params, emiss, tr, g_to);

    if (g_params.brokenPixel != 0)
    {
        MLX90641_BadPixelsCorrection(g_params.brokenPixel, g_to);
    }

    if (outTemps192)
    {
        for (int i = 0; i < 192; i++) outTemps192[i] = clamp_centi(g_to[i]);
    }
    if (outTaCenti) *outTaCenti = clamp_centi(ta);
    if (outSubpage) *outSubpage = sp;

    return 0;
}