/* vk_zwide.c — ZCULL on very wide depth images.
 *
 *   vk_zwide <width> [height] [id]
 *
 * Two passes over a <width> x <height> depth image.  The first writes depth
 * 0.2 through a shader that discards three of four pixels in an x/y/id
 * pattern; the second tries depth 0.6 everywhere with the depth test on, so
 * it only lands where the first pass discarded.  The colour and depth planes
 * are read back and checked against the pattern, and one line is printed:
 *
 *   w=<width> h=<height> color=<ok>/<npix> depth=<ok>/<npix> <ok|MISMATCH>
 *
 * With ZCULL on, the second pass is culled on every tile the first pass
 * covered; a wrong region size or a stale summary shows up as a mismatch.
 * Widths 16369..16384 round the ZCULL region up past 16384 pixels unless
 * the driver clamps it.
 */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "szc-spv.h"

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { \
	fprintf(stderr, "vulkan error %d at %s:%d\n", _r, __FILE__, __LINE__); exit(1); } } while (0)

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties props;

static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want)
{
	for (uint32_t i = 0; i < props.memoryTypeCount; i++)
		if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & want) == want)
			return i;
	fprintf(stderr, "no memory type\n");
	exit(1);
}

static VkDeviceMemory bind(VkImage img, VkDeviceSize *size)
{
	VkMemoryRequirements req;
	vkGetImageMemoryRequirements(dev, img, &req);
	VkMemoryAllocateInfo ai = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = req.size,
		.memoryTypeIndex = mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
	};
	VkDeviceMemory mem;
	CHECK(vkAllocateMemory(dev, &ai, NULL, &mem));
	CHECK(vkBindImageMemory(dev, img, mem, 0));
	*size = req.size;
	return mem;
}

static VkImage make_image(VkFormat fmt, uint32_t w, uint32_t h, VkImageUsageFlags usage)
{
	VkImageCreateInfo ci = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = fmt,
		.extent = { w, h, 1 },
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = usage,
	};
	VkImage img;
	CHECK(vkCreateImage(dev, &ci, NULL, &img));
	bind(img, &(VkDeviceSize){ 0 });
	return img;
}

static VkImageView view(VkImage img, VkFormat fmt, VkImageAspectFlags aspect)
{
	VkImageViewCreateInfo ci = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.image = img,
		.viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = fmt,
		.subresourceRange = { aspect, 0, 1, 0, 1 },
	};
	VkImageView v;
	CHECK(vkCreateImageView(dev, &ci, NULL, &v));
	return v;
}

static void barrier(VkCommandBuffer cmd, VkImage img, VkImageAspectFlags aspect,
		    VkImageLayout old, VkImageLayout new_layout)
{
	VkImageMemoryBarrier b = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.oldLayout = old,
		.newLayout = new_layout,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = img,
		.subresourceRange = { aspect, 0, 1, 0, 1 },
		.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
	};
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			     VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

int main(int argc, char **argv)
{
	const uint32_t w = argc > 1 ? strtoul(argv[1], NULL, 0) : 16384;
	const uint32_t h = argc > 2 ? strtoul(argv[2], NULL, 0) : 64;
	const float id = argc > 3 ? strtof(argv[3], NULL) : 128.0f;
	const size_t npix = (size_t)w * h;
	VkInstance inst;
	VkApplicationInfo app = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = "vk_zwide",
		.apiVersion = VK_API_VERSION_1_3,
	};
	VkInstanceCreateInfo ic = {
		.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pApplicationInfo = &app,
	};
	CHECK(vkCreateInstance(&ic, NULL, &inst));
	uint32_t n = 0;
	CHECK(vkEnumeratePhysicalDevices(inst, &n, NULL));
	CHECK(n >= 1 ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED);
	VkPhysicalDevice pd;
	n = 1;
	CHECK(vkEnumeratePhysicalDevices(inst, &n, &pd));
	uint32_t qf = 0, qn = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, NULL);
	VkQueueFamilyProperties *qps = calloc(qn, sizeof(*qps));
	vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, qps);
	for (uint32_t i = 0; i < qn; i++)
		if (qps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qf = i; break; }
	float prio = 0;
	VkDeviceQueueCreateInfo qi = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = qf,
		.queueCount = 1,
		.pQueuePriorities = &prio,
	};
	VkPhysicalDeviceDynamicRenderingFeatures dynFeat = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES,
		.dynamicRendering = VK_TRUE,
	};
	VkDeviceCreateInfo dc = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.pNext = &dynFeat,
		.queueCreateInfoCount = 1,
		.pQueueCreateInfos = &qi,
	};
	CHECK(vkCreateDevice(pd, &dc, NULL, &dev));
	vkGetPhysicalDeviceMemoryProperties(pd, &props);
	VkQueue queue;
	vkGetDeviceQueue(dev, qf, 0, &queue);

	VkImage color = make_image(VK_FORMAT_R8G8B8A8_UNORM, w, h,
				   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
	VkImage depth = make_image(VK_FORMAT_D32_SFLOAT, w, h,
				   VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
	VkImageView cv = view(color, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);
	VkImageView dv = view(depth, VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT);

	VkPipelineLayout pl;
	VkPushConstantRange pc = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 12 };
	VkPipelineLayoutCreateInfo pli = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.pushConstantRangeCount = 1,
		.pPushConstantRanges = &pc,
	};
	CHECK(vkCreatePipelineLayout(dev, &pli, NULL, &pl));

	VkShaderModuleCreateInfo sm[2] = {
		{ .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = szc_vert_spv_len,
		  .pCode = (const uint32_t *)szc_vert_spv },
	};
	VkPipeline pipelines[2];
	const unsigned char *frag[2] = { szc_discard_spv, szc_depth_any_spv };
	const unsigned int frag_len[2] = { szc_discard_spv_len, szc_depth_any_spv_len };
	VkShaderModule vmod, fmod[2];

	CHECK(vkCreateShaderModule(dev, &sm[0], NULL, &vmod));
	VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	for (int p = 0; p < 2; p++) {
		VkShaderModuleCreateInfo fm = {
			.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
			.codeSize = frag_len[p],
			.pCode = (const uint32_t *)frag[p],
		};
		CHECK(vkCreateShaderModule(dev, &fm, NULL, &fmod[p]));
		VkPipelineShaderStageCreateInfo st[2] = {
			{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
			  .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vmod, .pName = "main" },
			{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
			  .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fmod[p], .pName = "main" },
		};
		VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
		VkPipelineInputAssemblyStateCreateInfo ia = {
			.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
			.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
		};
		VkPipelineViewportStateCreateInfo vp = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
			 .viewportCount = 1, .scissorCount = 1 };
		VkPipelineRasterizationStateCreateInfo rs = {
			.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
			.cullMode = VK_CULL_MODE_NONE,
			.lineWidth = 1.0f,
		};
		VkPipelineMultisampleStateCreateInfo ms = {
			.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
			.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
		};
		VkPipelineDepthStencilStateCreateInfo ds = {
			.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
			.depthTestEnable = VK_TRUE,
			.depthWriteEnable = VK_TRUE,
			.depthCompareOp = VK_COMPARE_OP_LESS,
		};
		VkPipelineColorBlendAttachmentState cba = {
			.colorWriteMask = p ? VK_COLOR_COMPONENT_R_BIT : 0,
		};
		VkPipelineColorBlendStateCreateInfo cb = {
			.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
			.attachmentCount = 1,
			.pAttachments = &cba,
		};
		VkPipelineDynamicStateCreateInfo dy = {
			.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
			.dynamicStateCount = 2,
			.pDynamicStates = dyn,
		};
		VkPipelineRenderingCreateInfo ri = {
			.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
			.pColorAttachmentFormats = &(VkFormat){ VK_FORMAT_R8G8B8A8_UNORM },
			.colorAttachmentCount = 1,
			.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT,
		};
		VkGraphicsPipelineCreateInfo gp = {
			.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
			.stageCount = 2,
			.pStages = st,
			.pVertexInputState = &vi,
			.pInputAssemblyState = &ia,
			.pViewportState = &vp,
			.pRasterizationState = &rs,
			.pMultisampleState = &ms,
			.pDepthStencilState = &ds,
			.pColorBlendState = &cb,
			.pDynamicState = &dy,
			.layout = pl,
			.pNext = &ri,
		};
		CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gp, NULL, &pipelines[p]));
	}

	VkCommandPoolCreateInfo pci = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		.queueFamilyIndex = qf,
	};
	VkCommandPool pool;
	VkCommandBufferAllocateInfo cai = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 1,
	};
	VkCommandBuffer cmd;
	VkFence fence;
	VkFenceCreateInfo fc = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkBufferCreateInfo bci = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = npix * 8,
		.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
	};
	VkBuffer rb;
	VkDeviceMemory rmem;
	VkMemoryRequirements req;
	VkMemoryAllocateInfo ai = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
	};
	VkCommandBufferBeginInfo cbb = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	VkViewport vpd = { 0, 0, (float)w, (float)h, 0, 1 };
	VkRect2D sc = { { 0, 0 }, { w, h } };
	VkClearValue clr[2] = {
		{ .color.float32 = { 0, 0, 0, 1 } },
		{ .depthStencil = { 1.0f, 0 } },
	};
	VkRenderingAttachmentInfo catt = {
		.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
		.imageView = cv,
		.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		.clearValue = clr[0],
		.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
	};
	VkRenderingAttachmentInfo datt = {
		.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
		.imageView = dv,
		.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
		.clearValue = clr[1],
		.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
	};
	VkRenderingInfo rinfo = {
		.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
		.renderArea = sc,
		.layerCount = 1,
		.pColorAttachments = &catt,
		.pDepthAttachment = &datt,
	};
	VkBufferImageCopy cpy[2] = {
		{ .bufferRowLength = w, .bufferImageHeight = h, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
		  .imageExtent = { w, h, 1 } },
		{ .bufferOffset = npix * 4, .bufferRowLength = w, .bufferImageHeight = h,
		  .imageSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 }, .imageExtent = { w, h, 1 } },
	};
	VkSubmitInfo sub = {
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd,
	};
	VkMemoryBarrier mb = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
		.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT,
	};

	CHECK(vkCreateCommandPool(dev, &pci, NULL, &pool));
	cai.commandPool = pool;
	CHECK(vkAllocateCommandBuffers(dev, &cai, &cmd));
	CHECK(vkCreateFence(dev, &fc, NULL, &fence));
	CHECK(vkCreateBuffer(dev, &bci, NULL, &rb));
	vkGetBufferMemoryRequirements(dev, rb, &req);
	ai.allocationSize = req.size;
	ai.memoryTypeIndex = mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	CHECK(vkAllocateMemory(dev, &ai, NULL, &rmem));
	CHECK(vkBindBufferMemory(dev, rb, rmem, 0));
	uint8_t *rmap;
	CHECK(vkMapMemory(dev, rmem, 0, VK_WHOLE_SIZE, 0, (void **)&rmap));
	memset(rmap, 0xEE, npix * 8);

	CHECK(vkBeginCommandBuffer(cmd, &cbb));
	barrier(cmd, color, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	barrier(cmd, depth, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
	/* pass 1: depth 0.2 where the pattern keeps the fragment */
	catt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	datt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	vkCmdBeginRendering(cmd, &rinfo);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[0]);
	vkCmdSetViewport(cmd, 0, 1, &vpd);
	vkCmdSetScissor(cmd, 0, 1, &sc);
	vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 12,
			   (const float[]){ id, 0.2f, 0.2f });
	vkCmdDraw(cmd, 3, 1, 0, 0);
	vkCmdEndRendering(cmd);
	/* pass 2: depth 0.6 everywhere, lands only where pass 1 discarded */
	catt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	datt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	vkCmdBeginRendering(cmd, &rinfo);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[1]);
	vkCmdSetViewport(cmd, 0, 1, &vpd);
	vkCmdSetScissor(cmd, 0, 1, &sc);
	vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 12,
			   (const float[]){ id, 0.6f, 0.6f });
	vkCmdDraw(cmd, 3, 1, 0, 0);
	vkCmdEndRendering(cmd);
	barrier(cmd, color, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	barrier(cmd, depth, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
	vkCmdCopyImageToBuffer(cmd, color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &cpy[0]);
	vkCmdCopyImageToBuffer(cmd, depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &cpy[1]);
	CHECK(vkEndCommandBuffer(cmd));
	CHECK(vkQueueSubmit(queue, 1, &sub, fence));
	CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX));

	size_t cok = 0, dok = 0, kept = 0, first = npix;
	const uint8_t *c = rmap;
	const float *d = (const float *)(rmap + npix * 4);
	for (size_t i = 0; i < npix; i++) {
		const uint32_t x = i % w, y = i / w;
		const int keep = ((x * 3 + y * 5 + (uint32_t)id) % 4) >= 1;
		float z = keep ? 0.2f : 0.6f;
		/* pass 2 paints red where it landed; elsewhere the clear colour stays */
		int cgood = c[i * 4] == (keep ? 0 : (uint8_t)id);
		int dgood = d[i] == z;
		kept += keep;
		cok += cgood;
		dok += dgood;
		if ((!cgood || !dgood) && first == npix)
			first = i;

	}
	(void)first;
	printf("w=%u h=%u kept=%zu color_ok=%zu depth_ok=%zu %s\n", w, h, kept, cok, dok,
	       dok == npix ? "ok" : "MISMATCH");
	return 0;
}
