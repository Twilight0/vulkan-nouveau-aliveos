/* Compute shader derivatives probe: buf[lid] = dFdx(float(lid)) + dFdy(float(lid))
 * with an 8x8 derivative group, so every lane must read back 9.0.
 * Build: see vk_f64atom.c; shader in cderiv.spvasm (hand-written SPIR-V,
 * note the ArrayStride decoration on the SSBO array type). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <vulkan/vulkan.h>
#include "vk_cderiv-spv.h"
#define CHECK(x) do { VkResult _r=(x); if(_r){fprintf(stderr,"err %d %s:%d\n",_r,__FILE__,__LINE__); exit(1);} } while(0)
static uint32_t find_mem(VkPhysicalDevice pd, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
            return i;
    fprintf(stderr, "no memtype\n"); exit(1);
}
int main(void) {
    VkInstance inst;
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    CHECK(vkCreateInstance(&ici, NULL, &inst));
    uint32_t n = 0; vkEnumeratePhysicalDevices(inst, &n, NULL);
    VkPhysicalDevice *pds = malloc(n * sizeof(*pds));
    vkEnumeratePhysicalDevices(inst, &n, pds);
    VkPhysicalDevice pd = pds[0];
    float prio = 0;
    VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .pQueuePriorities = &prio, .queueCount = 1 };
    const char *exts[] = { "VK_KHR_compute_shader_derivatives" };
    VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR aff = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR,
        .computeDerivativeGroupQuads = VK_TRUE,
        .computeDerivativeGroupLinear = VK_TRUE,
    };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &aff, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi, .enabledExtensionCount = 1, .ppEnabledExtensionNames = exts };
    VkDevice dev;
    VkResult vr = vkCreateDevice(pd, &dci, NULL, &dev);
    if (vr != VK_SUCCESS) { printf("device create with compute derivatives failed: %d (not advertised)\n", vr); return 3; }
    VkQueue q; vkGetDeviceQueue(dev, 0, 0, &q);
    /* SSBO */
    VkBuffer buf; VkDeviceMemory mem; void *map;
    {
        VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 256, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT };
        CHECK(vkCreateBuffer(dev, &ci, NULL, &buf));
        VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, buf, &mr);
        VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = find_mem(pd, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
        CHECK(vkAllocateMemory(dev, &ai, NULL, &mem));
        CHECK(vkBindBufferMemory(dev, buf, mem, 0));
        CHECK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, &map));
        memset(map, 0, 256);
    }
    VkDescriptorSetLayout dsl;
    {
        VkDescriptorSetLayoutBinding b = { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT };
        VkDescriptorSetLayoutCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b };
        CHECK(vkCreateDescriptorSetLayout(dev, &ci, NULL, &dsl));
    }
    VkPipelineLayout layout;
    {
        VkPipelineLayoutCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl };
        CHECK(vkCreatePipelineLayout(dev, &ci, NULL, &layout));
    }
    VkDescriptorPool pool;
    {
        VkDescriptorPoolSize sz = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
        VkDescriptorPoolCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &sz };
        CHECK(vkCreateDescriptorPool(dev, &ci, NULL, &pool));
    }
    VkDescriptorSet ds;
    {
        VkDescriptorSetAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool, .descriptorSetCount = 1, .pSetLayouts = &dsl };
        CHECK(vkAllocateDescriptorSets(dev, &ai, &ds));
        VkDescriptorBufferInfo bi = { .buffer = buf, .offset = 0, .range = 256 };
        VkWriteDescriptorSet w = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi };
        vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
    }
    VkPipeline pipe;
    {
        VkShaderModuleCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(cderiv_spv), .pCode = cderiv_spv };
        VkShaderModule sm; CHECK(vkCreateShaderModule(dev, &sci, NULL, &sm));
        VkPipelineShaderStageCreateInfo stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" };
        VkComputePipelineCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = stage, .layout = layout };
        CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe));
    }
    VkCommandPool cpool;
    {
        VkCommandPoolCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        CHECK(vkCreateCommandPool(dev, &ci, NULL, &cpool));
    }
    VkCommandBuffer cmd;
    {
        VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cpool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
        CHECK(vkAllocateCommandBuffers(dev, &ai, &cmd));
        VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        CHECK(vkBeginCommandBuffer(cmd, &bi));
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &ds, 0, NULL);
        vkCmdDispatch(cmd, 1, 1, 1);
        CHECK(vkEndCommandBuffer(cmd));
        VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
        CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(q));
    }
    float *v = map;
    int ok = 1;
    for (int i = 0; i < 64; i++) if (v[i] != 9.0f) { ok = 0; printf("o[%d]=%g want 9\n", i, v[i]); }
    printf("CDERIV %s\n", ok ? "OK" : "FAIL");
    return ok ? 0 : 2;
}
