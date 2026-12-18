/* Measure swapchain pipeline depth on NVK: time spent blocked in
 * vkAcquireNextImageKHR at steady state, per present mode. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>
#include <xcb/xcb.h>
#include <vulkan/vulkan_xcb.h>

#define CHECK(x) do { VkResult _r=(x); if(_r){fprintf(stderr,"err %d %s:%d\n",_r,__FILE__,__LINE__); exit(1);} } while(0)

static double ms_between(struct timespec a, struct timespec b)
{
    return (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6;
}

int main(int argc, char **argv)
{
    int mode = argc > 1 ? atoi(argv[1]) : 0; /* 0=mailbox 1=fifo 2=immediate */
    xcb_connection_t *xcb = xcb_connect(NULL, NULL);
    const xcb_setup_t *setup = xcb_get_setup(xcb);
    xcb_screen_t *screen = xcb_setup_roots_iterator(setup).data;
    xcb_window_t win = xcb_generate_id(xcb);
    xcb_create_window(xcb, XCB_COPY_FROM_PARENT, win, screen->root,
                      0, 0, 256, 256, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      screen->root_visual, 0, NULL);
    xcb_map_window(xcb, win);
    xcb_flush(xcb);

    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                              .apiVersion = VK_API_VERSION_1_3 };
    const char *exts[] = { "VK_KHR_xcb_surface", "VK_KHR_surface" };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                 .pApplicationInfo = &app,
                                 .enabledExtensionCount = 2,
                                 .ppEnabledExtensionNames = exts };
    VkInstance inst;
    CHECK(vkCreateInstance(&ici, NULL, &inst));

    VkXcbSurfaceCreateInfoKHR sci = { .sType = VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR,
                                      .connection = xcb, .window = win };
    VkSurfaceKHR surf;
    CHECK(vkCreateXcbSurfaceKHR(inst, &sci, NULL, &surf));

    uint32_t ndev = 0;
    CHECK(vkEnumeratePhysicalDevices(inst, &ndev, NULL));
    VkPhysicalDevice *devs = malloc(ndev * sizeof(*devs));
    CHECK(vkEnumeratePhysicalDevices(inst, &ndev, devs));
    VkPhysicalDevice pd = NULL;
    for (uint32_t i = 0; i < ndev; i++) {
        VkPhysicalDeviceProperties pr;
        vkGetPhysicalDeviceProperties(devs[i], &pr);
        if (strstr(pr.deviceName, "940M")) pd = devs[i];
    }
    if (!pd) { printf("940M not found\n"); return 2; }

    uint32_t qf = 0, qn = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, NULL);
    VkQueueFamilyProperties *qps = malloc(qn * sizeof(*qps));
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, qps);
    for (uint32_t i = 0; i < qn; i++)
        if (qps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qf = i; break; }

    float prio = 0;
    VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                   .queueFamilyIndex = qf, .queueCount = 1,
                                   .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                               .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
                               .enabledExtensionCount = 1,
                               .ppEnabledExtensionNames = (const char *[]){ "VK_KHR_swapchain" } };
    VkDevice dev;
    CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
    VkQueue q;
    vkGetDeviceQueue(dev, qf, 0, &q);

    VkSurfaceCapabilitiesKHR caps;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surf, &caps));
    uint32_t nmode = 0;
    CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(pd, surf, &nmode, NULL));
    VkPresentModeKHR *modes = malloc(nmode * sizeof(*modes));
    CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(pd, surf, &nmode, modes));
    VkPresentModeKHR want = mode == 0 ? VK_PRESENT_MODE_MAILBOX_KHR :
                            mode == 1 ? VK_PRESENT_MODE_FIFO_KHR :
                                        VK_PRESENT_MODE_IMMEDIATE_KHR;
    int have = 0;
    for (uint32_t i = 0; i < nmode; i++) if (modes[i] == want) have = 1;
    printf("mode=%d supported=%d minImageCount=%u\n", mode, have, caps.minImageCount);
    if (!have) return 3;

    VkSwapchainCreateInfoKHR swci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = surf, .minImageCount = caps.minImageCount,
        .imageFormat = VK_FORMAT_B8G8R8A8_UNORM,
        .imageExtent = { 256, 256 },
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = want, .clipped = VK_TRUE,
    };
    VkSwapchainKHR sw;
    CHECK(vkCreateSwapchainKHR(dev, &swci, NULL, &sw));
    uint32_t nimg = 0;
    CHECK(vkGetSwapchainImagesKHR(dev, sw, &nimg, NULL));
    printf("swapchain images=%u\n", nimg);

    VkCommandPool pool;
    VkCommandPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                    .queueFamilyIndex = qf };
    CHECK(vkCreateCommandPool(dev, &pci, NULL, &pool));
    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                        .commandPool = pool,
                                        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                        .commandBufferCount = 1 };
    CHECK(vkAllocateCommandBuffers(dev, &cai, &cmd));
    VkSemaphore image_ready[4], done_[4];
    VkSemaphoreCreateInfo sem = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    for (int i = 0; i < 4; i++) {
        CHECK(vkCreateSemaphore(dev, &sem, NULL, &image_ready[i]));
        CHECK(vkCreateSemaphore(dev, &sem, NULL, &done_[i]));
    }

    double acquire_waits[600];
    double frame_times[600];
    const int FRAMES = 300;
    struct timespec prev = {0, 0};
    for (int f = 0; f < FRAMES; f++) {
        struct timespec ta, tb;
        clock_gettime(CLOCK_MONOTONIC, &ta);
        uint32_t img;
        VkSemaphore air = image_ready[f % 4];
        VkSemaphore dn = done_[f % 4];
        VkResult r = vkAcquireNextImageKHR(dev, sw, UINT64_MAX, air, VK_NULL_HANDLE, &img);
        clock_gettime(CLOCK_MONOTONIC, &tb);
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
            printf("acquire failed %d at frame %d\n", r, f);
            return 1;
        }
        acquire_waits[f] = ms_between(ta, tb);
        if (f > 0) frame_times[f] = ms_between(prev, ta);
        prev = ta;

        CHECK(vkResetCommandBuffer(cmd, 0));
        VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        CHECK(vkBeginCommandBuffer(cmd, &bi));
        CHECK(vkEndCommandBuffer(cmd));
        VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                            .waitSemaphoreCount = 1, .pWaitSemaphores = &air,
                            .pWaitDstStageMask = &wait_stage,
                            .commandBufferCount = 1, .pCommandBuffers = &cmd,
                            .signalSemaphoreCount = 1, .pSignalSemaphores = &dn };
        CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));

        VkPresentInfoKHR pi = { .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                                .waitSemaphoreCount = 1, .pWaitSemaphores = &dn,
                                .swapchainCount = 1, .pSwapchains = &sw,
                                .pImageIndices = &img };
        CHECK(vkQueuePresentKHR(q, &pi));
    }

    double aw = 0, ft = 0;
    int cnt = 0;
    for (int f = FRAMES / 2; f < FRAMES; f++) { aw += acquire_waits[f]; ft += frame_times[f]; cnt++; }
    printf("steady-state: avg acquire wait=%.2f ms, avg frame period=%.2f ms, depth~%.2f\n",
           aw / cnt, ft / cnt, (aw / cnt) / (ft / cnt > 0 ? ft / cnt : 1) + 1.0);
    return 0;
}
