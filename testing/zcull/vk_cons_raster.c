/* Test VK_EXT_conservative_rasterization coverage on NVK:
 * a small centered triangle is drawn three ways - normal
 * rasterization, OVERESTIMATE (+1.0), UNDERESTIMATE (+1.0) - and
 * covered (white) pixels are counted.  Conservative modes must
 * cover at least the normal count; overestimate must cover
 * strictly more for this triangle size.  On hardware without
 * support the feature query prints 0 and the test is skipped.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <vulkan/vulkan.h>
#include "vk-cons-vs-spv.h"
#include "vk-cons-fs-spv.h"

#define CHECK(x) do { VkResult _r=(x); if(_r){fprintf(stderr,"err %d %s:%d\n",_r,__FILE__,__LINE__); exit(1);} } while(0)

enum { W = 256, H = 256 };

static VkShaderModule make_mod(VkDevice d, const unsigned char *data, size_t len)
{
    VkShaderModuleCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = len, .pCode = (const uint32_t *)data,
    };
    VkShaderModule m;
    CHECK(vkCreateShaderModule(d, &ci, NULL, &m));
    return m;
}

static uint32_t find_memtype(VkPhysicalDevice pd, uint32_t bits, VkMemoryPropertyFlags want)
{
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
            return i;
    fprintf(stderr, "no memtype\n");
    exit(1);
}

int main(void)
{
    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .apiVersion = VK_API_VERSION_1_3,
    };
    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
    };
    VkInstance inst;
    CHECK(vkCreateInstance(&ici, NULL, &inst));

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

    /* MAXWELL_B and later use the hardware conservative state; on
     * MAXWELL_A (GM108) it is emulated by an injected geometry shader
     * that expands/shrinks triangles in pixel space.  The hardware
     * priv-register path traps the GR/FECS engine there
     * (gr: FECS MTHD ... mthd 1944; FECS ucode error 2), so the
     * emulation must never emit it.  Skip cleanly when unadvertised. */
    uint32_t next = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(pd, NULL, &next, NULL));
    VkExtensionProperties *exts = calloc(next, sizeof(*exts));
    CHECK(vkEnumerateDeviceExtensionProperties(pd, NULL, &next, exts));
    bool have_cons = false;
    for (uint32_t i = 0; i < next; i++)
        if (!strcmp(exts[i].extensionName, "VK_EXT_conservative_rasterization"))
            have_cons = true;
    free(exts);
    if (!have_cons) {
        printf("SKIP: VK_EXT_conservative_rasterization not advertised\n");
        return 3;
    }

    VkPhysicalDeviceConservativeRasterizationPropertiesEXT cons_props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONSERVATIVE_RASTERIZATION_PROPERTIES_EXT,
    };
    VkPhysicalDeviceProperties2 props2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &cons_props,
    };
    vkGetPhysicalDeviceProperties2(pd, &props2);
    printf("primitiveOverestimationSize=%f\n", cons_props.primitiveOverestimationSize);

    float prio = 0;
    VkDeviceQueueCreateInfo qi = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio,
    };
    const char *dexts[] = { "VK_EXT_conservative_rasterization" };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
        .enabledExtensionCount = 1, .ppEnabledExtensionNames = dexts,
    };
    VkDevice dev;
    CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
    VkQueue q;
    vkGetDeviceQueue(dev, 0, 0, &q);

    VkPipelineLayout playout;
    {
        VkPipelineLayoutCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        CHECK(vkCreatePipelineLayout(dev, &ci, NULL, &playout));
    }

    VkRenderPass rp;
    {
        VkAttachmentDescription att = {
            .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_GENERAL,
        };
        VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkSubpassDescription sub = {
            .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
            .colorAttachmentCount = 1, .pColorAttachments = &cref,
        };
        VkRenderPassCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &att,
            .subpassCount = 1, .pSubpasses = &sub,
        };
        CHECK(vkCreateRenderPass(dev, &ci, NULL, &rp));
    }

    VkImage image;
    {
        VkImageCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        CHECK(vkCreateImage(dev, &ci, NULL, &image));
        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(dev, image, &mr);
        uint32_t mt = find_memtype(pd, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                     .allocationSize = mr.size, .memoryTypeIndex = mt };
        VkDeviceMemory mem;
        CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
        CHECK(vkBindImageMemory(dev, image, mem, 0));
    }
    VkImageView view;
    {
        VkImageViewCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        CHECK(vkCreateImageView(dev, &ci, NULL, &view));
    }
    VkFramebuffer fb;
    {
        VkFramebufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp,
            .attachmentCount = 1, .pAttachments = &view, .width = W, .height = H,
            .layers = 1,
        };
        CHECK(vkCreateFramebuffer(dev, &ci, NULL, &fb));
    }

    VkBuffer readback;
    VkDeviceMemory readback_mem;
    void *readback_map;
    {
        VkBufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = W * H * 4,
            .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        CHECK(vkCreateBuffer(dev, &ci, NULL, &readback));
        VkMemoryRequirements mr;
        vkGetBufferMemoryRequirements(dev, readback, &mr);
        uint32_t mt = find_memtype(pd, mr.memoryTypeBits,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                     .allocationSize = mr.size, .memoryTypeIndex = mt };
        CHECK(vkAllocateMemory(dev, &mai, NULL, &readback_mem));
        CHECK(vkBindBufferMemory(dev, readback, readback_mem, 0));
        CHECK(vkMapMemory(dev, readback_mem, 0, mr.size, 0, &readback_map));
    }

    VkShaderModule vs = make_mod(dev, vk_cons_vs_spv, vk_cons_vs_spv_len);
    VkShaderModule fs = make_mod(dev, vk_cons_fs_spv, vk_cons_fs_spv_len);

    VkCommandPool pool;
    {
        VkCommandPoolCreateInfo pci = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0,
        };
        CHECK(vkCreateCommandPool(dev, &pci, NULL, &pool));
    }

    const struct { const char *name; VkConservativeRasterizationModeEXT mode; float over; } cases[] = {
        { "normal", VK_CONSERVATIVE_RASTERIZATION_MODE_DISABLED_EXT, 0.0f },
        { "overestimate-1.0", VK_CONSERVATIVE_RASTERIZATION_MODE_OVERESTIMATE_EXT, 1.0f },
        { "underestimate-1.0", VK_CONSERVATIVE_RASTERIZATION_MODE_UNDERESTIMATE_EXT, 1.0f },
    };
    int counts[3] = {0};
    int failures = 0;
    for (unsigned tc = 0; tc < 3; tc++) {
        VkPipelineRasterizationConservativeStateCreateInfoEXT cons = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_CONSERVATIVE_STATE_CREATE_INFO_EXT,
            .conservativeRasterizationMode = cases[tc].mode,
            .extraPrimitiveOverestimationSize = cases[tc].over,
        };
        VkShaderModule mods[2] = { vs, fs };
        VkPipelineShaderStageCreateInfo stages[] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = mods[0], .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = mods[1], .pName = "main" },
        };
        VkPipelineInputAssemblyStateCreateInfo ia = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        };
        VkViewport vp = { 0, 0, W, H, 0, 1 };
        VkRect2D sc = { {0, 0}, { W, H } };
        VkPipelineViewportStateCreateInfo vps = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rs = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .pNext = &cons,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineMultisampleStateCreateInfo ms = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
        };
        VkPipelineColorBlendAttachmentState cbatt = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo cb = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cbatt,
        };
        VkGraphicsPipelineCreateInfo gpi = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pInputAssemblyState = &ia, .pViewportState = &vps,
            .pRasterizationState = &rs, .pMultisampleState = &ms,
            .pColorBlendState = &cb, .layout = playout, .renderPass = rp,
        };
        VkPipeline pipe;
        VkResult pr = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe);
        if (pr) {
            printf("%s: pipeline create failed: %d\n", cases[tc].name, pr);
            failures++;
            continue;
        }

        VkCommandBuffer cmd;
        VkCommandBufferAllocateInfo cai = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        CHECK(vkAllocateCommandBuffers(dev, &cai, &cmd));
        VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        CHECK(vkBeginCommandBuffer(cmd, &bi));
        VkClearValue clear = { .color = { 0, 0, 0, 1 } };
        VkRenderPassBeginInfo rpbi = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp,
            .framebuffer = fb, .renderArea = { {0, 0}, { W, H } },
            .clearValueCount = 1, .pClearValues = &clear,
        };
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
        VkBufferImageCopy bic = {
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .imageExtent = { W, H, 1 },
        };
        vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_GENERAL, readback, 1, &bic);
        CHECK(vkEndCommandBuffer(cmd));
        VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                            .commandBufferCount = 1, .pCommandBuffers = &cmd };
        CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(q));

        const unsigned char *px = readback_map;
        int white = 0;
        for (int i = 0; i < W * H; i++)
            if (px[i * 4] > 200 && px[i * 4 + 1] > 200 && px[i * 4 + 2] > 200)
                white++;
        counts[tc] = white;
        printf("%s: %d white pixels\n", cases[tc].name, white);
        vkFreeCommandBuffers(dev, pool, 1, &cmd);
        vkDestroyPipeline(dev, pipe, NULL);
    }

    /* Normal rasterization covers ~half of a 0.4x0.4 NDC triangle:
     * area fraction 0.04 of pixels.  Overestimate must exceed it;
     * underestimate must not exceed overestimate. */
    if (counts[0] == 0) {
        printf("FAIL: normal case drew nothing\n");
        failures++;
    } else if (!(counts[1] > counts[0])) {
        printf("FAIL: overestimate did not expand coverage (%d <= %d)\n",
               counts[1], counts[0]);
        failures++;
    } else if (counts[2] > counts[1]) {
        printf("FAIL: underestimate covered more than overestimate (%d > %d)\n",
               counts[2], counts[1]);
        failures++;
    }
    printf("%s\n", failures ? "CONS FAIL" : "CONS OK");
    return failures != 0;
}
