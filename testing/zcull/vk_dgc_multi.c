/* Test VK_EXT_device_generated_commands DRAW_COUNT token
 * (deviceGeneratedCommandsMultiDrawIndirectCount) on NVK:
 * one sequence whose preprocess entry commands N indirect draws.
 * The VS shifts the triangle by gl_InstanceIndex (= firstInstance
 * from each draw struct, set to the draw slot here) and the FS
 * encodes the instance index in red, so readback tells exactly
 * how many of the generated draws executed:
 *   count=3: left strip = instance 1, rest = instance 2
 *   count=1: everywhere covered = instance 0 (red 0)
 *   count=0: nothing drawn (alpha stays at clear 0)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <vulkan/vulkan.h>
#include "vk-dgc-vs-spv.h"
#include "vk-dgc-fs-spv.h"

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

static VkDeviceMemory alloc_mem(VkDevice dev, VkBuffer buf, uint32_t type_bits)
{
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(dev, buf, &mr);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size, .memoryTypeIndex = (uint32_t)__builtin_ctz(type_bits),
    };
    VkDeviceMemory mem;
    CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
    return mem;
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

static VkDeviceAddress buffer_addr(VkDevice dev, VkBuffer buf)
{
    VkBufferDeviceAddressInfo bai = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = buf,
    };
    return vkGetBufferDeviceAddress(dev, &bai);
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

    VkPhysicalDeviceFeatures2 feats = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
    VkPhysicalDeviceDeviceGeneratedCommandsFeaturesEXT dgc_feats = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEVICE_GENERATED_COMMANDS_FEATURES_EXT,
    };
    VkPhysicalDeviceDeviceGeneratedCommandsPropertiesEXT dgc_props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEVICE_GENERATED_COMMANDS_PROPERTIES_EXT,
    };
    VkPhysicalDeviceProperties2 props2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &dgc_props,
    };
    feats.pNext = &dgc_feats;
    vkGetPhysicalDeviceFeatures2(pd, &feats);
    vkGetPhysicalDeviceProperties2(pd, &props2);
    printf("deviceGeneratedCommands=%u multiDrawIndirectCount=%u\n",
           dgc_feats.deviceGeneratedCommands,
           dgc_props.deviceGeneratedCommandsMultiDrawIndirectCount);

    const char *dexts[] = {
        "VK_EXT_device_generated_commands",
        "VK_KHR_buffer_device_address",
    };
    float prio = 0;
    VkDeviceQueueCreateInfo qi = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio,
    };
    VkPhysicalDeviceFeatures dev_feats = { 0 };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pEnabledFeatures = &dev_feats,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
        .enabledExtensionCount = 2, .ppEnabledExtensionNames = dexts,
    };
    VkDevice dev;
    CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
    VkQueue q;
    vkGetDeviceQueue(dev, 0, 0, &q);

    PFN_vkGetGeneratedCommandsMemoryRequirementsEXT get_mem_req =
        (PFN_vkGetGeneratedCommandsMemoryRequirementsEXT)
            vkGetDeviceProcAddr(dev, "vkGetGeneratedCommandsMemoryRequirementsEXT");
    PFN_vkCmdExecuteGeneratedCommandsEXT exec_cmds =
        (PFN_vkCmdExecuteGeneratedCommandsEXT)
            vkGetDeviceProcAddr(dev, "vkCmdExecuteGeneratedCommandsEXT");
    PFN_vkCreateIndirectCommandsLayoutEXT create_layout =
        (PFN_vkCreateIndirectCommandsLayoutEXT)
            vkGetDeviceProcAddr(dev, "vkCreateIndirectCommandsLayoutEXT");
    if (!get_mem_req || !exec_cmds || !create_layout) { printf("DGC entry points missing\n"); return 3; }

    /* Pipeline layout (empty) and pipeline. */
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

    VkPipeline pipe;
    {
        VkShaderModule vs = make_mod(dev, vk_dgc_vs_spv, vk_dgc_vs_spv_len);
        VkShaderModule fs = make_mod(dev, vk_dgc_fs_spv, vk_dgc_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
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
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe));
    }

    /* Execution set holding our pipeline at index 0. */
    VkIndirectExecutionSetEXT ies;
    {
        PFN_vkCreateIndirectExecutionSetEXT create_ies =
            (PFN_vkCreateIndirectExecutionSetEXT)
                vkGetDeviceProcAddr(dev, "vkCreateIndirectExecutionSetEXT");
        VkIndirectExecutionSetPipelineInfoEXT pinfo = {
            .sType = VK_STRUCTURE_TYPE_INDIRECT_EXECUTION_SET_PIPELINE_INFO_EXT,
            .initialPipeline = pipe,
            .maxPipelineCount = 1,
        };
        VkIndirectExecutionSetCreateInfoEXT ci = {
            .sType = VK_STRUCTURE_TYPE_INDIRECT_EXECUTION_SET_CREATE_INFO_EXT,
            .type = VK_INDIRECT_EXECUTION_SET_INFO_TYPE_PIPELINES_EXT,
            .info = { .pPipelineInfo = &pinfo },
        };
        CHECK(create_ies(dev, &ci, NULL, &ies));

        PFN_vkUpdateIndirectExecutionSetPipelineEXT update_ies =
            (PFN_vkUpdateIndirectExecutionSetPipelineEXT)
                vkGetDeviceProcAddr(dev, "vkUpdateIndirectExecutionSetPipelineEXT");
        VkWriteIndirectExecutionSetPipelineEXT wp = {
            .sType = VK_STRUCTURE_TYPE_WRITE_INDIRECT_EXECUTION_SET_PIPELINE_EXT,
            .index = 0,
            .pipeline = pipe,
        };
        update_ies(dev, ies, 1, &wp);
    }

    /* Color image + framebuffer. */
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
        VkPhysicalDeviceMemoryProperties mp;
        vkGetPhysicalDeviceMemoryProperties(pd, &mp);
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

    /* Host-visible buffers: draws, indirect (preprocess input),
     * sequence count, and readback. */
    VkBuffer draws_buf, indirect_buf, seqcount_buf, readback_buf;
    VkDeviceMemory draws_mem, indirect_mem, seqcount_mem, readback_mem;
    void *draws_map, *indirect_map;
    {
        struct { VkBuffer *buf; VkDeviceMemory *mem; uint32_t *map; VkDeviceSize size; } bufs[] = {
            { &draws_buf, &draws_mem, NULL, 4 * sizeof(VkDrawIndirectCommand) },
            { &indirect_buf, &indirect_mem, NULL, 32 },
            { &seqcount_buf, &seqcount_mem, NULL, sizeof(uint32_t) },
        };
        for (unsigned i = 0; i < 3; i++) {
            VkBufferCreateInfo ci = {
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .size = bufs[i].size,
                .usage = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            };
            CHECK(vkCreateBuffer(dev, &ci, NULL, bufs[i].buf));
            VkMemoryRequirements mr;
            vkGetBufferMemoryRequirements(dev, *bufs[i].buf, &mr);
            uint32_t mt = find_memtype(pd, mr.memoryTypeBits,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                         .allocationSize = mr.size, .memoryTypeIndex = mt };
            CHECK(vkAllocateMemory(dev, &mai, NULL, bufs[i].mem));
            CHECK(vkBindBufferMemory(dev, *bufs[i].buf, *bufs[i].mem, 0));
        }
        VkBufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = W * H * 4,
            .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        CHECK(vkCreateBuffer(dev, &ci, NULL, &readback_buf));
        VkMemoryRequirements mr;
        vkGetBufferMemoryRequirements(dev, readback_buf, &mr);
        uint32_t mt = find_memtype(pd, mr.memoryTypeBits,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                     .allocationSize = mr.size, .memoryTypeIndex = mt };
        CHECK(vkAllocateMemory(dev, &mai, NULL, &readback_mem));
        CHECK(vkBindBufferMemory(dev, readback_buf, readback_mem, 0));

        CHECK(vkMapMemory(dev, draws_mem, 0, VK_WHOLE_SIZE, 0, &draws_map));
        VkDrawIndirectCommand *draws = draws_map;
        for (int i = 0; i < 4; i++)
            draws[i] = (VkDrawIndirectCommand) { 3, 1, 0, (uint32_t)i };
        CHECK(vkMapMemory(dev, indirect_mem, 0, VK_WHOLE_SIZE, 0, &indirect_map));
        ((uint32_t *)indirect_map)[0] = 0; /* execution set index */
        void *seq_map;
        CHECK(vkMapMemory(dev, seqcount_mem, 0, VK_WHOLE_SIZE, 0, &seq_map));
        *(uint32_t *)seq_map = 1;
        vkUnmapMemory(dev, seqcount_mem);
    }

    /* Indirect commands layout: one DRAW_COUNT token at offset 0. */
    VkIndirectCommandsLayoutEXT layout;
    {
        VkIndirectCommandsExecutionSetTokenEXT eset = {
            .type = VK_INDIRECT_EXECUTION_SET_INFO_TYPE_PIPELINES_EXT,
            .shaderStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        };
        VkIndirectCommandsLayoutTokenEXT toks[2] = {
            {
                .sType = VK_STRUCTURE_TYPE_INDIRECT_COMMANDS_LAYOUT_TOKEN_EXT,
                .type = VK_INDIRECT_COMMANDS_TOKEN_TYPE_EXECUTION_SET_EXT,
                .data = { .pExecutionSet = &eset },
                .offset = 0,
            },
            {
                .sType = VK_STRUCTURE_TYPE_INDIRECT_COMMANDS_LAYOUT_TOKEN_EXT,
                .type = VK_INDIRECT_COMMANDS_TOKEN_TYPE_DRAW_COUNT_EXT,
                .offset = 16,
            },
        };
        VkIndirectCommandsLayoutCreateInfoEXT ci = {
            .sType = VK_STRUCTURE_TYPE_INDIRECT_COMMANDS_LAYOUT_CREATE_INFO_EXT,
            .flags = 0,
            .shaderStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            .indirectStride = 32,
            .pipelineLayout = playout,
            .tokenCount = 2, .pTokens = toks,
        };
        CHECK(create_layout(dev, &ci, NULL, &layout));
    }

    /* Preprocess buffer sized from driver requirements. */
    VkDeviceSize preprocess_size = 0;
    VkBuffer preprocess_buf;
    VkDeviceMemory preprocess_mem;
    {
        VkGeneratedCommandsMemoryRequirementsInfoEXT info = {
            .sType = VK_STRUCTURE_TYPE_GENERATED_COMMANDS_MEMORY_REQUIREMENTS_INFO_EXT,
            .indirectExecutionSet = ies,
            .indirectCommandsLayout = layout,
            .maxSequenceCount = 1,
            .maxDrawCount = 4,
        };
        VkMemoryRequirements2 mr2 = { .sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2 };
        get_mem_req(dev, &info, &mr2);
        VkBufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = mr2.memoryRequirements.size,
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        CHECK(vkCreateBuffer(dev, &ci, NULL, &preprocess_buf));
        {
            uint32_t mt = find_memtype(pd, mr2.memoryRequirements.memoryTypeBits,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                         .allocationSize = mr2.memoryRequirements.size,
                                         .memoryTypeIndex = mt };
            CHECK(vkAllocateMemory(dev, &mai, NULL, &preprocess_mem));
        }
        CHECK(vkBindBufferMemory(dev, preprocess_buf, preprocess_mem, 0));
        preprocess_size = mr2.memoryRequirements.size;
        printf("preprocess size=%" PRIu64 "\n", (uint64_t)preprocess_size);
    }

    VkCommandPool pool;
    {
        VkCommandPoolCreateInfo pci = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0,
        };
        CHECK(vkCreateCommandPool(dev, &pci, NULL, &pool));
    }

    VkDeviceAddress indirect_addr = buffer_addr(dev, indirect_buf);
    VkDeviceAddress preprocess_addr = buffer_addr(dev, preprocess_buf);
    VkDeviceAddress seqcount_addr = buffer_addr(dev, seqcount_buf);

    int failures = 0;
    const struct { uint32_t count; const char *name; } cases[] = {
        { 3, "count=3" }, { 1, "count=1" }, { 0, "count=0" },
    };
    for (unsigned tc = 0; tc < 3; tc++) {
        VkDrawIndirectCountIndirectCommandEXT *seq =
            (VkDrawIndirectCountIndirectCommandEXT *)((char *)indirect_map + 16);
        *seq = (VkDrawIndirectCountIndirectCommandEXT) {
            .bufferAddress = buffer_addr(dev, draws_buf),
            .stride = sizeof(VkDrawIndirectCommand),
            .commandCount = cases[tc].count,
        };

        VkCommandBuffer cmd;
        VkCommandBufferAllocateInfo cai = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        CHECK(vkAllocateCommandBuffers(dev, &cai, &cmd));
        VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        CHECK(vkBeginCommandBuffer(cmd, &bi));
        VkClearValue clear = { .color = { { 0, 0, 0, 0 } } };
        VkRenderPassBeginInfo rpbi = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp,
            .framebuffer = fb, .renderArea = { {0, 0}, { W, H } },
            .clearValueCount = 1, .pClearValues = &clear,
        };
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        VkGeneratedCommandsInfoEXT info = {
            .sType = VK_STRUCTURE_TYPE_GENERATED_COMMANDS_INFO_EXT,
            .shaderStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            .indirectExecutionSet = ies,
            .indirectCommandsLayout = layout,
            .indirectAddress = indirect_addr,
            .indirectAddressSize = 32,
            .preprocessAddress = preprocess_addr,
            .preprocessSize = preprocess_size,
            .maxSequenceCount = 1,
            .sequenceCountAddress = seqcount_addr,
            .maxDrawCount = 4,
        };
        exec_cmds(cmd, VK_FALSE, &info);
        vkCmdEndRenderPass(cmd);
        VkBufferImageCopy bic = {
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .imageExtent = { W, H, 1 },
        };
        vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_GENERAL, readback_buf, 1, &bic);
        CHECK(vkEndCommandBuffer(cmd));
        VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                            .commandBufferCount = 1, .pCommandBuffers = &cmd };
        CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(q));
        {
            void *pp;
            CHECK(vkMapMemory(dev, preprocess_mem, 0, 256, 0, &pp));
            const uint32_t *dw = pp;
            printf("preprocess[0..64]:");
            for (int i = 0; i < 64; i++) printf(" %08x", dw[i]);
            printf("\n");
            vkUnmapMemory(dev, preprocess_mem);
        }
        vkFreeCommandBuffers(dev, pool, 1, &cmd);

        void *bp;
        CHECK(vkMapMemory(dev, readback_mem, 0, VK_WHOLE_SIZE, 0, &bp));
        const unsigned char *px = bp;
        #define PX(x, y) (px + ((y) * W + (x)) * 4)
        const unsigned char *left = PX(W / 10, H / 2);
        const unsigned char *mid = PX(W / 2, H / 2);
        const unsigned char *right = PX(W - W / 10, H / 2);
        printf("%s: left R=%d A=%d | mid R=%d A=%d | right R=%d A=%d\n",
               cases[tc].name, left[0], left[3], mid[0], mid[3], right[0], right[3]);
        int ok;
        if (cases[tc].count == 3)
            /* draws 0,1,2 execute (firstInstance = draw slot):
             * left is last covered by instance 1 (R~102), mid/right
             * by instance 2 (R~204) */
            ok = left[3] == 255 && left[0] > 80 && left[0] < 130 &&
                 mid[0] > 180 && right[0] > 180;
        else if (cases[tc].count == 1)
            /* only draw 0 executes: instance 0 everywhere covered */
            ok = left[3] == 255 && left[0] == 0 && mid[0] == 0 && right[0] == 0;
        else
            ok = left[3] == 0 && mid[3] == 0 && right[3] == 0;
        printf("  -> %s\n", ok ? "OK" : "FAIL");
        if (!ok) failures++;
        vkUnmapMemory(dev, readback_mem);
    }

    /* Indexed variant: DRAW_INDEXED_COUNT token, count=2.  Draws 0,1
     * execute (firstInstance = draw slot), so every sampled point is
     * last covered by instance 1 (R~102). */
    {
        VkBuffer idraws_buf, iindex_buf, ipreprocess_buf;
        VkDeviceMemory idraws_mem, iindex_mem, ipreprocess_mem;
        void *idraws_map, *iindex_map;
        {
            VkBufferCreateInfo ci = {
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .size = 4 * sizeof(VkDrawIndexedIndirectCommand),
                .usage = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            };
            CHECK(vkCreateBuffer(dev, &ci, NULL, &idraws_buf));
            VkMemoryRequirements mr;
            vkGetBufferMemoryRequirements(dev, idraws_buf, &mr);
            uint32_t mt = find_memtype(pd, mr.memoryTypeBits,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            VkMemoryAllocateInfo mai = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                .allocationSize = mr.size, .memoryTypeIndex = mt };
            CHECK(vkAllocateMemory(dev, &mai, NULL, &idraws_mem));
            CHECK(vkBindBufferMemory(dev, idraws_buf, idraws_mem, 0));
            CHECK(vkMapMemory(dev, idraws_mem, 0, VK_WHOLE_SIZE, 0, &idraws_map));
            VkDrawIndexedIndirectCommand *idraws = idraws_map;
            for (int i = 0; i < 4; i++)
                idraws[i] = (VkDrawIndexedIndirectCommand) { 3, 1, 0, 0, (uint32_t)i };
        }
        {
            VkBufferCreateInfo ci = {
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .size = 3 * sizeof(uint32_t),
                .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                         VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            };
            CHECK(vkCreateBuffer(dev, &ci, NULL, &iindex_buf));
            VkMemoryRequirements mr;
            vkGetBufferMemoryRequirements(dev, iindex_buf, &mr);
            uint32_t mt = find_memtype(pd, mr.memoryTypeBits,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            VkMemoryAllocateInfo mai = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                .allocationSize = mr.size, .memoryTypeIndex = mt };
            CHECK(vkAllocateMemory(dev, &mai, NULL, &iindex_mem));
            CHECK(vkBindBufferMemory(dev, iindex_buf, iindex_mem, 0));
            CHECK(vkMapMemory(dev, iindex_mem, 0, VK_WHOLE_SIZE, 0, &iindex_map));
            uint32_t idx[3] = { 0, 1, 2 };
            memcpy(iindex_map, idx, sizeof(idx));
        }

        VkIndirectCommandsLayoutEXT ilayout;
        {
            VkIndirectCommandsExecutionSetTokenEXT eset = {
                .type = VK_INDIRECT_EXECUTION_SET_INFO_TYPE_PIPELINES_EXT,
                .shaderStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            };
            VkIndirectCommandsLayoutTokenEXT toks[2] = {
                { .sType = VK_STRUCTURE_TYPE_INDIRECT_COMMANDS_LAYOUT_TOKEN_EXT,
                  .type = VK_INDIRECT_COMMANDS_TOKEN_TYPE_EXECUTION_SET_EXT,
                  .data = { .pExecutionSet = &eset }, .offset = 0 },
                { .sType = VK_STRUCTURE_TYPE_INDIRECT_COMMANDS_LAYOUT_TOKEN_EXT,
                  .type = VK_INDIRECT_COMMANDS_TOKEN_TYPE_DRAW_INDEXED_COUNT_EXT,
                  .offset = 16 },
            };
            VkIndirectCommandsLayoutCreateInfoEXT ci = {
                .sType = VK_STRUCTURE_TYPE_INDIRECT_COMMANDS_LAYOUT_CREATE_INFO_EXT,
                .shaderStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                .indirectStride = 32,
                .pipelineLayout = playout,
                .tokenCount = 2, .pTokens = toks,
            };
            CHECK(create_layout(dev, &ci, NULL, &ilayout));
        }

        VkDeviceSize ipreprocess_size = 0;
        {
            VkGeneratedCommandsMemoryRequirementsInfoEXT info = {
                .sType = VK_STRUCTURE_TYPE_GENERATED_COMMANDS_MEMORY_REQUIREMENTS_INFO_EXT,
                .indirectExecutionSet = ies,
                .indirectCommandsLayout = ilayout,
                .maxSequenceCount = 1,
                .maxDrawCount = 4,
            };
            VkMemoryRequirements2 mr2 = { .sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2 };
            get_mem_req(dev, &info, &mr2);
            ipreprocess_size = mr2.memoryRequirements.size;
            VkBufferCreateInfo ci = {
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .size = ipreprocess_size,
                .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            };
            CHECK(vkCreateBuffer(dev, &ci, NULL, &ipreprocess_buf));
            uint32_t mt = find_memtype(pd, mr2.memoryRequirements.memoryTypeBits,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            VkMemoryAllocateInfo mai = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                .allocationSize = ipreprocess_size, .memoryTypeIndex = mt };
            CHECK(vkAllocateMemory(dev, &mai, NULL, &ipreprocess_mem));
            CHECK(vkBindBufferMemory(dev, ipreprocess_buf, ipreprocess_mem, 0));
        }

        VkDrawIndirectCountIndirectCommandEXT *iseq =
            (VkDrawIndirectCountIndirectCommandEXT *)((char *)indirect_map + 16);
        *iseq = (VkDrawIndirectCountIndirectCommandEXT) {
            .bufferAddress = buffer_addr(dev, idraws_buf),
            .stride = sizeof(VkDrawIndexedIndirectCommand),
            .commandCount = 2,
        };

        VkCommandBuffer cmd;
        VkCommandBufferAllocateInfo cai = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        CHECK(vkAllocateCommandBuffers(dev, &cai, &cmd));
        VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        CHECK(vkBeginCommandBuffer(cmd, &bi));
        VkClearValue clear = { .color = { { 0, 0, 0, 0 } } };
        VkRenderPassBeginInfo rpbi = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp,
            .framebuffer = fb, .renderArea = { {0, 0}, { W, H } },
            .clearValueCount = 1, .pClearValues = &clear,
        };
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdBindIndexBuffer(cmd, iindex_buf, 0, VK_INDEX_TYPE_UINT32);
        VkGeneratedCommandsInfoEXT info = {
            .sType = VK_STRUCTURE_TYPE_GENERATED_COMMANDS_INFO_EXT,
            .shaderStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            .indirectExecutionSet = ies,
            .indirectCommandsLayout = ilayout,
            .indirectAddress = indirect_addr,
            .indirectAddressSize = 32,
            .preprocessAddress = buffer_addr(dev, ipreprocess_buf),
            .preprocessSize = ipreprocess_size,
            .maxSequenceCount = 1,
            .sequenceCountAddress = seqcount_addr,
            .maxDrawCount = 4,
        };
        exec_cmds(cmd, VK_FALSE, &info);
        vkCmdEndRenderPass(cmd);
        VkBufferImageCopy bic = {
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .imageExtent = { W, H, 1 },
        };
        vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_GENERAL, readback_buf, 1, &bic);
        CHECK(vkEndCommandBuffer(cmd));
        VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                            .commandBufferCount = 1, .pCommandBuffers = &cmd };
        CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(q));
        vkFreeCommandBuffers(dev, pool, 1, &cmd);

        void *bp;
        CHECK(vkMapMemory(dev, readback_mem, 0, VK_WHOLE_SIZE, 0, &bp));
        const unsigned char *px = bp;
        #define IPX(x, y) (px + ((y) * W + (x)) * 4)
        const unsigned char *ileft = IPX(W / 10, H / 2);
        const unsigned char *imid = IPX(W / 2, H / 2);
        const unsigned char *iright = IPX(W - W / 10, H / 2);
        printf("indexed count=2: left R=%d A=%d | mid R=%d A=%d | right R=%d A=%d\n",
               ileft[0], ileft[3], imid[0], imid[3], iright[0], iright[3]);
        int ok = ileft[3] == 255 && ileft[0] > 80 && ileft[0] < 130 &&
                 imid[0] > 80 && imid[0] < 130 && iright[0] > 80 && iright[0] < 130;
        printf("  -> %s\n", ok ? "OK" : "FAIL");
        if (!ok) failures++;
        vkUnmapMemory(dev, readback_mem);
    }

    printf("%s\n", failures ? "DGC MULTI FAIL" : "DGC MULTI OK");
    return failures != 0;
}
