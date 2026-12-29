#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <vulkan/vulkan.h>

#include "shaders/tri.vert.spv.h"
#include "shaders/tri.frag.spv.h"
#include "shaders/tex.frag.spv.h"
#include "shaders/comp_ssbo.comp.spv.h"
#include "shaders/comp_tex_dyn.comp.spv.h"
#include "shaders/comp_fp16_fetch.comp.spv.h"
#include "shaders/comp_fp16_fetch_wide.comp.spv.h"
#include "shaders/comp_fp16_fetch_fixed.comp.spv.h"
#include "shaders/comp_globalid.comp.spv.h"
#include "shaders/comp_fp16_ssbo.comp.spv.h"
#include "shaders/comp_img_store.comp.spv.h"
#include "shaders/comp_img_rw.comp.spv.h"
#include "shaders/indexed_ubo.vert.spv.h"
#include "shaders/indexed_ubo.frag.spv.h"
#include "shaders/frag_depth.vert.spv.h"
#include "shaders/frag_depth.frag.spv.h"
#include "shaders/instanced_div.vert.spv.h"
#include "shaders/instanced_div.frag.spv.h"
#include "shaders/sampler_lod.vert.spv.h"
#include "shaders/sampler_lod.frag.spv.h"

#define VK_CHECK(call) do { \
    VkResult _r = (call); \
    if (_r != VK_SUCCESS) { \
        fprintf(stderr, "VK error %d at %s:%d (%s)\n", _r, __FILE__, __LINE__, #call); \
        return 1; \
    } \
} while (0)

struct vk_ctx {
    VkInstance instance;
    VkPhysicalDevice phys;
    VkPhysicalDeviceMemoryProperties mem_props;
    VkDevice dev;
    VkQueue queue;
    uint32_t queue_family;
    VkCommandPool cmd_pool;
};

static uint32_t find_mem_type(const VkPhysicalDeviceMemoryProperties *props,
                              uint32_t type_bits, VkMemoryPropertyFlags req)
{
    for (uint32_t i = 0; i < props->memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) &&
            (props->memoryTypes[i].propertyFlags & req) == req) {
            return i;
        }
    }
    return UINT32_MAX;
}

static int create_shader_module(VkDevice dev, const uint32_t *code, size_t size_bytes,
                                VkShaderModule *out)
{
    VkShaderModuleCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = size_bytes,
        .pCode = code,
    };
    VK_CHECK(vkCreateShaderModule(dev, &ci, NULL, out));
    return 0;
}

static int create_buffer(struct vk_ctx *ctx, VkDeviceSize size, VkBufferUsageFlags usage,
                         VkMemoryPropertyFlags mem_flags, VkBuffer *buf, VkDeviceMemory *mem)
{
    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VK_CHECK(vkCreateBuffer(ctx->dev, &bci, NULL, buf));

    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(ctx->dev, *buf, &req);

    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, mem_flags);
    if (mt == UINT32_MAX) {
        fprintf(stderr, "No suitable memory type for buffer\n");
        return 1;
    }

    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = mt,
    };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, mem));
    VK_CHECK(vkBindBufferMemory(ctx->dev, *buf, *mem, 0));
    return 0;
}

static int submit_and_wait(struct vk_ctx *ctx, VkCommandBuffer cmd)
{
    VK_CHECK(vkEndCommandBuffer(cmd));

    VkFence fence;
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VK_CHECK(vkCreateFence(ctx->dev, &fci, NULL, &fence));

    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    VK_CHECK(vkQueueSubmit(ctx->queue, 1, &si, fence));
    VK_CHECK(vkWaitForFences(ctx->dev, 1, &fence, VK_TRUE, 3000000000ULL));

    vkDestroyFence(ctx->dev, fence, NULL);
    vkFreeCommandBuffers(ctx->dev, ctx->cmd_pool, 1, &cmd);
    return 0;
}

static int alloc_cmd(struct vk_ctx *ctx, VkCommandBuffer *cmd)
{
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = ctx->cmd_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VK_CHECK(vkAllocateCommandBuffers(ctx->dev, &ai, cmd));

    VkCommandBufferBeginInfo bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    VK_CHECK(vkBeginCommandBuffer(*cmd, &bi));
    return 0;
}

static int test_graphics(struct vk_ctx *ctx, bool optimal, bool textured)
{
    const uint32_t W = 64, H = 64;
    VkImage img;
    VkDeviceMemory img_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { W, H, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = optimal ? VK_IMAGE_TILING_OPTIMAL : VK_IMAGE_TILING_LINEAR,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &img));

    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits,
                                optimal ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
                                        : (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT));
    if (mt == UINT32_MAX) return 1;

    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = mt,
    };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &img_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, img, img_mem, 0));

    VkImageView view;
    VkImageViewCreateInfo vci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &view));

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
    };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments = &ref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &att,
        .subpassCount = 1,
        .pSubpasses = &sub,
    };
    VK_CHECK(vkCreateRenderPass(ctx->dev, &rpci, NULL, &rp));

    VkFramebuffer fb;
    VkFramebufferCreateInfo fci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp,
        .attachmentCount = 1,
        .pAttachments = &view,
        .width = W,
        .height = H,
        .layers = 1,
    };
    VK_CHECK(vkCreateFramebuffer(ctx->dev, &fci, NULL, &fb));

    /* Optional texture */
    VkImage tex_img = VK_NULL_HANDLE;
    VkDeviceMemory tex_mem = VK_NULL_HANDLE;
    VkImageView tex_view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkBuffer tex_stage = VK_NULL_HANDLE;
    VkDeviceMemory tex_stage_mem = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkDescriptorPool dp = VK_NULL_HANDLE;
    VkDescriptorSet ds = VK_NULL_HANDLE;

    if (textured) {
        uint8_t pixels[4 * 4] = {
            255,   0,   0, 255,   0, 255,   0, 255,
              0,   0, 255, 255, 255, 255,   0, 255,
        };
        if (create_buffer(ctx, sizeof(pixels), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                          &tex_stage, &tex_stage_mem)) return 1;
        void *p;
        VK_CHECK(vkMapMemory(ctx->dev, tex_stage_mem, 0, sizeof(pixels), 0, &p));
        memcpy(p, pixels, sizeof(pixels));
        vkUnmapMemory(ctx->dev, tex_stage_mem);

        VkImageCreateInfo tici = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .extent = { 2, 2, 1 },
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VK_CHECK(vkCreateImage(ctx->dev, &tici, NULL, &tex_img));
        vkGetImageMemoryRequirements(ctx->dev, tex_img, &req);
        mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkMemoryAllocateInfo tmai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = req.size,
            .memoryTypeIndex = mt,
        };
        VK_CHECK(vkAllocateMemory(ctx->dev, &tmai, NULL, &tex_mem));
        VK_CHECK(vkBindImageMemory(ctx->dev, tex_img, tex_mem, 0));

        VkCommandBuffer cmd;
        if (alloc_cmd(ctx, &cmd)) return 1;
        VkImageMemoryBarrier b0 = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .image = tex_img,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b0);
        VkBufferImageCopy bic = {
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .imageExtent = { 2, 2, 1 },
        };
        vkCmdCopyBufferToImage(cmd, tex_stage, tex_img,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
        VkImageMemoryBarrier b1 = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .image = tex_img,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
        if (submit_and_wait(ctx, cmd)) return 1;

        VkImageViewCreateInfo tvci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = tex_img,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        VK_CHECK(vkCreateImageView(ctx->dev, &tvci, NULL, &tex_view));

        VkSamplerCreateInfo sci = {
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = VK_FILTER_NEAREST,
            .minFilter = VK_FILTER_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        };
        VK_CHECK(vkCreateSampler(ctx->dev, &sci, NULL, &sampler));

        VkDescriptorSetLayoutBinding bind = {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        };
        VkDescriptorSetLayoutCreateInfo dslci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = 1,
            .pBindings = &bind,
        };
        VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &dslci, NULL, &dsl));

        VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
        VkDescriptorPoolCreateInfo dpci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = 1,
            .poolSizeCount = 1,
            .pPoolSizes = &dps,
        };
        VK_CHECK(vkCreateDescriptorPool(ctx->dev, &dpci, NULL, &dp));
        VkDescriptorSetAllocateInfo dsai = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = dp,
            .descriptorSetCount = 1,
            .pSetLayouts = &dsl,
        };
        VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &dsai, &ds));
        VkDescriptorImageInfo dii = {
            .sampler = sampler,
            .imageView = tex_view,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkWriteDescriptorSet wds = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = ds,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &dii,
        };
        vkUpdateDescriptorSets(ctx->dev, 1, &wds, 0, NULL);
    }

    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = textured ? 1 : 0,
        .pSetLayouts = textured ? &dsl : NULL,
    };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));

    VkShaderModule vs, fs;
    if (create_shader_module(ctx->dev, tri_vert_spv, sizeof(tri_vert_spv), &vs)) return 1;
    if (textured) {
        if (create_shader_module(ctx->dev, tex_frag_spv, sizeof(tex_frag_spv), &fs)) return 1;
    } else {
        if (create_shader_module(ctx->dev, tri_frag_spv, sizeof(tri_frag_spv), &fs)) return 1;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0.0f, 1.0f };
    VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp,
        .scissorCount = 1, .pScissors = &sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vi,
        .pInputAssemblyState = &ia,
        .pViewportState = &vps,
        .pRasterizationState = &rs,
        .pMultisampleState = &ms,
        .pColorBlendState = &cb,
        .layout = pl,
        .renderPass = rp,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateGraphicsPipelines(ctx->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    VkBuffer dst_buf;
    VkDeviceMemory dst_mem;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &dst_buf, &dst_mem)) return 1;

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    VkClearValue clear = { .color = { .float32 = { 0.0f, 0.0f, 0.0f, 1.0f } } };
    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp,
        .framebuffer = fb,
        .renderArea = { {0, 0}, {W, H} },
        .clearValueCount = 1,
        .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    if (textured)
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    VkBufferImageCopy bic = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { W, H, 1 },
    };
    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_buf, 1, &bic);
    if (submit_and_wait(ctx, cmd)) return 1;

    uint8_t *out;
    VK_CHECK(vkMapMemory(ctx->dev, dst_mem, 0, W * H * 4, 0, (void **)&out));

    int err = 0;
    if (!textured) {
        /* Center pixel should be ~(64, 128, 191, 255) */
        uint8_t *px = &out[(32 * W + 32) * 4];
        if (abs(px[0] - 64) > 2 || abs(px[1] - 128) > 2 || abs(px[2] - 191) > 2 || px[3] != 255) {
            fprintf(stderr, "FAIL graphics(%s): center pixel=(%u,%u,%u,%u)\n",
                    optimal ? "optimal" : "linear", px[0], px[1], px[2], px[3]);
            err = 1;
        }
    } else {
        uint8_t *tl = &out[(8 * W + 8) * 4];
        uint8_t *tr = &out[(8 * W + 48) * 4];
        uint8_t *bl = &out[(48 * W + 8) * 4];
        uint8_t *br = &out[(48 * W + 48) * 4];
        if (tl[0] < 240 || tr[1] < 240 || bl[2] < 240 || br[0] < 240 || br[1] < 240) {
            fprintf(stderr, "FAIL graphics_textured: tl=(%u,%u,%u) tr=(%u,%u,%u) bl=(%u,%u,%u) br=(%u,%u,%u)\n",
                    tl[0], tl[1], tl[2], tr[0], tr[1], tr[2],
                    bl[0], bl[1], bl[2], br[0], br[1], br[2]);
            err = 1;
        }
    }

    vkUnmapMemory(ctx->dev, dst_mem);
    vkDestroyBuffer(ctx->dev, dst_buf, NULL);
    vkFreeMemory(ctx->dev, dst_mem, NULL);
    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, vs, NULL);
    vkDestroyShaderModule(ctx->dev, fs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    if (textured) {
        vkDestroyDescriptorPool(ctx->dev, dp, NULL);
        vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
        vkDestroySampler(ctx->dev, sampler, NULL);
        vkDestroyImageView(ctx->dev, tex_view, NULL);
        vkDestroyImage(ctx->dev, tex_img, NULL);
        vkFreeMemory(ctx->dev, tex_mem, NULL);
        vkDestroyBuffer(ctx->dev, tex_stage, NULL);
        vkFreeMemory(ctx->dev, tex_stage_mem, NULL);
    }
    vkDestroyFramebuffer(ctx->dev, fb, NULL);
    vkDestroyRenderPass(ctx->dev, rp, NULL);
    vkDestroyImageView(ctx->dev, view, NULL);
    vkDestroyImage(ctx->dev, img, NULL);
    vkFreeMemory(ctx->dev, img_mem, NULL);

    if (!err)
        printf("PASS %s\n", textured ? "graphics_textured" : (optimal ? "graphics_optimal_copy" : "graphics_linear"));
    return err;
}

static int test_compute_ssbo(struct vk_ctx *ctx)
{
    const uint32_t N = 64;
    const VkDeviceSize sz = N * sizeof(uint32_t);

    VkBuffer in_buf, out_buf;
    VkDeviceMemory in_mem, out_mem;
    if (create_buffer(ctx, sz, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &in_buf, &in_mem)) return 1;
    if (create_buffer(ctx, sz, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &out_buf, &out_mem)) return 1;

    uint32_t *in_ptr, *out_ptr;
    VK_CHECK(vkMapMemory(ctx->dev, in_mem, 0, sz, 0, (void **)&in_ptr));
    for (uint32_t i = 0; i < N; i++)
        in_ptr[i] = 100u + i;
    vkUnmapMemory(ctx->dev, in_mem);

    VK_CHECK(vkMapMemory(ctx->dev, out_mem, 0, sz, 0, (void **)&out_ptr));
    memset(out_ptr, 0xaa, sz);
    vkUnmapMemory(ctx->dev, out_mem);

    VkDescriptorSetLayoutBinding binds[2] = {
        { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2,
        .pBindings = binds,
    };
    VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &dslci, NULL, &dsl));

    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    VK_CHECK(vkCreateDescriptorPool(ctx->dev, &dpci, NULL, &dp));

    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &dsai, &ds));

    VkDescriptorBufferInfo dbis[2] = {
        { in_buf, 0, sz },
        { out_buf, 0, sz },
    };
    VkWriteDescriptorSet writes[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbis[0] },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbis[1] },
    };
    vkUpdateDescriptorSets(ctx->dev, 2, writes, 0, NULL);

    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
    };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));

    VkShaderModule cs;
    if (create_shader_module(ctx->dev, comp_ssbo_comp_spv, sizeof(comp_ssbo_comp_spv), &cs)) return 1;

    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = cs,
            .pName = "main",
        },
        .layout = pl,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateComputePipelines(ctx->dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cmd, N / 16, 1, 1);
    if (submit_and_wait(ctx, cmd)) return 1;

    VK_CHECK(vkMapMemory(ctx->dev, out_mem, 0, sz, 0, (void **)&out_ptr));
    int err = 0;
    for (uint32_t i = 0; i < N; i++) {
        uint32_t expected = (100u + i) * 2u + i + 7u;
        if (out_ptr[i] != expected) {
            fprintf(stderr, "FAIL compute_ssbo: idx=%u got=%u expected=%u\n",
                    i, out_ptr[i], expected);
            err = 1;
            break;
        }
    }
    vkUnmapMemory(ctx->dev, out_mem);

    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, cs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyDescriptorPool(ctx->dev, dp, NULL);
    vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
    vkDestroyBuffer(ctx->dev, in_buf, NULL);
    vkFreeMemory(ctx->dev, in_mem, NULL);
    vkDestroyBuffer(ctx->dev, out_buf, NULL);
    vkFreeMemory(ctx->dev, out_mem, NULL);

    if (!err)
        printf("PASS compute_ssbo (%u elements)\n", N);
    return err;
}

static int test_compute_tex_dyn_txs(struct vk_ctx *ctx)
{
    /* Create 2 textures of different sizes and colors:
     * tex[0]: 2x3, pixel (0,0) = (200, 10, 0, 255)
     * tex[1]: 4x5, pixel (0,0) = (10, 220, 0, 255)
     */
    const uint32_t widths[2] = { 2, 4 };
    const uint32_t heights[2] = { 3, 5 };
    const uint8_t colors[2][4] = {
        { 200, 10, 0, 255 },
        { 10, 220, 0, 255 },
    };

    VkImage imgs[2];
    VkDeviceMemory img_mems[2];
    VkImageView views[2];
    VkBuffer stages[2];
    VkDeviceMemory stage_mems[2];
    VkSampler sampler;

    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST,
    };
    VK_CHECK(vkCreateSampler(ctx->dev, &sci, NULL, &sampler));

    for (int t = 0; t < 2; t++) {
        VkDeviceSize sz = widths[t] * heights[t] * 4;
        if (create_buffer(ctx, sz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                          &stages[t], &stage_mems[t])) return 1;
        uint8_t *p;
        VK_CHECK(vkMapMemory(ctx->dev, stage_mems[t], 0, sz, 0, (void **)&p));
        for (uint32_t k = 0; k < widths[t] * heights[t]; k++)
            memcpy(p + k * 4, colors[t], 4);
        vkUnmapMemory(ctx->dev, stage_mems[t]);

        VkImageCreateInfo ici = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .extent = { widths[t], heights[t], 1 },
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &imgs[t]));

        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(ctx->dev, imgs[t], &req);
        uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = req.size,
            .memoryTypeIndex = mt,
        };
        VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &img_mems[t]));
        VK_CHECK(vkBindImageMemory(ctx->dev, imgs[t], img_mems[t], 0));

        VkCommandBuffer cmd;
        if (alloc_cmd(ctx, &cmd)) return 1;
        VkImageMemoryBarrier b0 = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .image = imgs[t],
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b0);
        VkBufferImageCopy bic = {
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .imageExtent = { widths[t], heights[t], 1 },
        };
        vkCmdCopyBufferToImage(cmd, stages[t], imgs[t],
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
        VkImageMemoryBarrier b1 = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .image = imgs[t],
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
        if (submit_and_wait(ctx, cmd)) return 1;

        VkImageViewCreateInfo vci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = imgs[t],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &views[t]));
    }

    const uint32_t N = 4;
    const VkDeviceSize out_sz = N * 4 * sizeof(uint32_t);
    VkBuffer out_buf;
    VkDeviceMemory out_mem;
    if (create_buffer(ctx, out_sz, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &out_buf, &out_mem)) return 1;

    VkDescriptorSetLayoutBinding binds[2] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2, .pBindings = binds,
    };
    VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &dslci, NULL, &dsl));

    VkDescriptorPoolSize dps[2] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 },
    };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = dps,
    };
    VK_CHECK(vkCreateDescriptorPool(ctx->dev, &dpci, NULL, &dp));

    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &dsai, &ds));

    VkDescriptorImageInfo diis[2] = {
        { sampler, views[0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { sampler, views[1], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
    };
    VkDescriptorBufferInfo dbi = { out_buf, 0, out_sz };
    VkWriteDescriptorSet writes[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0,
          .descriptorCount = 2, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = diis },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbi },
    };
    vkUpdateDescriptorSets(ctx->dev, 2, writes, 0, NULL);

    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
    };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));

    VkShaderModule cs;
    if (create_shader_module(ctx->dev, comp_tex_dyn_comp_spv, sizeof(comp_tex_dyn_comp_spv), &cs)) return 1;

    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = cs,
            .pName = "main",
        },
        .layout = pl,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateComputePipelines(ctx->dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cmd, 1, 1, 1);
    if (submit_and_wait(ctx, cmd)) return 1;

    uint32_t *out_ptr;
    VK_CHECK(vkMapMemory(ctx->dev, out_mem, 0, out_sz, 0, (void **)&out_ptr));
    int err = 0;
    for (uint32_t i = 0; i < N; i++) {
        uint32_t idx = i & 1u;
        uint32_t w = out_ptr[i * 4 + 0];
        uint32_t h = out_ptr[i * 4 + 1];
        uint32_t r = out_ptr[i * 4 + 2];
        uint32_t g = out_ptr[i * 4 + 3];
        if (w != widths[idx] || h != heights[idx] ||
            r != colors[idx][0] || g != colors[idx][1]) {
            fprintf(stderr, "FAIL compute_tex_dyn_txs[%u]: got=(%u,%u,%u,%u) expected=(%u,%u,%u,%u)\n",
                    i, w, h, r, g, widths[idx], heights[idx], colors[idx][0], colors[idx][1]);
            err = 1;
            break;
        }
    }
    vkUnmapMemory(ctx->dev, out_mem);

    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, cs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyDescriptorPool(ctx->dev, dp, NULL);
    vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
    vkDestroyBuffer(ctx->dev, out_buf, NULL);
    vkFreeMemory(ctx->dev, out_mem, NULL);
    for (int t = 0; t < 2; t++) {
        vkDestroyImageView(ctx->dev, views[t], NULL);
        vkDestroyImage(ctx->dev, imgs[t], NULL);
        vkFreeMemory(ctx->dev, img_mems[t], NULL);
        vkDestroyBuffer(ctx->dev, stages[t], NULL);
        vkFreeMemory(ctx->dev, stage_mems[t], NULL);
    }
    vkDestroySampler(ctx->dev, sampler, NULL);

    if (!err)
        printf("PASS compute_tex_dyn_txs (dynamic array + textureSize)\n");
    return err;
}

/* Minimal IEEE-754 binary16 encoder, enough for the exact values used here. */
static float half_to_float(uint16_t h)
{
    uint32_t sign = (uint32_t)(h & 0x8000) << 16;
    uint32_t exp = (h >> 10) & 0x1f;
    uint32_t mant = h & 0x3ff;
    if (exp == 0) {
        if (mant == 0) { union { uint32_t u; float f; } v = { sign }; return v.f; }
        exp = 1;
        while (!(mant & 0x400)) { mant <<= 1; exp--; }
        mant &= 0x3ff;
        exp += 127 - 15;
    } else if (exp == 31) {
        exp = 255;
    } else {
        exp += 127 - 15;
    }
    union { uint32_t u; float f; } v = { sign | (exp << 23) | (mant << 13) };
    return v.f;
}

static uint16_t half_bits(float f)
{
    union { float f; uint32_t u; } v = { f };
    uint32_t sign = (v.u >> 16) & 0x8000;
    int32_t exp = (int32_t)((v.u >> 23) & 0xff) - 127 + 15;
    uint32_t mant = v.u & 0x7fffff;
    if (f == 0.0f) return (uint16_t)sign;
    if (exp <= 0) return (uint16_t)sign;              /* flush tiny to zero */
    if (exp >= 31) return (uint16_t)(sign | 0x7bff);  /* saturate */
    return (uint16_t)(sign | ((uint32_t)exp << 10) | (mant >> 13));
}

/* Sample an R16G16B16A16_SFLOAT texture in a compute shader.
 *
 * ncnn's Vulkan backend stores weights and blobs as fp16 when the device
 * advertises fp16 storage (Fermi does: packing=1 storage=1 arithmetic=0),
 * and the upscaler produces garbage there while every R8G8B8A8 test passes.
 * This test isolates the fp16 sampled-texture path.
 */
static int test_compute_fp16_tex(struct vk_ctx *ctx)
{
    const uint32_t W = 4, H = 4;

    /* Every texel gets a unique, exactly-representable half-float in R so a
     * mismatch identifies the coordinate. G/B/A carry constant sentinels so a
     * channel swap is also visible. */
    uint16_t px[16][4];
    float expect[16][4];
    for (int k = 0; k < 16; k++) {
        float r = (float)k * 0.25f;   /* 0 .. 3.75, exact in fp16 */
        px[k][0] = half_bits(r);
        px[k][1] = half_bits(1.0f);
        px[k][2] = half_bits(2.0f);
        px[k][3] = half_bits(4.0f);
        expect[k][0] = r;
        expect[k][1] = 1.0f;
        expect[k][2] = 2.0f;
        expect[k][3] = 4.0f;
    }

    VkDeviceSize tex_sz = W * H * 8;
    VkBuffer stage;
    VkDeviceMemory stage_mem;
    if (create_buffer(ctx, tex_sz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &stage, &stage_mem)) return 1;
    uint8_t *sp;
    VK_CHECK(vkMapMemory(ctx->dev, stage_mem, 0, tex_sz, 0, (void **)&sp));
    for (uint32_t k = 0; k < W * H; k++)
        memcpy(sp + k * 8, px[k], 8);
    vkUnmapMemory(ctx->dev, stage_mem);

    VkImage img;
    VkDeviceMemory img_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .extent = { W, H, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = getenv("VK_FP16_TEX_LINEAR")
                      ? VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &img));

    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = mt,
    };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &img_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, img, img_mem, 0));

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    VkImageMemoryBarrier b0 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .image = img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b0);
    VkBufferImageCopy bic = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { W, H, 1 },
    };
    vkCmdCopyBufferToImage(cmd, stage, img,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .image = img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
    if (submit_and_wait(ctx, cmd)) return 1;

    VkImageView view;
    VkImageViewCreateInfo vci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &view));

    VkSampler sampler;
    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST,
    };
    VK_CHECK(vkCreateSampler(ctx->dev, &sci, NULL, &sampler));

    const VkDeviceSize out_sz = W * H * 4 * sizeof(float);
    VkBuffer out_buf;
    VkDeviceMemory out_mem;
    if (create_buffer(ctx, out_sz, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &out_buf, &out_mem)) return 1;

    VkDescriptorSetLayoutBinding binds[2] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2, .pBindings = binds,
    };
    VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &dslci, NULL, &dsl));

    VkDescriptorPoolSize dps[2] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 },
    };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = dps,
    };
    VK_CHECK(vkCreateDescriptorPool(ctx->dev, &dpci, NULL, &dp));

    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &dsai, &ds));

    VkDescriptorImageInfo dii = { sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorBufferInfo dbi = { out_buf, 0, out_sz };
    VkWriteDescriptorSet writes[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbi },
    };
    vkUpdateDescriptorSets(ctx->dev, 2, writes, 0, NULL);

    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
    };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));

    VkShaderModule cs;
    if (create_shader_module(ctx->dev, comp_fp16_fetch_comp_spv,
                             sizeof(comp_fp16_fetch_comp_spv), &cs)) return 1;

    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = cs,
            .pName = "main",
        },
        .layout = pl,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateComputePipelines(ctx->dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));

    if (alloc_cmd(ctx, &cmd)) return 1;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cmd, W, H, 1);
    if (submit_and_wait(ctx, cmd)) return 1;

    float *out_ptr;
    VK_CHECK(vkMapMemory(ctx->dev, out_mem, 0, out_sz, 0, (void **)&out_ptr));
    int err = 0;
    printf("  fp16 texel grid (R channel, expect k*0.25):\n");
    for (uint32_t y = 0; y < H; y++) {
        printf("   ");
        for (uint32_t x = 0; x < W; x++)
            printf(" %6.2f", out_ptr[(y * W + x) * 4 + 0]);
        printf("\n");
    }
    for (uint32_t k = 0; k < W * H && !err; k++) {
        for (int c = 0; c < 4; c++) {
            float got = out_ptr[k * 4 + c];
            float want = expect[k][c];
            if (got != want) {
                fprintf(stderr, "FAIL compute_fp16_tex[%u][%d]: got=%g expected=%g\n",
                        k, c, got, want);
                err = 1;
                break;
            }
        }
    }
    vkUnmapMemory(ctx->dev, out_mem);

    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, cs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyDescriptorPool(ctx->dev, dp, NULL);
    vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
    vkDestroyBuffer(ctx->dev, out_buf, NULL);
    vkFreeMemory(ctx->dev, out_mem, NULL);
    vkDestroySampler(ctx->dev, sampler, NULL);
    vkDestroyImageView(ctx->dev, view, NULL);
    vkDestroyImage(ctx->dev, img, NULL);
    vkFreeMemory(ctx->dev, img_mem, NULL);
    vkDestroyBuffer(ctx->dev, stage, NULL);
    vkFreeMemory(ctx->dev, stage_mem, NULL);

    if (!err)
        printf("PASS compute_fp16_tex (R16G16B16A16_SFLOAT texelFetch)\n");
    return err;
}


/* Wide-and-short fp16 texture (TODO "wide-and-short texture test"): the 4x4
 * [20] texture cannot expose a row-pitch error. This variant fetches every
 * texel of a 256x8 R16G16B16A16_SFLOAT texture in compute and verifies
 * R==x, G==y for all 2048 texels. Run once with LINEAR tiling (pitch
 * sensitive, like ncnn uploads) and once OPTIMAL. On failure the first
 * mismatches (and their x/y) are printed.
 */
static int test_compute_fp16_tex_wide(struct vk_ctx *ctx, int linear)
{
    const uint32_t W = 256, H = 8;
    const uint32_t npx = W * H;

    uint16_t *px = malloc((size_t)npx * 8);
    if (!px) return 1;
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            uint16_t *t = px + (size_t)(y * W + x) * 4;
            t[0] = half_bits((float)x);
            t[1] = half_bits((float)y);
            t[2] = half_bits(1.0f);
            t[3] = half_bits(4.0f);
        }
    }

    VkDeviceSize tex_sz = (VkDeviceSize)npx * 8;
    VkBuffer stage; VkDeviceMemory stage_mem;
    if (create_buffer(ctx, tex_sz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &stage, &stage_mem)) { free(px); return 1; }
    uint8_t *sp;
    VK_CHECK(vkMapMemory(ctx->dev, stage_mem, 0, tex_sz, 0, (void **)&sp));
    memcpy(sp, px, tex_sz);
    free(px);
    vkUnmapMemory(ctx->dev, stage_mem);

    VkImage img; VkDeviceMemory img_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .extent = { W, H, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = linear ? VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size, .memoryTypeIndex = mt,
    };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &img_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, img, img_mem, 0));

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    VkImageMemoryBarrier b0 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .image = img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b0);
    VkBufferImageCopy bic = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { W, H, 1 },
    };
    vkCmdCopyBufferToImage(cmd, stage, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .image = img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
    if (submit_and_wait(ctx, cmd)) return 1;

    VkImageView view;
    VkImageViewCreateInfo vci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &view));

    VkSampler sampler;
    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
    };
    VK_CHECK(vkCreateSampler(ctx->dev, &sci, NULL, &sampler));

    const VkDeviceSize out_sz = (VkDeviceSize)npx * 4 * sizeof(float);
    VkBuffer out_buf; VkDeviceMemory out_mem;
    if (create_buffer(ctx, out_sz, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &out_buf, &out_mem)) return 1;

    VkDescriptorSetLayoutBinding binds[2] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayout dsl;
    VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &(VkDescriptorSetLayoutCreateInfo){
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2, .pBindings = binds }, NULL, &dsl));
    VkDescriptorPoolSize dps[2] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 },
    };
    VkDescriptorPool dp;
    VK_CHECK(vkCreateDescriptorPool(ctx->dev, &(VkDescriptorPoolCreateInfo){
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = dps }, NULL, &dp));
    VkDescriptorSet ds;
    VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &(VkDescriptorSetAllocateInfo){
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl }, &ds));
    VkDescriptorImageInfo dii = { sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorBufferInfo dbi = { out_buf, 0, out_sz };
    VkWriteDescriptorSet writes[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbi },
    };
    vkUpdateDescriptorSets(ctx->dev, 2, writes, 0, NULL);

    VkPipelineLayout pl;
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &(VkPipelineLayoutCreateInfo){
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl }, NULL, &pl));

    VkShaderModule cs;
    if (create_shader_module(ctx->dev, comp_fp16_fetch_wide_comp_spv,
                             sizeof(comp_fp16_fetch_wide_comp_spv), &cs)) return 1;
    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = cs, .pName = "main",
        },
        .layout = pl,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateComputePipelines(ctx->dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));

    if (alloc_cmd(ctx, &cmd)) return 1;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cmd, W, H, 1);
    if (submit_and_wait(ctx, cmd)) return 1;

    float *out_ptr;
    VK_CHECK(vkMapMemory(ctx->dev, out_mem, 0, out_sz, 0, (void **)&out_ptr));
    int err = 0, shown = 0;
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            uint32_t k = y * W + x;
            float want[4] = { (float)x, (float)y, 1.0f, 4.0f };
            for (int c = 0; c < 4; c++) {
                float got = out_ptr[k * 4 + c];
                if (got != want[c]) {
                    if (shown < 10) {
                        fprintf(stderr, "FAIL wide[%s] x=%u y=%u ch=%d: got=%g expected=%g\n",
                                linear ? "linear" : "optimal", x, y, c, got, want[c]);
                        shown++;
                    }
                    err = 1;
                }
            }
        }
    }
    vkUnmapMemory(ctx->dev, out_mem);

    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, cs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyDescriptorPool(ctx->dev, dp, NULL);
    vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
    vkDestroyBuffer(ctx->dev, out_buf, NULL); vkFreeMemory(ctx->dev, out_mem, NULL);
    vkDestroySampler(ctx->dev, sampler, NULL);
    vkDestroyImageView(ctx->dev, view, NULL);
    vkDestroyImage(ctx->dev, img, NULL); vkFreeMemory(ctx->dev, img_mem, NULL);
    vkDestroyBuffer(ctx->dev, stage, NULL); vkFreeMemory(ctx->dev, stage_mem, NULL);

    if (!err)
        printf("PASS compute_fp16_tex_wide_%s (256x8 texelFetch, all 2048 texels)\n",
               linear ? "linear" : "optimal");
    return err;
}

/* Same texture as compute_fp16_tex but the shader fetches HARDCODED
 * coordinates. If this passes while compute_fp16_tex fails, the Y coordinate
 * derived from gl_GlobalInvocationID is broken; if it also fails, the texture
 * descriptor (height/stride) is wrong. */
static int test_compute_fp16_tex_fixed(struct vk_ctx *ctx)
{
    const uint32_t W = 4, H = 4;
    static uint16_t px[16][4];
    static float expect[16];
    for (uint32_t k = 0; k < W * H; k++) {
        float r = (float)k * 0.25f;
        px[k][0] = half_bits(r);
        px[k][1] = half_bits(1.0f);
        px[k][2] = half_bits(2.0f);
        px[k][3] = half_bits(4.0f);
        expect[k] = r;
    }

    VkDeviceSize tex_sz = W * H * 8;
    VkBuffer stage; VkDeviceMemory stage_mem;
    if (create_buffer(ctx, tex_sz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &stage, &stage_mem)) return 1;
    uint8_t *sp;
    VK_CHECK(vkMapMemory(ctx->dev, stage_mem, 0, tex_sz, 0, (void **)&sp));
    for (uint32_t k = 0; k < W * H; k++) memcpy(sp + k * 8, px[k], 8);
    vkUnmapMemory(ctx->dev, stage_mem);

    VkImage img; VkDeviceMemory img_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .extent = { W, H, 1 },
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size, .memoryTypeIndex = mt };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &img_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, img, img_mem, 0));

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    VkImageMemoryBarrier b0 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .image = img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b0);
    VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                              .imageExtent = { W, H, 1 } };
    vkCmdCopyBufferToImage(cmd, stage, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .image = img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b1);
    if (submit_and_wait(ctx, cmd)) return 1;

    VkImageView view;
    VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &view));

    VkSampler sampler;
    VkSamplerCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST };
    VK_CHECK(vkCreateSampler(ctx->dev, &sci, NULL, &sampler));

    const VkDeviceSize out_sz = 8 * sizeof(float);
    VkBuffer out_buf; VkDeviceMemory out_mem;
    if (create_buffer(ctx, out_sz, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &out_buf, &out_mem)) return 1;

    VkDescriptorSetLayoutBinding binds[2] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2, .pBindings = binds };
    VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &dslci, NULL, &dsl));
    VkDescriptorPoolSize dps[2] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 },
    };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = dps };
    VK_CHECK(vkCreateDescriptorPool(ctx->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &dsai, &ds));
    VkDescriptorImageInfo dii = { sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorBufferInfo dbi = { out_buf, 0, out_sz };
    VkWriteDescriptorSet writes[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbi },
    };
    vkUpdateDescriptorSets(ctx->dev, 2, writes, 0, NULL);

    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));

    VkShaderModule cs;
    if (create_shader_module(ctx->dev, comp_fp16_fetch_fixed_comp_spv,
                             sizeof(comp_fp16_fetch_fixed_comp_spv), &cs)) return 1;
    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = cs, .pName = "main" },
        .layout = pl,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateComputePipelines(ctx->dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));

    if (alloc_cmd(ctx, &cmd)) return 1;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cmd, 1, 1, 1);
    if (submit_and_wait(ctx, cmd)) return 1;

    float *o;
    VK_CHECK(vkMapMemory(ctx->dev, out_mem, 0, out_sz, 0, (void **)&o));
    printf("  texelFetch (0,0)=%g (1,0)=%g (0,1)=%g (1,1)=%g (0,2)=%g (0,3)=%g\n",
           o[0], o[1], o[2], o[3], o[4], o[5]);
    printf("  texture()  (0,0)=%g (0,1)=%g\n", o[6], o[7]);
    printf("  expected   (0,0)=0 (1,0)=0.25 (0,1)=1 (1,1)=1.25 (0,2)=2 (0,3)=3\n");
    int err = 0;
    /* expect[] is indexed by texel k = y*4 + x */
    if (o[0] != expect[0] || o[1] != expect[1] || o[2] != expect[4] ||
        o[3] != expect[5] || o[4] != expect[8] || o[5] != expect[12]) {
        fprintf(stderr, "FAIL compute_fp16_tex_fixed\n");
        err = 1;
    }
    vkUnmapMemory(ctx->dev, out_mem);

    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, cs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyDescriptorPool(ctx->dev, dp, NULL);
    vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
    vkDestroyBuffer(ctx->dev, out_buf, NULL);
    vkFreeMemory(ctx->dev, out_mem, NULL);
    vkDestroySampler(ctx->dev, sampler, NULL);
    vkDestroyImageView(ctx->dev, view, NULL);
    vkDestroyImage(ctx->dev, img, NULL);
    vkFreeMemory(ctx->dev, img_mem, NULL);
    vkDestroyBuffer(ctx->dev, stage, NULL);
    vkFreeMemory(ctx->dev, stage_mem, NULL);
    if (!err) printf("PASS compute_fp16_tex_fixed (hardcoded coords)\n");
    return err;
}

/* Verify gl_GlobalInvocationID for a 2D dispatch.
 *
 * Every other compute test in this file dispatches 1x1x1, so
 * gl_GlobalInvocationID.y is never exercised. That is exactly the gap the
 * upscaler fell through: it dispatches 2D and its Y coordinate is broken.
 */
static int test_compute_globalid_2d(struct vk_ctx *ctx)
{
    const uint32_t W = 4, H = 4;
    const VkDeviceSize out_sz = 12288 * sizeof(uint32_t);
    VkBuffer out_buf; VkDeviceMemory out_mem;
    if (create_buffer(ctx, out_sz, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &out_buf, &out_mem)) return 1;

    VkDescriptorSetLayoutBinding bind = {
        0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &bind };
    VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &dslci, NULL, &dsl));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps };
    VK_CHECK(vkCreateDescriptorPool(ctx->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &dsai, &ds));
    VkDescriptorBufferInfo dbi = { out_buf, 0, out_sz };
    VkWriteDescriptorSet wr = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds,
        .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbi };
    vkUpdateDescriptorSets(ctx->dev, 1, &wr, 0, NULL);

    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));
    VkShaderModule cs;
    if (create_shader_module(ctx->dev, comp_globalid_comp_spv,
                             sizeof(comp_globalid_comp_spv), &cs)) return 1;
    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = cs, .pName = "main" },
        .layout = pl,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateComputePipelines(ctx->dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cmd, W, H, 1);
    if (submit_and_wait(ctx, cmd)) return 1;

    uint32_t *o;
    VK_CHECK(vkMapMemory(ctx->dev, out_mem, 0, out_sz, 0, (void **)&o));
    int err = 0;
    printf("  gl_GlobalInvocationID.y grid (expect row index), dispatch %ux%u:\n", W, H);
    for (uint32_t y = 0; y < H; y++) {
        printf("   ");
        for (uint32_t x = 0; x < W; x++) {
            uint32_t v = o[(y & 63u) * 64u + (x & 63u)];
            uint32_t touched = o[8192u + (y & 63u) * 64u + (x & 63u)];
            printf(" %6u%s", v, touched ? "" : "(unset)");
        }
        printf("\n");
    }
    for (uint32_t y = 0; y < H && !err; y++) {
        for (uint32_t x = 0; x < W; x++) {
            uint32_t v = o[(y & 63u) * 64u + (x & 63u)];
            uint32_t gx = o[4096u + (y & 63u) * 64u + (x & 63u)];
            if (v != y || gx != x) {
                fprintf(stderr, "FAIL compute_globalid_2d at (%u,%u): got y=%u x=%u\n", x, y, v, gx);
                err = 1;
                break;
            }
        }
    }
    vkUnmapMemory(ctx->dev, out_mem);

    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, cs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyDescriptorPool(ctx->dev, dp, NULL);
    vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
    vkDestroyBuffer(ctx->dev, out_buf, NULL);
    vkFreeMemory(ctx->dev, out_mem, NULL);
    if (!err) printf("PASS compute_globalid_2d (gl_GlobalInvocationID x/y)\n");
    return err;
}

/* fp16 storage-buffer round trip: float16_t in, float16_t out, fp32 math.
 *
 * This is how ncnn's Vulkan backend stores weights and blobs on a device with
 * fp16 storage but no fp16 arithmetic, and it was the one path with no test
 * coverage. Requires shaderFloat16 and storageBuffer16BitAccess. */
static int test_compute_fp16_ssbo(struct vk_ctx *ctx)
{
    const uint32_t N = 16;

    VkPhysicalDeviceFeatures2 feats2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
    };
    VkPhysicalDevice16BitStorageFeatures s16 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES,
    };
    VkPhysicalDeviceShaderFloat16Int8Features f16 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES,
    };
    feats2.pNext = &s16;
    s16.pNext = &f16;
    vkGetPhysicalDeviceFeatures2(ctx->phys, &feats2);
    if (!s16.storageBuffer16BitAccess || !f16.shaderFloat16) {
        printf("SKIP compute_fp16_ssbo (fp16 storage/shader not supported)\n");
        return 0;
    }

    const VkDeviceSize n_bytes = N * 2;  /* 16 x half */
    VkBuffer in_buf, out_buf, f32_buf;
    VkDeviceMemory in_mem, out_mem, f32_mem;
    if (create_buffer(ctx, n_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &in_buf, &in_mem)) return 1;
    if (create_buffer(ctx, n_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &out_buf, &out_mem)) return 1;
    if (create_buffer(ctx, N * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &f32_buf, &f32_mem)) return 1;

    float want[N];
    uint16_t *ip;
    VK_CHECK(vkMapMemory(ctx->dev, in_mem, 0, n_bytes, 0, (void **)&ip));
    for (uint32_t i = 0; i < N; i++) {
        float v = (float)i * 0.25f;      /* exact in fp16 */
        ip[i] = half_bits(v);
        want[i] = v * 2.0f + 1.0f;       /* also exact: 2k+1 with k*0.5 */
    }
    vkUnmapMemory(ctx->dev, in_mem);

    VkDescriptorSetLayoutBinding binds[3] = {
        { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 3, .pBindings = binds };
    VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &dslci, NULL, &dsl));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps };
    VK_CHECK(vkCreateDescriptorPool(ctx->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &dsai, &ds));
    VkDescriptorBufferInfo dbis[3] = {
        { in_buf, 0, n_bytes }, { out_buf, 0, n_bytes }, { f32_buf, 0, N * 4 },
    };
    VkWriteDescriptorSet wr[3];
    for (int i = 0; i < 3; i++) {
        wr[i] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds,
            .dstBinding = (uint32_t)i, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbis[i] };
    }
    vkUpdateDescriptorSets(ctx->dev, 3, wr, 0, NULL);

    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));
    VkShaderModule cs;
    if (create_shader_module(ctx->dev, comp_fp16_ssbo_comp_spv,
                             sizeof(comp_fp16_ssbo_comp_spv), &cs)) return 1;
    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = cs, .pName = "main" },
        .layout = pl,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateComputePipelines(ctx->dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cmd, 1, 1, 1);
    if (submit_and_wait(ctx, cmd)) return 1;

    uint16_t *op; float *fp;
    VK_CHECK(vkMapMemory(ctx->dev, out_mem, 0, n_bytes, 0, (void **)&op));
    VK_CHECK(vkMapMemory(ctx->dev, f32_mem, 0, N * 4, 0, (void **)&fp));
    int err = 0;
    printf("  fp16 SSBO  i :  want  f32got  fp16got\n");
    for (uint32_t i = 0; i < N; i++) {
        float g16 = half_to_float(op[i]);
        printf("             %2u : %6.2f  %6.2f  %6.2f\n", i, want[i], fp[i], g16);
        if (fp[i] != want[i] || g16 != want[i]) {
            fprintf(stderr, "FAIL compute_fp16_ssbo[%u]: want=%g f32=%g fp16=%g\n",
                    i, want[i], fp[i], g16);
            err = 1;
        }
    }
    vkUnmapMemory(ctx->dev, out_mem);
    vkUnmapMemory(ctx->dev, f32_mem);

    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, cs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyDescriptorPool(ctx->dev, dp, NULL);
    vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
    vkDestroyBuffer(ctx->dev, in_buf, NULL);
    vkFreeMemory(ctx->dev, in_mem, NULL);
    vkDestroyBuffer(ctx->dev, out_buf, NULL);
    vkFreeMemory(ctx->dev, out_mem, NULL);
    vkDestroyBuffer(ctx->dev, f32_buf, NULL);
    vkFreeMemory(ctx->dev, f32_mem, NULL);
    if (!err) printf("PASS compute_fp16_ssbo (float16_t SSBO round trip)\n");
    return err;
}

static int test_compute_storage_image(struct vk_ctx *ctx)
{
    const uint32_t W = 4, H = 4;
    VkImage img;
    VkDeviceMemory img_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { W, H, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &img));

    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = mt,
    };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &img_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, img, img_mem, 0));

    VkImageView view;
    VkImageViewCreateInfo vci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &view));

    VkDescriptorSetLayoutBinding bind = {
        0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL,
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &bind,
    };
    VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &dslci, NULL, &dsl));

    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    VK_CHECK(vkCreateDescriptorPool(ctx->dev, &dpci, NULL, &dp));

    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &dsai, &ds));

    VkDescriptorImageInfo dii = {
        .imageView = view,
        .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
    };
    VkWriteDescriptorSet write = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = ds, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        .pImageInfo = &dii,
    };
    vkUpdateDescriptorSets(ctx->dev, 1, &write, 0, NULL);

    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
    };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));

    VkShaderModule cs;
    if (create_shader_module(ctx->dev, comp_img_store_comp_spv,
                             sizeof(comp_img_store_comp_spv), &cs)) return 1;

    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = cs,
            .pName = "main",
        },
        .layout = pl,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateComputePipelines(ctx->dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));

    VkBuffer dst_buf;
    VkDeviceMemory dst_mem;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &dst_buf, &dst_mem)) return 1;

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    VkImageMemoryBarrier b0 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .image = img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b0);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cmd, 1, 1, 1);

    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .image = img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);

    VkBufferImageCopy bic = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { W, H, 1 },
    };
    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_buf, 1, &bic);
    if (submit_and_wait(ctx, cmd)) return 1;

    uint8_t *out;
    VK_CHECK(vkMapMemory(ctx->dev, dst_mem, 0, W * H * 4, 0, (void **)&out));
    int err = 0;
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            uint8_t *px = &out[(y * W + x) * 4];
            uint8_t er = (uint8_t)((x * 255 + 1) / 3);
            uint8_t eg = (uint8_t)((y * 255 + 1) / 3);
            if (abs((int)px[0] - (int)er) > 2 || abs((int)px[1] - (int)eg) > 2 ||
                abs((int)px[2] - 128) > 2 || px[3] != 255) {
                fprintf(stderr, "FAIL compute_storage_image(%u,%u): got=(%u,%u,%u,%u) exp=(%u,%u,128,255)\n",
                        x, y, px[0], px[1], px[2], px[3], er, eg);
                err = 1;
                break;
            }
        }
        if (err) break;
    }
    vkUnmapMemory(ctx->dev, dst_mem);

    vkDestroyBuffer(ctx->dev, dst_buf, NULL);
    vkFreeMemory(ctx->dev, dst_mem, NULL);
    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, cs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyDescriptorPool(ctx->dev, dp, NULL);
    vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
    vkDestroyImageView(ctx->dev, view, NULL);
    vkDestroyImage(ctx->dev, img, NULL);
    vkFreeMemory(ctx->dev, img_mem, NULL);

    if (!err)
        printf("PASS compute_storage_image (4x4 imageStore)\n");
    return err;
}

static const uint32_t ubo_novb_vert_spv[] = {
    0x07230203, 0x00010000, 0x0008000b, 0x00000033, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0008000f, 0x00000000, 0x00000004, 0x6e69616d, 0x00000000, 0x00000018, 0x0000001c, 0x00000028,
    0x00030003, 0x00000002, 0x000001c2, 0x00040005, 0x00000004, 0x6e69616d, 0x00000000, 0x00030005,
    0x0000000c, 0x00736f70, 0x00060005, 0x00000016, 0x505f6c67, 0x65567265, 0x78657472, 0x00000000,
    0x00060006, 0x00000016, 0x00000000, 0x505f6c67, 0x7469736f, 0x006e6f69, 0x00070006, 0x00000016,
    0x00000001, 0x505f6c67, 0x746e696f, 0x657a6953, 0x00000000, 0x00070006, 0x00000016, 0x00000002,
    0x435f6c67, 0x4470696c, 0x61747369, 0x0065636e, 0x00070006, 0x00000016, 0x00000003, 0x435f6c67,
    0x446c6c75, 0x61747369, 0x0065636e, 0x00030005, 0x00000018, 0x00000000, 0x00060005, 0x0000001c,
    0x565f6c67, 0x65747265, 0x646e4978, 0x00007865, 0x00040005, 0x00000028, 0x6f635f76, 0x0000006c,
    0x00030005, 0x0000002c, 0x004f4255, 0x00040006, 0x0000002c, 0x00000000, 0x006c756d, 0x00030005,
    0x0000002e, 0x006f6275, 0x00030047, 0x00000016, 0x00000002, 0x00050048, 0x00000016, 0x00000000,
    0x0000000b, 0x00000000, 0x00050048, 0x00000016, 0x00000001, 0x0000000b, 0x00000001, 0x00050048,
    0x00000016, 0x00000002, 0x0000000b, 0x00000003, 0x00050048, 0x00000016, 0x00000003, 0x0000000b,
    0x00000004, 0x00040047, 0x0000001c, 0x0000000b, 0x0000002a, 0x00040047, 0x00000028, 0x0000001e,
    0x00000000, 0x00030047, 0x0000002c, 0x00000002, 0x00050048, 0x0000002c, 0x00000000, 0x00000023,
    0x00000000, 0x00040047, 0x0000002e, 0x00000021, 0x00000000, 0x00040047, 0x0000002e, 0x00000022,
    0x00000000, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000006,
    0x00000020, 0x00040017, 0x00000007, 0x00000006, 0x00000002, 0x00040015, 0x00000008, 0x00000020,
    0x00000000, 0x0004002b, 0x00000008, 0x00000009, 0x00000003, 0x0004001c, 0x0000000a, 0x00000007,
    0x00000009, 0x00040020, 0x0000000b, 0x00000007, 0x0000000a, 0x0004002b, 0x00000006, 0x0000000d,
    0xbf800000, 0x0005002c, 0x00000007, 0x0000000e, 0x0000000d, 0x0000000d, 0x0004002b, 0x00000006,
    0x0000000f, 0x40400000, 0x0005002c, 0x00000007, 0x00000010, 0x0000000f, 0x0000000d, 0x0005002c,
    0x00000007, 0x00000011, 0x0000000d, 0x0000000f, 0x0006002c, 0x0000000a, 0x00000012, 0x0000000e,
    0x00000010, 0x00000011, 0x00040017, 0x00000013, 0x00000006, 0x00000004, 0x0004002b, 0x00000008,
    0x00000014, 0x00000001, 0x0004001c, 0x00000015, 0x00000006, 0x00000014, 0x0006001e, 0x00000016,
    0x00000013, 0x00000006, 0x00000015, 0x00000015, 0x00040020, 0x00000017, 0x00000003, 0x00000016,
    0x0004003b, 0x00000017, 0x00000018, 0x00000003, 0x00040015, 0x00000019, 0x00000020, 0x00000001,
    0x0004002b, 0x00000019, 0x0000001a, 0x00000000, 0x00040020, 0x0000001b, 0x00000001, 0x00000019,
    0x0004003b, 0x0000001b, 0x0000001c, 0x00000001, 0x00040020, 0x0000001e, 0x00000007, 0x00000007,
    0x0004002b, 0x00000006, 0x00000021, 0x00000000, 0x0004002b, 0x00000006, 0x00000022, 0x3f800000,
    0x00040020, 0x00000026, 0x00000003, 0x00000013, 0x0004003b, 0x00000026, 0x00000028, 0x00000003,
    0x0004002b, 0x00000006, 0x00000029, 0x3f000000, 0x0004002b, 0x00000006, 0x0000002a, 0x3e800000,
    0x0007002c, 0x00000013, 0x0000002b, 0x00000022, 0x00000029, 0x0000002a, 0x00000022, 0x0003001e,
    0x0000002c, 0x00000013, 0x00040020, 0x0000002d, 0x00000002, 0x0000002c, 0x0004003b, 0x0000002d,
    0x0000002e, 0x00000002, 0x00040020, 0x0000002f, 0x00000002, 0x00000013, 0x00050036, 0x00000002,
    0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x0004003b, 0x0000000b, 0x0000000c,
    0x00000007, 0x0003003e, 0x0000000c, 0x00000012, 0x0004003d, 0x00000019, 0x0000001d, 0x0000001c,
    0x00050041, 0x0000001e, 0x0000001f, 0x0000000c, 0x0000001d, 0x0004003d, 0x00000007, 0x00000020,
    0x0000001f, 0x00050051, 0x00000006, 0x00000023, 0x00000020, 0x00000000, 0x00050051, 0x00000006,
    0x00000024, 0x00000020, 0x00000001, 0x00070050, 0x00000013, 0x00000025, 0x00000023, 0x00000024,
    0x00000021, 0x00000022, 0x00050041, 0x00000026, 0x00000027, 0x00000018, 0x0000001a, 0x0003003e,
    0x00000027, 0x00000025, 0x00050041, 0x0000002f, 0x00000030, 0x0000002e, 0x0000001a, 0x0004003d,
    0x00000013, 0x00000031, 0x00000030, 0x00050085, 0x00000013, 0x00000032, 0x0000002b, 0x00000031,
    0x0003003e, 0x00000028, 0x00000032, 0x000100fd, 0x00010038,
};

static const uint32_t pc_novb_vert_spv[] = {
    0x07230203, 0x00010000, 0x0008000b, 0x00000033, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0008000f, 0x00000000, 0x00000004, 0x6e69616d, 0x00000000, 0x00000018, 0x0000001c, 0x00000028,
    0x00030003, 0x00000002, 0x000001c2, 0x00040005, 0x00000004, 0x6e69616d, 0x00000000, 0x00030005,
    0x0000000c, 0x00736f70, 0x00060005, 0x00000016, 0x505f6c67, 0x65567265, 0x78657472, 0x00000000,
    0x00060006, 0x00000016, 0x00000000, 0x505f6c67, 0x7469736f, 0x006e6f69, 0x00070006, 0x00000016,
    0x00000001, 0x505f6c67, 0x746e696f, 0x657a6953, 0x00000000, 0x00070006, 0x00000016, 0x00000002,
    0x435f6c67, 0x4470696c, 0x61747369, 0x0065636e, 0x00070006, 0x00000016, 0x00000003, 0x435f6c67,
    0x446c6c75, 0x61747369, 0x0065636e, 0x00030005, 0x00000018, 0x00000000, 0x00060005, 0x0000001c,
    0x565f6c67, 0x65747265, 0x646e4978, 0x00007865, 0x00040005, 0x00000028, 0x6f635f76, 0x0000006c,
    0x00030005, 0x0000002c, 0x00004350, 0x00040006, 0x0000002c, 0x00000000, 0x006c756d, 0x00030005,
    0x0000002e, 0x00006370, 0x00030047, 0x00000016, 0x00000002, 0x00050048, 0x00000016, 0x00000000,
    0x0000000b, 0x00000000, 0x00050048, 0x00000016, 0x00000001, 0x0000000b, 0x00000001, 0x00050048,
    0x00000016, 0x00000002, 0x0000000b, 0x00000003, 0x00050048, 0x00000016, 0x00000003, 0x0000000b,
    0x00000004, 0x00040047, 0x0000001c, 0x0000000b, 0x0000002a, 0x00040047, 0x00000028, 0x0000001e,
    0x00000000, 0x00030047, 0x0000002c, 0x00000002, 0x00050048, 0x0000002c, 0x00000000, 0x00000023,
    0x00000000, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000006,
    0x00000020, 0x00040017, 0x00000007, 0x00000006, 0x00000002, 0x00040015, 0x00000008, 0x00000020,
    0x00000000, 0x0004002b, 0x00000008, 0x00000009, 0x00000003, 0x0004001c, 0x0000000a, 0x00000007,
    0x00000009, 0x00040020, 0x0000000b, 0x00000007, 0x0000000a, 0x0004002b, 0x00000006, 0x0000000d,
    0xbf800000, 0x0005002c, 0x00000007, 0x0000000e, 0x0000000d, 0x0000000d, 0x0004002b, 0x00000006,
    0x0000000f, 0x40400000, 0x0005002c, 0x00000007, 0x00000010, 0x0000000f, 0x0000000d, 0x0005002c,
    0x00000007, 0x00000011, 0x0000000d, 0x0000000f, 0x0006002c, 0x0000000a, 0x00000012, 0x0000000e,
    0x00000010, 0x00000011, 0x00040017, 0x00000013, 0x00000006, 0x00000004, 0x0004002b, 0x00000008,
    0x00000014, 0x00000001, 0x0004001c, 0x00000015, 0x00000006, 0x00000014, 0x0006001e, 0x00000016,
    0x00000013, 0x00000006, 0x00000015, 0x00000015, 0x00040020, 0x00000017, 0x00000003, 0x00000016,
    0x0004003b, 0x00000017, 0x00000018, 0x00000003, 0x00040015, 0x00000019, 0x00000020, 0x00000001,
    0x0004002b, 0x00000019, 0x0000001a, 0x00000000, 0x00040020, 0x0000001b, 0x00000001, 0x00000019,
    0x0004003b, 0x0000001b, 0x0000001c, 0x00000001, 0x00040020, 0x0000001e, 0x00000007, 0x00000007,
    0x0004002b, 0x00000006, 0x00000021, 0x00000000, 0x0004002b, 0x00000006, 0x00000022, 0x3f800000,
    0x00040020, 0x00000026, 0x00000003, 0x00000013, 0x0004003b, 0x00000026, 0x00000028, 0x00000003,
    0x0004002b, 0x00000006, 0x00000029, 0x3f000000, 0x0004002b, 0x00000006, 0x0000002a, 0x3e800000,
    0x0007002c, 0x00000013, 0x0000002b, 0x00000022, 0x00000029, 0x0000002a, 0x00000022, 0x0003001e,
    0x0000002c, 0x00000013, 0x00040020, 0x0000002d, 0x00000009, 0x0000002c, 0x0004003b, 0x0000002d,
    0x0000002e, 0x00000009, 0x00040020, 0x0000002f, 0x00000009, 0x00000013, 0x00050036, 0x00000002,
    0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x0004003b, 0x0000000b, 0x0000000c,
    0x00000007, 0x0003003e, 0x0000000c, 0x00000012, 0x0004003d, 0x00000019, 0x0000001d, 0x0000001c,
    0x00050041, 0x0000001e, 0x0000001f, 0x0000000c, 0x0000001d, 0x0004003d, 0x00000007, 0x00000020,
    0x0000001f, 0x00050051, 0x00000006, 0x00000023, 0x00000020, 0x00000000, 0x00050051, 0x00000006,
    0x00000024, 0x00000020, 0x00000001, 0x00070050, 0x00000013, 0x00000025, 0x00000023, 0x00000024,
    0x00000021, 0x00000022, 0x00050041, 0x00000026, 0x00000027, 0x00000018, 0x0000001a, 0x0003003e,
    0x00000027, 0x00000025, 0x00050041, 0x0000002f, 0x00000030, 0x0000002e, 0x0000001a, 0x0004003d,
    0x00000013, 0x00000031, 0x00000030, 0x00050085, 0x00000013, 0x00000032, 0x0000002b, 0x00000031,
    0x0003003e, 0x00000028, 0x00000032, 0x000100fd, 0x00010038,
};

static const uint32_t pc_frag_spv[] = {
    0x07230203, 0x00010000, 0x0008000b, 0x00000019, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0007000f, 0x00000004, 0x00000004, 0x6e69616d, 0x00000000, 0x00000009, 0x00000018, 0x00030010,
    0x00000004, 0x00000007, 0x00030003, 0x00000002, 0x000001c2, 0x00040005, 0x00000004, 0x6e69616d,
    0x00000000, 0x00040005, 0x00000009, 0x6f635f6f, 0x0000006c, 0x00030005, 0x0000000e, 0x00004350,
    0x00040006, 0x0000000e, 0x00000000, 0x006c756d, 0x00030005, 0x00000010, 0x00006370, 0x00040005,
    0x00000018, 0x6f635f76, 0x0000006c, 0x00040047, 0x00000009, 0x0000001e, 0x00000000, 0x00030047,
    0x0000000e, 0x00000002, 0x00050048, 0x0000000e, 0x00000000, 0x00000023, 0x00000000, 0x00040047,
    0x00000018, 0x0000001e, 0x00000000, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002,
    0x00030016, 0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006, 0x00000004, 0x00040020,
    0x00000008, 0x00000003, 0x00000007, 0x0004003b, 0x00000008, 0x00000009, 0x00000003, 0x0004002b,
    0x00000006, 0x0000000a, 0x3f800000, 0x0004002b, 0x00000006, 0x0000000b, 0x3f000000, 0x0004002b,
    0x00000006, 0x0000000c, 0x3e800000, 0x0007002c, 0x00000007, 0x0000000d, 0x0000000a, 0x0000000b,
    0x0000000c, 0x0000000a, 0x0003001e, 0x0000000e, 0x00000007, 0x00040020, 0x0000000f, 0x00000009,
    0x0000000e, 0x0004003b, 0x0000000f, 0x00000010, 0x00000009, 0x00040015, 0x00000011, 0x00000020,
    0x00000001, 0x0004002b, 0x00000011, 0x00000012, 0x00000000, 0x00040020, 0x00000013, 0x00000009,
    0x00000007, 0x00040020, 0x00000017, 0x00000001, 0x00000007, 0x0004003b, 0x00000017, 0x00000018,
    0x00000001, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005,
    0x00050041, 0x00000013, 0x00000014, 0x00000010, 0x00000012, 0x0004003d, 0x00000007, 0x00000015,
    0x00000014, 0x00050085, 0x00000007, 0x00000016, 0x0000000d, 0x00000015, 0x0003003e, 0x00000009,
    0x00000016, 0x000100fd, 0x00010038,
};

static const uint32_t cb1_frag_spv[] = {
    0x07230203, 0x00010000, 0x0008000b, 0x00000040, 0x00000000, 0x00020011,
    0x00000001, 0x0006000b, 0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e,
    0x00000000, 0x0003000e, 0x00000000, 0x00000001, 0x0007000f, 0x00000004,
    0x00000004, 0x6e69616d, 0x00000000, 0x0000000c, 0x00000016, 0x00030010,
    0x00000004, 0x00000007, 0x00030003, 0x00000002, 0x000001c2, 0x00040005,
    0x00000004, 0x6e69616d, 0x00000000, 0x00030005, 0x00000008, 0x00786469,
    0x00060005, 0x0000000c, 0x465f6c67, 0x43676172, 0x64726f6f, 0x00000000,
    0x00050005, 0x00000016, 0x4374756f, 0x726f6c6f, 0x00000000, 0x00050005,
    0x0000003c, 0x65646e69, 0x6c626178, 0x00000065, 0x00040047, 0x0000000c,
    0x0000000b, 0x0000000f, 0x00040047, 0x00000016, 0x0000001e, 0x00000000,
    0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00040015,
    0x00000006, 0x00000020, 0x00000001, 0x00040020, 0x00000007, 0x00000007,
    0x00000006, 0x00030016, 0x00000009, 0x00000020, 0x00040017, 0x0000000a,
    0x00000009, 0x00000004, 0x00040020, 0x0000000b, 0x00000001, 0x0000000a,
    0x0004003b, 0x0000000b, 0x0000000c, 0x00000001, 0x00040015, 0x0000000d,
    0x00000020, 0x00000000, 0x0004002b, 0x0000000d, 0x0000000e, 0x00000000,
    0x00040020, 0x0000000f, 0x00000001, 0x00000009, 0x0004002b, 0x00000006,
    0x00000013, 0x0000000f, 0x00040020, 0x00000015, 0x00000003, 0x0000000a,
    0x0004003b, 0x00000015, 0x00000016, 0x00000003, 0x0004002b, 0x0000000d,
    0x00000017, 0x00000010, 0x0004001c, 0x00000018, 0x0000000a, 0x00000017,
    0x0004002b, 0x00000009, 0x00000019, 0x3d800000, 0x0004002b, 0x00000009,
    0x0000001a, 0x3f800000, 0x0007002c, 0x0000000a, 0x0000001b, 0x00000019,
    0x0000001a, 0x0000001a, 0x0000001a, 0x0004002b, 0x00000009, 0x0000001c,
    0x3e000000, 0x0007002c, 0x0000000a, 0x0000001d, 0x0000001c, 0x0000001a,
    0x0000001a, 0x0000001a, 0x0004002b, 0x00000009, 0x0000001e, 0x3e400000,
    0x0007002c, 0x0000000a, 0x0000001f, 0x0000001e, 0x0000001a, 0x0000001a,
    0x0000001a, 0x0004002b, 0x00000009, 0x00000020, 0x3e800000, 0x0007002c,
    0x0000000a, 0x00000021, 0x00000020, 0x0000001a, 0x0000001a, 0x0000001a,
    0x0004002b, 0x00000009, 0x00000022, 0x3ea00000, 0x0007002c, 0x0000000a,
    0x00000023, 0x00000022, 0x0000001a, 0x0000001a, 0x0000001a, 0x0004002b,
    0x00000009, 0x00000024, 0x3ec00000, 0x0007002c, 0x0000000a, 0x00000025,
    0x00000024, 0x0000001a, 0x0000001a, 0x0000001a, 0x0004002b, 0x00000009,
    0x00000026, 0x3ee00000, 0x0007002c, 0x0000000a, 0x00000027, 0x00000026,
    0x0000001a, 0x0000001a, 0x0000001a, 0x0004002b, 0x00000009, 0x00000028,
    0x3f000000, 0x0007002c, 0x0000000a, 0x00000029, 0x00000028, 0x0000001a,
    0x0000001a, 0x0000001a, 0x0004002b, 0x00000009, 0x0000002a, 0x3f100000,
    0x0007002c, 0x0000000a, 0x0000002b, 0x0000002a, 0x0000001a, 0x0000001a,
    0x0000001a, 0x0004002b, 0x00000009, 0x0000002c, 0x3f200000, 0x0007002c,
    0x0000000a, 0x0000002d, 0x0000002c, 0x0000001a, 0x0000001a, 0x0000001a,
    0x0004002b, 0x00000009, 0x0000002e, 0x3f300000, 0x0007002c, 0x0000000a,
    0x0000002f, 0x0000002e, 0x0000001a, 0x0000001a, 0x0000001a, 0x0004002b,
    0x00000009, 0x00000030, 0x3f400000, 0x0007002c, 0x0000000a, 0x00000031,
    0x00000030, 0x0000001a, 0x0000001a, 0x0000001a, 0x0004002b, 0x00000009,
    0x00000032, 0x3f500000, 0x0007002c, 0x0000000a, 0x00000033, 0x00000032,
    0x0000001a, 0x0000001a, 0x0000001a, 0x0004002b, 0x00000009, 0x00000034,
    0x3f600000, 0x0007002c, 0x0000000a, 0x00000035, 0x00000034, 0x0000001a,
    0x0000001a, 0x0000001a, 0x0004002b, 0x00000009, 0x00000036, 0x3f700000,
    0x0007002c, 0x0000000a, 0x00000037, 0x00000036, 0x0000001a, 0x0000001a,
    0x0000001a, 0x0007002c, 0x0000000a, 0x00000038, 0x0000001a, 0x0000001a,
    0x0000001a, 0x0000001a, 0x0013002c, 0x00000018, 0x00000039, 0x0000001b,
    0x0000001d, 0x0000001f, 0x00000021, 0x00000023, 0x00000025, 0x00000027,
    0x00000029, 0x0000002b, 0x0000002d, 0x0000002f, 0x00000031, 0x00000033,
    0x00000035, 0x00000037, 0x00000038, 0x00040020, 0x0000003b, 0x00000007,
    0x00000018, 0x00040020, 0x0000003d, 0x00000007, 0x0000000a, 0x00050036,
    0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005,
    0x0004003b, 0x00000007, 0x00000008, 0x00000007, 0x0004003b, 0x0000003b,
    0x0000003c, 0x00000007, 0x00050041, 0x0000000f, 0x00000010, 0x0000000c,
    0x0000000e, 0x0004003d, 0x00000009, 0x00000011, 0x00000010, 0x0004006e,
    0x00000006, 0x00000012, 0x00000011, 0x000500c7, 0x00000006, 0x00000014,
    0x00000012, 0x00000013, 0x0003003e, 0x00000008, 0x00000014, 0x0004003d,
    0x00000006, 0x0000003a, 0x00000008, 0x0003003e, 0x0000003c, 0x00000039,
    0x00050041, 0x0000003d, 0x0000003e, 0x0000003c, 0x0000003a, 0x0004003d,
    0x0000000a, 0x0000003f, 0x0000003e, 0x0003003e, 0x00000016, 0x0000003f,
    0x000100fd, 0x00010038,
};

static int test_graphics_indexed_ubo(struct vk_ctx *ctx)
{
    const uint32_t W = 32, H = 32;
    VkImage img;
    VkDeviceMemory img_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { W, H, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size, .memoryTypeIndex = mt,
    };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &img_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, img, img_mem, 0));

    VkImageView view;
    VkImageViewCreateInfo vci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &view));

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
    };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &ref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub,
    };
    VK_CHECK(vkCreateRenderPass(ctx->dev, &rpci, NULL, &rp));

    VkFramebuffer fb;
    VkFramebufferCreateInfo fci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .pAttachments = &view,
        .width = W, .height = H, .layers = 1,
    };
    VK_CHECK(vkCreateFramebuffer(ctx->dev, &fci, NULL, &fb));

    struct vert { float x, y, r, g, b; };
    const struct vert verts[4] = {
        { -1.0f, -1.0f, 1.0f, 0.5f, 0.25f },
        {  1.0f, -1.0f, 1.0f, 0.5f, 0.25f },
        {  1.0f,  1.0f, 1.0f, 0.5f, 0.25f },
        { -1.0f,  1.0f, 1.0f, 0.5f, 0.25f },
    };
    const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };
    const float ubo_data[4] = { 0.5f, 1.0f, 1.0f, 1.0f };

    VkBuffer vb, ib, ub, dst_buf;
    VkDeviceMemory vb_mem, ib_mem, ub_mem, dst_mem;
    VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (create_buffer(ctx, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, hv, &vb, &vb_mem)) return 1;
    if (create_buffer(ctx, sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, hv, &ib, &ib_mem)) return 1;
    if (create_buffer(ctx, sizeof(ubo_data), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, hv, &ub, &ub_mem)) return 1;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, hv, &dst_buf, &dst_mem)) return 1;

    void *p;
    VK_CHECK(vkMapMemory(ctx->dev, vb_mem, 0, sizeof(verts), 0, &p)); memcpy(p, verts, sizeof(verts)); vkUnmapMemory(ctx->dev, vb_mem);
    VK_CHECK(vkMapMemory(ctx->dev, ib_mem, 0, sizeof(indices), 0, &p)); memcpy(p, indices, sizeof(indices)); vkUnmapMemory(ctx->dev, ib_mem);
    VK_CHECK(vkMapMemory(ctx->dev, ub_mem, 0, sizeof(ubo_data), 0, &p)); memcpy(p, ubo_data, sizeof(ubo_data)); vkUnmapMemory(ctx->dev, ub_mem);

    VkDescriptorSetLayoutBinding bind = { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &bind,
    };
    VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &dslci, NULL, &dsl));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    VK_CHECK(vkCreateDescriptorPool(ctx->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &dsai, &ds));
    VkDescriptorBufferInfo dbi = { ub, 0, sizeof(ubo_data) };
    VkWriteDescriptorSet wds = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0,
        .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &dbi,
    };
    vkUpdateDescriptorSets(ctx->dev, 1, &wds, 0, NULL);

    VkPipelineLayout pl;
    VkPushConstantRange pcr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16 };
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr,
    };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));

    VkShaderModule vs, fs;
    if (create_shader_module(ctx->dev, tri_vert_spv, sizeof(tri_vert_spv), &vs)) return 1;
    if (create_shader_module(ctx->dev, pc_frag_spv, sizeof(pc_frag_spv), &fs)) return 1;
    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vib = { 0, sizeof(struct vert), VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription via[2] = {
        { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, 8 },
    };
    (void)vib; (void)via;
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0.0f, 1.0f };
    VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba,
    };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages, .pVertexInputState = &vi,
        .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = pl, .renderPass = rp,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateGraphicsPipelines(ctx->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    VkClearValue clear = { .color = { .float32 = { 0.0f, 0.0f, 0.0f, 1.0f } } };
    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
        .renderArea = { {0, 0}, {W, H} }, .clearValueCount = 1, .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    const float pc_vals[4] = { 0.5f, 1.0f, 1.0f, 1.0f };
    vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, pc_vals);
    vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(cmd, 3, 1, 0, 0, 0);
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy bic = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 },
    };
    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_buf, 1, &bic);
    if (submit_and_wait(ctx, cmd)) return 1;

    uint8_t *out;
    VK_CHECK(vkMapMemory(ctx->dev, dst_mem, 0, W * H * 4, 0, (void **)&out));
    uint8_t *px = &out[(16 * W + 16) * 4];
    int err = 0;
    /* Expected: (1.0*0.5, 0.5*1.0, 0.25*1.0, 1.0) = (128, 128, 64, 255) */
    if (abs((int)px[0] - 128) > 2 || abs((int)px[1] - 128) > 2 || abs((int)px[2] - 64) > 2 || px[3] != 255) {
        fprintf(stderr, "FAIL graphics_indexed_ubo: got=(%u,%u,%u,%u) exp=(128,128,64,255)\n",
                px[0], px[1], px[2], px[3]);
        err = 1;
    }
    vkUnmapMemory(ctx->dev, dst_mem);

    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, vs, NULL);
    vkDestroyShaderModule(ctx->dev, fs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyDescriptorPool(ctx->dev, dp, NULL);
    vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
    vkDestroyBuffer(ctx->dev, vb, NULL); vkFreeMemory(ctx->dev, vb_mem, NULL);
    vkDestroyBuffer(ctx->dev, ib, NULL); vkFreeMemory(ctx->dev, ib_mem, NULL);
    vkDestroyBuffer(ctx->dev, ub, NULL); vkFreeMemory(ctx->dev, ub_mem, NULL);
    vkDestroyBuffer(ctx->dev, dst_buf, NULL); vkFreeMemory(ctx->dev, dst_mem, NULL);
    vkDestroyFramebuffer(ctx->dev, fb, NULL);
    vkDestroyRenderPass(ctx->dev, rp, NULL);
    vkDestroyImageView(ctx->dev, view, NULL);
    vkDestroyImage(ctx->dev, img, NULL);
    vkFreeMemory(ctx->dev, img_mem, NULL);

    if (!err)
        printf("PASS graphics_indexed_ubo\n");
    return err;
}

static int test_graphics_indexed_no_ubo(struct vk_ctx *ctx)
{
    const uint32_t W = 32, H = 32;
    VkImage img; VkDeviceMemory img_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { W, H, 1 },
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &img));
    VkMemoryRequirements req; vkGetImageMemoryRequirements(ctx->dev, img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = mt };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &img_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, img, img_mem, 0));
    VkImageView view;
    VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &view));
    VkAttachmentDescription att = { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ref };
    VkRenderPass rp; VkRenderPassCreateInfo rpci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub };
    VK_CHECK(vkCreateRenderPass(ctx->dev, &rpci, NULL, &rp));
    VkFramebuffer fb; VkFramebufferCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &view, .width = W, .height = H, .layers = 1 };
    VK_CHECK(vkCreateFramebuffer(ctx->dev, &fci, NULL, &fb));
    const uint16_t indices[6] = { 0, 1, 2, 0, 1, 2 };
    VkBuffer ib, dst_buf; VkDeviceMemory ib_mem, dst_mem;
    VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (create_buffer(ctx, sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, hv, &ib, &ib_mem)) return 1;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, hv, &dst_buf, &dst_mem)) return 1;
    void *p; VK_CHECK(vkMapMemory(ctx->dev, ib_mem, 0, sizeof(indices), 0, &p)); memcpy(p, indices, sizeof(indices)); vkUnmapMemory(ctx->dev, ib_mem);
    VkPipelineLayout pl; VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));
    VkShaderModule vs, fs;
    if (create_shader_module(ctx->dev, tri_vert_spv, sizeof(tri_vert_spv), &vs)) return 1;
    if (create_shader_module(ctx->dev, tri_frag_spv, sizeof(tri_frag_spv), &fs)) return 1;
    VkPipelineShaderStageCreateInfo stages[2] = { { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" }, { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" } };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0.0f, 1.0f }; VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkGraphicsPipelineCreateInfo gpci = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = pl, .renderPass = rp };
    VkPipeline pipe; VK_CHECK(vkCreateGraphicsPipelines(ctx->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));
    VkCommandBuffer cmd; if (alloc_cmd(ctx, &cmd)) return 1;
    VkClearValue clear = { .color = { .float32 = { 0, 0, 0, 1 } } };
    VkRenderPassBeginInfo rpbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = { {0,0}, {W,H} }, .clearValueCount = 1, .pClearValues = &clear };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(cmd, 3, 1, 0, 0, 0);
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_buf, 1, &bic);
    if (submit_and_wait(ctx, cmd)) return 1;
    printf("PASS graphics_indexed_no_ubo\n");
    vkDestroyPipeline(ctx->dev, pipe, NULL); vkDestroyShaderModule(ctx->dev, vs, NULL); vkDestroyShaderModule(ctx->dev, fs, NULL); vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyBuffer(ctx->dev, ib, NULL); vkFreeMemory(ctx->dev, ib_mem, NULL); vkDestroyBuffer(ctx->dev, dst_buf, NULL); vkFreeMemory(ctx->dev, dst_mem, NULL);
    vkDestroyFramebuffer(ctx->dev, fb, NULL); vkDestroyRenderPass(ctx->dev, rp, NULL); vkDestroyImageView(ctx->dev, view, NULL); vkDestroyImage(ctx->dev, img, NULL); vkFreeMemory(ctx->dev, img_mem, NULL);
    return 0;
}

static int test_m2mf_blocklinear_gradient(struct vk_ctx *ctx)
{
    const uint32_t W = 64, H = 64;
    const VkDeviceSize size = (VkDeviceSize)W * H * 4;
    VkBuffer src_buf, dst_buf;
    VkDeviceMemory src_mem, dst_mem;
    if (create_buffer(ctx, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &src_buf, &src_mem)) return 1;
    if (create_buffer(ctx, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &dst_buf, &dst_mem)) return 1;

    uint8_t *src_px;
    VK_CHECK(vkMapMemory(ctx->dev, src_mem, 0, size, 0, (void **)&src_px));
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            uint8_t *p = &src_px[(y * W + x) * 4];
            p[0] = (uint8_t)(x * 4);
            p[1] = (uint8_t)(y * 4);
            p[2] = (uint8_t)((x ^ y) * 3);
            p[3] = 255;
        }
    }
    vkUnmapMemory(ctx->dev, src_mem);

    VkImage img;
    VkDeviceMemory img_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { W, H, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mt == UINT32_MAX) return 1;
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = mt,
    };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &img_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, img, img_mem, 0));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = ctx->cmd_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VK_CHECK(vkAllocateCommandBuffers(ctx->dev, &cbai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VK_CHECK(vkBeginCommandBuffer(cmd, &bi));

    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .image = img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b1);

    VkBufferImageCopy region = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { W, H, 1 },
    };
    vkCmdCopyBufferToImage(cmd, src_buf, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier b2 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .image = img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b2);

    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_buf, 1, &region);

    VK_CHECK(vkEndCommandBuffer(cmd));
    submit_and_wait(ctx, cmd);

    uint8_t *dst_px;
    VK_CHECK(vkMapMemory(ctx->dev, dst_mem, 0, size, 0, (void **)&dst_px));
    int mismatches = 0;
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            const uint8_t *p = &dst_px[(y * W + x) * 4];
            uint8_t er = (uint8_t)(x * 4), eg = (uint8_t)(y * 4), eb = (uint8_t)((x ^ y) * 3);
            if (p[0] != er || p[1] != eg || p[2] != eb || p[3] != 255) {
                if (mismatches < 5) {
                    fprintf(stderr, "FAIL m2mf_blocklinear_64x64 at (%u,%u): got=(%u,%u,%u,%u) exp=(%u,%u,%u,255)\n",
                            x, y, p[0], p[1], p[2], p[3], er, eg, eb);
                }
                mismatches++;
            }
        }
    }
    vkUnmapMemory(ctx->dev, dst_mem);

    vkFreeCommandBuffers(ctx->dev, ctx->cmd_pool, 1, &cmd);
    vkDestroyImage(ctx->dev, img, NULL);
    vkFreeMemory(ctx->dev, img_mem, NULL);
    vkDestroyBuffer(ctx->dev, src_buf, NULL);
    vkFreeMemory(ctx->dev, src_mem, NULL);
    vkDestroyBuffer(ctx->dev, dst_buf, NULL);
    vkFreeMemory(ctx->dev, dst_mem, NULL);

    if (mismatches) {
        fprintf(stderr, "FAIL m2mf_blocklinear_64x64 (%d mismatches)\n", mismatches);
        return 1;
    }
    printf("PASS m2mf_blocklinear_64x64\n");
    return 0;
}

static int test_graphics_bc1(struct vk_ctx *ctx)
{
    const uint32_t W = 64, H = 64;
    const uint32_t TW = 16, TH = 16; /* 4x4 BC1 blocks */
    /* Each BC1 block is 8 bytes: uint16 c0, uint16 c1, uint32 indices (0 = c0). */
    uint8_t bc1[16 * 8];
    memset(bc1, 0, sizeof(bc1));
    for (uint32_t by = 0; by < 4; by++) {
        for (uint32_t bx = 0; bx < 4; bx++) {
            uint8_t *blk = &bc1[(by * 4 + bx) * 8];
            /* Top-left (bx<2, by<2): pure red (0xF800); else pure green (0x07E0) */
            uint16_t c0 = (bx < 2 && by < 2) ? 0xF800 : 0x07E0;
            blk[0] = (uint8_t)(c0 & 0xff);
            blk[1] = (uint8_t)(c0 >> 8);
            blk[2] = blk[0];
            blk[3] = blk[1];
        }
    }

    VkBuffer stage;
    VkDeviceMemory stage_mem;
    if (create_buffer(ctx, sizeof(bc1), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &stage, &stage_mem)) return 1;
    void *mp;
    VK_CHECK(vkMapMemory(ctx->dev, stage_mem, 0, sizeof(bc1), 0, &mp));
    memcpy(mp, bc1, sizeof(bc1));
    vkUnmapMemory(ctx->dev, stage_mem);

    VkImage tex_img, rt_img;
    VkDeviceMemory tex_mem, rt_mem;
    VkImageCreateInfo tici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK,
        .extent = { TW, TH, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &tici, NULL, &tex_img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, tex_img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = mt };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &tex_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, tex_img, tex_mem, 0));

    VkImageCreateInfo rici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { W, H, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &rici, NULL, &rt_img));
    vkGetImageMemoryRequirements(ctx->dev, rt_img, &req);
    mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    mai.allocationSize = req.size; mai.memoryTypeIndex = mt;
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &rt_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, rt_img, rt_mem, 0));

    VkImageView tex_view, rt_view;
    VkImageViewCreateInfo tvci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = tex_img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &tvci, NULL, &tex_view));
    VkImageViewCreateInfo rvci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = rt_img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &rvci, NULL, &rt_view));

    VkSampler sampler;
    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    VK_CHECK(vkCreateSampler(ctx->dev, &sci, NULL, &sampler));

    VkDescriptorSetLayoutBinding dslb = {
        .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &dslb };
    VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &dslci, NULL, &dsl));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps };
    VK_CHECK(vkCreateDescriptorPool(ctx->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &dsai, &ds));
    VkDescriptorImageInfo dii = { .sampler = sampler, .imageView = tex_view, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wds = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii };
    vkUpdateDescriptorSets(ctx->dev, 1, &wds, 0, NULL);

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
    };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ref };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub };
    VK_CHECK(vkCreateRenderPass(ctx->dev, &rpci, NULL, &rp));
    VkFramebuffer fb;
    VkFramebufferCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &rt_view, .width = W, .height = H, .layers = 1 };
    VK_CHECK(vkCreateFramebuffer(ctx->dev, &fci, NULL, &fb));

    VkShaderModule vs, fs;
    if (create_shader_module(ctx->dev, tri_vert_spv, sizeof(tri_vert_spv), &vs)) return 1;
    if (create_shader_module(ctx->dev, tex_frag_spv, sizeof(tex_frag_spv), &fs)) return 1;
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));

    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkPipelineVertexInputStateCreateInfo vis = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ias = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0.0f, 1.0f };
    VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cbs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vis, .pInputAssemblyState = &ias, .pViewportState = &vps,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cbs,
        .layout = pl, .renderPass = rp,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateGraphicsPipelines(ctx->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    VkBuffer rb_buf; VkDeviceMemory rb_mem;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &rb_buf, &rb_mem)) return 1;

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo cbai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = ctx->cmd_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VK_CHECK(vkAllocateCommandBuffers(ctx->dev, &cbai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VK_CHECK(vkBeginCommandBuffer(cmd, &bi));

    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = 0, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .image = tex_img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
    VkBufferImageCopy treg = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { TW, TH, 1 } };
    vkCmdCopyBufferToImage(cmd, stage, tex_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &treg);
    VkImageMemoryBarrier b2 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .image = tex_img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b2);

    VkClearValue cv = { .color = { .float32 = { 0, 0, 0, 1 } } };
    VkRenderPassBeginInfo rpbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = { {0,0}, {W,H} }, .clearValueCount = 1, .pClearValues = &cv };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    VkBufferImageCopy rreg = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
    vkCmdCopyImageToBuffer(cmd, rt_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb_buf, 1, &rreg);
    VK_CHECK(vkEndCommandBuffer(cmd));
    submit_and_wait(ctx, cmd);

    uint8_t *px;
    VK_CHECK(vkMapMemory(ctx->dev, rb_mem, 0, W * H * 4, 0, (void **)&px));
    /* Check center of top-left quadrant (16,16) -> red, and bottom-right (48,48) -> green */
    const uint8_t *tl = &px[(16 * W + 16) * 4];
    const uint8_t *br = &px[(48 * W + 48) * 4];
    int fail = !(tl[0] > 240 && tl[1] < 10 && br[1] > 240 && br[0] < 10);
    if (fail)
        fprintf(stderr, "FAIL graphics_bc1: tl=(%u,%u,%u,%u) br=(%u,%u,%u,%u)\n",
                tl[0], tl[1], tl[2], tl[3], br[0], br[1], br[2], br[3]);
    else
        printf("PASS graphics_bc1\n");
    vkUnmapMemory(ctx->dev, rb_mem);

    vkFreeCommandBuffers(ctx->dev, ctx->cmd_pool, 1, &cmd);
    vkDestroyBuffer(ctx->dev, rb_buf, NULL); vkFreeMemory(ctx->dev, rb_mem, NULL);
    vkDestroyPipeline(ctx->dev, pipe, NULL); vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyShaderModule(ctx->dev, vs, NULL); vkDestroyShaderModule(ctx->dev, fs, NULL);
    vkDestroyFramebuffer(ctx->dev, fb, NULL); vkDestroyRenderPass(ctx->dev, rp, NULL);
    vkDestroyDescriptorPool(ctx->dev, dp, NULL); vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
    vkDestroySampler(ctx->dev, sampler, NULL);
    vkDestroyImageView(ctx->dev, tex_view, NULL); vkDestroyImageView(ctx->dev, rt_view, NULL);
    vkDestroyImage(ctx->dev, tex_img, NULL); vkFreeMemory(ctx->dev, tex_mem, NULL);
    vkDestroyImage(ctx->dev, rt_img, NULL); vkFreeMemory(ctx->dev, rt_mem, NULL);
    vkDestroyBuffer(ctx->dev, stage, NULL); vkFreeMemory(ctx->dev, stage_mem, NULL);
    return fail;
}

static int test_frag_depth(struct vk_ctx *ctx)
{
    const uint32_t W = 64, H = 64;
    VkImage col_img, ds_img;
    VkDeviceMemory col_mem, ds_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { W, H, 1 },
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &col_img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, col_img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = mt };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &col_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, col_img, col_mem, 0));

    ici.format = VK_FORMAT_D32_SFLOAT;
    ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &ds_img));
    vkGetImageMemoryRequirements(ctx->dev, ds_img, &req);
    mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    mai.allocationSize = req.size; mai.memoryTypeIndex = mt;
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &ds_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, ds_img, ds_mem, 0));

    VkImageView col_view, ds_view;
    VkImageViewCreateInfo vci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = col_img,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &col_view));
    vci.image = ds_img; vci.format = VK_FORMAT_D32_SFLOAT;
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &ds_view));

    VkAttachmentDescription atts[2] = {
        {
            .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        },
        {
            .format = VK_FORMAT_D32_SFLOAT, .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        },
    };
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference dref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &cref, .pDepthStencilAttachment = &dref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = atts, .subpassCount = 1, .pSubpasses = &sub };
    VK_CHECK(vkCreateRenderPass(ctx->dev, &rpci, NULL, &rp));
    VkImageView views[2] = { col_view, ds_view };
    VkFramebuffer fb;
    VkFramebufferCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 2, .pAttachments = views, .width = W, .height = H, .layers = 1 };
    VK_CHECK(vkCreateFramebuffer(ctx->dev, &fci, NULL, &fb));

    VkShaderModule vs, fs;
    if (create_shader_module(ctx->dev, frag_depth_vert_spv, sizeof(frag_depth_vert_spv), &vs)) return 1;
    if (create_shader_module(ctx->dev, frag_depth_frag_spv, sizeof(frag_depth_frag_spv), &fs)) return 1;
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));
    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkPipelineVertexInputStateCreateInfo vis = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ias = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0.0f, 1.0f };
    VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineDepthStencilStateCreateInfo dss = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cbs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vis, .pInputAssemblyState = &ias, .pViewportState = &vps,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &dss, .pColorBlendState = &cbs,
        .layout = pl, .renderPass = rp,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateGraphicsPipelines(ctx->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    VkBuffer rb; VkDeviceMemory rb_mem;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &rb, &rb_mem)) return 1;

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    VkClearValue cvs[2] = {
        { .color = { .float32 = { 0, 0, 0, 1 } } },
        { .depthStencil = { .depth = 0.5f, .stencil = 0 } },
    };
    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
        .renderArea = { {0, 0}, {W, H} }, .clearValueCount = 2, .pClearValues = cvs,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy reg = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
    vkCmdCopyImageToBuffer(cmd, col_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &reg);
    if (submit_and_wait(ctx, cmd)) return 1;

    uint8_t *px;
    VK_CHECK(vkMapMemory(ctx->dev, rb_mem, 0, W * H * 4, 0, (void **)&px));
    const uint8_t *p1 = &px[(16 * W + 16) * 4];
    const uint8_t *p2 = &px[(48 * W + 48) * 4];
    int fail = !(abs((int)p1[0] - 49) <= 3 && abs((int)p2[0] - 97) <= 3 && p1[1] >= 126 && p2[1] >= 126);
    if (fail)
        fprintf(stderr, "FAIL graphics_frag_depth: p1=(%u,%u,%u,%u) p2=(%u,%u,%u,%u)\n",
                p1[0], p1[1], p1[2], p1[3], p2[0], p2[1], p2[2], p2[3]);
    else
        printf("PASS graphics_frag_depth\n");
    vkUnmapMemory(ctx->dev, rb_mem);

    vkDestroyBuffer(ctx->dev, rb, NULL); vkFreeMemory(ctx->dev, rb_mem, NULL);
    vkDestroyPipeline(ctx->dev, pipe, NULL); vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyShaderModule(ctx->dev, vs, NULL); vkDestroyShaderModule(ctx->dev, fs, NULL);
    vkDestroyFramebuffer(ctx->dev, fb, NULL); vkDestroyRenderPass(ctx->dev, rp, NULL);
    vkDestroyImageView(ctx->dev, col_view, NULL); vkDestroyImageView(ctx->dev, ds_view, NULL);
    vkDestroyImage(ctx->dev, col_img, NULL); vkFreeMemory(ctx->dev, col_mem, NULL);
    vkDestroyImage(ctx->dev, ds_img, NULL); vkFreeMemory(ctx->dev, ds_mem, NULL);
    return fail;
}

static int test_compute_image_rw(struct vk_ctx *ctx)
{
    const uint32_t W = 4, H = 4;
    VkImage imgs[2];
    VkDeviceMemory img_mems[2];
    VkImageView views[2];
    for (int i = 0; i < 2; i++) {
        VkImageCreateInfo ici = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_R32_UINT, .extent = { W, H, 1 },
            .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &imgs[i]));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(ctx->dev, imgs[i], &req);
        uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = mt,
        };
        VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &img_mems[i]));
        VK_CHECK(vkBindImageMemory(ctx->dev, imgs[i], img_mems[i], 0));
        VkImageViewCreateInfo vci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = imgs[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R32_UINT,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &views[i]));
    }

    VkBuffer src_buf, dst_buf;
    VkDeviceMemory src_mem, dst_mem;
    VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, hv, &src_buf, &src_mem)) return 1;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, hv, &dst_buf, &dst_mem)) return 1;

    uint32_t *in_p;
    VK_CHECK(vkMapMemory(ctx->dev, src_mem, 0, W * H * 4, 0, (void **)&in_p));
    for (uint32_t i = 0; i < W * H; i++) in_p[i] = 10u + i;
    vkUnmapMemory(ctx->dev, src_mem);

    VkDescriptorSetLayoutBinding binds[2] = {
        { 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = binds,
    };
    VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &dslci, NULL, &dsl));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    VK_CHECK(vkCreateDescriptorPool(ctx->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &dsai, &ds));
    VkDescriptorImageInfo diis[2] = {
        { .imageView = views[0], .imageLayout = VK_IMAGE_LAYOUT_GENERAL },
        { .imageView = views[1], .imageLayout = VK_IMAGE_LAYOUT_GENERAL },
    };
    VkWriteDescriptorSet writes[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &diis[0] },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &diis[1] },
    };
    vkUpdateDescriptorSets(ctx->dev, 2, writes, 0, NULL);

    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl,
    };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));
    VkShaderModule cs;
    if (create_shader_module(ctx->dev, comp_img_rw_comp_spv, sizeof(comp_img_rw_comp_spv), &cs)) return 1;
    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = cs, .pName = "main" },
        .layout = pl,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateComputePipelines(ctx->dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    VkImageMemoryBarrier b0[2] = {
        { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
          .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
          .image = imgs[0], .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } },
        { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
          .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
          .image = imgs[1], .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 2, b0);
    VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
    vkCmdCopyBufferToImage(cmd, src_buf, imgs[0], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL, .image = imgs[0],
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b1);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cmd, 1, 1, 1);
    VkImageMemoryBarrier b2 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .image = imgs[1],
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b2);
    vkCmdCopyImageToBuffer(cmd, imgs[1], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_buf, 1, &bic);
    if (submit_and_wait(ctx, cmd)) return 1;

    uint32_t *out;
    VK_CHECK(vkMapMemory(ctx->dev, dst_mem, 0, W * H * 4, 0, (void **)&out));
    int err = 0;
    for (uint32_t i = 0; i < W * H; i++) {
        uint32_t exp = (10u + i) * 3u + 1u;
        if (out[i] != exp) {
            fprintf(stderr, "FAIL compute_image_rw[%u]: got=%u exp=%u\n", i, out[i], exp);
            err = 1;
            break;
        }
    }
    vkUnmapMemory(ctx->dev, dst_mem);

    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, cs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyDescriptorPool(ctx->dev, dp, NULL);
    vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
    vkDestroyBuffer(ctx->dev, src_buf, NULL); vkFreeMemory(ctx->dev, src_mem, NULL);
    vkDestroyBuffer(ctx->dev, dst_buf, NULL); vkFreeMemory(ctx->dev, dst_mem, NULL);
    for (int i = 0; i < 2; i++) {
        vkDestroyImageView(ctx->dev, views[i], NULL);
        vkDestroyImage(ctx->dev, imgs[i], NULL);
        vkFreeMemory(ctx->dev, img_mems[i], NULL);
    }

    if (!err)
        printf("PASS compute_image_rw (4x4 imageLoad+imageStore)\n");
    return err;
}

static int test_d24_s8_depth_bounds(struct vk_ctx *ctx)
{
    const uint32_t W = 64, H = 64;
    VkImage col_img, ds_img;
    VkDeviceMemory col_mem, ds_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { W, H, 1 },
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &col_img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, col_img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = mt };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &col_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, col_img, col_mem, 0));

    ici.format = VK_FORMAT_D24_UNORM_S8_UINT;
    ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &ds_img));
    vkGetImageMemoryRequirements(ctx->dev, ds_img, &req);
    mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    mai.allocationSize = req.size; mai.memoryTypeIndex = mt;
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &ds_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, ds_img, ds_mem, 0));

    VkImageView col_view, ds_view;
    VkImageViewCreateInfo vci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = col_img,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &col_view));
    vci.image = ds_img; vci.format = VK_FORMAT_D24_UNORM_S8_UINT;
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &ds_view));

    VkAttachmentDescription atts[2] = {
        {
            .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        },
        {
            .format = VK_FORMAT_D24_UNORM_S8_UINT, .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        },
    };
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference dref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &cref, .pDepthStencilAttachment = &dref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = atts, .subpassCount = 1, .pSubpasses = &sub };
    VK_CHECK(vkCreateRenderPass(ctx->dev, &rpci, NULL, &rp));
    VkImageView views[2] = { col_view, ds_view };
    VkFramebuffer fb;
    VkFramebufferCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 2, .pAttachments = views, .width = W, .height = H, .layers = 1 };
    VK_CHECK(vkCreateFramebuffer(ctx->dev, &fci, NULL, &fb));

    VkShaderModule vs, fs;
    if (create_shader_module(ctx->dev, frag_depth_vert_spv, sizeof(frag_depth_vert_spv), &vs)) return 1;
    if (create_shader_module(ctx->dev, frag_depth_frag_spv, sizeof(frag_depth_frag_spv), &fs)) return 1;
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));
    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkPipelineVertexInputStateCreateInfo vis = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ias = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0.0f, 1.0f };
    VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkStencilOpState sop = {
        .failOp = VK_STENCIL_OP_KEEP, .passOp = VK_STENCIL_OP_REPLACE, .depthFailOp = VK_STENCIL_OP_KEEP,
        .compareOp = VK_COMPARE_OP_ALWAYS, .compareMask = 0xff, .writeMask = 0xff, .reference = 0x5a,
    };
    VkPipelineDepthStencilStateCreateInfo dss = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS,
        .depthBoundsTestEnable = VK_TRUE, .minDepthBounds = 0.25f, .maxDepthBounds = 0.75f,
        .stencilTestEnable = VK_TRUE, .front = sop, .back = sop,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cbs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vis, .pInputAssemblyState = &ias, .pViewportState = &vps,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &dss, .pColorBlendState = &cbs,
        .layout = pl, .renderPass = rp,
    };
    VkPipeline pipe;
    VK_CHECK(vkCreateGraphicsPipelines(ctx->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    VkBuffer rb, srb, drb; VkDeviceMemory rb_mem, srb_mem, drb_mem;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &rb, &rb_mem)) return 1;
    if (create_buffer(ctx, W * H, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &srb, &srb_mem)) return 1;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &drb, &drb_mem)) return 1;
    {
        void *tmp;
        VK_CHECK(vkMapMemory(ctx->dev, srb_mem, 0, W * H, 0, &tmp));
        memset(tmp, 0xaa, W * H);
        vkUnmapMemory(ctx->dev, srb_mem);
        VK_CHECK(vkMapMemory(ctx->dev, drb_mem, 0, W * H * 4, 0, &tmp));
        memset(tmp, 0xbb, W * H * 4);
        vkUnmapMemory(ctx->dev, drb_mem);
    }

    VkCommandBuffer cmd;
    if (alloc_cmd(ctx, &cmd)) return 1;
    VkClearValue cvs[2] = {
        { .color = { .float32 = { 0, 0, 0, 1 } } },
        { .depthStencil = { .depth = 0.5f, .stencil = 1 } },
    };
    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
        .renderArea = { {0, 0}, {W, H} }, .clearValueCount = 2, .pClearValues = cvs,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    VkImageMemoryBarrier dsb = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .image = ds_img,
        .subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &dsb);
    VkBufferImageCopy reg = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
    vkCmdCopyImageToBuffer(cmd, col_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &reg);
    VkBufferImageCopy sreg = { .imageSubresource = { VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
    vkCmdCopyImageToBuffer(cmd, ds_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, srb, 1, &sreg);
    VkBufferImageCopy dreg = { .imageSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
    vkCmdCopyImageToBuffer(cmd, ds_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, drb, 1, &dreg);
    if (submit_and_wait(ctx, cmd)) return 1;

    uint8_t *px, *spx, *dpx;
    VK_CHECK(vkMapMemory(ctx->dev, rb_mem, 0, W * H * 4, 0, (void **)&px));
    VK_CHECK(vkMapMemory(ctx->dev, srb_mem, 0, W * H, 0, (void **)&spx));
    VK_CHECK(vkMapMemory(ctx->dev, drb_mem, 0, W * H * 4, 0, (void **)&dpx));
    const uint8_t *p1 = &px[(16 * W + 16) * 4];
    const uint8_t *p2 = &px[(48 * W + 48) * 4];
    uint8_t s1 = spx[16 * W + 16];
    uint8_t s2 = spx[48 * W + 48];
    const uint8_t *d1 = &dpx[(16 * W + 16) * 4];
    int fail = !(abs((int)p1[0] - 49) <= 3 && abs((int)p2[0] - 97) <= 3 &&
                 p1[1] >= 126 && p2[1] >= 126 && s1 == 0x5a && s2 == 0x5a);
    if (fail)
        fprintf(stderr, "FAIL d24_s8_depth_bounds: p1=(%u,%u,%u,%u) p2=(%u,%u,%u,%u) s1=0x%02x s2=0x%02x d1=(%02x,%02x,%02x,%02x)\n",
                p1[0], p1[1], p1[2], p1[3], p2[0], p2[1], p2[2], p2[3], s1, s2, d1[0], d1[1], d1[2], d1[3]);
    else
        printf("PASS d24_s8_depth_bounds\n");
    vkUnmapMemory(ctx->dev, rb_mem);
    vkUnmapMemory(ctx->dev, srb_mem);
    vkUnmapMemory(ctx->dev, drb_mem);

    vkFreeCommandBuffers(ctx->dev, ctx->cmd_pool, 1, &cmd);
    vkDestroyBuffer(ctx->dev, rb, NULL); vkFreeMemory(ctx->dev, rb_mem, NULL);
    vkDestroyBuffer(ctx->dev, srb, NULL); vkFreeMemory(ctx->dev, srb_mem, NULL);
    vkDestroyBuffer(ctx->dev, drb, NULL); vkFreeMemory(ctx->dev, drb_mem, NULL);
    vkDestroyPipeline(ctx->dev, pipe, NULL); vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyShaderModule(ctx->dev, vs, NULL); vkDestroyShaderModule(ctx->dev, fs, NULL);
    vkDestroyFramebuffer(ctx->dev, fb, NULL); vkDestroyRenderPass(ctx->dev, rp, NULL);
    vkDestroyImageView(ctx->dev, col_view, NULL); vkDestroyImageView(ctx->dev, ds_view, NULL);
    vkDestroyImage(ctx->dev, col_img, NULL); vkFreeMemory(ctx->dev, col_mem, NULL);
    vkDestroyImage(ctx->dev, ds_img, NULL); vkFreeMemory(ctx->dev, ds_mem, NULL);
    return fail;
}

static int test_instanced_divisor(struct vk_ctx *ctx)
{
    const uint32_t W = 32, H = 32;
    VkImage img;
    VkDeviceMemory img_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { W, H, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size, .memoryTypeIndex = mt,
    };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &img_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, img, img_mem, 0));

    VkImageView view;
    VkImageViewCreateInfo vci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &view));

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
    };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &ref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub,
    };
    VK_CHECK(vkCreateRenderPass(ctx->dev, &rpci, NULL, &rp));

    VkFramebuffer fb;
    VkFramebufferCreateInfo fci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .pAttachments = &view,
        .width = W, .height = H, .layers = 1,
    };
    VK_CHECK(vkCreateFramebuffer(ctx->dev, &fci, NULL, &fb));

    const float verts[4][2] = {
        { -1.0f, -1.0f }, {  1.0f, -1.0f },
        {  1.0f,  1.0f }, { -1.0f,  1.0f },
    };
    float inst_colors[8][4];
    for (int i = 0; i < 8; i++) {
        inst_colors[i][0] = ((i + 1) * 10) / 255.0f;
        inst_colors[i][1] = 0.25f;
        inst_colors[i][2] = 0.5f;
        inst_colors[i][3] = 1.0f;
    }
    const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };

    VkBuffer vb, ib_inst, ib, dst_buf;
    VkDeviceMemory vb_mem, ib_inst_mem, ib_mem, dst_mem;
    VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (create_buffer(ctx, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, hv, &vb, &vb_mem)) return 1;
    if (create_buffer(ctx, sizeof(inst_colors), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, hv, &ib_inst, &ib_inst_mem)) return 1;
    if (create_buffer(ctx, sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, hv, &ib, &ib_mem)) return 1;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, hv, &dst_buf, &dst_mem)) return 1;

    void *p;
    VK_CHECK(vkMapMemory(ctx->dev, vb_mem, 0, sizeof(verts), 0, &p)); memcpy(p, verts, sizeof(verts)); vkUnmapMemory(ctx->dev, vb_mem);
    VK_CHECK(vkMapMemory(ctx->dev, ib_inst_mem, 0, sizeof(inst_colors), 0, &p)); memcpy(p, inst_colors, sizeof(inst_colors)); vkUnmapMemory(ctx->dev, ib_inst_mem);
    VK_CHECK(vkMapMemory(ctx->dev, ib_mem, 0, sizeof(indices), 0, &p)); memcpy(p, indices, sizeof(indices)); vkUnmapMemory(ctx->dev, ib_mem);

    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));

    VkShaderModule vs, fs;
    if (create_shader_module(ctx->dev, instanced_div_vert_spv, sizeof(instanced_div_vert_spv), &vs)) return 1;
    if (create_shader_module(ctx->dev, instanced_div_frag_spv, sizeof(instanced_div_frag_spv), &fs)) return 1;

    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vbd[2] = {
        { .binding = 0, .stride = 8, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX },
        { .binding = 1, .stride = 16, .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE },
    };
    VkVertexInputAttributeDescription vad[2] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = 0 },
        { .location = 1, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 0 },
    };
    VkVertexInputBindingDivisorDescriptionEXT div_desc = { .binding = 1, .divisor = 4 };
    VkPipelineVertexInputDivisorStateCreateInfoEXT div_ci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_EXT,
        .vertexBindingDivisorCount = 1,
        .pVertexBindingDivisors = &div_desc,
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .pNext = &div_ci,
        .vertexBindingDescriptionCount = 2, .pVertexBindingDescriptions = vbd,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = vad,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0.0f, 1.0f };
    VkRect2D sc = { { 0, 0 }, { W, H } };
    VkPipelineViewportStateCreateInfo vs_ci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkPipeline pipe;
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vs_ci, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pColorBlendState = &cb, .layout = pl, .renderPass = rp,
    };
    VK_CHECK(vkCreateGraphicsPipelines(ctx->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = ctx->cmd_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    VK_CHECK(vkAllocateCommandBuffers(ctx->dev, &cbai, &cmd));
    VkCommandBufferBeginInfo cbbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VK_CHECK(vkBeginCommandBuffer(cmd, &cbbi));

    VkClearValue clear = { .color = { .float32 = { 0, 0, 0, 1 } } };
    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp, .framebuffer = fb, .renderArea = { { 0, 0 }, { W, H } },
        .clearValueCount = 1, .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkBuffer vbs[2] = { vb, ib_inst };
    VkDeviceSize offs[2] = { 0, 0 };
    vkCmdBindVertexBuffers(cmd, 0, 2, vbs, offs);
    vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(cmd, 6, 4, 0, 0, 3);
    vkCmdEndRenderPass(cmd);

    VkBufferImageCopy region = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { W, H, 1 },
    };
    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_buf, 1, &region);

    if (submit_and_wait(ctx, cmd)) return 1;

    uint8_t *px = NULL;
    VK_CHECK(vkMapMemory(ctx->dev, dst_mem, 0, W * H * 4, 0, (void **)&px));
    uint8_t r0 = px[(16 * W + 4) * 4];
    uint8_t r1 = px[(16 * W + 12) * 4];
    uint8_t r2 = px[(16 * W + 20) * 4];
    uint8_t r3 = px[(16 * W + 28) * 4];
    vkUnmapMemory(ctx->dev, dst_mem);

    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, vs, NULL);
    vkDestroyShaderModule(ctx->dev, fs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyBuffer(ctx->dev, vb, NULL); vkFreeMemory(ctx->dev, vb_mem, NULL);
    vkDestroyBuffer(ctx->dev, ib_inst, NULL); vkFreeMemory(ctx->dev, ib_inst_mem, NULL);
    vkDestroyBuffer(ctx->dev, ib, NULL); vkFreeMemory(ctx->dev, ib_mem, NULL);
    vkDestroyBuffer(ctx->dev, dst_buf, NULL); vkFreeMemory(ctx->dev, dst_mem, NULL);
    vkDestroyFramebuffer(ctx->dev, fb, NULL);
    vkDestroyRenderPass(ctx->dev, rp, NULL);
    vkDestroyImageView(ctx->dev, view, NULL);
    vkDestroyImage(ctx->dev, img, NULL);
    vkFreeMemory(ctx->dev, img_mem, NULL);

    if (r0 != 40 || r1 != 40 || r2 != 40 || r3 != 40) {
        fprintf(stderr, "FAIL instanced_divisor: got R=(%u,%u,%u,%u) expected (40,40,40,40)\n",
                r0, r1, r2, r3);
        return 1;
    }
    printf("PASS instanced_divisor (R=%u,%u,%u,%u)\n", r0, r1, r2, r3);
    return 0;
}

static int test_instanced_divisor_u32_crossover(struct vk_ctx *ctx)
{
    const uint32_t W = 64, H = 32;
    VkImage img;
    VkDeviceMemory img_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { W, H, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &ici, NULL, &img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, img, &req);
    uint32_t mt = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size, .memoryTypeIndex = mt,
    };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &img_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, img, img_mem, 0));

    VkImageView view;
    VkImageViewCreateInfo vci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &vci, NULL, &view));

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
    };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &ref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub,
    };
    VK_CHECK(vkCreateRenderPass(ctx->dev, &rpci, NULL, &rp));

    VkFramebuffer fb;
    VkFramebufferCreateInfo fci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .pAttachments = &view,
        .width = W, .height = H, .layers = 1,
    };
    VK_CHECK(vkCreateFramebuffer(ctx->dev, &fci, NULL, &fb));

    /* Tile width is 0.5 in shader (-1 + slot*0.5 .. -1 + (slot+1)*0.5),
     * so we draw instances 0..3 -> slots 0..3, then a second draw with
     * firstInstance = 3, instanceCount = 4? No, use 1 draw with 4 instances
     * and UINT32 indices across 4 draws inside 1 cmdbuf: (1,3), (2,3), (4,0), (4,3)!
     */
    const float verts[4][2] = {
        { -1.0f, -1.0f }, {  1.0f, -1.0f },
        {  1.0f,  1.0f }, { -1.0f,  1.0f },
    };
    float inst_colors[12][4];
    for (int i = 0; i < 12; i++) {
        inst_colors[i][0] = ((i + 1) * 10) / 255.0f;
        inst_colors[i][1] = 0.25f;
        inst_colors[i][2] = 0.5f;
        inst_colors[i][3] = 1.0f;
    }
    const uint32_t indices[6] = { 0, 1, 2, 0, 2, 3 };

    VkBuffer vb, ib_inst, ib, dst_buf;
    VkDeviceMemory vb_mem, ib_inst_mem, ib_mem, dst_mem;
    VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (create_buffer(ctx, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, hv, &vb, &vb_mem)) return 1;
    if (create_buffer(ctx, sizeof(inst_colors), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, hv, &ib_inst, &ib_inst_mem)) return 1;
    if (create_buffer(ctx, sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, hv, &ib, &ib_mem)) return 1;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, hv, &dst_buf, &dst_mem)) return 1;

    void *p;
    VK_CHECK(vkMapMemory(ctx->dev, vb_mem, 0, sizeof(verts), 0, &p)); memcpy(p, verts, sizeof(verts)); vkUnmapMemory(ctx->dev, vb_mem);
    VK_CHECK(vkMapMemory(ctx->dev, ib_inst_mem, 0, sizeof(inst_colors), 0, &p)); memcpy(p, inst_colors, sizeof(inst_colors)); vkUnmapMemory(ctx->dev, ib_inst_mem);
    VK_CHECK(vkMapMemory(ctx->dev, ib_mem, 0, sizeof(indices), 0, &p)); memcpy(p, indices, sizeof(indices)); vkUnmapMemory(ctx->dev, ib_mem);

    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));

    VkShaderModule vs, fs;
    if (create_shader_module(ctx->dev, instanced_div_vert_spv, sizeof(instanced_div_vert_spv), &vs)) return 1;
    if (create_shader_module(ctx->dev, instanced_div_frag_spv, sizeof(instanced_div_frag_spv), &fs)) return 1;

    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vbd[2] = {
        { .binding = 0, .stride = 8, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX },
        { .binding = 1, .stride = 16, .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE },
    };
    VkVertexInputAttributeDescription vad[2] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = 0 },
        { .location = 1, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 0 },
    };
    VkVertexInputBindingDivisorDescriptionEXT div_desc = { .binding = 1, .divisor = 4 };
    VkPipelineVertexInputDivisorStateCreateInfoEXT div_ci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_EXT,
        .vertexBindingDivisorCount = 1,
        .pVertexBindingDivisors = &div_desc,
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .pNext = &div_ci,
        .vertexBindingDescriptionCount = 2, .pVertexBindingDescriptions = vbd,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = vad,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0.0f, 1.0f };
    VkRect2D sc = { { 0, 0 }, { W, H } };
    VkPipelineViewportStateCreateInfo vs_ci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkPipeline pipe;
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vs_ci, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pColorBlendState = &cb, .layout = pl, .renderPass = rp,
    };
    VK_CHECK(vkCreateGraphicsPipelines(ctx->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = ctx->cmd_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    VK_CHECK(vkAllocateCommandBuffers(ctx->dev, &cbai, &cmd));
    VkCommandBufferBeginInfo cbbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VK_CHECK(vkBeginCommandBuffer(cmd, &cbbi));

    VkClearValue clear = { .color = { .float32 = { 0, 0, 0, 1 } } };
    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp, .framebuffer = fb, .renderArea = { { 0, 0 }, { W, H } },
        .clearValueCount = 1, .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkBuffer vbs[2] = { vb, ib_inst };
    VkDeviceSize offs[2] = { 0, 0 };
    vkCmdBindVertexBuffers(cmd, 0, 2, vbs, offs);
    vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cmd, 6, 6, 0, 0, 3);
    vkCmdEndRenderPass(cmd);

    VkBufferImageCopy region = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { W, H, 1 },
    };
    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_buf, 1, &region);

    if (submit_and_wait(ctx, cmd)) return 1;

    uint8_t *px = NULL;
    VK_CHECK(vkMapMemory(ctx->dev, dst_mem, 0, W * H * 4, 0, (void **)&px));
    /* inst 0..3 -> x in [0..64), each slot 16 px wide; inst 4,5 go off right edge (x>=64) unless viewport allows:
     * check slots 0..3 (centers 8, 24, 40, 56) */
    uint8_t r0 = px[(16 * W + 8) * 4];
    uint8_t r1 = px[(16 * W + 24) * 4];
    uint8_t r2 = px[(16 * W + 40) * 4];
    uint8_t r3 = px[(16 * W + 56) * 4];
    vkUnmapMemory(ctx->dev, dst_mem);

    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, vs, NULL);
    vkDestroyShaderModule(ctx->dev, fs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyBuffer(ctx->dev, vb, NULL); vkFreeMemory(ctx->dev, vb_mem, NULL);
    vkDestroyBuffer(ctx->dev, ib_inst, NULL); vkFreeMemory(ctx->dev, ib_inst_mem, NULL);
    vkDestroyBuffer(ctx->dev, ib, NULL); vkFreeMemory(ctx->dev, ib_mem, NULL);
    vkDestroyBuffer(ctx->dev, dst_buf, NULL); vkFreeMemory(ctx->dev, dst_mem, NULL);
    vkDestroyFramebuffer(ctx->dev, fb, NULL);
    vkDestroyRenderPass(ctx->dev, rp, NULL);
    vkDestroyImageView(ctx->dev, view, NULL);
    vkDestroyImage(ctx->dev, img, NULL);
    vkFreeMemory(ctx->dev, img_mem, NULL);

    if (r0 != 40 || r1 != 40 || r2 != 40 || r3 != 40) {
        fprintf(stderr, "FAIL instanced_divisor_u32: got R=(%u,%u,%u,%u) expected (40,40,40,40)\n",
                r0, r1, r2, r3);
        return 1;
    }
    printf("PASS instanced_divisor_u32 (R=%u,%u,%u,%u)\n", r0, r1, r2, r3);
    return 0;
}

static int test_sampler_lod_cts(struct vk_ctx *ctx)
{
    const uint32_t TEX_W = 32, TEX_H = 32, MIP_LEVELS = 6;
    const uint32_t W = 16, H = 16;

    VkImage tex, rt;
    VkDeviceMemory tex_mem, rt_mem;
    VkImageCreateInfo tci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { TEX_W, TEX_H, 1 },
        .mipLevels = MIP_LEVELS, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &tci, NULL, &tex));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->dev, tex, &req);
    uint32_t mt_dev = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = mt_dev };
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &tex_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, tex, tex_mem, 0));

    VkImageCreateInfo rtci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { W, H, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VK_CHECK(vkCreateImage(ctx->dev, &rtci, NULL, &rt));
    vkGetImageMemoryRequirements(ctx->dev, rt, &req);
    mt_dev = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    mai.allocationSize = req.size; mai.memoryTypeIndex = mt_dev;
    VK_CHECK(vkAllocateMemory(ctx->dev, &mai, NULL, &rt_mem));
    VK_CHECK(vkBindImageMemory(ctx->dev, rt, rt_mem, 0));

    VkImageView tex_view, rt_view;
    VkImageViewCreateInfo tvci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = tex, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, MIP_LEVELS, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &tvci, NULL, &tex_view));
    VkImageViewCreateInfo rtvci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = rt, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(ctx->dev, &rtvci, NULL, &rt_view));

    /* Distinct solid color per mip: L=0 -> 0, L=1 -> 40, L=2 -> 80, L=3 -> 120, L=4 -> 160, L=5 -> 200 */
    VkBuffer src_buf, dst_buf;
    VkDeviceMemory src_mem, dst_mem;
    VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    size_t src_off[6];
    size_t total_src = 0;
    for (uint32_t l = 0; l < MIP_LEVELS; l++) {
        uint32_t lw = TEX_W >> l;
        uint32_t lh = TEX_H >> l;
        src_off[l] = total_src;
        total_src += (size_t)lw * lh * 4;
    }
    if (create_buffer(ctx, total_src, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, hv, &src_buf, &src_mem)) return 1;
    if (create_buffer(ctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, hv, &dst_buf, &dst_mem)) return 1;

    uint8_t *sp = NULL;
    VK_CHECK(vkMapMemory(ctx->dev, src_mem, 0, total_src, 0, (void **)&sp));
    for (uint32_t l = 0; l < MIP_LEVELS; l++) {
        uint32_t lw = TEX_W >> l;
        uint32_t lh = TEX_H >> l;
        uint8_t val = (uint8_t)(l * 40);
        for (uint32_t i = 0; i < lw * lh; i++) {
            sp[src_off[l] + i * 4 + 0] = val;
            sp[src_off[l] + i * 4 + 1] = 255 - val;
            sp[src_off[l] + i * 4 + 2] = 128;
            sp[src_off[l] + i * 4 + 3] = 255;
        }
    }
    vkUnmapMemory(ctx->dev, src_mem);

    /* Upload texture once */
    {
        VkCommandBuffer cmd;
        VkCommandBufferAllocateInfo cbai = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = ctx->cmd_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
        };
        VK_CHECK(vkAllocateCommandBuffers(ctx->dev, &cbai, &cmd));
        VkCommandBufferBeginInfo cbbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VK_CHECK(vkBeginCommandBuffer(cmd, &cbbi));

        VkImageMemoryBarrier bar = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = 0, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = tex, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, MIP_LEVELS, 0, 1 },
        };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &bar);

        VkBufferImageCopy copies[6];
        for (uint32_t l = 0; l < MIP_LEVELS; l++) {
            copies[l] = (VkBufferImageCopy){
                .bufferOffset = src_off[l],
                .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1 },
                .imageExtent = { TEX_W >> l, TEX_H >> l, 1 },
            };
        }
        vkCmdCopyBufferToImage(cmd, src_buf, tex, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, MIP_LEVELS, copies);

        bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        bar.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        bar.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        bar.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &bar);

        if (submit_and_wait(ctx, cmd)) return 1;
    }

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
    };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &ref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub,
    };
    VK_CHECK(vkCreateRenderPass(ctx->dev, &rpci, NULL, &rp));

    VkFramebuffer fb;
    VkFramebufferCreateInfo fci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .pAttachments = &rt_view,
        .width = W, .height = H, .layers = 1,
    };
    VK_CHECK(vkCreateFramebuffer(ctx->dev, &fci, NULL, &fb));

    VkDescriptorSetLayoutBinding dslb = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &dslb,
    };
    VK_CHECK(vkCreateDescriptorSetLayout(ctx->dev, &dslci, NULL, &dsl));
    VkPushConstantRange pcr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float) };
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr,
    };
    VK_CHECK(vkCreatePipelineLayout(ctx->dev, &plci, NULL, &pl));

    VkShaderModule vs, fs;
    if (create_shader_module(ctx->dev, sampler_lod_vert_spv, sizeof(sampler_lod_vert_spv), &vs)) return 1;
    if (create_shader_module(ctx->dev, sampler_lod_frag_spv, sizeof(sampler_lod_frag_spv), &fs)) return 1;
    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0.0f, 1.0f };
    VkRect2D sc = { { 0, 0 }, { W, H } };
    VkPipelineViewportStateCreateInfo vs_ci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkPipeline pipe;
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vs_ci, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pColorBlendState = &cb, .layout = pl, .renderPass = rp,
    };
    VK_CHECK(vkCreateGraphicsPipelines(ctx->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    VK_CHECK(vkCreateDescriptorPool(ctx->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    VK_CHECK(vkAllocateDescriptorSets(ctx->dev, &dsai, &ds));

    struct { const char *name; float min_lod, max_lod, bias, tex_lod; float expected_lod; } cases[] = {
        { "equal_min_3_max_3", 3.0f, 3.0f,  0.0f, 0.0f,    3.0f },
        { "select_min_1",      1.0f, 5.0f,  0.0f, 0.0f,    1.0f },
        { "select_max_4",      0.0f, 4.0f,  0.0f, 5.0f,    4.0f },
        { "select_bias_2_1",   0.0f, 2.1f,  5.0f, 0.0f,    2.1f },
        { "select_bias_2_5",   0.0f, 5.0f,  2.5f, 0.00001f,2.5f },
        { "select_bias_3_1",   0.0f, 5.0f, -0.9f, 4.0f,    3.1f },
        { "select_bias_3_7",   0.0f, 5.0f,  3.0f, 0.7f,    3.7f },
    };

    int bad = 0;
    for (int mm = 0; mm < 2; mm++) {
        VkSamplerMipmapMode mode = mm ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        const char *mname = mm ? "linear" : "nearest";
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
            VkSampler samp;
            VkSamplerCreateInfo sci = {
                .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
                .mipmapMode = mode,
                .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                .mipLodBias = cases[c].bias,
                .maxAnisotropy = 1.0f,
                .minLod = cases[c].min_lod,
                .maxLod = cases[c].max_lod,
            };
            VK_CHECK(vkCreateSampler(ctx->dev, &sci, NULL, &samp));
            VkDescriptorImageInfo dii = { .sampler = samp, .imageView = tex_view, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            VkWriteDescriptorSet wds = {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = ds, .dstBinding = 0, .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii,
            };
            vkUpdateDescriptorSets(ctx->dev, 1, &wds, 0, NULL);

            VkCommandBuffer cmd;
            VkCommandBufferAllocateInfo cbai = {
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                .commandPool = ctx->cmd_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
            };
            VK_CHECK(vkAllocateCommandBuffers(ctx->dev, &cbai, &cmd));
            VkCommandBufferBeginInfo cbbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
            VK_CHECK(vkBeginCommandBuffer(cmd, &cbbi));
            VkClearValue clear = { .color = { .float32 = { 0, 0, 0, 1 } } };
            VkRenderPassBeginInfo rpbi = {
                .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                .renderPass = rp, .framebuffer = fb, .renderArea = { { 0, 0 }, { W, H } },
                .clearValueCount = 1, .pClearValues = &clear,
            };
            vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
            vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float), &cases[c].tex_lod);
            vkCmdDraw(cmd, 3, 1, 0, 0);
            vkCmdEndRenderPass(cmd);
            VkBufferImageCopy region = {
                .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                .imageExtent = { W, H, 1 },
            };
            vkCmdCopyImageToBuffer(cmd, rt, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_buf, 1, &region);
            if (submit_and_wait(ctx, cmd)) return 1;

            uint8_t *px = NULL;
            VK_CHECK(vkMapMemory(ctx->dev, dst_mem, 0, W * H * 4, 0, (void **)&px));
            uint8_t r = px[(8 * W + 8) * 4 + 0];
            uint8_t g = px[(8 * W + 8) * 4 + 1];
            vkUnmapMemory(ctx->dev, dst_mem);
            vkDestroySampler(ctx->dev, samp, NULL);

            int exp_r = mm ? (int)(cases[c].expected_lod * 40.0f + 0.5f)
                           : ((int)(cases[c].expected_lod + 0.5f)) * 40;
            if (cases[c].tex_lod == 0.0f) {
                /* implicit lod on 32x32->16x16 is ~1.0, select_min_1 & bias_2_1 & equal_3_3 should still match */
                exp_r = mm ? (int)(cases[c].expected_lod * 40.0f + 0.5f)
                           : ((int)(cases[c].expected_lod + 0.5f)) * 40;
            }
            int diff = r - exp_r; if (diff < 0) diff = -diff;
            printf("  sampler_lod %s.%s -> R=%u G=%u (expected R~=%d, eff_lod=%.2f)\n",
                   mname, cases[c].name, r, g, exp_r, cases[c].expected_lod);
            if (diff > 6) bad++;
        }
    }

    vkDestroyDescriptorPool(ctx->dev, dp, NULL);
    vkDestroyPipeline(ctx->dev, pipe, NULL);
    vkDestroyShaderModule(ctx->dev, vs, NULL);
    vkDestroyShaderModule(ctx->dev, fs, NULL);
    vkDestroyPipelineLayout(ctx->dev, pl, NULL);
    vkDestroyDescriptorSetLayout(ctx->dev, dsl, NULL);
    vkDestroyFramebuffer(ctx->dev, fb, NULL);
    vkDestroyRenderPass(ctx->dev, rp, NULL);
    vkDestroyBuffer(ctx->dev, src_buf, NULL); vkFreeMemory(ctx->dev, src_mem, NULL);
    vkDestroyBuffer(ctx->dev, dst_buf, NULL); vkFreeMemory(ctx->dev, dst_mem, NULL);
    vkDestroyImageView(ctx->dev, tex_view, NULL);
    vkDestroyImageView(ctx->dev, rt_view, NULL);
    vkDestroyImage(ctx->dev, tex, NULL); vkFreeMemory(ctx->dev, tex_mem, NULL);
    vkDestroyImage(ctx->dev, rt, NULL); vkFreeMemory(ctx->dev, rt_mem, NULL);

    if (bad) {
        fprintf(stderr, "FAIL sampler_lod_cts (%d mismatch(es))\n", bad);
        return 1;
    }
    printf("PASS sampler_lod_cts\n");
    return 0;
}

static int test_zink_shader_object(struct vk_ctx *ctx)
{
    const uint32_t W = 32, H = 32;
    const char *exts[] = {
        VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME,
        VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME,
        VK_EXT_SHADER_OBJECT_EXTENSION_NAME,
        VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME,
        VK_EXT_MULTI_DRAW_EXTENSION_NAME,
        VK_EXT_ROBUSTNESS_2_EXTENSION_NAME,
    };
    VkPhysicalDeviceRobustness2FeaturesEXT rob2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT,
        .robustBufferAccess2 = VK_TRUE,
        .nullDescriptor = VK_TRUE,
    };
    VkPhysicalDeviceMultiDrawFeaturesEXT md_f = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTI_DRAW_FEATURES_EXT,
        .pNext = &rob2,
        .multiDraw = VK_TRUE,
    };
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT vi_f = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT,
        .pNext = &md_f,
        .vertexInputDynamicState = VK_TRUE,
    };
    VkPhysicalDeviceShaderObjectFeaturesEXT so_f = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_OBJECT_FEATURES_EXT,
        .pNext = &vi_f,
        .shaderObject = VK_TRUE,
    };
    VkPhysicalDeviceDynamicRenderingFeatures dr_f = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES,
        .pNext = &so_f,
        .dynamicRendering = VK_TRUE,
    };
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = ctx->queue_family,
        .queueCount = 1, .pQueuePriorities = &prio,
    };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = &dr_f,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci,
        .enabledExtensionCount = sizeof(exts) / sizeof(exts[0]),
        .ppEnabledExtensionNames = exts,
    };
    VkDevice dev;
    VK_CHECK(vkCreateDevice(ctx->phys, &dci, NULL, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, ctx->queue_family, 0, &queue);

    PFN_vkCreateShadersEXT pfnCreateShadersEXT =
        (PFN_vkCreateShadersEXT)vkGetDeviceProcAddr(dev, "vkCreateShadersEXT");
    PFN_vkDestroyShaderEXT pfnDestroyShaderEXT =
        (PFN_vkDestroyShaderEXT)vkGetDeviceProcAddr(dev, "vkDestroyShaderEXT");
    PFN_vkCmdBindShadersEXT pfnCmdBindShadersEXT =
        (PFN_vkCmdBindShadersEXT)vkGetDeviceProcAddr(dev, "vkCmdBindShadersEXT");
    PFN_vkCmdSetVertexInputEXT pfnCmdSetVertexInputEXT =
        (PFN_vkCmdSetVertexInputEXT)vkGetDeviceProcAddr(dev, "vkCmdSetVertexInputEXT");
    PFN_vkCmdDrawMultiEXT pfnCmdDrawMultiEXT =
        (PFN_vkCmdDrawMultiEXT)vkGetDeviceProcAddr(dev, "vkCmdDrawMultiEXT");
    PFN_vkCmdBeginRenderingKHR pfnCmdBeginRendering =
        (PFN_vkCmdBeginRenderingKHR)vkGetDeviceProcAddr(dev, "vkCmdBeginRenderingKHR");
    PFN_vkCmdEndRenderingKHR pfnCmdEndRendering =
        (PFN_vkCmdEndRenderingKHR)vkGetDeviceProcAddr(dev, "vkCmdEndRenderingKHR");
    PFN_vkCmdSetViewportWithCountEXT pfnCmdSetViewportWithCount =
        (PFN_vkCmdSetViewportWithCountEXT)vkGetDeviceProcAddr(dev, "vkCmdSetViewportWithCountEXT");
    PFN_vkCmdSetScissorWithCountEXT pfnCmdSetScissorWithCount =
        (PFN_vkCmdSetScissorWithCountEXT)vkGetDeviceProcAddr(dev, "vkCmdSetScissorWithCountEXT");
    PFN_vkCmdSetRasterizerDiscardEnableEXT pfnCmdSetRastDiscard =
        (PFN_vkCmdSetRasterizerDiscardEnableEXT)vkGetDeviceProcAddr(dev, "vkCmdSetRasterizerDiscardEnableEXT");
    PFN_vkCmdSetCullModeEXT pfnCmdSetCullMode =
        (PFN_vkCmdSetCullModeEXT)vkGetDeviceProcAddr(dev, "vkCmdSetCullModeEXT");
    PFN_vkCmdSetDepthTestEnableEXT pfnCmdSetDepthTest =
        (PFN_vkCmdSetDepthTestEnableEXT)vkGetDeviceProcAddr(dev, "vkCmdSetDepthTestEnableEXT");
    PFN_vkCmdSetDepthWriteEnableEXT pfnCmdSetDepthWrite =
        (PFN_vkCmdSetDepthWriteEnableEXT)vkGetDeviceProcAddr(dev, "vkCmdSetDepthWriteEnableEXT");
    PFN_vkCmdSetStencilTestEnableEXT pfnCmdSetStencilTest =
        (PFN_vkCmdSetStencilTestEnableEXT)vkGetDeviceProcAddr(dev, "vkCmdSetStencilTestEnableEXT");
    PFN_vkCmdSetPrimitiveTopologyEXT pfnCmdSetTopology =
        (PFN_vkCmdSetPrimitiveTopologyEXT)vkGetDeviceProcAddr(dev, "vkCmdSetPrimitiveTopologyEXT");
    PFN_vkCmdSetPrimitiveRestartEnableEXT pfnCmdSetPrimRestart =
        (PFN_vkCmdSetPrimitiveRestartEnableEXT)vkGetDeviceProcAddr(dev, "vkCmdSetPrimitiveRestartEnableEXT");
    PFN_vkCmdSetColorBlendEnableEXT pfnCmdSetColorBlendEnable =
        (PFN_vkCmdSetColorBlendEnableEXT)vkGetDeviceProcAddr(dev, "vkCmdSetColorBlendEnableEXT");
    PFN_vkCmdSetColorWriteMaskEXT pfnCmdSetColorWriteMask =
        (PFN_vkCmdSetColorWriteMaskEXT)vkGetDeviceProcAddr(dev, "vkCmdSetColorWriteMaskEXT");
    PFN_vkCmdSetPolygonModeEXT pfnCmdSetPolygonMode =
        (PFN_vkCmdSetPolygonModeEXT)vkGetDeviceProcAddr(dev, "vkCmdSetPolygonModeEXT");
    PFN_vkCmdSetRasterizationSamplesEXT pfnCmdSetRastSamples =
        (PFN_vkCmdSetRasterizationSamplesEXT)vkGetDeviceProcAddr(dev, "vkCmdSetRasterizationSamplesEXT");
    PFN_vkCmdSetSampleMaskEXT pfnCmdSetSampleMask =
        (PFN_vkCmdSetSampleMaskEXT)vkGetDeviceProcAddr(dev, "vkCmdSetSampleMaskEXT");
    PFN_vkCmdSetAlphaToCoverageEnableEXT pfnCmdSetA2C =
        (PFN_vkCmdSetAlphaToCoverageEnableEXT)vkGetDeviceProcAddr(dev, "vkCmdSetAlphaToCoverageEnableEXT");
    PFN_vkCmdSetDepthBiasEnableEXT pfnCmdSetDepthBias =
        (PFN_vkCmdSetDepthBiasEnableEXT)vkGetDeviceProcAddr(dev, "vkCmdSetDepthBiasEnableEXT");
    PFN_vkCmdSetDepthClampEnableEXT pfnCmdSetDepthClamp =
        (PFN_vkCmdSetDepthClampEnableEXT)vkGetDeviceProcAddr(dev, "vkCmdSetDepthClampEnableEXT");
    PFN_vkCmdSetFrontFaceEXT pfnCmdSetFrontFace =
        (PFN_vkCmdSetFrontFaceEXT)vkGetDeviceProcAddr(dev, "vkCmdSetFrontFaceEXT");
    PFN_vkCmdSetLogicOpEnableEXT pfnCmdSetLogicOpEnable =
        (PFN_vkCmdSetLogicOpEnableEXT)vkGetDeviceProcAddr(dev, "vkCmdSetLogicOpEnableEXT");
    PFN_vkCmdSetAlphaToOneEnableEXT pfnCmdSetA2O =
        (PFN_vkCmdSetAlphaToOneEnableEXT)vkGetDeviceProcAddr(dev, "vkCmdSetAlphaToOneEnableEXT");

    if (!pfnCreateShadersEXT || !pfnCmdBindShadersEXT || !pfnCmdBeginRendering || !pfnCmdDrawMultiEXT) {
        fprintf(stderr, "FAIL zink_shader_object: missing proc addrs\n");
        vkDestroyDevice(dev, NULL);
        return 1;
    }

    struct vk_ctx subctx = *ctx;
    subctx.dev = dev;
    subctx.queue = queue;

    VkCommandPoolCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = ctx->queue_family,
    };
    VK_CHECK(vkCreateCommandPool(dev, &cpci, NULL, &subctx.cmd_pool));

    VkImage img;
    VkDeviceMemory img_mem;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { W, H, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VK_CHECK(vkCreateImage(dev, &ici, NULL, &img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, img, &req);
    uint32_t mt_dev = find_mem_type(&ctx->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = mt_dev };
    VK_CHECK(vkAllocateMemory(dev, &mai, NULL, &img_mem));
    VK_CHECK(vkBindImageMemory(dev, img, img_mem, 0));

    VkImageView view;
    VkImageViewCreateInfo vci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VK_CHECK(vkCreateImageView(dev, &vci, NULL, &view));

    VkBuffer dst_buf;
    VkDeviceMemory dst_mem;
    VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (create_buffer(&subctx, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, hv, &dst_buf, &dst_mem)) return 1;

    VkShaderCreateInfoEXT scis[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT,
            .flags = VK_SHADER_CREATE_LINK_STAGE_BIT_EXT,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .nextStage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT,
            .codeSize = sizeof(tri_vert_spv),
            .pCode = tri_vert_spv,
            .pName = "main",
        },
        {
            .sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT,
            .flags = VK_SHADER_CREATE_LINK_STAGE_BIT_EXT,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .nextStage = 0,
            .codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT,
            .codeSize = sizeof(tri_frag_spv),
            .pCode = tri_frag_spv,
            .pName = "main",
        },
    };
    VkShaderEXT shaders[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE };
    VK_CHECK(pfnCreateShadersEXT(dev, 2, scis, NULL, shaders));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = subctx.cmd_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    VK_CHECK(vkAllocateCommandBuffers(dev, &cbai, &cmd));
    VkCommandBufferBeginInfo cbbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VK_CHECK(vkBeginCommandBuffer(cmd, &cbbi));

    VkImageMemoryBarrier bar = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = 0, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         0, 0, NULL, 0, NULL, 1, &bar);

    VkRenderingAttachmentInfo color_att = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = { .color = { .float32 = { 0, 0, 0, 1 } } },
    };
    VkRenderingInfo rinfo = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = { { 0, 0 }, { W, H } },
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color_att,
    };
    pfnCmdBeginRendering(cmd, &rinfo);

    VkShaderStageFlagBits bind_stages[5] = {
        VK_SHADER_STAGE_VERTEX_BIT,
        VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,
        VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT,
        VK_SHADER_STAGE_GEOMETRY_BIT,
        VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    VkShaderEXT bind_shaders[5] = { shaders[0], VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, shaders[1] };
    pfnCmdBindShadersEXT(cmd, 5, bind_stages, bind_shaders);

    VkViewport vp = { 0, 0, (float)W, (float)H, 0.0f, 1.0f };
    VkRect2D sc = { { 0, 0 }, { W, H } };
    pfnCmdSetViewportWithCount(cmd, 1, &vp);
    pfnCmdSetScissorWithCount(cmd, 1, &sc);
    if (pfnCmdSetRastDiscard) pfnCmdSetRastDiscard(cmd, VK_FALSE);
    if (pfnCmdSetCullMode) pfnCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
    if (pfnCmdSetFrontFace) pfnCmdSetFrontFace(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    if (pfnCmdSetDepthTest) pfnCmdSetDepthTest(cmd, VK_FALSE);
    if (pfnCmdSetDepthWrite) pfnCmdSetDepthWrite(cmd, VK_FALSE);
    if (pfnCmdSetStencilTest) pfnCmdSetStencilTest(cmd, VK_FALSE);
    if (pfnCmdSetTopology) pfnCmdSetTopology(cmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    if (pfnCmdSetPrimRestart) pfnCmdSetPrimRestart(cmd, VK_FALSE);
    if (pfnCmdSetDepthBias) pfnCmdSetDepthBias(cmd, VK_FALSE);
    if (pfnCmdSetDepthClamp) pfnCmdSetDepthClamp(cmd, VK_FALSE);
    if (pfnCmdSetPolygonMode) pfnCmdSetPolygonMode(cmd, VK_POLYGON_MODE_FILL);
    if (pfnCmdSetRastSamples) pfnCmdSetRastSamples(cmd, VK_SAMPLE_COUNT_1_BIT);
    VkSampleMask sm = 1;
    if (pfnCmdSetSampleMask) pfnCmdSetSampleMask(cmd, VK_SAMPLE_COUNT_1_BIT, &sm);
    if (pfnCmdSetA2C) pfnCmdSetA2C(cmd, VK_FALSE);
    if (pfnCmdSetA2O) pfnCmdSetA2O(cmd, VK_FALSE);
    if (pfnCmdSetLogicOpEnable) pfnCmdSetLogicOpEnable(cmd, VK_FALSE);
    VkBool32 cbe = VK_FALSE;
    VkColorComponentFlags cwm = 0xf;
    if (pfnCmdSetColorBlendEnable) pfnCmdSetColorBlendEnable(cmd, 0, 1, &cbe);
    if (pfnCmdSetColorWriteMask) pfnCmdSetColorWriteMask(cmd, 0, 1, &cwm);
    if (pfnCmdSetVertexInputEXT) pfnCmdSetVertexInputEXT(cmd, 0, NULL, 0, NULL);

    VkMultiDrawInfoEXT mdi = { .firstVertex = 0, .vertexCount = 3 };
    pfnCmdDrawMultiEXT(cmd, 1, &mdi, 1, 0, sizeof(mdi));
    pfnCmdEndRendering(cmd);

    bar.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    bar.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    bar.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    bar.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &bar);

    VkBufferImageCopy region = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { W, H, 1 },
    };
    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_buf, 1, &region);
    if (submit_and_wait(&subctx, cmd)) {
        vkDestroyDevice(dev, NULL);
        return 1;
    }

    uint8_t *px = NULL;
    VK_CHECK(vkMapMemory(dev, dst_mem, 0, W * H * 4, 0, (void **)&px));
    uint8_t r = px[(16 * W + 16) * 4 + 0];
    uint8_t g = px[(16 * W + 16) * 4 + 1];
    uint8_t b = px[(16 * W + 16) * 4 + 2];
    vkUnmapMemory(dev, dst_mem);

    pfnDestroyShaderEXT(dev, shaders[0], NULL);
    pfnDestroyShaderEXT(dev, shaders[1], NULL);
    vkDestroyBuffer(dev, dst_buf, NULL); vkFreeMemory(dev, dst_mem, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, img, NULL); vkFreeMemory(dev, img_mem, NULL);
    vkDestroyCommandPool(dev, subctx.cmd_pool, NULL);
    vkDestroyDevice(dev, NULL);

    if (r < 60 || r > 68 || g < 124 || g > 132 || b < 188 || b > 196) {
        fprintf(stderr, "FAIL zink_shader_object: got RGB=(%u,%u,%u) expected ~(64,128,191)\n", r, g, b);
        return 1;
    }
    printf("PASS zink_shader_object (RGB=%u,%u,%u)\n", r, g, b);
    return 0;
}

int main(void)
{
    struct vk_ctx ctx = {0};

    VkApplicationInfo ai = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "nvk_fermi_smoke",
        .apiVersion = VK_API_VERSION_1_2,
    };
    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &ai,
    };
    VK_CHECK(vkCreateInstance(&ici, NULL, &ctx.instance));

    uint32_t count = 0;
    VK_CHECK(vkEnumeratePhysicalDevices(ctx.instance, &count, NULL));
    if (count == 0) {
        fprintf(stderr, "No Vulkan physical devices found\n");
        return 1;
    }
    VkPhysicalDevice *devs = calloc(count, sizeof(*devs));
    VK_CHECK(vkEnumeratePhysicalDevices(ctx.instance, &count, devs));
    ctx.phys = devs[0];
    int best_score = 0;
    for (uint32_t i = 0; i < count; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(devs[i], &p);
        int score = 0;
        if (p.vendorID == 0x10de)
            score = strstr(p.deviceName, "NVK") ? 3 : 2;
        if (score > best_score) {
            best_score = score;
            ctx.phys = devs[i];
        }
    }
    free(devs);

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(ctx.phys, &props);
    printf("Device: %s (driverVersion %u.%u.%u)\n", props.deviceName,
           VK_VERSION_MAJOR(props.driverVersion),
           VK_VERSION_MINOR(props.driverVersion),
           VK_VERSION_PATCH(props.driverVersion));
    vkGetPhysicalDeviceMemoryProperties(ctx.phys, &ctx.mem_props);

    uint32_t qf_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(ctx.phys, &qf_count, NULL);
    VkQueueFamilyProperties *qfs = calloc(qf_count, sizeof(*qfs));
    vkGetPhysicalDeviceQueueFamilyProperties(ctx.phys, &qf_count, qfs);
    ctx.queue_family = UINT32_MAX;
    for (uint32_t i = 0; i < qf_count; i++) {
        if ((qfs[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
            (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) {
            ctx.queue_family = i;
            break;
        }
    }
    free(qfs);
    if (ctx.queue_family == UINT32_MAX) {
        fprintf(stderr, "No graphics+compute queue family\n");
        return 1;
    }

    VkPhysicalDeviceFeatures sup_feats;
    vkGetPhysicalDeviceFeatures(ctx.phys, &sup_feats);
    VkPhysicalDeviceFeatures enabled_feats = {
        .depthBounds = sup_feats.depthBounds,
    };

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = ctx.queue_family,
        .queueCount = 1,
        .pQueuePriorities = &prio,
    };
    /* fp16 storage/shader features, needed by compute_fp16_ssbo. Request them
     * only when the device advertises them. */
    VkPhysicalDevice16BitStorageFeatures en16 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES,
    };
    VkPhysicalDeviceShaderFloat16Int8Features enf16 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES,
    };
    {
        VkPhysicalDeviceFeatures2 q = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
        q.pNext = &en16;
        en16.pNext = &enf16;
        vkGetPhysicalDeviceFeatures2(ctx.phys, &q);
        enf16.pNext = NULL;
        en16.pNext = &enf16;
    }

    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = &en16,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qci,
        .pEnabledFeatures = &enabled_feats,
    };
    VK_CHECK(vkCreateDevice(ctx.phys, &dci, NULL, &ctx.dev));
    vkGetDeviceQueue(ctx.dev, ctx.queue_family, 0, &ctx.queue);

    VkCommandPoolCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = ctx.queue_family,
    };
    VK_CHECK(vkCreateCommandPool(ctx.dev, &cpci, NULL, &ctx.cmd_pool));

    int fails = 0;
    const char *only = getenv("VK_SMOKE_ONLY"); /* comma list of indices */
#define RUN(n) (!only || strstr(only, "[" #n "]"))
    if (RUN(0)) fails += test_graphics(&ctx, false, false);
    if (RUN(1)) fails += test_graphics(&ctx, true, false);
    if (RUN(2)) fails += test_graphics(&ctx, true, true);
    if (RUN(3)) fails += test_m2mf_blocklinear_gradient(&ctx);
    if (RUN(4)) fails += test_graphics_bc1(&ctx);
    if (RUN(5)) fails += test_frag_depth(&ctx);
    if (RUN(6)) fails += test_graphics_indexed_ubo(&ctx);
    if (RUN(7)) fails += test_compute_ssbo(&ctx);
    if (RUN(8)) fails += test_compute_tex_dyn_txs(&ctx);
    if (RUN(9)) fails += test_compute_storage_image(&ctx);
    if (RUN(10)) fails += test_graphics_indexed_ubo(&ctx);
    if (RUN(11)) fails += test_compute_image_rw(&ctx);
    if (RUN(12)) fails += test_d24_s8_depth_bounds(&ctx);
    if (RUN(13)) fails += test_instanced_divisor(&ctx);
    if (RUN(14)) fails += test_instanced_divisor_u32_crossover(&ctx);
    if (RUN(15)) fails += test_sampler_lod_cts(&ctx);
    if (RUN(16)) fails += test_zink_shader_object(&ctx);
    if (RUN(20)) fails += test_compute_fp16_tex(&ctx);
    if (RUN(21)) fails += test_compute_fp16_tex_fixed(&ctx);
    if (RUN(22)) fails += test_compute_globalid_2d(&ctx);
    if (RUN(23)) fails += test_compute_fp16_ssbo(&ctx);
    if (RUN(24)) fails += test_compute_fp16_tex_wide(&ctx, 1);
    if (RUN(25)) fails += test_compute_fp16_tex_wide(&ctx, 0);

    if (only && strstr(only, "[17]")) fails += test_graphics(&ctx, false, false);
    if (only && strstr(only, "[18]")) fails += test_graphics(&ctx, true, false);
    if (only && strstr(only, "[19]")) fails += test_frag_depth(&ctx);
    vkDestroyCommandPool(ctx.dev, ctx.cmd_pool, NULL);
    vkDestroyDevice(ctx.dev, NULL);
    vkDestroyInstance(ctx.instance, NULL);

    if (fails) {
        fprintf(stderr, "FAILED %d test(s)\n", fails);
        return 1;
    }
    printf("ALL SMOKE TESTS PASSED\n");
    return 0;
}
