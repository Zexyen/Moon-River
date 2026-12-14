/* nvn_reflex.h - NVIDIA Reflex through VK_NV_low_latency2, behind calls that do nothing when it is off.
 *
 * Off unless MR_REFLEX=1 and the device offers VK_NV_low_latency2: every call below then returns at once. The handles
 * are void * so the files that call it (display.c, nvn_vk.c, nvn_vk_draw.c) need no Vulkan declarations of their own.
 */
#ifndef NVN_REFLEX_H
#define NVN_REFLEX_H
#include <stdint.h>
#include <stdio.h>

/* 1 when MR_REFLEX=1 asks for Reflex (read once); the device extension is still checked before anything is used */
int nvn_reflex_wanted(void);

/* nvn_vk.c, after vkCreateDevice with VK_NV_low_latency2 enabled: the entry points, and the timeline semaphore the
 * driver signals when it lets the frame go (gdpa = vkGetDeviceProcAddr). 1 when Reflex can be used. */
int nvn_reflex_device_created(void *device, void *(*gdpa)(void *, const char *));

/* nvn_vk.c, swapchain_create: the VkSwapchainLatencyCreateInfoNV to chain into VkSwapchainCreateInfoKHR.pNext (NULL
 * when Reflex is not in use), then, once the swapchain exists, the sleep mode (Reflex is on from here) */
void *nvn_reflex_swapchain_chain(void);
int nvn_reflex_swapchain_created(void *swapchain, uint32_t width, uint32_t height);
void nvn_reflex_swapchain_destroyed(void);

int nvn_reflex_active(void);

/* the frame's sleep: at the place where the game would go on to poll its pads (display.c lat_release). It returns when
 * the driver's clock says the frame is due, which is what replaces latency = low's fixed D. */
void nvn_reflex_sleep(void);

/* markers, for vkGetLatencyTimingsNV (the report at exit): the input poll, the end of the frame's own work, the present */
void nvn_reflex_input(void);
void nvn_reflex_sim_end(void);
void nvn_reflex_present_start(void);
void nvn_reflex_present_end(void);

/* nvn_vk_draw.c cmd_submit: chains VkLatencySubmissionPresentIdNV into the submission that presents (1 when chained) */
int nvn_reflex_submit(void *submit_info);

/* the latency timings of the last frames, at exit (nvn_vk_report and nvn_vk_shutdown) */
void nvn_reflex_report(FILE *out);

#endif
