/* nvn_reflex.c - NVIDIA Reflex through VK_NV_low_latency2, off unless MR_REFLEX=1 (test switch, no release uses it).
 *
 * What the game already does: display.c keeps its own refresh clock, and latency = low releases the game thread from
 * display_wait_refresh D ms after the tick, D measured so that the pad poll happens as late as the frame can still be
 * ready for that tick. Reflex replaces that guess with the driver's: the app says "I am about to sample my input and
 * simulate" (vkLatencySleepNV) and the driver wakes it when the frame must start to reach the display, from its view of
 * the GPU queue and of which submission made the picture being presented (VkLatencySubmissionPresentIdNV).
 *
 * So the calls land where the game's own parts are:
 *   vkLatencySleepNV        display.c lat_release(), where the game thread goes on to read the pads
 *   INPUT_SAMPLE, SIM_START the pad poll (display_l1_poll, nnhid.c)
 *   SIM_END                 display_present_plan(), the frame's own work is done
 *   PRESENT_START/END       around vkQueuePresentKHR (nvn_vk_draw.c, nvn_vk.c)
 *   present ID              cmd_submit's submission that signals the present's semaphore
 *
 * With MR_REFLEX unset, or a device without the extension, every call returns at once and nothing changes.
 */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#include "nvn_reflex.h"

typedef VkResult (VKAPI_PTR *PFN_reflex_set_mode)(VkDevice, VkSwapchainKHR, const VkLatencySleepModeInfoNV *);
typedef VkResult (VKAPI_PTR *PFN_reflex_sleep)(VkDevice, VkSwapchainKHR, const VkLatencySleepInfoNV *);
typedef void     (VKAPI_PTR *PFN_reflex_marker)(VkDevice, VkSwapchainKHR, const VkSetLatencyMarkerInfoNV *);
typedef void     (VKAPI_PTR *PFN_reflex_timings)(VkDevice, VkSwapchainKHR, VkGetLatencyMarkerInfoNV *);
typedef VkResult (VKAPI_PTR *PFN_reflex_wait_sem)(VkDevice, const VkSemaphoreWaitInfo *, uint64_t);
typedef VkResult (VKAPI_PTR *PFN_reflex_create_sem)(VkDevice, const VkSemaphoreCreateInfo *, const VkAllocationCallbacks *, VkSemaphore *);

static VkDevice g_dev;
static VkSwapchainKHR g_sc;
static void *(*g_gdpa)(void *, const char *);
static PFN_reflex_set_mode g_set_mode;
static PFN_reflex_sleep g_sleep;
static PFN_reflex_marker g_marker;
static PFN_reflex_timings g_timings;
static PFN_reflex_wait_sem g_wait_sem;
static PFN_reflex_create_sem g_create_sem;
static VkSemaphore g_sem;
static uint64_t g_sem_value;
static uint64_t g_frame_id;               /* the id this frame's markers carry */
static uint64_t g_next_id;                /* the id the next submission takes: frame generation presents twice */
static int g_ready;                       /* the device has the extension and all the entry points */
static int g_active;                      /* the swapchain has latencyModeEnable and the sleep mode is set */
/* the chain nvn_vk.c puts into VkSwapchainCreateInfoKHR.pNext: latencyModeEnable, as the sleep mode needs it */
static VkSwapchainLatencyCreateInfoNV g_chain = {VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV, NULL, VK_TRUE};
static VkLatencySubmissionPresentIdNV g_pid = {VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV};
static unsigned g_timing_frames;
static unsigned long long g_n_sleeps, g_n_markers;
static double g_sleep_ms_sum, g_sleep_ms_max;
static double g_sum_pipeline_ms, g_sum_present_ms;   /* from the last frames, as the driver reported them */
static int g_reported;

int nvn_reflex_wanted(void) {
    static int w = -1;
    if (w < 0) { const char *e = getenv("MR_REFLEX"); w = e && atoi(e) ? 1 : 0; }
    return w;
}

static void *gp(const char *name) { return g_gdpa ? g_gdpa(g_dev, name) : NULL; }

int nvn_reflex_device_created(void *device, void *(*gdpa)(void *, const char *)) {
    g_dev = (VkDevice)device;
    g_gdpa = gdpa;
    g_set_mode = (PFN_reflex_set_mode)gp("vkSetLatencySleepModeNV");
    g_sleep = (PFN_reflex_sleep)gp("vkLatencySleepNV");
    g_marker = (PFN_reflex_marker)gp("vkSetLatencyMarkerNV");
    g_timings = (PFN_reflex_timings)gp("vkGetLatencyTimingsNV");
    g_wait_sem = (PFN_reflex_wait_sem)gp("vkWaitSemaphores");
    g_create_sem = (PFN_reflex_create_sem)gp("vkCreateSemaphore");
    if (!g_set_mode || !g_sleep || !g_marker || !g_timings || !g_wait_sem || !g_create_sem) {
        printf("nvn_reflex: the loader has no VK_NV_low_latency2 entry points the design needs: Reflex is off%c", 10);
        fflush(stdout);
        return 0;
    }
    VkSemaphoreTypeCreateInfo tci = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    tci.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    tci.initialValue = 0;
    VkSemaphoreCreateInfo sci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    sci.pNext = &tci;
    if (g_create_sem(g_dev, &sci, NULL, &g_sem) != VK_SUCCESS) {
        printf("nvn_reflex: no timeline semaphore for the sleep: Reflex is off%c", 10);
        fflush(stdout);
        return 0;
    }
    g_ready = 1;
    printf("nvn_reflex: VK_NV_low_latency2 taken up%c", 10);
    fflush(stdout);
    return 1;
}

void *nvn_reflex_swapchain_chain(void) { return g_ready ? &g_chain : NULL; }

int nvn_reflex_swapchain_created(void *swapchain, uint32_t width, uint32_t height) {
    if (!g_ready) return 0;
    (void)width; (void)height;
    g_sc = (VkSwapchainKHR)swapchain;
    const char *e = getenv("MR_REFLEX_INTERVAL_US");
    /* minimumIntervalUs 0: the game paces itself from display.c's clock and asks for no floor of its own; a display whose
     * cadence must be kept (vsync without the tick) can set MR_REFLEX_INTERVAL_US=16667 and so on */
    VkLatencySleepModeInfoNV mi = {VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV};
    mi.lowLatencyMode = VK_TRUE;
    /* MR_REFLEX_BOOST=1 = Reflex "On + Boost": the driver keeps the GPU from downclocking when it is the limiter. Off by
     * default: it costs power and does nothing while the game is CPU-bound (the driver ignores it then). */
    const char *b = getenv("MR_REFLEX_BOOST");
    mi.lowLatencyBoost = b && atoi(b) ? VK_TRUE : VK_FALSE;
    mi.minimumIntervalUs = e ? (uint32_t)atoi(e) : 0;
    VkResult r = g_set_mode(g_dev, g_sc, &mi);
    if (r != VK_SUCCESS) {
        printf("nvn_reflex: vkSetLatencySleepModeNV failed (%d): Reflex is off, display.c paces as before%c", (int)r, 10);
        fflush(stdout);
        g_ready = 0;
        return 0;
    }
    g_active = 1;
    printf("nvn_reflex: sleep mode on: low latency%s, minimum interval %u us%c", mi.lowLatencyBoost ? " + boost" : "", mi.minimumIntervalUs, 10);
    fflush(stdout);
    return 1;
}

void nvn_reflex_swapchain_destroyed(void) { g_active = 0; g_sc = VK_NULL_HANDLE; }

int nvn_reflex_active(void) { return g_active; }

/* milliseconds now: the runtime builds on Linux and macOS too (CI) */
static double now_ms(void) {
#ifdef _WIN32
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
}

void nvn_reflex_sleep(void) {
    if (!g_active) return;
    g_n_sleeps++;
    double t0 = now_ms();
    VkLatencySleepInfoNV si = {VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV};
    si.signalSemaphore = g_sem;
    si.value = ++g_sem_value;
    VkResult r = g_sleep(g_dev, g_sc, &si);
    if (r != VK_SUCCESS) {
        static int said;
        if (!said) { said = 1; printf("nvn_reflex: vkLatencySleepNV failed (%d): Reflex is off, display.c paces as before%c", (int)r, 10); fflush(stdout); }
        g_active = 0;
        return;
    }
    VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &g_sem;
    wi.pValues = &g_sem_value;
    /* A second without the driver's signal: go on regardless (the frame would be late, not lost). TEST ONLY: said once. */
    if (g_wait_sem(g_dev, &wi, 1000000000ull) == VK_TIMEOUT) {
        static int said;
        if (!said) { said = 1; printf("nvn_reflex: vkLatencySleepNV's signal did not come within 1 s: going on without it%c", 10); fflush(stdout); }
    }
    double dt = now_ms() - t0;                        /* how long the driver held the frame: the whole point of the sleep */
    g_sleep_ms_sum += dt;
    if (dt > g_sleep_ms_max) g_sleep_ms_max = dt;
}

static void marker(VkLatencyMarkerNV m) {
    if (!g_active) return;
    g_n_markers++;
    VkSetLatencyMarkerInfoNV info = {VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV};
    info.presentID = g_frame_id;
    info.marker = m;
    g_marker(g_dev, g_sc, &info);
}

void nvn_reflex_input(void) {
    if (!g_active) return;
    g_frame_id = g_next_id;                           /* this frame's id; with frame generation the second present takes +1 */
    marker(VK_LATENCY_MARKER_INPUT_SAMPLE_NV);
    marker(VK_LATENCY_MARKER_SIMULATION_START_NV);
}
void nvn_reflex_sim_end(void) { marker(VK_LATENCY_MARKER_SIMULATION_END_NV); }
void nvn_reflex_present_start(void) { marker(VK_LATENCY_MARKER_PRESENT_START_NV); }
void nvn_reflex_present_end(void) { marker(VK_LATENCY_MARKER_PRESENT_END_NV); }

int nvn_reflex_submit(void *submit_info) {
    if (!g_active) return 0;
    VkSubmitInfo *sb = (VkSubmitInfo *)submit_info;
    g_pid.presentID = g_next_id++;                    /* one id per present: frame generation submits the real frame after the generated one */
    sb->pNext = &g_pid;
    return 1;
}

/* vkGetLatencyTimingsNV gives the timestamps of the last frames the markers described (us). Kept for the report, so the
 * swapchain can be gone by then. */
void nvn_reflex_report(FILE *out) {
    if (!g_active || !g_timings || !g_sc || g_reported) return;
    static VkLatencyTimingsFrameReportNV t[64];
    VkGetLatencyMarkerInfoNV gi = {VK_STRUCTURE_TYPE_GET_LATENCY_MARKER_INFO_NV};
    gi.timingCount = 64;
    gi.pTimings = t;
    if (g_timings) g_timings(g_dev, g_sc, &gi);
    fprintf(out, "nvn_reflex: %llu sleeps, %llu markers, %u timings from the driver\n", g_n_sleeps, g_n_markers, gi.timingCount);
    if (g_n_sleeps)
        fprintf(out, "nvn_reflex: the driver held the frame %.2f ms on average, %.2f ms at most (the sleep; mean over the run)\n",
                g_sleep_ms_sum / (double)g_n_sleeps, g_sleep_ms_max);
    if (!gi.timingCount) { g_reported = 1; return; }
    unsigned used = 0, odd = 0;
    for (uint32_t i = 0; i < gi.timingCount; i++) {
        if (!t[i].simStartTimeUs || !t[i].presentEndTimeUs) continue;
        if (t[i].presentStartTimeUs < t[i].simStartTimeUs || t[i].presentEndTimeUs < t[i].presentStartTimeUs ||
            t[i].presentEndTimeUs - t[i].simStartTimeUs > 100000) { odd++; continue; }      /* > 100 ms: not a frame's report */
        g_sum_pipeline_ms += (double)(t[i].presentStartTimeUs - t[i].simStartTimeUs) / 1000.0;
        g_sum_present_ms += (double)(t[i].presentEndTimeUs - t[i].presentStartTimeUs) / 1000.0;
        g_timing_frames++;
        used++;
    }
    (void)used;
    g_reported = 1;
    if (!g_timing_frames) {
        if (out) fprintf(out, "nvn_reflex: no usable driver timings (%u rows, %u out of range)\n", gi.timingCount, odd);
        return;
    }
    fprintf(out, "nvn_reflex: driver timings of %u frames: simulation start -> present start %.2f ms (mean), present call %.2f ms; presents tagged %llu\n",
            g_timing_frames, g_sum_pipeline_ms / (double)g_timing_frames, g_sum_present_ms / (double)g_timing_frames, (unsigned long long)g_next_id);
}
