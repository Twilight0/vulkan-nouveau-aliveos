#include <vulkan/vulkan.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <unistd.h>

#include "shaders/comp_mul2.comp.spv.h"

#define VK_CHECK(x) do { \
    VkResult err = (x); \
    if (err != VK_SUCCESS) { \
        fprintf(stderr, "Vulkan error %d at %s:%d\n", err, __FILE__, __LINE__); \
        exit(1); \
    } \
} while (0)

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

typedef struct {
    volatile int stop;
    long sum_busy;
    int samples;
    int max_busy;
} busy_mon_t;

static void * busy_mon_thread(void * arg) {
    busy_mon_t * m = (busy_mon_t *)arg;
    while (!m->stop) {
        FILE * f = fopen("/sys/class/drm/card0/device/gpu_busy_percent", "r");
        if (f) {
            int v = 0;
            if (fscanf(f, "%d", &v) == 1) {
                m->sum_busy += v;
                m->samples++;
                if (v > m->max_busy) m->max_busy = v;
            }
            fclose(f);
        }
        usleep(5000);
    }
    return NULL;
}

static uint32_t find_mem_type(VkPhysicalDevice phys, uint32_t filter, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if ((filter & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props)
            return i;
    }
    fprintf(stderr, "No suitable memory type\n");
    exit(1);
}

/* Correctness gate.
 *
 * The throughput loop cannot distinguish "fast" from "not executing":
 * mapped[0] starts at 1 and doubles per dispatch, so after 10,000 dispatches
 * it is 0 whether every dispatch ran or none did. A short run with a small,
 * unambiguous expected value does detect skipped or corrupted dispatches.
 *
 * This exists because 1:26.3.1-8 gated the Fermi CTA config on "shader
 * changed" and the throughput number improved 2.16x while the dispatches
 * were in fact being mis-executed.
 */
static int validate_dispatches(VkDevice dev, VkQueue queue, VkCommandPool pool,
                               VkPipeline pipe, VkPipelineLayout layout,
                               VkDescriptorSet dset, VkBuffer buf, uint32_t * mapped) {
    (void)buf;
    const int n = 8;
    mapped[0] = 1u;

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VK_CHECK(vkAllocateCommandBuffers(dev, &cbai, &cmd));

    VkCommandBufferBeginInfo cbbi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    VK_CHECK(vkBeginCommandBuffer(cmd, &cbbi));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &dset, 0, NULL);
    for (int i = 0; i < n; i++)
        vkCmdDispatch(cmd, 1, 1, 1);
    VK_CHECK(vkEndCommandBuffer(cmd));

    VkFence fence;
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VK_CHECK(vkCreateFence(dev, &fci, NULL, &fence));
    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    VK_CHECK(vkQueueSubmit(queue, 1, &si, fence));
    VK_CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX));

    uint32_t expect = 1u << n;
    int ok = (mapped[0] == expect);
    printf("%-32s | %5d dispatches |            expected %u, got %-10u | %s\n",
           "validate (correctness)", n, expect, mapped[0], ok ? "PASS" : "FAIL");

    vkDestroyFence(dev, fence, NULL);
    vkFreeCommandBuffers(dev, pool, 1, &cmd);
    return ok;
}

static void run_bench(VkDevice dev, VkQueue queue, VkCommandPool pool,
                      VkPipeline pipe, VkPipelineLayout layout, VkDescriptorSet dset,
                      VkBuffer buf, uint32_t * mapped, int n_dispatches, int with_barriers,
                      const char * label) {
    for (int i = 0; i < 64; i++) mapped[i] = 1u;

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VK_CHECK(vkAllocateCommandBuffers(dev, &cbai, &cmd));

    VkCommandBufferBeginInfo cbbi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    VK_CHECK(vkBeginCommandBuffer(cmd, &cbbi));

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &dset, 0, NULL);

    VkBufferMemoryBarrier b = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = buf,
        .offset = 0,
        .size = VK_WHOLE_SIZE,
    };

    for (int i = 0; i < n_dispatches; i++) {
        vkCmdDispatch(cmd, 1, 1, 1);
        if (with_barriers && i + 1 < n_dispatches) {
            vkCmdPipelineBarrier(cmd,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                0, 0, NULL, 1, &b, 0, NULL);
        }
    }
    VK_CHECK(vkEndCommandBuffer(cmd));

    VkFence fence;
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VK_CHECK(vkCreateFence(dev, &fci, NULL, &fence));

    busy_mon_t mon = {0};
    pthread_t th;
    pthread_create(&th, NULL, busy_mon_thread, &mon);

    double t0 = now_ms();
    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    VK_CHECK(vkQueueSubmit(queue, 1, &si, fence));
    VK_CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX));
    double dt = now_ms() - t0;

    mon.stop = 1;
    pthread_join(th, NULL);

    double dps = (n_dispatches * 1000.0) / dt;
    double avg_busy = mon.samples ? (double)mon.sum_busy / mon.samples : 0.0;
    printf("%-32s | %5d dispatches | %8.2f ms | %9.1f disp/s | HW busy avg %.1f%% (max %d%%) | val[0]=%u\n",
           label, n_dispatches, dt, dps, avg_busy, mon.max_busy, mapped[0]);

    vkDestroyFence(dev, fence, NULL);
    vkFreeCommandBuffers(dev, pool, 1, &cmd);
}

int main(int argc, char ** argv) {
    int n_dispatches = (argc > 1) ? atoi(argv[1]) : 10000;

    VkApplicationInfo ai = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "bench_compute_dispatch",
        .apiVersion = VK_API_VERSION_1_1,
    };
    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &ai,
    };
    VkInstance inst;
    VK_CHECK(vkCreateInstance(&ici, NULL, &inst));

    uint32_t ndev = 1;
    VkPhysicalDevice phys;
    VK_CHECK(vkEnumeratePhysicalDevices(inst, &ndev, &phys));
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(phys, &props);
    printf("Device: %s\n", props.deviceName);

    uint32_t qfc = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(phys, &qfc, NULL);
    VkQueueFamilyProperties * qfp = calloc(qfc, sizeof(*qfp));
    vkGetPhysicalDeviceQueueFamilyProperties(phys, &qfc, qfp);

    uint32_t gfx_qf = UINT32_MAX, comp_qf = UINT32_MAX;
    for (uint32_t i = 0; i < qfc; i++) {
        if ((qfp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && gfx_qf == UINT32_MAX)
            gfx_qf = i;
        if ((qfp[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && !(qfp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
            comp_qf = i;
    }
    if (comp_qf == UINT32_MAX) comp_qf = gfx_qf;

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qcis[2];
    uint32_t nq = 0;
    qcis[nq++] = (VkDeviceQueueCreateInfo){
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = gfx_qf,
        .queueCount = 1,
        .pQueuePriorities = &prio,
    };
    if (comp_qf != gfx_qf) {
        qcis[nq++] = (VkDeviceQueueCreateInfo){
            .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            .queueFamilyIndex = comp_qf,
            .queueCount = 1,
            .pQueuePriorities = &prio,
        };
    }

    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = nq,
        .pQueueCreateInfos = qcis,
    };
    VkDevice dev;
    VK_CHECK(vkCreateDevice(phys, &dci, NULL, &dev));

    VkQueue gfx_q, comp_q;
    vkGetDeviceQueue(dev, gfx_qf, 0, &gfx_q);
    vkGetDeviceQueue(dev, comp_qf, 0, &comp_q);

    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = 4096,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkBuffer buf;
    VK_CHECK(vkCreateBuffer(dev, &bci, NULL, &buf));
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(dev, buf, &mr);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = find_mem_type(phys, mr.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
    };
    VkDeviceMemory mem;
    VK_CHECK(vkAllocateMemory(dev, &mai, NULL, &mem));
    VK_CHECK(vkBindBufferMemory(dev, buf, mem, 0));
    uint32_t * mapped = NULL;
    VK_CHECK(vkMapMemory(dev, mem, 0, 4096, 0, (void **)&mapped));

    VkDescriptorSetLayoutBinding dslb = {
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
    };
    VkDescriptorSetLayout dsl;
    VK_CHECK(vkCreateDescriptorSetLayout(dev, &(VkDescriptorSetLayoutCreateInfo){
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1,
        .pBindings = &dslb,
    }, NULL, &dsl));

    VkPipelineLayout layout;
    VK_CHECK(vkCreatePipelineLayout(dev, &(VkPipelineLayoutCreateInfo){
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &dsl,
    }, NULL, &layout));

    VkShaderModule sm;
    VK_CHECK(vkCreateShaderModule(dev, &(VkShaderModuleCreateInfo){
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(comp_mul2_comp_spv),
        .pCode = comp_mul2_comp_spv,
    }, NULL, &sm));

    VkPipeline pipe;
    VK_CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &(VkComputePipelineCreateInfo){
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = sm,
            .pName = "main",
        },
        .layout = layout,
    }, NULL, &pipe));

    VkDescriptorPool dp;
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
    VK_CHECK(vkCreateDescriptorPool(dev, &(VkDescriptorPoolCreateInfo){
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1,
        .poolSizeCount = 1,
        .pPoolSizes = &dps,
    }, NULL, &dp));

    VkDescriptorSet dset;
    VK_CHECK(vkAllocateDescriptorSets(dev, &(VkDescriptorSetAllocateInfo){
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp,
        .descriptorSetCount = 1,
        .pSetLayouts = &dsl,
    }, &dset));

    VkDescriptorBufferInfo dbi = { buf, 0, VK_WHOLE_SIZE };
    vkUpdateDescriptorSets(dev, 1, &(VkWriteDescriptorSet){
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = dset,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .pBufferInfo = &dbi,
    }, 0, NULL);

    VkCommandPool gfx_pool;
    VK_CHECK(vkCreateCommandPool(dev, &(VkCommandPoolCreateInfo){
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = gfx_qf,
    }, NULL, &gfx_pool));

    // Warmup
    run_bench(dev, gfx_q, gfx_pool, pipe, layout, dset, buf, mapped, 100, 1, "warmup");
    if (!validate_dispatches(dev, gfx_q, gfx_pool, pipe, layout, dset, buf, mapped)) {
        fprintf(stderr, "\nFAIL: compute dispatches are not executing correctly.\n"
                        "Throughput numbers below are meaningless.\n");
        return 1;
    }

    run_bench(dev, gfx_q, gfx_pool, pipe, layout, dset, buf, mapped, n_dispatches, 0, "gfx_queue no_barrier");
    run_bench(dev, gfx_q, gfx_pool, pipe, layout, dset, buf, mapped, n_dispatches, 1, "gfx_queue with_barrier");

    if (comp_qf != gfx_qf) {
        VkCommandPool comp_pool;
        VK_CHECK(vkCreateCommandPool(dev, &(VkCommandPoolCreateInfo){
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .queueFamilyIndex = comp_qf,
        }, NULL, &comp_pool));
        run_bench(dev, comp_q, comp_pool, pipe, layout, dset, buf, mapped, n_dispatches, 0, "comp_queue no_barrier");
        run_bench(dev, comp_q, comp_pool, pipe, layout, dset, buf, mapped, n_dispatches, 1, "comp_queue with_barrier");
        vkDestroyCommandPool(dev, comp_pool, NULL);
    }

    vkDestroyCommandPool(dev, gfx_pool, NULL);
    vkDestroyDescriptorPool(dev, dp, NULL);
    vkDestroyPipeline(dev, pipe, NULL);
    vkDestroyShaderModule(dev, sm, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyDescriptorSetLayout(dev, dsl, NULL);
    vkUnmapMemory(dev, mem);
    vkFreeMemory(dev, mem, NULL);
    vkDestroyBuffer(dev, buf, NULL);
    vkDestroyDevice(dev, NULL);
    vkDestroyInstance(inst, NULL);
    free(qfp);
    return 0;
}
