/* Wide-and-short linear texture pitch test: fill a W×H LINEAR
 * R8G8B8A8 image with R=x, G=y gradients via buffer copy, then a
 * compute shader texelFetches every texel and writes it to an SSBO.
 * Verifies all texels host-side.  On Fermi this reproduces the
 * sampler_lod_cts-adjacent 16-column-periodic zeroing from the
 * ncnn upscaler investigation (TODO section 11/12) if pitch is
 * mishandled; on Maxwell it guards the shared nil pitch path.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include "vk-pitch-cs-spv.h"

#define CHECK(x) do { VkResult _r=(x); if(_r){fprintf(stderr,"err %d %s:%d\n",_r,__FILE__,__LINE__); exit(1);} } while(0)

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

static VkDeviceMemory alloc_for_buffer(VkDevice dev, VkPhysicalDevice pd,
                                       VkBuffer buf, void **map_out)
{
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(dev, buf, &mr);
    uint32_t mt = find_memtype(pd, mr.memoryTypeBits,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                 .allocationSize = mr.size, .memoryTypeIndex = mt };
    VkDeviceMemory mem;
    CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
    CHECK(vkBindBufferMemory(dev, buf, mem, 0));
    if (map_out)
        CHECK(vkMapMemory(dev, mem, 0, mr.size, 0, map_out));
    return mem;
}

static int run_case(VkDevice dev, VkPhysicalDevice pd, VkQueue q,
                    uint32_t W, uint32_t H)
{
    const VkDeviceSize img_bytes = (VkDeviceSize)W * H * 4;
    const VkDeviceSize out_bytes = (VkDeviceSize)W * H * 16;

    /* Fill buffer: tight rows for the copy source.  The image copy
     * must respect the image's row pitch, which for LINEAR may
     * exceed W*4; vkCmdCopyBufferToImage handles that via the
     * subresource layout.  Gradient values survive either way. */
    VkBuffer fill_buf;
    {
        VkBufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = img_bytes,
            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        CHECK(vkCreateBuffer(dev, &ci, NULL, &fill_buf));
    }
    void *fill_map;
    VkDeviceMemory fill_mem = alloc_for_buffer(dev, pd, fill_buf, &fill_map);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++) {
            unsigned char *p = (unsigned char *)fill_map + (y * W + x) * 4;
            p[0] = (unsigned char)x;
            p[1] = (unsigned char)y;
            p[2] = 0x7f;
            p[3] = 0xff;
        }

    VkImage image;
    {
        VkImageCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_LINEAR,
            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        CHECK(vkCreateImage(dev, &ci, NULL, &image));
        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(dev, image, &mr);
        VkPhysicalDeviceMemoryProperties mp;
        vkGetPhysicalDeviceMemoryProperties(pd, &mp);
        uint32_t mt = find_memtype(pd, mr.memoryTypeBits,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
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
    VkSampler sampler;
    {
        VkSamplerCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
            .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .maxAnisotropy = 1.0f,
            .maxLod = 0.0f,
        };
        CHECK(vkCreateSampler(dev, &ci, NULL, &sampler));
    }

    VkBuffer out_buf;
    {
        VkBufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = out_bytes,
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        CHECK(vkCreateBuffer(dev, &ci, NULL, &out_buf));
    }
    void *out_map;
    VkDeviceMemory out_mem = alloc_for_buffer(dev, pd, out_buf, &out_map);
    memset(out_map, 0, out_bytes);

    VkDescriptorSetLayout dsl;
    {
        VkDescriptorSetLayoutBinding binds[] = {
            { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
              .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
            { .binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
              .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
        };
        VkDescriptorSetLayoutCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = 2, .pBindings = binds,
        };
        CHECK(vkCreateDescriptorSetLayout(dev, &ci, NULL, &dsl));
    }
    VkDescriptorPool dpool;
    {
        VkDescriptorPoolSize sizes[] = {
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 },
            { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 },
        };
        VkDescriptorPoolCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
            .poolSizeCount = 2, .pPoolSizes = sizes,
        };
        CHECK(vkCreateDescriptorPool(dev, &ci, NULL, &dpool));
    }
    VkDescriptorSet dset;
    {
        VkDescriptorSetAllocateInfo ai = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = dpool, .descriptorSetCount = 1, .pSetLayouts = &dsl,
        };
        CHECK(vkAllocateDescriptorSets(dev, &ai, &dset));
        VkDescriptorImageInfo ii = { .sampler = sampler, .imageView = view,
                                     .imageLayout = VK_IMAGE_LAYOUT_GENERAL };
        VkDescriptorBufferInfo bi = { .buffer = out_buf, .offset = 0, .range = out_bytes };
        VkWriteDescriptorSet writes[] = {
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = dset,
              .dstBinding = 0, .descriptorCount = 1,
              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
              .pImageInfo = &ii },
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = dset,
              .dstBinding = 1, .descriptorCount = 1,
              .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
              .pBufferInfo = &bi },
        };
        vkUpdateDescriptorSets(dev, 2, writes, 0, NULL);
    }
    VkPipelineLayout playout;
    {
        VkPipelineLayoutCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 1, .pSetLayouts = &dsl,
        };
        CHECK(vkCreatePipelineLayout(dev, &ci, NULL, &playout));
    }
    VkPipeline pipe;
    {
        VkShaderModule cs = make_mod(dev, vk_pitch_cs_spv, vk_pitch_cs_spv_len);
        VkPipelineShaderStageCreateInfo st = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = cs, .pName = "main",
        };
        VkComputePipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = st, .layout = playout,
        };
        CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe));
    }

    VkCommandPool pool;
    {
        VkCommandPoolCreateInfo pci = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0,
        };
        CHECK(vkCreateCommandPool(dev, &pci, NULL, &pool));
    }
    VkCommandBuffer cmd;
    {
        VkCommandBufferAllocateInfo cai = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        CHECK(vkAllocateCommandBuffers(dev, &cai, &cmd));
    }
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkBufferImageCopy bic = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { W, H, 1 },
    };
    vkCmdCopyBufferToImage(cmd, fill_buf, image, VK_IMAGE_LAYOUT_GENERAL, 1, &bic);
    VkImageMemoryBarrier bar = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .image = image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 1, &bar);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &dset, 0, NULL);
    vkCmdDispatch(cmd, (W * H + 255) / 256, 1, 1);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                        .commandBufferCount = 1, .pCommandBuffers = &cmd };
    CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(q));

    int errors = 0;
    const uint32_t *out = out_map;
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            const uint32_t *p = out + (y * W + x) * 4;
            if (p[0] != (x & 0xff) || p[1] != y || p[2] != 0x7f || p[3] != 0xff) {
                if (errors < 8)
                    printf("  mismatch (%u,%u): got %u,%u,%u,%u want %u,%u,127,255\n",
                           x, y, p[0], p[1], p[2], p[3], x, y);
                errors++;
            }
        }
    }
    printf("%ux%u linear: %d mismatches -> %s\n", W, H, errors,
           errors ? "FAIL" : "OK");
    return errors != 0;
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
    VkPhysicalDeviceFeatures feats = { 0 };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pEnabledFeatures = &feats,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
    };
    VkDevice dev;
    CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
    VkQueue q;
    vkGetDeviceQueue(dev, 0, 0, &q);

    int fails = 0;
    fails += run_case(dev, pd, q, 256, 8);
    fails += run_case(dev, pd, q, 64, 4);
    fails += run_case(dev, pd, q, 1024, 16);
    printf("%s\n", fails ? "PITCH FAIL" : "PITCH OK");
    return fails != 0;
}
