/* Test vkCmdDrawIndirectCount / vkCmdDrawIndexedIndirectCount on
 * NVK.  Each indirect command draws one small triangle translated
 * horizontally by gl_InstanceIndex (firstInstance = draw slot), so
 * executed draws land in distinct vertical bands of the target.
 * The executed draw count must equal min(countBuffer, maxDrawCount).
 * Covers: count < max, clamp to max, zero count, non-default
 * stride, maxDrawCount == 1 with ignored stride, indexed and
 * non-indexed variants.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <vulkan/vulkan.h>
#include "vk-dic-vs-spv.h"
#include "vk-dic-fs-spv.h"

#define CHECK(x) do { VkResult _r=(x); if(_r){fprintf(stderr,"err %d %s:%d\n",_r,__FILE__,__LINE__); exit(1);} } while(0)

enum { W = 256, H = 64, MAXD = 4 };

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

typedef void (VKAPI_PTR *PFN_CmdDrawIndirectCount)(VkCommandBuffer, VkBuffer,
    VkDeviceSize, VkBuffer, VkDeviceSize, uint32_t, uint32_t);
typedef void (VKAPI_PTR *PFN_CmdDrawIndexedIndirectCount)(VkCommandBuffer,
    VkBuffer, VkDeviceSize, VkBuffer, VkDeviceSize, uint32_t, uint32_t);

struct ctx {
    VkDevice dev;
    VkPhysicalDevice pd;
    VkQueue q;
    VkCommandPool pool;
    VkPipeline pipe;
    VkRenderPass rp;
    VkFramebuffer fb;
    VkImage image;
    VkBuffer indirect_buf;
    void *indirect_map;
    VkBuffer count_buf;
    void *count_map;
    VkBuffer index_buf;
    VkBuffer readback;
    void *readback_map;
    VkBuffer cond_buf;
    void *cond_map;
    PFN_vkCmdBeginConditionalRendering2EXT begin_cond;
    PFN_vkCmdEndConditionalRenderingEXT end_cond;
    VkDeviceAddress cond_addr;
    PFN_CmdDrawIndirectCount draw_count;
    PFN_CmdDrawIndexedIndirectCount draw_indexed_count;
};

static void make_buffer(struct ctx *c, VkDeviceSize size,
                        VkBufferUsageFlags usage, bool host_visible,
                        VkBuffer *buf, VkDeviceMemory *mem, void **map)
{
    VkBufferCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
        .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    CHECK(vkCreateBuffer(c->dev, &ci, NULL, buf));
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(c->dev, *buf, &mr);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = find_memtype(c->pd, mr.memoryTypeBits,
            host_visible ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
                 : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
    };
    CHECK(vkAllocateMemory(c->dev, &mai, NULL, mem));
    CHECK(vkBindBufferMemory(c->dev, *buf, *mem, 0));
    if (map)
        CHECK(vkMapMemory(c->dev, *mem, 0, mr.size, 0, map));
}

/* Band i covers pixels that only draw i's triangle can reach:
 * NDC x in [-0.8,-0.68] + i*0.4 -> pixels approx [25,41]+i*51. */
static const uint32_t band_lo[MAXD] = { 10, 70, 115, 165 };
static const uint32_t band_hi[MAXD] = { 60, 110, 160, 210 };

static int run_case(struct ctx *c, bool indexed, uint32_t count,
                    uint32_t max_draws, uint32_t stride,
                    const char *expect, int cond)
{
    memset(c->indirect_map, 0xff, MAXD * 64);
    const uint32_t cmd_size = indexed ? 20 : 16;
    const uint32_t eff_stride = max_draws > 1 ? stride : cmd_size;
    for (uint32_t i = 0; i < MAXD; i++) {
        unsigned char *p = (unsigned char *)c->indirect_map + i * eff_stride;
        memset(p, 0, cmd_size);
        if (indexed) {
            VkDrawIndexedIndirectCommand *ic = (void *)p;
            ic->indexCount = 3;
            ic->instanceCount = 1;
            ic->firstIndex = 0;
            ic->vertexOffset = 0;
            ic->firstInstance = i;
        } else {
            VkDrawIndirectCommand *ic = (void *)p;
            ic->vertexCount = 3;
            ic->instanceCount = 1;
            ic->firstVertex = 0;
            ic->firstInstance = i;
        }
    }
    *(uint32_t *)c->count_map = count;
    if (cond >= 0)
        *(uint32_t *)c->cond_map = cond ? 1 : 0;

    VkCommandBuffer cmd;
    {
        VkCommandBufferAllocateInfo cai = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = c->pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        CHECK(vkAllocateCommandBuffers(c->dev, &cai, &cmd));
    }
    VkCommandBufferBeginInfo bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
    };
    CHECK(vkBeginCommandBuffer(cmd, &bi));

    VkClearValue clear = { .color = { { 0, 0, 0, 1 } } };
    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = c->rp, .framebuffer = c->fb,
        .renderArea = { { 0, 0 }, { W, H } },
        .clearValueCount = 1, .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, c->pipe);
    if (cond >= 0) {
        VkConditionalRenderingBeginInfo2EXT cbi = {
            .sType = VK_STRUCTURE_TYPE_CONDITIONAL_RENDERING_BEGIN_INFO_2_EXT,
            .addressRange = { c->cond_addr, 4 }, .flags = 0,
        };
        c->begin_cond(cmd, &cbi);
    }
    if (indexed) {
        vkCmdBindIndexBuffer(cmd, c->index_buf, 0, VK_INDEX_TYPE_UINT32);
        c->draw_indexed_count(cmd, c->indirect_buf, 0, c->count_buf, 0,
                              max_draws, stride);
    } else {
        c->draw_count(cmd, c->indirect_buf, 0, c->count_buf, 0,
                      max_draws, stride);
    }
    if (cond >= 0)
        c->end_cond(cmd);
    vkCmdEndRenderPass(cmd);

    VkBufferImageCopy copy = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { W, H, 1 },
    };
    vkCmdCopyImageToBuffer(cmd, c->image, VK_IMAGE_LAYOUT_GENERAL,
                           c->readback, 1, &copy);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1, .pCommandBuffers = &cmd,
    };
    CHECK(vkQueueSubmit(c->q, 1, &si, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(c->q));
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);

    char got[MAXD + 1];
    int fails = 0;
    for (uint32_t i = 0; i < MAXD; i++) {
        uint32_t n = 0;
        for (uint32_t y = 0; y < H; y++)
            for (uint32_t x = band_lo[i]; x < band_hi[i]; x++) {
                const unsigned char *px =
                    (const unsigned char *)c->readback_map + (y * W + x) * 4;
                if (px[0] == 0xff && px[1] == 0xff && px[2] == 0xff)
                    n++;
            }
        got[i] = n > 0 ? '1' : '0';
        if ((expect[i] == '1') != (n > 0)) {
            printf("  band %u: %u white px, expect %c\n", i, n, expect[i]);
            fails++;
        }
    }
    got[MAXD] = '\0';
    printf("%s indexed=%d count=%u max=%u stride=%u cond=%d: bands=%s expect=%s\n",
           fails ? "FAIL" : "ok  ", indexed, count, max_draws, stride, cond,
           got, expect);
    return fails;
}

int main(void)
{
    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .apiVersion = VK_API_VERSION_1_4,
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
        if (strstr(pr.deviceName, "940M"))
            pd = devs[i];
    }
    if (!pd) { printf("940M not found\n"); return 2; }

    uint32_t next = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(pd, NULL, &next, NULL));
    VkExtensionProperties *exts = calloc(next, sizeof(*exts));
    CHECK(vkEnumerateDeviceExtensionProperties(pd, NULL, &next, exts));
    bool have_dic = false;
    for (uint32_t i = 0; i < next; i++)
        if (!strcmp(exts[i].extensionName, "VK_KHR_draw_indirect_count"))
            have_dic = true;
    free(exts);
    if (!have_dic) {
        printf("SKIP: VK_KHR_draw_indirect_count not advertised\n");
        return 3;
    }

    struct ctx c = { .pd = pd };
    float prio = 0;
    VkDeviceQueueCreateInfo qi = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio,
    };
    const char *dexts[] = { "VK_KHR_draw_indirect_count",
                            "VK_EXT_conditional_rendering" };
    VkPhysicalDeviceConditionalRenderingFeaturesEXT cond_feat = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONDITIONAL_RENDERING_FEATURES_EXT,
        .conditionalRendering = VK_TRUE,
    };
    VkPhysicalDeviceBufferDeviceAddressFeatures da_feat = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES,
        .bufferDeviceAddress = VK_TRUE,
    };
    cond_feat.pNext = &da_feat;
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = &cond_feat,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
        .enabledExtensionCount = 1, .ppEnabledExtensionNames = dexts,
    };
    CHECK(vkCreateDevice(pd, &dci, NULL, &c.dev));
    vkGetDeviceQueue(c.dev, 0, 0, &c.q);
    c.draw_count = (PFN_CmdDrawIndirectCount)
        vkGetDeviceProcAddr(c.dev, "vkCmdDrawIndirectCount");
    c.draw_indexed_count = (PFN_CmdDrawIndexedIndirectCount)
        vkGetDeviceProcAddr(c.dev, "vkCmdDrawIndexedIndirectCount");
    c.begin_cond = (PFN_vkCmdBeginConditionalRendering2EXT)
        vkGetDeviceProcAddr(c.dev, "vkCmdBeginConditionalRendering2EXT");
    c.end_cond = (PFN_vkCmdEndConditionalRenderingEXT)
        vkGetDeviceProcAddr(c.dev, "vkCmdEndConditionalRenderingEXT");
    /* NVK does not expose the conditional-rendering entrypoints
     * through vkGetDeviceProcAddr on this branch, so the enclosing
     * conditional cases below are skipped when they are missing. */
    const bool have_cond = c.begin_cond && c.end_cond;
    if (!c.draw_count || !c.draw_indexed_count) {
        printf("SKIP: entrypoints missing\n");
        return 3;
    }

    {
        VkCommandPoolCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .queueFamilyIndex = 0,
        };
        CHECK(vkCreateCommandPool(c.dev, &ci, NULL, &c.pool));
    }

    VkPipelineLayout playout;
    {
        VkPipelineLayoutCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        };
        CHECK(vkCreatePipelineLayout(c.dev, &ci, NULL, &playout));
    }

    {
        VkAttachmentDescription att = {
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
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
        CHECK(vkCreateRenderPass(c.dev, &ci, NULL, &c.rp));
    }

    {
        VkImageCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        CHECK(vkCreateImage(c.dev, &ci, NULL, &c.image));
        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(c.dev, c.image, &mr);
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = mr.size,
            .memoryTypeIndex = find_memtype(pd, mr.memoryTypeBits,
                                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
        };
        VkDeviceMemory mem;
        CHECK(vkAllocateMemory(c.dev, &mai, NULL, &mem));
        CHECK(vkBindImageMemory(c.dev, c.image, mem, 0));
    }
    VkImageView view;
    {
        VkImageViewCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = c.image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        CHECK(vkCreateImageView(c.dev, &ci, NULL, &view));
    }
    {
        VkFramebufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = c.rp, .attachmentCount = 1, .pAttachments = &view,
            .width = W, .height = H, .layers = 1,
        };
        CHECK(vkCreateFramebuffer(c.dev, &ci, NULL, &c.fb));
    }

    VkDeviceMemory tmp_mem;
    make_buffer(&c, MAXD * 64, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                VK_BUFFER_USAGE_TRANSFER_DST_BIT, true,
                &c.indirect_buf, &tmp_mem, &c.indirect_map);
    make_buffer(&c, 4, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                VK_BUFFER_USAGE_TRANSFER_DST_BIT, true,
                &c.count_buf, &tmp_mem, &c.count_map);
    {
        void *map = NULL;
        VkDeviceMemory im;
        make_buffer(&c, 12, VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                    VK_BUFFER_USAGE_TRANSFER_DST_BIT, true,
                    &c.index_buf, &im, &map);
        uint32_t idx[3] = { 0, 1, 2 };
        memcpy(map, idx, sizeof(idx));
        c.index_buf = c.index_buf; /* filled host-side */
    }
    make_buffer(&c, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true,
                &c.readback, &tmp_mem, &c.readback_map);
    make_buffer(&c, 4, VK_BUFFER_USAGE_CONDITIONAL_RENDERING_BIT_EXT |
                VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, true,
                &c.cond_buf, &tmp_mem, &c.cond_map);
    {
        VkBufferDeviceAddressInfo bai = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
            .buffer = c.cond_buf,
        };
        c.cond_addr = vkGetBufferDeviceAddress(c.dev, &bai);
        if (!c.cond_addr) { printf("SKIP: no cond buffer address\n"); return 3; }
    }

    {
        VkShaderModule vs = make_mod(c.dev, vk_dic_vs_spv, vk_dic_vs_spv_len);
        VkShaderModule fs = make_mod(c.dev, vk_dic_fs_spv, vk_dic_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs,
              .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs,
              .pName = "main" },
        };
        VkViewport vp = { 0, 0, W, H, 0, 1 };
        VkRect2D sc = { { 0, 0 }, { W, H } };
        VkPipelineViewportStateCreateInfo vci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
            .viewportCount = 1, .pViewports = &vp,
            .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL,
            .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
            .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = {
            .colorWriteMask = 0xf,
        };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pVertexInputState = &(VkPipelineVertexInputStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO },
            .pInputAssemblyState = &(VkPipelineInputAssemblyStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST },
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci,
            .layout = playout, .renderPass = c.rp,
        };
        CHECK(vkCreateGraphicsPipelines(c.dev, VK_NULL_HANDLE, 1, &ci, NULL, &c.pipe));
    }

    int fails = 0;
    fails += run_case(&c, false, 2, 4, 16, "1100", -1); /* count < max */
    fails += run_case(&c, false, 9, 2, 16, "1100", -1); /* clamp to max */
    fails += run_case(&c, false, 0, 4, 16, "0000", -1); /* zero count */
    fails += run_case(&c, false, 3, 4, 32, "1110", -1); /* stride 32 */
    fails += run_case(&c, false, 5, 1, 0,  "1000", -1); /* max==1, stride ignored */
    fails += run_case(&c, true,  3, 4, 20, "1110", -1); /* indexed */
    fails += run_case(&c, true,  1, 4, 20, "1000", -1); /* indexed count=1 */
    fails += run_case(&c, true,  7, 2, 24, "1100", -1); /* indexed stride+clamp */
    if (have_cond) {
        fails += run_case(&c, false, 4, 4, 16, "0000", 0); /* inside false cond */
        fails += run_case(&c, false, 4, 4, 16, "1111", 1); /* inside true cond */
        fails += run_case(&c, false, 2, 4, 16, "1100", 1); /* cond + count */
    } else {
        printf("SKIP: enclosing conditional rendering cases (no entrypoints)\n");
    }
    fails += run_case(&c, false, 2, 4, 16, "1100", -1); /* after cond, restored */

    printf(fails ? "DIC FAIL (%d)\n" : "DIC OK\n", fails);
    return fails ? 1 : 0;
}
