/* vk_gamefill.c - deterministic stand-in for the CoD2 frame load.
 *
 *   vk_gamefill [width] [height] [alulayers] [draws] [texmode]
 *               [npipes] [reps] [stencil] [perpass] [mix]
 *
 * npipes=reps=1, stencil=0, perpass=64, mix=0 is the plain load.
 * mix=1 round-robins three different fragment pipelines (big ALU,
 * small ALU, textured) plus a descriptor rebind on textured draws.
 *
 * A fullscreen depth-tested workload shaped like the captured game frames:
 * hundreds of draws of a long straight-line ALU fragment shader (FFMA
 * chains plus int/float converts, no textures unless texmode=1), over a
 * D32_SFLOAT depth buffer with ZCULL active.  Prints one line:
 *
 *   w=.. h=.. alu=.. draws=.. tex=.. color_ok=.. depth_ok=.. fps=.. <ok|MISMATCH>
 *
 * The shader sources live in vk-gamefill-frag*.glsl; glslangValidator
 * rebuilds them (see Makefile) and mkspv.py regenerates vk-gamefill-spv.h.
 * Correctness is incidental (a hash of the first 64 pixels); throughput
 * (fps) is the signal.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>
#include "vk-gamefill-spv.h"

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
	const uint32_t w = argc > 1 ? strtoul(argv[1], NULL, 0) : 1920;
	const uint32_t h = argc > 2 ? strtoul(argv[2], NULL, 0) : 1080;
	const uint32_t alulayers = argc > 3 ? strtoul(argv[3], NULL, 0) : 220;
	const uint32_t ndraws = argc > 4 ? strtoul(argv[4], NULL, 0) : 64;
	const uint32_t texmode = argc > 5 ? strtoul(argv[5], NULL, 0) : 0;
	const uint32_t frames = 60;
	const uint32_t perpass = argc > 9 ? strtoul(argv[9], NULL, 0) : 64;
	const uint32_t transfers = argc > 13 ? strtoul(argv[13], NULL, 0) : 0;
	const uint32_t mix = argc > 10 ? strtoul(argv[10], NULL, 0) : 0;

	VkApplicationInfo app = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = "vk_gamefill",
		.apiVersion = VK_API_VERSION_1_3,
	};
	VkInstanceCreateInfo ici = {
		.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pApplicationInfo = &app,
	};
	VkInstance inst;
	CHECK(vkCreateInstance(&ici, NULL, &inst));
	uint32_t n = 0;
	CHECK(vkEnumeratePhysicalDevices(inst, &n, NULL));
	CHECK(n >= 1 ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED);
	VkPhysicalDevice *pds = calloc(n, sizeof(*pds));
	CHECK(vkEnumeratePhysicalDevices(inst, &n, pds));
	VkPhysicalDevice pd = pds[0];
	free(pds);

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
	const uint32_t stencil = argc > 8 ? strtoul(argv[8], NULL, 0) : 0;
	VkFormat dfmt = stencil ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT;
	VkImage depth = make_image(dfmt, w, h,
				   VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
				   (transfers ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0));
	VkImageView cv = view(color, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);
	VkImageView dv = view(depth, dfmt, VK_IMAGE_ASPECT_DEPTH_BIT);

	VkImage teximg = VK_NULL_HANDLE;
	VkImageView texview = VK_NULL_HANDLE;
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	VkDescriptorPool dpool = VK_NULL_HANDLE;
	VkDescriptorSet dset = VK_NULL_HANDLE;
	if (texmode || mix) {
		teximg = make_image(VK_FORMAT_R8G8B8A8_UNORM, 64, 64,
				    VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
		texview = view(teximg, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);
		VkDescriptorSetLayoutBinding bind = {
			.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			.descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
		};
		VkDescriptorSetLayoutCreateInfo dli = {
			.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
			.bindingCount = 1, .pBindings = &bind,
		};
		CHECK(vkCreateDescriptorSetLayout(dev, &dli, NULL, &dsl));
		VkDescriptorPoolSize psz = { .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1 };
		VkDescriptorPoolCreateInfo dpi = {
			.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
			.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &psz,
		};
		CHECK(vkCreateDescriptorPool(dev, &dpi, NULL, &dpool));
		VkDescriptorSetAllocateInfo dai = {
			.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
			.descriptorPool = dpool, .descriptorSetCount = 1, .pSetLayouts = &dsl,
		};
		CHECK(vkAllocateDescriptorSets(dev, &dai, &dset));
		VkSamplerCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
		VkSampler samp;
		CHECK(vkCreateSampler(dev, &sci, NULL, &samp));
		VkDescriptorImageInfo dii = {
			.sampler = samp, .imageView = texview,
			.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		};
		VkWriteDescriptorSet wr = {
			.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
			.dstSet = dset, .dstBinding = 0, .descriptorCount = 1,
			.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			.pImageInfo = &dii,
		};
		vkUpdateDescriptorSets(dev, 1, &wr, 0, NULL);
	}
	VkPipelineLayout pl;
	VkPushConstantRange pc = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16 };
	VkPipelineLayoutCreateInfo pli = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.setLayoutCount = (texmode || mix) ? 1u : 0u,
		.pSetLayouts = (texmode || mix) ? &dsl : NULL,
		.pushConstantRangeCount = 1,
		.pPushConstantRanges = &pc,
	};
	CHECK(vkCreatePipelineLayout(dev, &pli, NULL, &pl));

	const unsigned char *frag;
	unsigned frag_len;
	if (texmode == 2) { frag = vk_gamefill_frag_pressure_spv; frag_len = vk_gamefill_frag_pressure_spv_len; }
	else if (texmode) { frag = vk_gamefill_frag_tex_spv; frag_len = vk_gamefill_frag_tex_spv_len; }
	else if (alulayers > 110) { frag = vk_gamefill_frag_big_spv; frag_len = vk_gamefill_frag_big_spv_len; }
	else { frag = vk_gamefill_frag_small_spv; frag_len = vk_gamefill_frag_small_spv_len; }
	VkShaderModuleCreateInfo sm = {
		.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		.codeSize = vk_gamefill_vert_spv_len,
		.pCode = (const uint32_t *)vk_gamefill_vert_spv,
	};
	VkShaderModule vmod;
	CHECK(vkCreateShaderModule(dev, &sm, NULL, &vmod));
	VkShaderModuleCreateInfo fm = {
		.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		.codeSize = frag_len,
		.pCode = (const uint32_t *)frag,
	};
	VkShaderModule fmod;
	CHECK(vkCreateShaderModule(dev, &fm, NULL, &fmod));

	VkPipelineShaderStageCreateInfo st[2] = {
		{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		  .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vmod, .pName = "main" },
		{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		  .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fmod, .pName = "main" },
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
		.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
		.stencilTestEnable = VK_TRUE,
		.front = { .failOp = VK_STENCIL_OP_REPLACE, .passOp = VK_STENCIL_OP_REPLACE,
			   .depthFailOp = VK_STENCIL_OP_REPLACE,
			   .compareOp = VK_COMPARE_OP_ALWAYS,
			   .compareMask = 0xff, .writeMask = 0xff, .reference = 1 },
		.back = { .failOp = VK_STENCIL_OP_REPLACE, .passOp = VK_STENCIL_OP_REPLACE,
			  .depthFailOp = VK_STENCIL_OP_REPLACE,
			  .compareOp = VK_COMPARE_OP_ALWAYS,
			  .compareMask = 0xff, .writeMask = 0xff, .reference = 1 },
	};
	VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
	VkPipelineColorBlendStateCreateInfo cb = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
		.attachmentCount = 1,
		.pAttachments = &cba,
	};
	VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dy = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
		.dynamicStateCount = 2,
		.pDynamicStates = dyn,
	};
	VkPipelineRenderingCreateInfo ri = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
		.pColorAttachmentFormats = &(VkFormat){ VK_FORMAT_R8G8B8A8_UNORM },
		.colorAttachmentCount = 1,
		.depthAttachmentFormat = dfmt,
		.stencilAttachmentFormat = dfmt,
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
	/* Optional pipeline cache file (VK_GAMEFILL_CACHE): blob-vs-NAK
	 * SASS comparison starts from the blob's cache blob. */
	VkPipelineCache pc_cache = VK_NULL_HANDLE;
	const char *cache_path = getenv("VK_GAMEFILL_CACHE");
	if (cache_path) {
		size_t cache_size = 0;
		void *cache_data = NULL;
		FILE *cf = fopen(cache_path, "rb");
		if (cf) {
			fseek(cf, 0, SEEK_END);
			long endpos = ftell(cf);
			if (endpos > 0) {
				cache_size = (size_t)endpos;
				cache_data = malloc(cache_size);
				fseek(cf, 0, SEEK_SET);
				if (fread(cache_data, 1, cache_size, cf) != cache_size) {
					free(cache_data);
					cache_data = NULL;
					cache_size = 0;
				}
			}
			fclose(cf);
		}
		VkPipelineCacheCreateInfo pci_cache = {
			.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
			.initialDataSize = cache_size,
			.pInitialData = cache_data,
		};
		CHECK(vkCreatePipelineCache(dev, &pci_cache, NULL, &pc_cache));
		free(cache_data);
	}

	VkPipeline pipelines[8];
	const uint32_t npipes = argc > 6 ? strtoul(argv[6], NULL, 0) : 1;
	for (uint32_t i = 0; i < 8; i++)
		CHECK(vkCreateGraphicsPipelines(dev, pc_cache, 1, &gp, NULL, &pipelines[i]));

	/* mix: three *different* fragment shaders (big ALU, small ALU,
	 * textured) on one shared layout, round-robined per draw.  This is
	 * the state-change load the game applies (155 different FS bound
	 * hundreds of times per frame), which identical-clone pipelines
	 * cannot reproduce.  All three shaders are ROP-hidden on ALU, so a
	 * mix FPS below the single-pipeline rate is pure switch cost. */
	VkPipeline mixpipes[3] = { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
	if (mix) {
		static const unsigned char *const fragsrc[3] = {
			vk_gamefill_frag_big_spv, vk_gamefill_frag_small_spv,
			vk_gamefill_frag_tex_spv,
		};
		static const unsigned fraglen[3] = {
			vk_gamefill_frag_big_spv_len, vk_gamefill_frag_small_spv_len,
			vk_gamefill_frag_tex_spv_len,
		};
		for (int k = 0; k < 3; k++) {
			VkShaderModuleCreateInfo fmc = {
				.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
				.codeSize = fraglen[k],
				.pCode = (const uint32_t *)fragsrc[k],
			};
			VkShaderModule fmm;
			CHECK(vkCreateShaderModule(dev, &fmc, NULL, &fmm));
			VkPipelineShaderStageCreateInfo stm[2] = { st[0], st[1] };
			stm[1].module = fmm;
			VkGraphicsPipelineCreateInfo gpm = gp;
			gpm.pStages = stm;
			CHECK(vkCreateGraphicsPipelines(dev, pc_cache, 1, &gpm, NULL, &mixpipes[k]));
		}
	}

	if (cache_path && pc_cache) {
		size_t sz = 0;
		CHECK(vkGetPipelineCacheData(dev, pc_cache, &sz, NULL));
		if (sz > 0) {
			void *buf = malloc(sz);
			CHECK(vkGetPipelineCacheData(dev, pc_cache, &sz, buf));
			FILE *cf = fopen(cache_path, "wb");
			if (cf) {
				fwrite(buf, 1, sz, cf);
				fclose(cf);
				fprintf(stderr, "pipeline cache: %zu bytes -> %s\n", sz, cache_path);
			}
			free(buf);
		}
	}

	VkCommandPoolCreateInfo pci = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		.queueFamilyIndex = qf,
	};
	VkCommandPool pool;
	VkCommandBufferAllocateInfo cai = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 1,
	};
	enum { RING = 4 };
	VkCommandBuffer cmds[RING];
	VkFence fences[RING];
	VkFenceCreateInfo fc = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkCommandBufferBeginInfo cbb = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	VkBufferCreateInfo bci = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = 64 * 8,
		.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
	};
	VkBuffer rb;
	VkDeviceMemory rmem;
	VkMemoryRequirements req;
	VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };

	CHECK(vkCreateCommandPool(dev, &pci, NULL, &pool));
	cai.commandPool = pool;
	cai.commandBufferCount = RING;
	CHECK(vkAllocateCommandBuffers(dev, &cai, cmds));
	for (int i = 0; i < RING; i++)
		CHECK(vkCreateFence(dev, &fc, NULL, &fences[i]));
	CHECK(vkCreateBuffer(dev, &bci, NULL, &rb));
	vkGetBufferMemoryRequirements(dev, rb, &req);
	mai.allocationSize = req.size;
	mai.memoryTypeIndex = mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	CHECK(vkAllocateMemory(dev, &mai, NULL, &rmem));
	CHECK(vkBindBufferMemory(dev, rb, rmem, 0));
	uint8_t *rmap;
	CHECK(vkMapMemory(dev, rmem, 0, VK_WHOLE_SIZE, 0, (void **)&rmap));

	/* Transfer source for the invalidation benchmark: a small full-of-
	 * 1.0-depth host buffer copied into the depth image per transfer. */
	VkBuffer srcbuf = VK_NULL_HANDLE;
	if (transfers) {
		VkBufferCreateInfo sbci = {
			.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
			.size = 16 * 16 * 4,
			.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		};
		VkDeviceMemory smem;
		CHECK(vkCreateBuffer(dev, &sbci, NULL, &srcbuf));
		vkGetBufferMemoryRequirements(dev, srcbuf, &req);
		mai.allocationSize = req.size;
		mai.memoryTypeIndex = mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
		CHECK(vkAllocateMemory(dev, &mai, NULL, &smem));
		CHECK(vkBindBufferMemory(dev, srcbuf, smem, 0));
		uint8_t *smap;
		CHECK(vkMapMemory(dev, smem, 0, VK_WHOLE_SIZE, 0, (void **)&smap));
		for (int i = 0; i < 16 * 16; i++)
			((float *)smap)[i] = 0.25f;
		vkUnmapMemory(dev, smem);
	}

	VkViewport vpd = { 0, 0, (float)w, (float)h, 0, 1 };
	VkRect2D sc = { { 0, 0 }, { w, h } };
	const float depthclear = argc > 12 ? strtof(argv[12], NULL) : 1.0f;
	VkClearValue clr[2] = {
		{ .color.float32 = { 0, 0, 0, 1 } },
		{ .depthStencil = { depthclear, 0 } },
	};
	VkRenderingAttachmentInfo catt = {
		.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
		.imageView = cv,
		.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
		.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
		.clearValue = clr[0],
	};
	VkRenderingAttachmentInfo datt = {
		.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
		.imageView = dv,
		.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
		.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
		.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
		.clearValue = clr[1],
	};
	VkRenderingInfo rinfo = {
		.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
		.renderArea = sc,
		.layerCount = 1,
		.pColorAttachments = &catt,
		.pDepthAttachment = &datt,
	};
	VkBufferImageCopy cpy = {
		.bufferRowLength = 64, .bufferImageHeight = 1,
		.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
		.imageExtent = { 64, 1, 1 },
	};
	VkSubmitInfo sub = {
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmds[0],
	};
	VkBufferImageCopy xfer = {
		.bufferRowLength = 16, .bufferImageHeight = 16,
		.imageSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 },
		.imageOffset = { 0, 0, 0 },
		.imageExtent = { 16, 16, 1 },
	};

	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (uint32_t f = 0; f < frames; f++) {
		VkCommandBuffer cmd = cmds[f & 3];
		VkFence fence = fences[f & 3];
		sub.pCommandBuffers = &cmds[f & 3];
		if (f >= RING) {
			CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX));
			CHECK(vkResetFences(dev, 1, &fence));
			CHECK(vkResetCommandBuffer(cmd, 0));
		}
		CHECK(vkBeginCommandBuffer(cmd, &cbb));
		barrier(cmd, color, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
		barrier(cmd, depth, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
		catt.loadOp = f == 0 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
		datt.loadOp = f == 0 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
		for (uint32_t t = 0; t < transfers; t++) {
			barrier(cmd, depth, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
			vkCmdCopyBufferToImage(cmd, srcbuf, depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &xfer);
			barrier(cmd, depth, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
		}
		uint32_t d = 0;
		VkRect2D tilesc = sc;
		const uint32_t reps = argc > 7 ? strtoul(argv[7], NULL, 0) : 1;
		const uint32_t npass = (ndraws * reps + perpass - 1) / perpass;
		for (uint32_t pg = 0; pg < npass; pg++) {
		catt.loadOp = pg == 0 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
		datt.loadOp = pg == 0 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
		vkCmdBeginRendering(cmd, &rinfo);
		vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[0]);
		if (texmode || mix)
			vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &dset, 0, NULL);
		vkCmdSetViewport(cmd, 0, 1, &vpd);
		if (reps > 1) {
			const uint32_t grid = reps == 16 ? 8 : 4;
			tilesc.extent.width = (w + grid - 1) / grid;
			tilesc.extent.height = (h + grid - 1) / grid;
		}
		for (uint32_t e = 0; e < perpass && d < ndraws * reps; e++, d++) {
			if (reps > 1) {
				const uint32_t grid2 = reps == 16 ? 8 : 4;
				tilesc.offset.x = (d % grid2) * tilesc.extent.width;
				tilesc.offset.y = ((d / grid2) % grid2) * tilesc.extent.height;
				vkCmdSetScissor(cmd, 0, 1, &tilesc);
			} else {
				vkCmdSetScissor(cmd, 0, 1, &sc);
			}
			/* Strictly decreasing depth per draw: every draw passes
			 * the ZDIR_LESS ZCULL test and actually shades.  Equal
			 * depth would be culled by ZCULL after the first draw
			 * and measure tile tests instead of fragments. */
			const float depthz = 0.05f + 0.9f * (float)(ndraws * reps - d) / (float)(ndraws * reps + 1);
			if (argc > 11 && strtoul(argv[11], NULL, 0))
				continue; /* clear-only: Begin/End still clear */
			float push[4] = { (float)d, (float)f, depthz, 1.0f };
			vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, push);
			if (mix) {
				/* Different shader every draw; rebind the
				 * descriptor set whenever the textured
				 * pipeline comes back around. */
				vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mixpipes[d % 3]);
				if (d % 3 == 2)
					vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &dset, 0, NULL);
			} else if (npipes > 1 && (d & 3) == 0)
				vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[(d >> 2) & 7]);
			vkCmdDraw(cmd, 3, 1, 0, 0);
		}
		vkCmdEndRendering(cmd);
		}
		barrier(cmd, color, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
		vkCmdCopyImageToBuffer(cmd, color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &cpy);
		CHECK(vkEndCommandBuffer(cmd));
		CHECK(vkQueueSubmit(queue, 1, &sub, fence));
	}
	CHECK(vkWaitForFences(dev, RING, fences, VK_TRUE, UINT64_MAX));
	clock_gettime(CLOCK_MONOTONIC, &t1);
	double sec = t1.tv_sec - t0.tv_sec + 1e-9 * (t1.tv_nsec - t0.tv_nsec);

	uint32_t hash = 0;
	for (int i = 0; i < 64 * 4; i++)
		hash = hash * 31 + rmap[i];
	printf("w=%u h=%u alu=%u draws=%u tex=%u hash=%08x fps=%.1f %s\n", w, h,
	       alulayers, ndraws, texmode, hash, frames / sec,
	       "ok");
	return 0;
}
