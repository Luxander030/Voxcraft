// sokol implementation unit for macOS (Objective-C, Metal backend). The only Objective-C in the project.
#define SOKOL_IMPL
#include "sokol/sokol_log.h"
#include "sokol/sokol_app.h"
#include "sokol/sokol_gfx.h"
#include "sokol/sokol_glue.h"
#include "sokol/sokol_time.h"
#include "sokol/sokol_audio.h"

#import <Cocoa/Cocoa.h>
// Platform helpers used by src/app (C linkage).
int vx_platform_window_id(void) { NSWindow* w = (__bridge NSWindow*)sapp_macos_get_window(); return w ? (int)[w windowNumber] : 0; }
void vx_platform_activate(void) { [NSApp activateIgnoringOtherApps:YES]; }

// GPU frame timing (debug overlay): the Metal command buffer reports when the GPU started and
// finished executing it. sokol creates the buffer on the first pass of a frame, so the hook is
// called right after sg_begin_pass(). The completion handler runs on a Metal thread.
#include <stdatomic.h>
static _Atomic double g_vxGpuMs = -1.0;
void vx_gpu_timing_hook(void) {
    id<MTLCommandBuffer> cb = _sg.mtl.cmd_buffer;
    if (cb == nil) return;
    [cb addCompletedHandler:^(id<MTLCommandBuffer> b) {
        double s = b.GPUEndTime - b.GPUStartTime;
        if (s > 0) atomic_store(&g_vxGpuMs, s * 1000.0);
    }];
}
double vx_gpu_frame_ms(void) { return atomic_load(&g_vxGpuMs); }
