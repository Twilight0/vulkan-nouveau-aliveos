/* Test multiview mesh shaders on NVK Maxwell A via the GS
 * emulation path: a two-view renderpass (viewMask=3) with a
 * mesh-only pipeline whose shader colors by gl_ViewIndex,
 * and a task+mesh pipeline whose task shader derives its
 * payload from gl_ViewIndex (42 + view).  Layer 0 must read
 * view 0 values and layer 1 view 1 values in both cases.
 * Hand-written SPIR-V (meshview.spvasm / taskview.spvasm /
 * meshviewtask.spvasm) because system glslang segfaults on
 * mesh shaders. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <vulkan/vulkan.h>
#include "vk-mesh-fs-spv.h"
#include "vk_meshview-spv.h"
#include "vk_taskview-spv.h"
#include "vk_meshviewtask-spv.h"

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

    float prio = 0;
    VkDeviceQueueCreateInfo qi = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio,
    };
    const char *dexts[] = { "VK_EXT_mesh_shader", "VK_KHR_multiview" };
    uint32_t dext_count = 2;
    VkPhysicalDeviceMeshShaderFeaturesEXT mf = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT,
        .meshShader = VK_TRUE, .taskShader = VK_TRUE,
        .multiviewMeshShader = VK_TRUE,
    };
    VkPhysicalDeviceMultiviewFeatures mvf = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES,
        .multiview = VK_TRUE,
    };
    mvf.pNext = &mf;
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &mvf,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
        .enabledExtensionCount = dext_count, .ppEnabledExtensionNames = dexts,
    };
    VkDevice dev;
    VkResult vr = vkCreateDevice(pd, &dci, NULL, &dev);
    if (vr != VK_SUCCESS) {
        printf("device create with multiviewMeshShader failed: %d\n", vr);
        return 1;
    }
    VkQueue q;
    vkGetDeviceQueue(dev, 0, 0, &q);
    PFN_vkCmdDrawMeshTasksEXT draw_mesh =
        (PFN_vkCmdDrawMeshTasksEXT)vkGetDeviceProcAddr(dev, "vkCmdDrawMeshTasksEXT");
    PFN_vkCmdDrawMeshTasksIndirectEXT draw_mesh_indirect =
        (PFN_vkCmdDrawMeshTasksIndirectEXT)vkGetDeviceProcAddr(dev, "vkCmdDrawMeshTasksIndirectEXT");
    if (!draw_mesh || !draw_mesh_indirect) { printf("SKIP: mesh draw entrypoints missing\n"); return 3; }

    VkPipelineLayout playout;
    {
        VkPipelineLayoutCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        };
        CHECK(vkCreatePipelineLayout(dev, &ci, NULL, &playout));
    }

    VkRenderPass rp;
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
        uint32_t view_mask = 3, corr_mask = 3;
        VkRenderPassMultiviewCreateInfo mv = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO,
            .subpassCount = 1, .pViewMasks = &view_mask,
            .correlationMaskCount = 1, .pCorrelationMasks = &corr_mask,
        };
        VkRenderPassCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .pNext = &mv,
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
            .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 2,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        CHECK(vkCreateImage(dev, &ci, NULL, &image));
        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(dev, image, &mr);
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = mr.size,
            .memoryTypeIndex = find_memtype(pd, mr.memoryTypeBits,
                                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
        };
        VkDeviceMemory mem;
        CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
        CHECK(vkBindImageMemory(dev, image, mem, 0));
    }
    VkImageView view;
    {
        VkImageViewCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2 },
        };
        CHECK(vkCreateImageView(dev, &ci, NULL, &view));
    }
    VkFramebuffer fb;
    {
        VkFramebufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = rp, .attachmentCount = 1, .pAttachments = &view,
            .width = W, .height = H, .layers = 2,
        };
        CHECK(vkCreateFramebuffer(dev, &ci, NULL, &fb));
    }

    VkBuffer readback;
    void *readback_map;
    {
        VkBufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 2 * W * H * 4,
            .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        CHECK(vkCreateBuffer(dev, &ci, NULL, &readback));
        VkMemoryRequirements mr;
        vkGetBufferMemoryRequirements(dev, readback, &mr);
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = mr.size,
            .memoryTypeIndex = find_memtype(pd, mr.memoryTypeBits,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
        };
        VkDeviceMemory mem;
        CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
        CHECK(vkBindBufferMemory(dev, readback, mem, 0));
        CHECK(vkMapMemory(dev, mem, 0, mr.size, 0, &readback_map));
    }

    VkPipeline pipe;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshview_spv, vk_meshview_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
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
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkFormat cfmt = VK_FORMAT_R8G8B8A8_UNORM;
        VkPipelineRenderingCreateInfo mv = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
            .viewMask = 3,
            .colorAttachmentCount = 1, .pColorAttachmentFormats = &cfmt,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .pNext = &mv,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe);
        if (r != VK_SUCCESS) {
            printf("multiview mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    VkPipeline pipe2;
    {
        VkShaderModule task_mod = make_mod(dev, vk_taskview_spv, vk_taskview_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_meshviewtask_spv, vk_meshviewtask_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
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
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkFormat cfmt = VK_FORMAT_R8G8B8A8_UNORM;
        VkPipelineRenderingCreateInfo mv = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
            .viewMask = 3,
            .colorAttachmentCount = 1, .pColorAttachmentFormats = &cfmt,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .pNext = &mv,
            .stageCount = 3, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe2);
        if (r != VK_SUCCESS) {
            printf("multiview mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    VkBuffer indirect_buf;
    {
        VkBufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 24,
            .usage = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        CHECK(vkCreateBuffer(dev, &ci, NULL, &indirect_buf));
        VkMemoryRequirements mr;
        vkGetBufferMemoryRequirements(dev, indirect_buf, &mr);
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = mr.size,
            .memoryTypeIndex = find_memtype(pd, mr.memoryTypeBits,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
        };
        VkDeviceMemory mem;
        CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
        CHECK(vkBindBufferMemory(dev, indirect_buf, mem, 0));
        void *map;
        CHECK(vkMapMemory(dev, mem, 0, 24, 0, &map));
        uint32_t *cmds = map;
        cmds[0] = 1; cmds[1] = 1; cmds[2] = 1;
        cmds[3] = 1; cmds[4] = 1; cmds[5] = 1;
    }

    VkCommandPool pool;
    {
        VkCommandPoolCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .queueFamilyIndex = 0,
        };
        CHECK(vkCreateCommandPool(dev, &ci, NULL, &pool));
    }
    const struct { const char *name; VkPipeline pipe; bool indirect; } cases[] = {
        { "mesh-only", pipe, false },
        { "task+mesh", pipe2, false },
        { "task+mesh indirect", pipe2, true },
    };
    int failures = 0;
    for (unsigned tc = 0; tc < 3; tc++) {
        VkCommandBuffer cmd;
        {
            VkCommandBufferAllocateInfo ai = {
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                .commandBufferCount = 1,
            };
            CHECK(vkAllocateCommandBuffers(dev, &ai, &cmd));
        }
        VkCommandBufferBeginInfo bi = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        };
        CHECK(vkBeginCommandBuffer(cmd, &bi));
        VkClearValue clear = { .color = { { 0, 0, 0, 0 } } };
        VkRenderPassBeginInfo rpbi = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = rp, .framebuffer = fb,
            .renderArea = { { 0, 0 }, { W, H } },
            .clearValueCount = 1, .pClearValues = &clear,
        };
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, cases[tc].pipe);
        if (cases[tc].indirect)
            draw_mesh_indirect(cmd, indirect_buf, 0, 2, 12);
        else
            draw_mesh(cmd, 1, 1, 1);
        vkCmdEndRenderPass(cmd);
        VkBufferImageCopy copies[2] = {
            { .bufferOffset = 0, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
              .imageExtent = { W, H, 1 } },
            { .bufferOffset = W * H * 4, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 1 },
              .imageExtent = { W, H, 1 } },
        };
        vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_GENERAL,
                               readback, 2, copies);
        CHECK(vkEndCommandBuffer(cmd));
        VkSubmitInfo si = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1, .pCommandBuffers = &cmd,
        };
        CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(q));
        vkFreeCommandBuffers(dev, pool, 1, &cmd);

        const unsigned char *px = readback_map;
        for (int layer = 0; layer < 2; layer++) {
            const unsigned char *lp = px + layer * W * H * 4;
            uint32_t covered = 0;
            for (int i = 0; i < W * H; i++)
                if (lp[i * 4 + 3] == 255)
                    covered++;
            const unsigned char *centroid = lp + (106 * W + 106) * 4;
            printf("%s layer %d: centroid RGBA=%d,%d,%d,%d covered=%u\n",
                   cases[tc].name, layer,
                   centroid[0], centroid[1], centroid[2], centroid[3], covered);
            int ok = centroid[3] == 255 && covered > 1000 &&
                     centroid[0] == layer * 255;
            printf("  -> %s\n", ok ? "OK" : "FAIL");
            failures += !ok;
        }
    }
    printf(failures ? "MESHVIEW FAIL\n" : "MESHVIEW OK\n");
    return failures != 0;
}
