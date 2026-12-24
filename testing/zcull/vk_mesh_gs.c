/* Test mesh shaders on NVK Maxwell A via the GS emulation path
 * (0038-style stage transformation in vk_pipeline.c): a mesh-only
 * pipeline (no task shader) draws one triangle whose vertices are
 * written by mesh threads 0,1,2 (positions (-0.5,0.5),(0,0),(0.5,0))
 * with per-vertex color = thread id in red.  The mesh SPIR-V is
 * hand-written (testing/zcull/mesh.spvasm) because the system
 * glslang segfaults on mesh shaders.  Skips when
 * VK_EXT_mesh_shader is not advertised.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <vulkan/vulkan.h>
#include "vk-mesh-mesh-spv.h"
#include "vk-mesh-fs-spv.h"
#include "vk_taskmesh_mesh-spv.h"
#include "vk_taskmesh_task-spv.h"
#include "vk_taskdesc_task-spv.h"
#include "vk_meshpartial-spv.h"
#include "vk_taskpartial-spv.h"
#include "vk_taskmulti-spv.h"
#include "vk_meshmulti-spv.h"
#include "vk_meshshared-spv.h"
#include "vk_meshsubgroup-spv.h"
#include "vk_meshelect-spv.h"
#include "vk_meshxlanes-spv.h"
#include "vk_meshcf-spv.h"
#include "vk_meshrorate-spv.h"
#include "vk_meshloop-spv.h"
#include "vk_meshsharedcap-spv.h"
#include "vk_meshloopvar-spv.h"
#include "vk_meshsharedorder-spv.h"
#include "vk_meshsharedpartial-spv.h"
#include "vk_meshsharedatomic-spv.h"
#include "vk_meshbool-spv.h"
#include "vk_tasksubgroup-spv.h"
#include "vk_meshoutpartial-spv.h"
#include "vk_taskpayloadpartial-spv.h"
#include "vk_meshpayloadpartial-spv.h"
#include "vk_meshbudget-spv.h"
#include "vk_taskatomic-spv.h"
#include "vk_meshpayatom-spv.h"
#include "vk_task128-spv.h"
#include "vk_mesh128-spv.h"
#include "vk_meshpsiz-spv.h"
#include "vk_meshchain-spv.h"
#include "vk_task1023-spv.h"
#include "vk_mesh1022-spv.h"
#include "vk_meshfloatatom-spv.h"
#include "vk_meshloopbig-spv.h"
#include "vk_meshprimstruct-spv.h"
#include "vk_meshuserstruct-spv.h"
#include "vk_task64-spv.h"
#include "vk_meshpayatom64-spv.h"
#include "vk_meshchainshared-spv.h"
#include "vk_meshchain6-spv.h"
#include "vk_meshint8-spv.h"
#include "vk_meshfirstchain-spv.h"
#include "vk_mesh2046-spv.h"
#include "vk_mesh4095-spv.h"
#include "vk_mesh2047-spv.h"
#include "vk_mesh1only-spv.h"
#include "vk_meshint8red-spv.h"
#include "vk_meshloopchain-spv.h"
#include "vk_taskbig-spv.h"
#include "vk_meshbig-spv.h"
#include "vk_meshbig128-spv.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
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

static VkResult make_test_pipe_maybe(VkDevice dev, VkRenderPass rp,
                                     VkPipelineLayout layout,
                                     const VkPipelineShaderStageCreateInfo *stages,
                                     uint32_t stage_count, VkPipeline *pipe_out)
{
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
    VkGraphicsPipelineCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = stage_count, .pStages = stages,
        .pViewportState = &vci,
        .pRasterizationState = &rci,
        .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
        .pColorBlendState = &bci,
        .layout = layout, .renderPass = rp,
    };
    return vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci,
                                     NULL, pipe_out);
}

static VkPipeline make_test_pipe(VkDevice dev, VkRenderPass rp,
                                 VkPipelineLayout layout,
                                 const VkPipelineShaderStageCreateInfo *stages,
                                 uint32_t stage_count)
{
    VkPipeline pipe;
    VkResult r = make_test_pipe_maybe(dev, rp, layout, stages, stage_count,
                                      &pipe);
    if (r != VK_SUCCESS) {
        fprintf(stderr, "pipeline create failed: %d\n", r);
        exit(1);
    }
    return pipe;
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

    uint32_t next = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(pd, NULL, &next, NULL));
    VkExtensionProperties *exts = calloc(next, sizeof(*exts));
    CHECK(vkEnumerateDeviceExtensionProperties(pd, NULL, &next, exts));
    bool have_mesh = false;
    for (uint32_t i = 0; i < next; i++)
        if (!strcmp(exts[i].extensionName, "VK_EXT_mesh_shader"))
            have_mesh = true;
    free(exts);
    if (!have_mesh) {
        printf("SKIP: VK_EXT_mesh_shader not advertised\n");
        return 3;
    }

    float prio = 0;
    VkDeviceQueueCreateInfo qi = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio,
    };
    const char *dexts[] = { "VK_EXT_mesh_shader" };
    VkPhysicalDeviceMeshShaderFeaturesEXT mf = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT,
        .meshShader = VK_TRUE, .taskShader = VK_TRUE,
    };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &mf,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
        .enabledExtensionCount = 1, .ppEnabledExtensionNames = dexts,
    };
    VkDevice dev;
    CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
    VkQueue q;
    vkGetDeviceQueue(dev, 0, 0, &q);
    PFN_vkCmdDrawMeshTasksEXT draw_mesh =
        (PFN_vkCmdDrawMeshTasksEXT)vkGetDeviceProcAddr(dev, "vkCmdDrawMeshTasksEXT");
    if (!draw_mesh) { printf("SKIP: vkCmdDrawMeshTasksEXT missing\n"); return 3; }
    PFN_vkCmdDrawMeshTasksIndirectEXT draw_mesh_indirect2 =
        (PFN_vkCmdDrawMeshTasksIndirectEXT)vkGetDeviceProcAddr(dev, "vkCmdDrawMeshTasksIndirectEXT");
    PFN_vkCmdDrawMeshTasksIndirectCountEXT draw_mesh_indirect_count2 =
        (PFN_vkCmdDrawMeshTasksIndirectCountEXT)vkGetDeviceProcAddr(dev, "vkCmdDrawMeshTasksIndirectCountEXT");
    if (!draw_mesh_indirect2 || !draw_mesh_indirect_count2) {
        printf("SKIP: indirect mesh entrypoints missing\n");
        return 3;
    }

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
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        CHECK(vkCreateImageView(dev, &ci, NULL, &view));
    }
    VkFramebuffer fb;
    {
        VkFramebufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = rp, .attachmentCount = 1, .pAttachments = &view,
            .width = W, .height = H, .layers = 1,
        };
        CHECK(vkCreateFramebuffer(dev, &ci, NULL, &fb));
    }

    VkBuffer readback;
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
        VkShaderModule mesh_mod = make_mod(dev, vk_mesh_mesh_spv, vk_mesh_mesh_spv_len);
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
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci,
            .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe);
        if (r != VK_SUCCESS) {
            printf("mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Task+mesh pipeline: the task shader stores payload=42 and
     * launches mesh workgroups; the payload-aware mesh shader
     * only raises the triangle when the payload reads back 42,
     * so a pass proves task dispatch + payload transfer. */
    VkPipeline pipe2;
    {
        VkShaderModule task_mod = make_mod(dev, vk_taskmesh_task_spv, vk_taskmesh_task_spv_len);
        VkShaderModule mesh2_mod = make_mod(dev, vk_taskmesh_mesh_spv, vk_taskmesh_mesh_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh2_mod, .pName = "main" },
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
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 3, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci,
            .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe2);
        if (r != VK_SUCCESS) {
            printf("task+mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Partial-payload pipeline: lane 0 writes payload components
     * x=42 and y=7 with separate component stores. */
    VkPipeline pipe4;
    {
        VkShaderModule task_mod = make_mod(dev, vk_taskpartial_spv, vk_taskpartial_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_meshpartial_spv, vk_meshpartial_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 3, .pStages = stages,
            .pViewportState = &vci, .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe4);
        if (r != VK_SUCCESS) {
            printf("partial task+mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Multi-launch pipeline: each of the two task workgroups
     * stores a distinct payload (77/99) and emits two mesh
     * workgroups; the mesh shader shifts its triangle by +0.5
     * in x for payload 99.  The covered-pixel count (union of
     * both triangles) proves per-launch payload slots: if both
     * launches read the same slot the triangles coincide. */
    VkPipeline pipe5;
    {
        VkShaderModule task_mod = make_mod(dev, vk_taskmulti_spv, vk_taskmulti_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_meshmulti_spv, vk_meshmulti_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 3, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe5);
        if (r != VK_SUCCESS) {
            printf("multi-launch task+mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline with user shared variables: thread 0
     * writes a shared scalar, array element, vector component
     * and an atomic counter before the barrier; the triangle
     * is raised only when all values read back as written. */
    VkPipeline pipe6;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshshared_spv, vk_meshshared_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe6);
        if (r != VK_SUCCESS) {
            printf("shared-var mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline with lane-0 subgroup reads: every thread
     * computes tid*10+5; read_first_invocation and
     * read_invocation(,0) must read lane 0 value 5 everywhere. */
    VkPipeline pipe7;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshsubgroup_spv, vk_meshsubgroup_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe7);
        if (r != VK_SUCCESS) {
            printf("subgroup mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline with subgroup elect: elect must be true
     * only on thread 0 (which raises vertex 0). */
    VkPipeline pipe8;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshelect_spv, vk_meshelect_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe8);
        if (r != VK_SUCCESS) {
            printf("elect mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline with cross-lane subgroup ops: shuffle,
     * read_invocation, ballot and reduce must all read values
     * from other lanes (two-pass capture). */
    VkPipeline pipe9;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshxlanes_spv, vk_meshxlanes_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe9);
        if (r != VK_SUCCESS) {
            printf("cross-lane subgroup pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline with capture in CF plus vec4/cluster
     * reduces (two-pass capture). */
    VkPipeline pipe10;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshcf_spv, vk_meshcf_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe10);
        if (r != VK_SUCCESS) {
            printf("cf subgroup pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline with subgroup rotate (cluster 4). */
    VkPipeline pipe11;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshrorate_spv, vk_meshrorate_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe11);
        if (r != VK_SUCCESS) {
            printf("rotate mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline with a loop-invariant capture site
     * inside a loop. */
    VkPipeline pipe12;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshloop_spv, vk_meshloop_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe12);
        if (r != VK_SUCCESS) {
            printf("loop mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline combining shared vars (producer +
     * atomic) with a loop capture site. */
    VkPipeline pipe13;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshsharedcap_spv, vk_meshsharedcap_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe13);
        if (r != VK_SUCCESS) {
            printf("shared-cap mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline with a loop-variant capture site
     * (dynamic loop bound, iteration-indexed capture). */
    VkPipeline pipe14;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshloopvar_spv, vk_meshloopvar_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe14);
        if (r != VK_SUCCESS) {
            printf("loop-variant mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline with cross-thread shared ordering:
     * lane 3 produces in phase 0, lane 1 overwrites in
     * phase 1, reads checked in phase 2 (per-phase capture). */
    VkPipeline pipe15;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshsharedorder_spv, vk_meshsharedorder_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe15);
        if (r != VK_SUCCESS) {
            printf("shared-order mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline with partial shared stores across
     * phases (vec3 full+component writes, merged reads). */
    VkPipeline pipe16;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshsharedpartial_spv, vk_meshsharedpartial_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe16);
        if (r != VK_SUCCESS) {
            printf("shared-partial mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline with shared atomics across phases
     * (per-phase capture slots, mirrored to live). */
    VkPipeline pipe17;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshsharedatomic_spv, vk_meshsharedatomic_spv_len);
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
            .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
        };
        VkPipelineRasterizationStateCreateInfo rci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
        VkPipelineColorBlendStateCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &cba,
        };
        VkGraphicsPipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pViewportState = &vci,
            .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe17);
        if (r != VK_SUCCESS) {
            printf("shared-atomic mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Mesh-only pipeline exercising scalar bool subgroup capture:
     * lane-0 read_first_invocation and cross-lane read_invocation
     * on a bool source, through 32-bit capture slots. */
    VkPipeline pipe18;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshbool_spv, vk_meshbool_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe18 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* Task pipeline exercising a native subgroup reduce in the
     * task-as-compute dispatch; payload 42 only when sum==10. */
    VkPipeline pipe19;
    {
        VkShaderModule task_mod = make_mod(dev, vk_tasksubgroup_spv, vk_tasksubgroup_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_taskmesh_mesh_spv, vk_taskmesh_mesh_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe19 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* Mesh-only pipeline with partial mesh output stores: a full
     * base color followed by component 0/1 overwrites must merge
     * with the base for components 2/3. */
    VkPipeline pipe20;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshoutpartial_spv, vk_meshoutpartial_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe20 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* Task+mesh pipeline with partial task-payload stores: a full
     * payload followed by component 0/1 overwrites must merge with
     * the full payload for components 2/3. */
    VkPipeline pipe21;
    {
        VkShaderModule task_mod = make_mod(dev, vk_taskpayloadpartial_spv, vk_taskpayloadpartial_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_meshpayloadpartial_spv, vk_meshpayloadpartial_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe21 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* Task+mesh pipeline whose mesh shader has a 16 KiB shared
     * array: exceeds the old 12 KiB task-path staging cap and
     * exercises the 60 KiB staging budget. */
    VkPipeline pipe22;
    {
        VkShaderModule task_mod = make_mod(dev, vk_taskmesh_task_spv, vk_taskmesh_task_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_meshbudget_spv, vk_meshbudget_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe22 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* Task pipeline with an atomic add on the task payload. */
    VkPipeline pipe23;
    {
        VkShaderModule task_mod = make_mod(dev, vk_taskatomic_spv, vk_taskatomic_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_taskmesh_mesh_spv, vk_taskmesh_mesh_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe23 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* Mesh-side task payload atomic: lane 0 atomicAdds 8 to
     * payload 42, the triangle checks for 50. */
    VkPipeline pipe24;
    {
        VkShaderModule task_mod = make_mod(dev, vk_taskmesh_task_spv, vk_taskmesh_task_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_meshpayatom_spv, vk_meshpayatom_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe24 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* 128 task launches (>127 per-launch cap): task writes
     * payload = WorkGroupID, mesh raises the triangle only
     * for launch 127. */
    VkPipeline pipe25;
    {
        VkShaderModule task_mod = make_mod(dev, vk_task128_spv, vk_task128_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_mesh128_spv, vk_mesh128_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe25 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* Mesh-only pipeline with a gl_PerVertex struct carrying
     * gl_PointSize next to gl_Position. */
    VkPipeline pipe26;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshpsiz_spv, vk_meshpsiz_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe26 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* Mesh-only pipeline with chained subgroup capture
     * (shuffle_down feeding shuffle_down). */
    VkPipeline pipe27;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshchain_spv, vk_meshchain_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe27 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* 1023 task launches: task writes payload = WorkGroupID,
     * mesh raises the triangle only for launch 1022. */
    VkPipeline pipe28;
    {
        VkShaderModule task_mod = make_mod(dev, vk_task1023_spv, vk_task1023_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_mesh1022_spv, vk_mesh1022_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe28 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* Loop-variant capture overflow case: 100+ iteration loop
     * exceeds the capture cap; emit must be suppressed. */
    VkPipeline pipe29;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshloopbig_spv, vk_meshloopbig_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe29 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* Mesh-only pipeline with a per-primitive struct color. */
    VkPipeline pipe30;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshprimstruct_spv, vk_meshprimstruct_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe30 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* Mesh-only pipeline with a user per-vertex struct color. */
    VkPipeline pipe31;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshuserstruct_spv, vk_meshuserstruct_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe31 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* Task+mesh pipeline with a uint64 payload atomic. */
    VkPipeline pipe32;
    {
        VkShaderModule task_mod = make_mod(dev, vk_task64_spv, vk_task64_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_meshpayatom64_spv, vk_meshpayatom64_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe32 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* Mesh-only pipeline with chained capture plus a shared var. */
    VkPipeline pipe33;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshchainshared_spv, vk_meshchainshared_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe33 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* Mesh-only pipeline: capture chained through read_first_invocation. */
    VkPipeline pipe36;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshfirstchain_spv, vk_meshfirstchain_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe36 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* Mesh-only pipeline with int8 chained capture. */
    VkPipeline pipe37;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshint8_spv, vk_meshint8_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe37 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* Mesh-only pipeline with a 6-deep chained capture. */
    VkPipeline pipe34;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshchain6_spv, vk_meshchain6_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe34 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* 2047 heterogeneous direct launches via the GS slot scan:
     * task writes payload = WorkGroupID, mesh raises only for
     * launch 2046. */
    VkPipeline pipe38;
    {
        VkShaderModule task_mod = make_mod(dev, vk_task1023_spv, vk_task1023_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_mesh2046_spv, vk_mesh2046_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe38 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* Indirect heterogeneous task draws via the GS slot scan:
     * draw 1 launches two task workgroups (payloads 0 and 1);
     * only payload 1 raises the triangle. */
    VkPipeline pipe39;
    {
        VkShaderModule task_mod = make_mod(dev, vk_task128_spv, vk_task128_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_mesh1only_spv, vk_mesh1only_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe39 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* Mesh-only pipeline with int8 subgroup reduce capture. */
    VkPipeline pipe40;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshint8red_spv, vk_meshint8red_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe40 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* 4096 heterogeneous direct launches across three scan
     * batches: only launch 4095 raises the triangle. */
    VkPipeline pipe41;
    {
        VkShaderModule task_mod = make_mod(dev, vk_task1023_spv, vk_task1023_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_mesh2047_spv, vk_mesh2047_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe41 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* Indirect hetero at the payload-slot boundary: 2048
     * launches in one indirect draw, only launch 2047 raises. */
    VkPipeline pipe42;
    {
        VkShaderModule task_mod = make_mod(dev, vk_task1023_spv, vk_task1023_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_mesh2047_spv, vk_mesh2047_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe42 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* Loop-carried chained capture mesh pipeline (mesh-only):
     * the shuffle result feeds the loop accumulator that feeds
     * the shuffle; handled by fixpoint capture passes. */
    VkPipeline pipe43;
    {
        VkShaderModule mesh_mod = make_mod(dev, vk_meshloopchain_spv, vk_meshloopchain_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe43 = make_test_pipe(dev, rp, playout, stages, 2);
    }

    /* Large-payload (256B stride, 128 slots) task+mesh pipeline:
     * 200 launches exceed the payload slot count, exercising
     * direct batching and indirect payload waves. */
    VkPipeline pipe44;
    {
        VkShaderModule task_mod = make_mod(dev, vk_taskbig_spv, vk_taskbig_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_meshbig_spv, vk_meshbig_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe44 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* Large-payload direct boundary case: 129 launches with
     * 128 payload slots; batch 1 holds only launch 128. */
    VkPipeline pipe45;
    {
        VkShaderModule task_mod = make_mod(dev, vk_taskbig_spv, vk_taskbig_spv_len);
        VkShaderModule mesh_mod = make_mod(dev, vk_meshbig128_spv, vk_meshbig128_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        pipe45 = make_test_pipe(dev, rp, playout, stages, 3);
    }

    /* SSBO-fed task pipeline: the task shader reads payload=42
     * from a storage buffer through a TASK-stage descriptor set;
     * proves the emulated dispatch resolves descriptor cbufs
     * against the mirrored graphics descriptor state. */
    VkPipeline pipe3;
    VkPipelineLayout playout2;
    VkDescriptorSet desc_set;
    {
        VkBuffer ssbo;
        VkDescriptorSetLayout dslayout;
        VkBufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = 4, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        CHECK(vkCreateBuffer(dev, &ci, NULL, &ssbo));
        VkMemoryRequirements mr;
        vkGetBufferMemoryRequirements(dev, ssbo, &mr);
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = mr.size,
            .memoryTypeIndex = find_memtype(pd, mr.memoryTypeBits,
                                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
        };
        VkDeviceMemory mem;
        CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
        CHECK(vkBindBufferMemory(dev, ssbo, mem, 0));
        void *map;
        CHECK(vkMapMemory(dev, mem, 0, 4, 0, &map));
        *(uint32_t *)map = 42;
        VkMappedMemoryRange range = {
            .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
            .memory = mem, .offset = 0, .size = 4,
        };
        vkFlushMappedMemoryRanges(dev, 1, &range);
        vkUnmapMemory(dev, mem);

        VkDescriptorSetLayoutBinding db = {
            .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_TASK_BIT_EXT,
        };
        VkDescriptorSetLayoutCreateInfo dci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = 1, .pBindings = &db,
        };
        CHECK(vkCreateDescriptorSetLayout(dev, &dci, NULL, &dslayout));
        VkPipelineLayoutCreateInfo lci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 1, .pSetLayouts = &dslayout,
        };
        CHECK(vkCreatePipelineLayout(dev, &lci, NULL, &playout2));

        VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
        VkDescriptorPoolCreateInfo dpci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps,
        };
        VkDescriptorPool pool;
        CHECK(vkCreateDescriptorPool(dev, &dpci, NULL, &pool));
        VkDescriptorSetAllocateInfo dsai = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = pool, .descriptorSetCount = 1,
            .pSetLayouts = &dslayout,
        };
        CHECK(vkAllocateDescriptorSets(dev, &dsai, &desc_set));
        VkDescriptorBufferInfo dbi = { .buffer = ssbo, .offset = 0, .range = 4 };
        VkWriteDescriptorSet wds = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = desc_set, .dstBinding = 0, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &dbi,
        };
        vkUpdateDescriptorSets(dev, 1, &wds, 0, NULL);

        VkShaderModule task_mod = make_mod(dev, vk_taskdesc_task_spv, vk_taskdesc_task_spv_len);
        VkShaderModule mesh2_mod = make_mod(dev, vk_taskmesh_mesh_spv, vk_taskmesh_mesh_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[3] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = task_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh2_mod, .pName = "main" },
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
        VkGraphicsPipelineCreateInfo ci2 = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 3, .pStages = stages,
            .pViewportState = &vci, .pRasterizationState = &rci,
            .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo) {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
            .pColorBlendState = &bci, .layout = playout2, .renderPass = rp,
        };
        VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci2, NULL, &pipe3);
        if (r != VK_SUCCESS) {
            printf("ssbo task+mesh pipeline create failed: %d\n", r);
            return 1;
        }
    }

    /* Indirect mesh command buffers: 2100 {x,y,z} commands
     * (enough to cross the 1024-draw prepass chunk in the
     * driver) and a count buffer. */
    VkBuffer indirect_buf, count_buf;
    void *indirect_map, *count_map;
    VkDeviceAddress indirect_addr, count_addr;
    {
        struct { VkBuffer *buf; void **map; VkDeviceSize size; } bufs[] = {
            { &indirect_buf, &indirect_map, 2100 * 12 },
            { &count_buf, &count_map, 4 },
        };
        for (unsigned i = 0; i < 2; i++) {
            VkBufferCreateInfo ci = {
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .size = bufs[i].size,
                .usage = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                         VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            };
            CHECK(vkCreateBuffer(dev, &ci, NULL, bufs[i].buf));
            VkMemoryRequirements mr;
            vkGetBufferMemoryRequirements(dev, *bufs[i].buf, &mr);
            uint32_t mt = find_memtype(pd, mr.memoryTypeBits,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            VkMemoryAllocateInfo mai = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                .allocationSize = mr.size, .memoryTypeIndex = mt };
            VkDeviceMemory mem;
            CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
            CHECK(vkBindBufferMemory(dev, *bufs[i].buf, mem, 0));
            CHECK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, bufs[i].map));
        }
        uint32_t *cmds = indirect_map;
        cmds[0] = 1; cmds[1] = 1; cmds[2] = 1;
        cmds[3] = 2; cmds[4] = 1; cmds[5] = 1;
        for (uint32_t i = 2; i < 2100; i++) {
            cmds[i * 3] = 1; cmds[i * 3 + 1] = 1; cmds[i * 3 + 2] = 1;
        }
        VkBufferDeviceAddressInfo bai = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
            .buffer = indirect_buf,
        };
        indirect_addr = vkGetBufferDeviceAddress(dev, &bai);
        bai.buffer = count_buf;
        count_addr = vkGetBufferDeviceAddress(dev, &bai);
    }

    VkCommandPool pool;
    {
        VkCommandPoolCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .queueFamilyIndex = 0,
        };
        CHECK(vkCreateCommandPool(dev, &ci, NULL, &pool));
    }
    struct test_case { const char *name; int kind; uint32_t count; } cases[] = {
        { "direct 1x1x1 + 2x2x1", 0, 0 },
        { "indirect2 fixed=2", 1, 2 },
        { "indirectCount count=0", 2, 0 },
        { "indirectCount count=1", 2, 1 },
        { "indirect2 fixed=2100", 1, 2100 },
        { "indirectCount chunk1500/2100", 9, 1500 },
        { "task 1x1x1", 3, 1 },
        { "task 2x1x1", 3, 2 },
        { "task ssbo 1x1x1", 4, 1 },
        { "task partial 1x1x1", 5, 1 },
        { "task multi 2x1x1", 6, 2 },
        { "mesh shared 1x1x1", 7, 1 },
        { "mesh subgroup-lane0 1x1x1", 8, 1 },
        { "mesh elect 1x1x1", 10, 1 },
        { "mesh xlanes 1x1x1", 11, 1 },
        { "mesh cf 1x1x1", 12, 1 },
        { "task indirect2 fixed=2", 13, 2 },
        { "task indirectCount count=1", 14, 1 },
        { "mesh rotate 1x1x1", 15, 1 },
        { "mesh loop 1x1x1", 16, 1 },
        { "mesh sharedcap 1x1x1", 17, 1 },
        { "mesh loopvar 1x1x1", 18, 1 },
        { "mesh sharedorder 1x1x1", 19, 1 },
        { "mesh sharedpartial 1x1x1", 20, 1 },
        { "mesh sharedatomic 1x1x1", 21, 1 },
        { "mesh bool subgroup 1x1x1", 22, 1 },
        { "task subgroup 1x1x1", 23, 1 },
        { "mesh out partial 1x1x1", 24, 1 },
        { "task payload partial 1x1x1", 25, 1 },
        { "mesh budget 16K shared 1x1x1", 26, 1 },
        { "task payload atomic 1x1x1", 27, 1 },
        { "mesh payload atomic 1x1x1", 28, 1 },
        { "task 128 launches 127only", 29, 128 },
        { "mesh pointsize struct 1x1x1", 30, 1 },
        { "mesh chained capture 1x1x1", 31, 1 },
        { "task 1023 launches 1022only", 32, 1023 },
        { "task 2047 launches 2046only", 41, 2047 },
        { "task indirect hetero payload1", 42, 2 },
        { "task 4096 launches 4095only", 44, 4096 },
        { "task indirect 2048 hetero", 45, 1 },
        { "task 2048 launches 2047only", 44, 2048 },
        { "mesh loopvar overflow 1x1x1", 33, 1 },
        { "mesh prim struct color 1x1x1", 34, 1 },
        { "mesh user struct color 1x1x1", 35, 1 },
        { "mesh payload atomic64 1x1x1", 36, 1 },
        { "mesh chained+shared 1x1x1", 37, 1 },
        { "mesh firstchain capture 1x1x1", 39, 1 },
        { "mesh chained6 capture 1x1x1", 40, 1 },
        { "mesh int8 chained capture 1x1x1", 40, 1 },
        { "mesh int8 reduce capture 1x1x1", 43, 1 },
        { "task 2048 launches uniform", 3, 2048 },
        { "mesh loopchain 1x1x1", 46, 1 },
        { "task bigpayload 129 launches 128only", 49, 129 },
        { "task bigpayload indirect 200", 48, 1 },
    };
    int failures = 0;
    {
        /* Float shared atomic + capture must bail the transform:
         * pipeline creation fails cleanly on pre-Turing. */
        VkShaderModule mesh_mod = make_mod(dev, vk_meshfloatatom_spv, vk_meshfloatatom_spv_len);
        VkShaderModule fs_mod = make_mod(dev, vk_mesh_fs_spv, vk_mesh_fs_spv_len);
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = mesh_mod, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs_mod, .pName = "main" },
        };
        VkPipeline bad_pipe;
        VkResult r = make_test_pipe_maybe(dev, rp, playout, stages, 2,
                                          &bad_pipe);
        printf("mesh float-atomic capture bail: create=%d\n", r);
        if (r == VK_SUCCESS) {
            printf("  -> FAIL (pipeline created)\n");
            failures++;
            vkDestroyPipeline(dev, bad_pipe, NULL);
        } else {
            printf("  -> OK\n");
        }
    }
    for (unsigned tc = 0; tc < ARRAY_SIZE(cases); tc++) {
        *(uint32_t *)count_map = cases[tc].count;
        VkCommandBuffer cmd;
        VkCommandBufferAllocateInfo ai = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        CHECK(vkAllocateCommandBuffers(dev, &ai, &cmd));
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
        if (cases[tc].kind == 4)
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    playout2, 0, 1, &desc_set, 0, NULL);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          cases[tc].kind >= 49 ? pipe45 :
                          cases[tc].kind >= 47 ? pipe44 :
                          cases[tc].kind >= 46 ? pipe43 :
                          cases[tc].kind >= 45 ? pipe42 :
                          cases[tc].kind >= 44 ? pipe41 :
                          cases[tc].kind >= 43 ? pipe40 :
                          cases[tc].kind >= 40 ? pipe37 :
                          cases[tc].kind >= 42 ? pipe39 :
                          cases[tc].kind >= 41 ? pipe38 :
                          cases[tc].kind >= 40 ? pipe34 :
                          cases[tc].kind >= 39 ? pipe36 :
                          cases[tc].kind >= 37 ? pipe33 :
                          cases[tc].kind >= 36 ? pipe32 :
                          cases[tc].kind >= 35 ? pipe31 :
                          cases[tc].kind >= 34 ? pipe30 :
                          cases[tc].kind >= 33 ? pipe29 :
                          cases[tc].kind >= 32 ? pipe28 :
                          cases[tc].kind >= 31 ? pipe27 :
                          cases[tc].kind >= 30 ? pipe26 :
                          cases[tc].kind >= 29 ? pipe25 :
                          cases[tc].kind >= 28 ? pipe24 :
                          cases[tc].kind >= 27 ? pipe23 :
                          cases[tc].kind >= 26 ? pipe22 :
                          cases[tc].kind >= 25 ? pipe21 :
                          cases[tc].kind >= 24 ? pipe20 :
                          cases[tc].kind >= 23 ? pipe19 :
                          cases[tc].kind >= 22 ? pipe18 :
                          cases[tc].kind >= 21 ? pipe17 :
                          cases[tc].kind >= 20 ? pipe16 :
                          cases[tc].kind >= 19 ? pipe15 :
                          cases[tc].kind >= 18 ? pipe14 :
                          cases[tc].kind >= 17 ? pipe13 :
                          cases[tc].kind >= 16 ? pipe12 :
                          cases[tc].kind >= 15 ? pipe11 :
                          cases[tc].kind >= 13 ? pipe2 :
                          cases[tc].kind == 9 ? pipe :
                          cases[tc].kind >= 12 ? pipe10 :
                          cases[tc].kind >= 11 ? pipe9 :
                          cases[tc].kind >= 10 ? pipe8 :
                          cases[tc].kind >= 8 ? pipe7 :
                          cases[tc].kind >= 7 ? pipe6 :
                          cases[tc].kind >= 6 ? pipe5 :
                          cases[tc].kind >= 5 ? pipe4 :
                          cases[tc].kind >= 4 ? pipe3 :
                          cases[tc].kind >= 3 ? pipe2 : pipe);
        if (cases[tc].kind == 48) {
            uint32_t *cmds = indirect_map;
            cmds[0] = 200; cmds[1] = 1; cmds[2] = 1;
            draw_mesh_indirect2(cmd, indirect_buf, 0, 1, 12);
        } else if (cases[tc].kind == 45) {
            uint32_t *cmds = indirect_map;
            cmds[0] = 2048; cmds[1] = 1; cmds[2] = 1;
            draw_mesh_indirect2(cmd, indirect_buf, 0, 1, 12);
        } else if (cases[tc].kind == 0) {
            draw_mesh(cmd, 1, 1, 1);
            draw_mesh(cmd, 2, 2, 1);
        } else if (cases[tc].kind == 13 || cases[tc].kind == 42) {
            draw_mesh_indirect2(cmd, indirect_buf, 0, 2, 12);
        } else if (cases[tc].kind == 14) {
            draw_mesh_indirect_count2(cmd, indirect_buf, 0, count_buf, 0, 2, 12);
        } else if (cases[tc].kind == 9) {
            draw_mesh_indirect_count2(cmd, indirect_buf, 0, count_buf, 0, 2100, 12);
        } else if (cases[tc].kind >= 3) {
            draw_mesh(cmd, cases[tc].count, 1, 1);
        } else if (cases[tc].kind == 1) {
            draw_mesh_indirect2(cmd, indirect_buf, 0, cases[tc].count, 12);
        } else {
            draw_mesh_indirect_count2(cmd, indirect_buf, 0, count_buf, 0, 2, 12);
        }
        vkCmdEndRenderPass(cmd);

        VkBufferImageCopy copy = {
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .imageExtent = { W, H, 1 },
        };
        vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_GENERAL,
                               readback, 1, &copy);
        CHECK(vkEndCommandBuffer(cmd));
        VkSubmitInfo si = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1, .pCommandBuffers = &cmd,
        };
        CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(q));
        vkFreeCommandBuffers(dev, pool, 1, &cmd);

        const unsigned char *px = readback_map;
        uint32_t covered = 0;
        for (int i = 0; i < W * H; i++)
            if (px[i * 4 + 3] == 255)
                covered++;
        const unsigned char *centroid = px + (106 * W + 106) * 4;
        printf("%s: centroid RGBA=%d,%d,%d,%d covered=%u\n", cases[tc].name,
               centroid[0], centroid[1], centroid[2], centroid[3], covered);
        int ok;
        if (cases[tc].kind == 33) {
            /* Loop-variant capture overflow must suppress emit. */
            ok = covered == 0 && centroid[3] == 0;
        } else if (cases[tc].kind == 2 && cases[tc].count == 0) {
            ok = covered == 0;
        } else if (cases[tc].kind == 6) {
            /* Both launches' triangles (one shifted +0.5 in x)
             * must be present: a single triangle covers ~2080
             * pixels, the union of both covers ~4160. */
            ok = centroid[3] == 255 && covered > 3000;
        } else if (cases[tc].kind == 24) {
            /* Base color (0.2,0.4,0.6,1.0) with components 0/1
             * overwritten by 0.5/0.8; components 2/3 must survive
             * the partial store merge: (128,204,153,255). */
            ok = centroid[3] == 255 &&
                 centroid[0] >= 120 && centroid[0] <= 136 &&
                 centroid[1] >= 196 && centroid[1] <= 212 &&
                 centroid[2] >= 145 && centroid[2] <= 161 &&
                 covered > 1000;
        } else {
            /* Centroid pixel (106,106) has barycentric weights
             * ~(0.34,0.66,0) over tids (0,1,2), so red ~169. */
            ok = centroid[3] == 255 && centroid[0] > 100 && centroid[0] < 220 &&
                 covered > 1000;
        }
        printf("  -> %s\n", ok ? "OK" : "FAIL");
        if (!ok)
            failures++;
    }

    printf(failures ? "MESH GS FAIL\n" : "MESH GS OK\n");
    return failures != 0;
}
