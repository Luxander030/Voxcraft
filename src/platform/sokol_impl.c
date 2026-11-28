// sokol implementation unit for Windows (D3D11 backend) and other non-Apple platforms.
#define SOKOL_IMPL
#include "sokol/sokol_log.h"
#include "sokol/sokol_app.h"
#include "sokol/sokol_gfx.h"
#include "sokol/sokol_glue.h"
#include "sokol/sokol_time.h"
#include "sokol/sokol_audio.h"

int vx_platform_window_id(void) { return 0; }
void vx_platform_activate(void) {}

// GPU frame timing is only implemented for Metal so far (see PERFORMANCE.md); -1 means "n/a".
void vx_gpu_timing_hook(void) {}
double vx_gpu_frame_ms(void) { return -1.0; }
