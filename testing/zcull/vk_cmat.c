/* Test VK_KHR_cooperative_matrix (4x4x4 float32 load/muladd/store)
 * on NVK.  On Maxwell (SM50/SM52) there are no tensor cores; the
 * matrices are lowered with a full-replication layout in NAK, so
 * this verifies D = A * B + C (row-major) computed by that path.
 * If the extension is not advertised the test skips.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <math.h>
#include <vulkan/vulkan.h>
#include "vk-cmat-spv.h"

#define CHECK(x) do { VkResult _r=(x); if(_r){fprintf(stderr,"err %d %s:%d\n",_r,__FILE__,__LINE__); exit(1);} } while(0)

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
    bool have_cmat = false;
    for (uint32_t i = 0; i < next; i++)
        if (!strcmp(exts[i].extensionName, "VK_KHR_cooperative_matrix"))
            have_cmat = true;
    free(exts);
    if (!have_cmat) {
        printf("SKIP: VK_KHR_cooperative_matrix not advertised\n");
        return 3;
    }

    /* Confirm a 4x4x4 float32 property entry is advertised. */
    {
        PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR get_props =
            (PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR)
            vkGetInstanceProcAddr(inst, "vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR");
        if (!get_props) { printf("SKIP: properties entrypoint missing\n"); return 3; }
        uint32_t count = 0;
        CHECK(get_props(pd, &count, NULL));
        VkCooperativeMatrixPropertiesKHR *props =
            calloc(count, sizeof(*props));
        for (uint32_t i = 0; i < count; i++)
            props[i].sType = VK_STRUCTURE_TYPE_COOPERATIVE_MATRIX_PROPERTIES_KHR;
        CHECK(get_props(pd, &count, props));
        bool found = false;
        for (uint32_t i = 0; i < count; i++) {
            printf("cmat props M=%u N=%u K=%u A=%d B=%d C=%d R=%d scope=%d\n",
                   props[i].MSize, props[i].NSize, props[i].KSize,
                   props[i].AType, props[i].BType, props[i].CType,
                   props[i].ResultType, props[i].scope);
            if (props[i].MSize == 4 && props[i].NSize == 4 && props[i].KSize == 4 &&
                props[i].AType == VK_COMPONENT_TYPE_FLOAT32_KHR &&
                props[i].BType == VK_COMPONENT_TYPE_FLOAT32_KHR &&
                props[i].CType == VK_COMPONENT_TYPE_FLOAT32_KHR)
                found = true;
        }
        free(props);
        if (!found) {
            printf("SKIP: no 4x4x4 f32 cooperative matrix properties\n");
            return 3;
        }
    }

    float prio = 0;
    VkDeviceQueueCreateInfo qi = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio,
    };
    const char *dexts[] = { "VK_KHR_cooperative_matrix" };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
        .enabledExtensionCount = 1, .ppEnabledExtensionNames = dexts,
    };
    VkDevice dev;
    CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
    VkQueue q;
    vkGetDeviceQueue(dev, 0, 0, &q);

    /* SSBO: a[16] b[16] c[16] d[16] floats. */
    VkBuffer buf;
    {
        VkBufferCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 256,
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        CHECK(vkCreateBuffer(dev, &ci, NULL, &buf));
    }
    void *map;
    {
        VkMemoryRequirements mr;
        vkGetBufferMemoryRequirements(dev, buf, &mr);
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = mr.size,
            .memoryTypeIndex = find_memtype(pd, mr.memoryTypeBits,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
        };
        VkDeviceMemory mem;
        CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
        CHECK(vkBindBufferMemory(dev, buf, mem, 0));
        CHECK(vkMapMemory(dev, mem, 0, mr.size, 0, &map));
    }
    float *f = map;
    float A[16], B[16], C[16], Dexp[16];
    for (int i = 0; i < 16; i++) {
        A[i] = (float)(i + 1);
        B[i] = (float)(16 - i);
        C[i] = (float)(i - 8);
    }
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = C[i * 4 + j];
            for (int k = 0; k < 4; k++)
                s += A[i * 4 + k] * B[k * 4 + j];
            Dexp[i * 4 + j] = s;
        }
    memcpy(f, A, sizeof(A));
    memcpy(f + 16, B, sizeof(B));
    memcpy(f + 32, C, sizeof(C));
    memset(f + 48, 0, sizeof(float) * 16);

    VkDescriptorSetLayout dsl;
    {
        VkDescriptorSetLayoutBinding b = {
            .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        };
        VkDescriptorSetLayoutCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = 1, .pBindings = &b,
        };
        CHECK(vkCreateDescriptorSetLayout(dev, &ci, NULL, &dsl));
    }
    VkDescriptorPool pool;
    {
        VkDescriptorPoolSize sz = {
            .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1,
        };
        VkDescriptorPoolCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &sz,
        };
        CHECK(vkCreateDescriptorPool(dev, &ci, NULL, &pool));
    }
    VkDescriptorSet dset;
    {
        VkDescriptorSetAllocateInfo ai = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = pool, .descriptorSetCount = 1, .pSetLayouts = &dsl,
        };
        CHECK(vkAllocateDescriptorSets(dev, &ai, &dset));
        VkDescriptorBufferInfo bi = { .buffer = buf, .offset = 0, .range = 256 };
        VkWriteDescriptorSet w = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = dset, .dstBinding = 0, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &bi,
        };
        vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
    }
    VkPipelineLayout playout;
    {
        VkPipelineLayoutCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 1, .pSetLayouts = &dsl,
        };
        CHECK(vkCreatePipelineLayout(dev, &ci, NULL, &playout));
    }
    VkShaderModule mod;
    {
        VkShaderModuleCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = vk_cmat_comp_spv_len,
            .pCode = (const uint32_t *)vk_cmat_comp_spv,
        };
        CHECK(vkCreateShaderModule(dev, &ci, NULL, &mod));
    }
    VkPipeline pipe;
    {
        VkPipelineShaderStageCreateInfo st = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = mod, .pName = "main",
        };
        VkComputePipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = st, .layout = playout,
        };
        CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe));
    }
    VkCommandPool cpool;
    {
        VkCommandPoolCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .queueFamilyIndex = 0,
        };
        CHECK(vkCreateCommandPool(dev, &ci, NULL, &cpool));
    }
    VkCommandBuffer cmd;
    {
        VkCommandBufferAllocateInfo ai = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = cpool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        CHECK(vkAllocateCommandBuffers(dev, &ai, &cmd));
    }
    VkCommandBufferBeginInfo bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
    };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, playout,
                            0, 1, &dset, 0, NULL);
    vkCmdDispatch(cmd, 1, 1, 1);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1, .pCommandBuffers = &cmd,
    };
    CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(q));

    int fails = 0;
    for (int i = 0; i < 16; i++) {
        float got = f[48 + i];
        if (fabsf(got - Dexp[i]) > 0.01f) {
            printf("D[%d] = %f, expect %f\n", i, got, Dexp[i]);
            fails++;
        }
    }
    printf(fails ? "CMAT FAIL (%d)\n" : "CMAT OK\n", fails);
    return fails ? 1 : 0;
}
