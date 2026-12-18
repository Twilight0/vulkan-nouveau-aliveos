/* vk_stencil_zcull.c — stencil x depth x ZCULL correctness probe for NVK.
 *
 * Every case runs a seeded random script over one colour image and one
 * depth-stencil image: full-screen draws with random depth/stencil pipeline
 * states, push-constant depth, scissor and render area, mid-pass
 * vkCmdClearAttachments on any aspect subset, and render pass boundaries with
 * every load-op combination.  Afterwards colour, depth and stencil are read
 * back and one FNV-1a hash is printed per aspect.
 *
 *   vk_stencil_zcull [cases] [seed]      hashes only; ZC_DEPTH_FORMAT=D24|D32
 *   vk_stencil_zcull -c [cases] [seed]   D32_SFLOAT_S8_UINT and also checks
 *                                        colour and stencil against a CPU model
 *
 * With ZC_XFER=1 the depth image also gets TRANSFER_DST usage and scripts
 * contain steps that end the render pass and write the image with
 * vkCmdClearDepthStencilImage (which NVK performs as a render pass) or with
 * vkCmdCopyBufferToImage from a staging buffer (which bypasses the 3D engine's
 * depth path) before the next render pass loads it.  A transfer leaves the
 * stored ZCULL summaries stale unless the driver makes them conservative, so
 * the ZCULL-on run of these scripts is what catches a missing invalidation.
 *
 * Run it once plain and once with the no_zcull.so preload shim and diff the
 * output: any differing hash is a ZCULL-visible difference.  In -c mode a
 * "model ok" line additionally means the run agrees with the API semantics.
 *
 * Depth values are k/1024.  A depth written by the shader (gl_FragDepth) and
 * a cleared depth are bit-exact, so the model compares them exactly.  A depth
 * interpolated from gl_Position.z may be an ulp off, so when such a value is
 * compared against a stored depth of the same nominal value the model cannot
 * predict the outcome and the case is reported as skipped.
 */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#include "szc-spv.h"

typedef struct { float id, z, fz; } PC;
struct rect { int32_t x, y; uint32_t w, h; };

enum { SH_FLAT, SH_DEPTH_ANY, SH_DEPTH_LESS, SH_DEPTH_GREATER, SH_DISCARD, SH_COUNT };

struct st {
	uint8_t shader;
	uint8_t depth_test, depth_write, depth_op;
	uint8_t stencil_test;
	uint8_t fail_op, pass_op, depth_fail_op, sfunc;
	uint8_t smask, wmask, sref;
};

#define POOL 160
#define MAX_STEPS 24
#define ZK 1024

enum { STEP_DRAW, STEP_CLEAR, STEP_RP, STEP_XFER };
enum { XFER_CLEAR, XFER_COPY };
struct step {
	int kind;
	int pipe;              /* draw */
	PC pc;
	struct rect scissor;   /* draw and clear */
	uint32_t aspects;      /* clear */
	VkClearColorValue cv_color;
	VkClearDepthStencilValue cv_ds;
	int rp;                /* render pass boundary; XFER_CLEAR/XFER_COPY for STEP_XFER */
	struct rect area;
	VkClearValue clears[2];
};

struct script {
	uint32_t w, h;
	int nsteps;
	struct step steps[MAX_STEPS];
};

#define COLOR_FORMAT VK_FORMAT_B8G8R8A8_UNORM

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { \
	fprintf(stderr, "vulkan error %d at %s:%d\n", _r, __FILE__, __LINE__); \
	exit(1); } } while (0)

static uint64_t rng;
static uint32_t rnd(uint32_t n)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return (uint32_t)(rng >> 32) % n;
}

static VkPhysicalDevice pdev;
static VkDevice dev;
static VkQueue queue;
static VkCommandPool cpool;
static VkCommandBuffer cmd;
static VkFence fence;
static VkShaderModule vmod;
static VkShaderModule fmods[SH_COUNT];
static VkPipelineLayout playout;
static VkPipeline pipes[POOL];
static struct st sts[POOL];
static VkRenderPass rps[8];
static VkFramebuffer fb;
static int check_mode;
static int trace_x = -1, trace_y = -1, trace_case = -1;
static int trace_on;
static int xfer_mode;
static VkFormat ds_format;

static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags props)
{
	VkPhysicalDeviceMemoryProperties mp;

	vkGetPhysicalDeviceMemoryProperties(pdev, &mp);
	for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
		if ((bits & (1u << i)) &&
		    (mp.memoryTypes[i].propertyFlags & props) == props)
			return i;
	}
	return 0;
}

static void make_image(VkFormat format, uint32_t w, uint32_t h,
		       VkImageUsageFlags usage, VkImageAspectFlags aspects,
		       VkImage *image, VkDeviceMemory *mem, VkImageView *view)
{
	VkImageCreateInfo ci = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = format,
		.extent = { w, h, 1 },
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = usage,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	VkImageViewCreateInfo vci = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = format,
		.subresourceRange = { aspects, 0, 1, 0, 1 },
	};
	VkMemoryRequirements req;

	CHECK(vkCreateImage(dev, &ci, NULL, image));
	vkGetImageMemoryRequirements(dev, *image, &req);
	VkMemoryAllocateInfo mai = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = req.size,
		.memoryTypeIndex = mem_type(req.memoryTypeBits,
					    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
	};
	CHECK(vkAllocateMemory(dev, &mai, NULL, mem));
	CHECK(vkBindImageMemory(dev, *image, *mem, 0));
	vci.image = *image;
	CHECK(vkCreateImageView(dev, &vci, NULL, view));
}

static void make_pipe(int i)
{
	const struct st *s = &sts[i];
	VkPipelineShaderStageCreateInfo stages[2] = {
		{
			.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
			.stage = VK_SHADER_STAGE_VERTEX_BIT,
			.module = vmod,
			.pName = "main",
		}, {
			.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
			.stage = VK_SHADER_STAGE_FRAGMENT_BIT,
			.module = fmods[s->shader],
			.pName = "main",
		},
	};
	VkPipelineVertexInputStateCreateInfo vi = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
	};
	VkPipelineInputAssemblyStateCreateInfo ia = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	};
	VkPipelineViewportStateCreateInfo vps = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
		.viewportCount = 1,
		.scissorCount = 1,
	};
	VkPipelineRasterizationStateCreateInfo rs = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
		.polygonMode = VK_POLYGON_MODE_FILL,
		.cullMode = VK_CULL_MODE_NONE,
		.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
		.lineWidth = 1,
	};
	VkPipelineMultisampleStateCreateInfo ms = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
		.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
	};
	VkStencilOpState so = {
		.failOp = s->fail_op,
		.passOp = s->pass_op,
		.depthFailOp = s->depth_fail_op,
		.compareOp = s->sfunc,
		.compareMask = s->smask,
		.writeMask = s->wmask,
		.reference = s->sref,
	};
	VkPipelineDepthStencilStateCreateInfo ds = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
		.depthTestEnable = s->depth_test,
		.depthWriteEnable = s->depth_write,
		.depthCompareOp = s->depth_op,
		.minDepthBounds = 0,
		.maxDepthBounds = 1,
		.stencilTestEnable = s->stencil_test,
		.front = so,
		.back = so,
	};
	VkPipelineColorBlendAttachmentState cba = {
		.colorWriteMask = VK_COLOR_COMPONENT_R_BIT |
				  VK_COLOR_COMPONENT_G_BIT |
				  VK_COLOR_COMPONENT_B_BIT |
				  VK_COLOR_COMPONENT_A_BIT,
	};
	VkPipelineColorBlendStateCreateInfo cb = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
		.attachmentCount = 1,
		.pAttachments = &cba,
	};
	VkDynamicState dyn[2] = {
		VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
	};
	VkPipelineDynamicStateCreateInfo dsci = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
		.dynamicStateCount = 2,
		.pDynamicStates = dyn,
	};
	VkGraphicsPipelineCreateInfo gp = {
		.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
		.stageCount = 2,
		.pStages = stages,
		.pVertexInputState = &vi,
		.pInputAssemblyState = &ia,
		.pViewportState = &vps,
		.pRasterizationState = &rs,
		.pMultisampleState = &ms,
		.pDepthStencilState = &ds,
		.pColorBlendState = &cb,
		.pDynamicState = &dsci,
		.layout = playout,
		.renderPass = rps[0],
		.subpass = 0,
		.basePipelineIndex = -1,
	};

	CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gp, NULL,
					&pipes[i]));
}

static void make_rps(void)
{
	for (int i = 0; i < 8; i++) {
		VkAttachmentDescription atts[2] = {
			{
				.format = COLOR_FORMAT,
				.samples = VK_SAMPLE_COUNT_1_BIT,
				.loadOp = (i & 1) ? VK_ATTACHMENT_LOAD_OP_CLEAR :
						    VK_ATTACHMENT_LOAD_OP_LOAD,
				.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
				.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
				.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
				.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			}, {
				.format = ds_format,
				.samples = VK_SAMPLE_COUNT_1_BIT,
				.loadOp = (i & 2) ? VK_ATTACHMENT_LOAD_OP_CLEAR :
						    VK_ATTACHMENT_LOAD_OP_LOAD,
				.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
				.stencilLoadOp = (i & 4) ? VK_ATTACHMENT_LOAD_OP_CLEAR :
							  VK_ATTACHMENT_LOAD_OP_LOAD,
				.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE,
				.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
				.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
			},
		};
		VkAttachmentReference refs[2] = {
			{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
			{ 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL },
		};
		VkSubpassDescription sub = {
			.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
			.colorAttachmentCount = 1,
			.pColorAttachments = &refs[0],
			.pDepthStencilAttachment = &refs[1],
		};
		const VkPipelineStageFlags stages =
			VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
			VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
			VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		const VkAccessFlags access =
			VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
			VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
			VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
			VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		VkSubpassDependency deps[2] = {
			{
				.srcSubpass = VK_SUBPASS_EXTERNAL,
				.dstSubpass = 0,
				.srcStageMask = stages,
				.dstStageMask = stages,
				.srcAccessMask = access,
				.dstAccessMask = access,
			}, {
				.srcSubpass = 0,
				.dstSubpass = VK_SUBPASS_EXTERNAL,
				.srcStageMask = stages,
				.dstStageMask = stages,
				.srcAccessMask = access,
				.dstAccessMask = access,
			},
		};
		VkRenderPassCreateInfo ci = {
			.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
			.attachmentCount = 2,
			.pAttachments = atts,
			.subpassCount = 1,
			.pSubpasses = &sub,
			.dependencyCount = 2,
			.pDependencies = deps,
		};

		CHECK(vkCreateRenderPass(dev, &ci, NULL, &rps[i]));
	}
}

static void gen_pool(void)
{
	static const uint8_t masks[] = { 0xff, 0x0f, 0x55, 0x01, 0x00 };

	for (int i = 0; i < POOL; i++) {
		struct st *s = &sts[i];
		uint32_t r = rnd(100);

		s->shader = r < 50 ? SH_FLAT : r < 65 ? SH_DISCARD :
			    r < 80 ? SH_DEPTH_ANY : r < 90 ? SH_DEPTH_LESS :
			    SH_DEPTH_GREATER;
		s->depth_test = rnd(100) < 85;
		s->depth_write = rnd(100) < 65;
		s->depth_op = rnd(8);
		s->stencil_test = rnd(100) < 75;
		s->fail_op = rnd(8);
		s->pass_op = rnd(8);
		s->depth_fail_op = rnd(8);
		s->sfunc = rnd(8);
		s->smask = masks[rnd(5)];
		s->wmask = masks[rnd(5)];
		s->sref = rnd(256);
	}
}

static struct rect rnd_rect(uint32_t w, uint32_t h, int full_ok)
{
	struct rect r;

	if (full_ok && rnd(2) == 0) {
		r.x = 0;
		r.y = 0;
		r.w = w;
		r.h = h;
		return r;
	}
	uint32_t x0 = rnd(w), y0 = rnd(h);

	r.x = x0;
	r.y = y0;
	r.w = 1 + rnd(w - x0);
	r.h = 1 + rnd(h - y0);
	return r;
}

/* The spec leaves clipping to the application: draws are not limited to the
 * render area and clear rects must lie inside it.  Keep every rect within the
 * area that is current when the step runs. */
static struct rect inside(const struct rect *r, const struct rect *area)
{
	int64_t x0 = r->x > area->x ? r->x : area->x;
	int64_t y0 = r->y > area->y ? r->y : area->y;
	int64_t x1 = (int64_t)r->x + r->w, y1 = (int64_t)r->y + r->h;
	int64_t ax1 = (int64_t)area->x + area->w, ay1 = (int64_t)area->y + area->h;
	struct rect out;

	if (x1 > ax1) x1 = ax1;
	if (y1 > ay1) y1 = ay1;
	out.x = x0;
	out.y = y0;
	out.w = x1 > x0 ? (uint32_t)(x1 - x0) : 0;
	out.h = y1 > y0 ? (uint32_t)(y1 - y0) : 0;
	return out;
}

static VkClearValue rnd_ds_clear(void)
{
	return (VkClearValue) { .depthStencil = { (float)rnd(ZK + 1) / ZK, rnd(256) } };
}

static VkClearValue rnd_color_clear(void)
{
	return (VkClearValue) { .color.float32 = { (float)rnd(256) / 255.0f, 0.0f, 0.0f, 1.0f } };
}

static void gen_script(struct script *c)
{
	static const uint32_t sizes[][2] = {
		{ 65, 7 }, { 173, 127 }, { 256, 256 }, { 321, 201 },
		{ 48, 48 }, { 127, 321 }, { 800, 450 }, { 64, 64 },
	};
	const uint32_t *sz = sizes[rnd(8)];

	struct rect area = { 0, 0, sz[0], sz[1] };

	c->w = sz[0];
	c->h = sz[1];
	int force_rp = 0;

	c->nsteps = 6 + (int)rnd(MAX_STEPS - 5);
	for (int i = 0; i < c->nsteps; i++) {
		struct step *s = &c->steps[i];
		uint32_t k = rnd(100);

		memset(s, 0, sizeof(*s));
		if (force_rp)
			k = 99;
		force_rp = 0;
		if (k < 70) {
			uint32_t zk = rnd(ZK + 1);

			s->kind = STEP_DRAW;
			s->pipe = rnd(POOL);
			s->pc.id = (float)rnd(256);
			s->pc.z = (float)zk / ZK;
			switch (sts[s->pipe].shader) {
			case SH_DEPTH_LESS:
				s->pc.fz = (float)rnd(zk + 1) / ZK;
				break;
			case SH_DEPTH_GREATER:
				s->pc.fz = zk < ZK ?
					   (float)(zk + 1 + rnd(ZK - zk)) / ZK : 1.0f;
				break;
			default:
				s->pc.fz = (float)rnd(ZK + 1) / ZK;
				break;
			}
			struct rect r = rnd_rect(c->w, c->h, 1);

			s->scissor = inside(&r, &area);
		} else if (k < 82) {
			s->kind = STEP_CLEAR;
			s->aspects = rnd(7) + 1;
			struct rect r = rnd_rect(c->w, c->h, 1);

			s->scissor = inside(&r, &area);
			s->cv_color = rnd_color_clear().color;
			s->cv_ds = rnd_ds_clear().depthStencil;
		} else if (xfer_mode && k < 99 && i + 1 < c->nsteps) {
			/* whole-image write outside a render pass; a render pass follows */
			s->kind = STEP_XFER;
			s->rp = k < 90 ? XFER_CLEAR : XFER_COPY;
			s->aspects = (rnd(2) ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) |
				     (rnd(2) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
			if (s->aspects == 0)
				s->aspects = VK_IMAGE_ASPECT_DEPTH_BIT |
					     VK_IMAGE_ASPECT_STENCIL_BIT;
			s->cv_ds = rnd_ds_clear().depthStencil;
			force_rp = 1;
		} else {
			s->kind = STEP_RP;
			s->rp = rnd(8);
			s->area = rnd_rect(c->w, c->h, 1);
			s->scissor = s->area;
			area = s->area;
			s->clears[0] = rnd_color_clear();
			s->clears[1] = rnd_ds_clear();
		}
	}
}

static void barrier(VkImage image, VkImageAspectFlags aspects,
		    VkImageLayout old_layout, VkImageLayout new_layout,
		    VkPipelineStageFlags src_stage, VkAccessFlags src_access,
		    VkPipelineStageFlags dst_stage, VkAccessFlags dst_access)
{
	VkImageMemoryBarrier b = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.srcAccessMask = src_access,
		.dstAccessMask = dst_access,
		.oldLayout = old_layout,
		.newLayout = new_layout,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = image,
		.subresourceRange = { aspects, 0, 1, 0, 1 },
	};

	vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &b);
}

static void rp_begin(VkRenderPass rp, const struct rect *area,
		     const VkClearValue clears[2])
{
	VkRenderPassBeginInfo b = {
		.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		.renderPass = rp,
		.framebuffer = fb,
		.renderArea = { { area->x, area->y }, { area->w, area->h } },
		.clearValueCount = 2,
		.pClearValues = clears,
	};

	vkCmdBeginRenderPass(cmd, &b, VK_SUBPASS_CONTENTS_INLINE);
}

/* Each copy step gets its own staging region: depth texels (4 B) first, then
 * stencil bytes (1 B).  Recording fills it, execution reads it later, so two
 * steps must not share one. */
#define STAGE_REGION ((VkDeviceSize)800 * 450 * 5)

static void fill_stage(void *map, const struct script *c, const struct step *s)
{
	const size_t npix = (size_t)c->w * c->h;
	float *dep = map;
	uint8_t *stn = (uint8_t *)map + npix * 4;

	for (size_t i = 0; i < npix; i++)
		dep[i] = s->cv_ds.depth;
	memset(stn, s->cv_ds.stencil, npix);
}

static void record_script(const struct script *c, VkImage color, VkImage depth,
			  VkBuffer readback, VkBuffer stage, void *stage_map)
{
	const VkPipelineStageFlags att_stages =
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
		VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
		VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
	const VkAccessFlags att_access =
		VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
		VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	VkCommandBufferBeginInfo cbb = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
	};
	VkClearValue first[2] = {
		{ .color.float32 = { 1.0f, 1.0f, 1.0f, 1.0f } },
		{ .depthStencil = { 1.0f, 0 } },
	};
	VkViewport vp = {
		0, 0, (float)c->w, (float)c->h, 0, 1,
	};

	CHECK(vkResetCommandBuffer(cmd, 0));
	CHECK(vkBeginCommandBuffer(cmd, &cbb));

	barrier(color, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, att_stages, att_access);
	barrier(depth, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
		VK_IMAGE_LAYOUT_UNDEFINED,
		VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
		VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, att_stages, att_access);

	rp_begin(rps[7], &(struct rect) { 0, 0, c->w, c->h }, first);
	vkCmdSetViewport(cmd, 0, 1, &vp);

	int in_rp = 1;

	for (int i = 0; i < c->nsteps; i++) {
		const struct step *s = &c->steps[i];

		if ((s->kind == STEP_DRAW || s->kind == STEP_CLEAR) &&
		    (s->scissor.w == 0 || s->scissor.h == 0))
			continue;
		if (s->kind == STEP_DRAW) {
			VkRect2D sc = {
				{ s->scissor.x, s->scissor.y },
				{ s->scissor.w, s->scissor.h },
			};

			vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
					  pipes[s->pipe]);
			vkCmdSetScissor(cmd, 0, 1, &sc);
			vkCmdPushConstants(cmd, playout,
					   VK_SHADER_STAGE_VERTEX_BIT |
					   VK_SHADER_STAGE_FRAGMENT_BIT,
					   0, sizeof(s->pc), &s->pc);
			vkCmdDraw(cmd, 3, 1, 0, 0);
		} else if (s->kind == STEP_CLEAR) {
			VkClearAttachment atts[2];
			uint32_t natts = 0;

			if (s->aspects & VK_IMAGE_ASPECT_COLOR_BIT) {
				atts[natts++] = (VkClearAttachment) {
					.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
					.clearValue.color = s->cv_color,
				};
			}
			if (s->aspects & (VK_IMAGE_ASPECT_DEPTH_BIT |
					  VK_IMAGE_ASPECT_STENCIL_BIT)) {
				atts[natts++] = (VkClearAttachment) {
					.aspectMask = s->aspects & (VK_IMAGE_ASPECT_DEPTH_BIT |
								    VK_IMAGE_ASPECT_STENCIL_BIT),
					.clearValue.depthStencil = s->cv_ds,
				};
			}
			VkClearRect cr = {
				.rect = { { s->scissor.x, s->scissor.y },
					  { s->scissor.w, s->scissor.h } },
				.baseArrayLayer = 0,
				.layerCount = 1,
			};

			vkCmdClearAttachments(cmd, natts, atts, 1, &cr);
		} else if (s->kind == STEP_RP) {
			if (in_rp)
				vkCmdEndRenderPass(cmd);
			in_rp = 1;
			rp_begin(rps[s->rp], &s->area, s->clears);
			vkCmdSetViewport(cmd, 0, 1, &vp);
		} else {
			VkImageSubresourceRange range = { s->aspects, 0, 1, 0, 1 };
			VkImageMemoryBarrier to_dst = {
				.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
				.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
				.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
				.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
				.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
				.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
				.image = depth,
				.subresourceRange = range,
			};
			VkImageMemoryBarrier to_att = to_dst;
			VkClearDepthStencilValue value = s->cv_ds;

			to_att.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			to_att.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
					       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			to_att.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			to_att.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

			vkCmdEndRenderPass(cmd);
			in_rp = 0;
			vkCmdPipelineBarrier(cmd,
					     VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
					     VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
					     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
					     1, &to_dst);
			if (s->rp == XFER_CLEAR) {
				vkCmdClearDepthStencilImage(cmd, depth,
							    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
							    &value, 1, &range);
			} else {
				VkBufferImageCopy regions[2];
				uint32_t n = 0;
				const VkDeviceSize depth_off = STAGE_REGION * i;
				const VkDeviceSize stencil_off =
					depth_off + (VkDeviceSize)c->w * c->h * 4;

				fill_stage((char *)stage_map + depth_off, c, s);
				if (s->aspects & VK_IMAGE_ASPECT_DEPTH_BIT) {
					regions[n++] = (VkBufferImageCopy) {
						.bufferOffset = depth_off,
						.bufferRowLength = c->w,
						.bufferImageHeight = c->h,
						.imageSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 },
						.imageExtent = { c->w, c->h, 1 },
					};
				}
				if (s->aspects & VK_IMAGE_ASPECT_STENCIL_BIT) {
					regions[n++] = (VkBufferImageCopy) {
						.bufferOffset = stencil_off,
						.bufferRowLength = c->w,
						.bufferImageHeight = c->h,
						.imageSubresource = { VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1 },
						.imageExtent = { c->w, c->h, 1 },
					};
				}
				vkCmdCopyBufferToImage(cmd, stage, depth,
						       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
						       n, regions);
			}
			vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
					     VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
					     VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
					     0, 0, NULL, 0, NULL, 1, &to_att);
		}
	}
	if (in_rp)
		vkCmdEndRenderPass(cmd);

	/* order every earlier write, copy-engine ones included, before the readback */
	VkMemoryBarrier all_writes = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
		.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT,
	};

	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			     VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &all_writes,
			     0, NULL, 0, NULL);

	barrier(color, VK_IMAGE_ASPECT_COLOR_BIT,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
		VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
	barrier(depth, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
		VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
		VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
		VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);

	const VkDeviceSize plane = (VkDeviceSize)c->w * c->h * 4;
	VkBufferImageCopy regions[3] = {
		{
			.bufferOffset = 0,
			.bufferRowLength = c->w,
			.bufferImageHeight = c->h,
			.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
			.imageExtent = { c->w, c->h, 1 },
		}, {
			.bufferOffset = plane,
			.bufferRowLength = c->w,
			.bufferImageHeight = c->h,
			.imageSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 },
			.imageExtent = { c->w, c->h, 1 },
		}, {
			.bufferOffset = 2 * plane,
			.bufferRowLength = c->w,
			.bufferImageHeight = c->h,
			.imageSubresource = { VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1 },
			.imageExtent = { c->w, c->h, 1 },
		},
	};

	vkCmdCopyImageToBuffer(cmd, color,
			       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback,
			       1, &regions[0]);
	vkCmdCopyImageToBuffer(cmd, depth,
			       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback,
			       1, &regions[1]);
	vkCmdCopyImageToBuffer(cmd, depth,
			       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback,
			       1, &regions[2]);
	CHECK(vkEndCommandBuffer(cmd));
}

/* Both depth formats copy the stencil aspect as S8_UINT, one byte per
 * texel (verified on this driver with vk_s8copy); D24_UNORM_X8 copies leave
 * the fourth byte of every depth texel undefined, which hash_depth skips. */
static uint8_t stencil_at(const unsigned char *rb, size_t npix, size_t i)
{
	return rb[npix * 8 + i];
}

static uint64_t hash_stencil(const unsigned char *rb, size_t npix)
{
	uint64_t hash = 1469598103934665603ull;

	for (size_t i = 0; i < npix; i++) {
		hash ^= stencil_at(rb, npix, i);
		hash *= 1099511628211ull;
	}
	return hash;
}

static uint64_t hash_depth(const unsigned char *data, size_t npix, int d24)
{
	uint64_t hash = 1469598103934665603ull;

	for (size_t i = 0; i < npix; i++) {
		for (int b = 0; b < (d24 ? 3 : 4); b++) {
			hash ^= data[i * 4 + b];
			hash *= 1099511628211ull;
		}
	}
	return hash;
}

static uint64_t hash_bytes(const void *data, size_t len)
{
	const unsigned char *p = data;
	uint64_t hash = 1469598103934665603ull;

	for (size_t i = 0; i < len; i++) {
		hash ^= p[i];
		hash *= 1099511628211ull;
	}
	return hash;
}

/* ---- CPU model ---------------------------------------------------------- */

static int cmp_i(uint32_t op, uint32_t a, uint32_t b)
{
	switch (op) {
	case VK_COMPARE_OP_NEVER: return 0;
	case VK_COMPARE_OP_LESS: return a < b;
	case VK_COMPARE_OP_EQUAL: return a == b;
	case VK_COMPARE_OP_LESS_OR_EQUAL: return a <= b;
	case VK_COMPARE_OP_GREATER: return a > b;
	case VK_COMPARE_OP_NOT_EQUAL: return a != b;
	case VK_COMPARE_OP_GREATER_OR_EQUAL: return a >= b;
	default: return 1;
	}
}

static int cmp_f(uint32_t op, float a, float b)
{
	switch (op) {
	case VK_COMPARE_OP_NEVER: return 0;
	case VK_COMPARE_OP_LESS: return a < b;
	case VK_COMPARE_OP_EQUAL: return a == b;
	case VK_COMPARE_OP_LESS_OR_EQUAL: return a <= b;
	case VK_COMPARE_OP_GREATER: return a > b;
	case VK_COMPARE_OP_NOT_EQUAL: return a != b;
	case VK_COMPARE_OP_GREATER_OR_EQUAL: return a >= b;
	default: return 1;
	}
}

static uint8_t stencil_op(uint32_t op, uint8_t s, uint8_t ref)
{
	switch (op) {
	case VK_STENCIL_OP_ZERO: return 0;
	case VK_STENCIL_OP_REPLACE: return ref;
	case VK_STENCIL_OP_INCREMENT_AND_CLAMP: return s < 255 ? s + 1 : 255;
	case VK_STENCIL_OP_DECREMENT_AND_CLAMP: return s > 0 ? s - 1 : 0;
	case VK_STENCIL_OP_INVERT: return (uint8_t)~s;
	case VK_STENCIL_OP_INCREMENT_AND_WRAP: return (uint8_t)(s + 1);
	case VK_STENCIL_OP_DECREMENT_AND_WRAP: return (uint8_t)(s - 1);
	default: return s;
	}
}

/* B8G8R8A8_UNORM memory order; every channel used here is exactly representable */
static void set_color(uint8_t *px, const float rgba[4])
{
	px[0] = (uint8_t)lroundf(rgba[2] * 255.0f);
	px[1] = (uint8_t)lroundf(rgba[1] * 255.0f);
	px[2] = (uint8_t)lroundf(rgba[0] * 255.0f);
	px[3] = (uint8_t)lroundf(rgba[3] * 255.0f);
}

static void clip(const struct rect *r, const struct rect *area, uint32_t w,
		 uint32_t h, int32_t *x0, int32_t *y0, int32_t *x1, int32_t *y1)
{
	int64_t ax0 = r->x > area->x ? r->x : area->x;
	int64_t ay0 = r->y > area->y ? r->y : area->y;
	int64_t ax1 = (int64_t)r->x + r->w, ay1 = (int64_t)r->y + r->h;
	int64_t bx1 = (int64_t)area->x + area->w, by1 = (int64_t)area->y + area->h;

	if (ax1 > bx1) ax1 = bx1;
	if (ay1 > by1) ay1 = by1;
	*x0 = ax0 < 0 ? 0 : ax0;
	*y0 = ay0 < 0 ? 0 : ay0;
	*x1 = ax1 > w ? w : ax1;
	*y1 = ay1 > h ? h : ay1;
}

static const char *op_names[8] = {
	"NEVER", "LESS", "EQUAL", "LEQUAL", "GREATER", "NOTEQUAL", "GEQUAL", "ALWAYS",
};
static const char *st_names[8] = {
	"KEEP", "ZERO", "REPLACE", "INCR", "DECR", "INVERT", "INCR_WRAP", "DECR_WRAP",
};

static void trace_draw(const struct script *c, int si, int x, int y, uint8_t sv,
		       float dv, const struct st *p, const PC *pc, const char *what,
		       int spass, int dpass, int written)
{
	if (!trace_on || x != trace_x || y != trace_y)
		return;
	printf("  step %d %s id=%u z=%.6f fz=%.6f: before s=%u d=%.6f; depth[%s test=%d write=%d %s] "
	       "stencil[test=%d %s ref=%u&%u -> %s; fail=%s pass=%s dfail=%s wmask=%u] -> %s\n",
	       si, what, (unsigned)pc->id, pc->z, pc->fz, sv, dv,
	       p->shader == SH_FLAT ? "interp" : "fz", p->depth_test, p->depth_write,
	       op_names[p->depth_op], p->stencil_test, op_names[p->sfunc], p->sref, p->smask,
	       spass < 0 ? "-" : (spass ? "pass" : "FAIL"), st_names[p->fail_op],
	       st_names[p->pass_op], st_names[p->depth_fail_op], p->wmask,
	       p->shader == SH_DISCARD && (3 * x + 5 * y + (unsigned)pc->id) % 4 == 0 ?
	       "discard" : dpass ? (written ? "depth pass, written" : "depth pass") : "depth FAIL");
}

/* Returns 0 when every comparison in the case was exact, -1 when a depth
 * comparison depended on an ulp of interpolation. */
static int model_script(const struct script *c, uint8_t *col, float *dep,
			uint8_t *dep_exact, uint8_t *stn)
{
	const size_t npix = (size_t)c->w * c->h;
	struct rect area = { 0, 0, c->w, c->h };

	for (size_t i = 0; i < npix; i++) {
		col[i * 4 + 0] = col[i * 4 + 1] = col[i * 4 + 2] = 255;
		col[i * 4 + 3] = 255;
		dep[i] = 1.0f;
		dep_exact[i] = 1;
		stn[i] = 0;
	}

	for (int si = 0; si < c->nsteps; si++) {
		const struct step *s = &c->steps[si];
		int32_t x0, y0, x1, y1;

		if (s->kind == STEP_XFER) {
			if (trace_on)
				printf("  step %d %s: aspects=0x%x depth=%.6f stencil=%u\n", si,
				       s->rp == XFER_CLEAR ? "clear image" : "copy buffer->image",
				       s->aspects, s->cv_ds.depth, s->cv_ds.stencil);
			for (size_t i = 0; i < npix; i++) {
				if (s->aspects & VK_IMAGE_ASPECT_DEPTH_BIT) {
					dep[i] = s->cv_ds.depth;
					dep_exact[i] = 1;
				}
				if (s->aspects & VK_IMAGE_ASPECT_STENCIL_BIT)
					stn[i] = s->cv_ds.stencil;
			}
			continue;
		}

		if (s->kind == STEP_RP) {
			area = s->area;
			clip(&s->area, &s->area, c->w, c->h, &x0, &y0, &x1, &y1);
			for (int32_t y = y0; y < y1; y++) {
				for (int32_t x = x0; x < x1; x++) {
					size_t i = (size_t)y * c->w + x;

					if (s->rp & 1)
						set_color(&col[i * 4], s->clears[0].color.float32);
					if (s->rp & 2) {
						dep[i] = s->clears[1].depthStencil.depth;
						dep_exact[i] = 1;
					}
					if (s->rp & 4)
						stn[i] = s->clears[1].depthStencil.stencil;
					if (trace_on && x == trace_x && y == trace_y)
						printf("  step %d RP begin: area=(%d,%d %ux%u) load color=%s depth=%s stencil=%s -> s=%u d=%.6f color=%u\n",
						       si, s->area.x, s->area.y, s->area.w, s->area.h,
						       s->rp & 1 ? "CLEAR" : "load", s->rp & 2 ? "CLEAR" : "load",
						       s->rp & 4 ? "CLEAR" : "load", stn[i], dep[i],
						       (s->rp & 1) ? (unsigned)lroundf(s->clears[0].color.float32[0] * 255.0f) : 0u);
				}
			}
			continue;
		}

		clip(&s->scissor, &area, c->w, c->h, &x0, &y0, &x1, &y1);
		if (x0 >= x1 || y0 >= y1)
			continue;

		if (s->kind == STEP_CLEAR) {
			for (int32_t y = y0; y < y1; y++) {
				for (int32_t x = x0; x < x1; x++) {
					size_t i = (size_t)y * c->w + x;

					if (s->aspects & VK_IMAGE_ASPECT_COLOR_BIT)
						set_color(&col[i * 4], s->cv_color.float32);
					if (s->aspects & VK_IMAGE_ASPECT_DEPTH_BIT) {
						dep[i] = s->cv_ds.depth;
						dep_exact[i] = 1;
					}
					if (s->aspects & VK_IMAGE_ASPECT_STENCIL_BIT)
						stn[i] = s->cv_ds.stencil;
					if (trace_on && x == trace_x && y == trace_y)
						printf("  step %d clear: aspects=0x%x -> s=%u d=%.6f\n", si,
						       s->aspects, stn[i], dep[i]);
				}
			}
			continue;
		}

		const struct st *p = &sts[s->pipe];
		const int interp = p->shader == SH_FLAT || p->shader == SH_DISCARD;
		const float frag_z = interp ? s->pc.z : s->pc.fz;
		const uint8_t id = (uint8_t)s->pc.id;

		for (int32_t y = y0; y < y1; y++) {
			for (int32_t x = x0; x < x1; x++) {
				size_t i = (size_t)y * c->w + x;
				uint8_t sv = stn[i];

				if (trace_on && x == trace_x && y == trace_y) {
					trace_draw(c, si, x, y, sv, dep[i], p, &s->pc,
						   "draw  ", -1, 0, 0);
					if (!(p->shader == SH_DISCARD &&
					      (3 * x + 5 *y + id) % 4 == 0) &&
					    !(p->stencil_test &&
					      !cmp_i(p->sfunc, p->sref & p->smask, sv & p->smask)))
						trace_draw(c, si, x, y, sv, dep[i], p, &s->pc,
							   "depth ", cmp_i(p->sfunc, p->sref & p->smask,
									    sv & p->smask) ? 1 : 0,
							   !p->depth_test || p->depth_op == VK_COMPARE_OP_ALWAYS ||
							   p->depth_op == VK_COMPARE_OP_NEVER ?
							   (!p->depth_test || p->depth_op != VK_COMPARE_OP_NEVER) :
							   (frag_z == dep[i] ? 0 :
							    cmp_f(p->depth_op, frag_z, dep[i])),
							   p->depth_write && p->depth_test);
				}
				if (p->shader == SH_DISCARD &&
				    (3 * x + 5 * y + id) % 4 == 0)
					continue;

				if (p->stencil_test &&
				    !cmp_i(p->sfunc, p->sref & p->smask, sv & p->smask)) {
					stn[i] = (sv & ~p->wmask) |
						 (stencil_op(p->fail_op, sv, p->sref) & p->wmask);
					continue;
				}

				int dpass;
				int ambiguous = 0;

				/* with the test disabled the compare op is irrelevant */
				if (!p->depth_test || p->depth_op == VK_COMPARE_OP_ALWAYS ||
				    p->depth_op == VK_COMPARE_OP_NEVER) {
					dpass = !p->depth_test || p->depth_op != VK_COMPARE_OP_NEVER;
				} else if (interp || !dep_exact[i]) {
					/* at least one side may be an ulp off */
					if (frag_z == dep[i]) {
						ambiguous = 1;
						dpass = 0;
					} else {
						dpass = cmp_f(p->depth_op, frag_z, dep[i]);
					}
				} else {
					dpass = cmp_f(p->depth_op, frag_z, dep[i]);
				}
				if (ambiguous)
					return -1;

				if (dpass) {
					/* Vulkan: no depth writes while the depth test is disabled */
					if (p->depth_write && p->depth_test) {
						dep[i] = frag_z;
						dep_exact[i] = !interp;
					}
					if (p->stencil_test)
						stn[i] = (sv & ~p->wmask) |
							 (stencil_op(p->pass_op, sv, p->sref) & p->wmask);
					col[i * 4 + 0] = 0;
					col[i * 4 + 1] = 0;
					col[i * 4 + 2] = id;
					col[i * 4 + 3] = 255;
				} else if (p->stencil_test) {
					stn[i] = (sv & ~p->wmask) |
						 (stencil_op(p->depth_fail_op, sv, p->sref) & p->wmask);
				}
			}
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	int argi = 1;

	if (argi < argc && !strcmp(argv[argi], "-c")) {
		check_mode = 1;
		argi++;
	}
	int cases = argi < argc ? atoi(argv[argi]) : 300;
	uint64_t seed = argi + 1 < argc ? strtoull(argv[argi + 1], NULL, 0) : 1;
	const char *fmt_env = getenv("ZC_DEPTH_FORMAT");

	const char *xfer_env = getenv("ZC_XFER");

	xfer_mode = xfer_env != NULL && strcmp(xfer_env, "0") != 0;
	const char *trace_env = getenv("ZC_TRACE");

	if (trace_env)
		if (sscanf(trace_env, "%d,%d", &trace_x, &trace_y) != 2)
			trace_x = trace_y = -1;
	trace_case = getenv("ZC_TRACE_CASE") ? atoi(getenv("ZC_TRACE_CASE")) : -1;

	/* -c defaults to D32 model-checked; ZC_DEPTH_FORMAT=D24 selects the
	 * D24_S8 model check instead (color+stencil against the CPU model,
	 * depth covered by the on/off hash comparison in run.sh - the
	 * model's float depths cannot be compared bit-exactly against
	 * interpolated hardware depths in either format). */
	ds_format = (fmt_env && !strcmp(fmt_env, "D24")) ? VK_FORMAT_D24_UNORM_S8_UINT :
		    (check_mode || (fmt_env && !strcmp(fmt_env, "D32"))) ?
		    VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D24_UNORM_S8_UINT;

	VkApplicationInfo app = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = "vk_stencil_zcull",
		.apiVersion = VK_API_VERSION_1_0,
	};
	VkInstanceCreateInfo ici = {
		.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pApplicationInfo = &app,
	};
	VkInstance inst;

	CHECK(vkCreateInstance(&ici, NULL, &inst));

	uint32_t pcount = 0;

	CHECK(vkEnumeratePhysicalDevices(inst, &pcount, NULL));
	if (pcount == 0) {
		fprintf(stderr, "no Vulkan device\n");
		return 1;
	}
	VkPhysicalDevice *pdevs = malloc(pcount * sizeof(*pdevs));

	CHECK(vkEnumeratePhysicalDevices(inst, &pcount, pdevs));
	pdev = pdevs[0];
	free(pdevs);

	VkPhysicalDeviceProperties props;
	VkFormatProperties fprops;

	vkGetPhysicalDeviceProperties(pdev, &props);
	vkGetPhysicalDeviceFormatProperties(pdev, ds_format, &fprops);
	printf("device: %s  depth format: %s  mode: %s%s  cases: %d  seed: %llu\n",
	       props.deviceName, ds_format == VK_FORMAT_D32_SFLOAT_S8_UINT ?
	       "D32_SFLOAT_S8_UINT" : "D24_UNORM_S8_UINT",
	       check_mode ? "model check" : "hash", xfer_mode ? " + transfer writes" : "", cases,
	       (unsigned long long)seed);
	if (!(fprops.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
		fprintf(stderr, "depth format not supported as attachment (0x%x)\n",
			fprops.optimalTilingFeatures);
		return 1;
	}

	uint32_t qfamily = 0, qcount = 0;

	vkGetPhysicalDeviceQueueFamilyProperties(pdev, &qcount, NULL);
	VkQueueFamilyProperties *qprops = malloc(qcount * sizeof(*qprops));

	vkGetPhysicalDeviceQueueFamilyProperties(pdev, &qcount, qprops);
	for (uint32_t i = 0; i < qcount; i++) {
		if (qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
			qfamily = i;
			break;
		}
	}
	free(qprops);

	float prio = 1.0f;
	VkDeviceQueueCreateInfo qci = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = qfamily,
		.queueCount = 1,
		.pQueuePriorities = &prio,
	};
	VkDeviceCreateInfo dci = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.queueCreateInfoCount = 1,
		.pQueueCreateInfos = &qci,
	};

	CHECK(vkCreateDevice(pdev, &dci, NULL, &dev));
	vkGetDeviceQueue(dev, qfamily, 0, &queue);

	const unsigned char *spv[SH_COUNT] = {
		szc_flat_spv, szc_depth_any_spv, szc_depth_less_spv,
		szc_depth_greater_spv, szc_discard_spv,
	};
	const unsigned int spv_len[SH_COUNT] = {
		szc_flat_spv_len, szc_depth_any_spv_len,
		szc_depth_less_spv_len, szc_depth_greater_spv_len,
		szc_discard_spv_len,
	};
	VkShaderModuleCreateInfo sci = {
		.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		.codeSize = szc_vert_spv_len,
		.pCode = (const uint32_t *)szc_vert_spv,
	};

	CHECK(vkCreateShaderModule(dev, &sci, NULL, &vmod));
	for (int i = 0; i < SH_COUNT; i++) {
		sci.codeSize = spv_len[i];
		sci.pCode = (const uint32_t *)spv[i];
		CHECK(vkCreateShaderModule(dev, &sci, NULL, &fmods[i]));
	}

	VkPushConstantRange pcr = {
		.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
		.offset = 0,
		.size = sizeof(PC),
	};
	VkPipelineLayoutCreateInfo plci = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.pushConstantRangeCount = 1,
		.pPushConstantRanges = &pcr,
	};

	CHECK(vkCreatePipelineLayout(dev, &plci, NULL, &playout));
	make_rps();

	VkCommandPoolCreateInfo pci = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		.queueFamilyIndex = qfamily,
	};

	CHECK(vkCreateCommandPool(dev, &pci, NULL, &cpool));
	VkCommandBufferAllocateInfo cai = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = cpool,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 1,
	};

	CHECK(vkAllocateCommandBuffers(dev, &cai, &cmd));
	VkFenceCreateInfo fci = {
		.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
	};

	CHECK(vkCreateFence(dev, &fci, NULL, &fence));

	VkBufferCreateInfo rbci = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = (VkDeviceSize)800 * 450 * 4 * 3,
		.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
	};
	VkBuffer readback;
	VkDeviceMemory readback_mem;
	VkMemoryRequirements rreq;
	void *readback_map;

	CHECK(vkCreateBuffer(dev, &rbci, NULL, &readback));
	vkGetBufferMemoryRequirements(dev, readback, &rreq);
	VkMemoryAllocateInfo rmai = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = rreq.size,
		.memoryTypeIndex = mem_type(rreq.memoryTypeBits,
					    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
					    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
	};
	CHECK(vkAllocateMemory(dev, &rmai, NULL, &readback_mem));
	CHECK(vkBindBufferMemory(dev, readback, readback_mem, 0));
	CHECK(vkMapMemory(dev, readback_mem, 0, VK_WHOLE_SIZE, 0, &readback_map));

	VkBuffer stage;
	VkDeviceMemory stage_mem;
	void *stage_map;

	if (xfer_mode) {
		VkBufferCreateInfo sci = {
			.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
			.size = STAGE_REGION * MAX_STEPS,
			.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
			.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		};
		VkMemoryRequirements sreq;

		CHECK(vkCreateBuffer(dev, &sci, NULL, &stage));
		vkGetBufferMemoryRequirements(dev, stage, &sreq);
		VkMemoryAllocateInfo smai = {
			.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
			.allocationSize = sreq.size,
			.memoryTypeIndex = mem_type(sreq.memoryTypeBits,
						    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
						    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
		};
		CHECK(vkAllocateMemory(dev, &smai, NULL, &stage_mem));
		CHECK(vkBindBufferMemory(dev, stage, stage_mem, 0));
		CHECK(vkMapMemory(dev, stage_mem, 0, VK_WHOLE_SIZE, 0, &stage_map));
	}

	rng = seed ? seed : 1;
	for (int i = 0; i < 8; i++)
		rnd(2);
	gen_pool();
	for (int i = 0; i < POOL; i++)
		make_pipe(i);
	printf("pipelines: %d\n", POOL);

	uint8_t *mcol = malloc(800 * 450 * 4);
	uint8_t *mstn = malloc(800 * 450);
	float *mdep = malloc(800 * 450 * sizeof(float));
	uint8_t *mdex = malloc(800 * 450);
	int ok = 0, skipped = 0, bad = 0;

	/* ZC_STOP=<n>: keep only steps 0..n of every script (debugging aid) */
	const int stop = getenv("ZC_STOP") ? atoi(getenv("ZC_STOP")) : -1;

	for (int ci = 0; ci < cases; ci++) {
		struct script c;

		gen_script(&c);
		if (stop >= 0 && stop < c.nsteps)
			c.nsteps = stop + 1;

		VkImage color, depth;
		VkDeviceMemory cmem, dmem;
		VkImageView cview, dview;

		make_image(COLOR_FORMAT, c.w, c.h,
			   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
			   VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
			   &color, &cmem, &cview);
		make_image(ds_format, c.w, c.h,
			   VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
			   VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
			   (xfer_mode ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0),
			   VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
			   &depth, &dmem, &dview);

		VkImageView views[2] = { cview, dview };
		VkFramebufferCreateInfo fbci = {
			.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
			.renderPass = rps[0],
			.attachmentCount = 2,
			.pAttachments = views,
			.width = c.w,
			.height = c.h,
			.layers = 1,
		};

		CHECK(vkCreateFramebuffer(dev, &fbci, NULL, &fb));

		record_script(&c, color, depth, readback, stage, stage_map);

		VkSubmitInfo submit = {
			.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
			.commandBufferCount = 1,
			.pCommandBuffers = &cmd,
		};

		CHECK(vkResetFences(dev, 1, &fence));
		CHECK(vkQueueSubmit(queue, 1, &submit, fence));
		CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX));

		const size_t npix = (size_t)c.w * c.h;
		const unsigned char *rb = readback_map;
		uint64_t hc = hash_bytes(rb, npix * 4);
		uint64_t hd = hash_depth(rb + npix * 4, npix,
					 ds_format == VK_FORMAT_D24_UNORM_S8_UINT);
		uint64_t hs = hash_stencil(rb, npix);

		/* ZC_DUMP=<prefix>: raw planes of the traced case, for offline diffing */
		if (getenv("ZC_DUMP") && ci == trace_case) {
			char path[256];

			snprintf(path, sizeof(path), "%s-color.bin", getenv("ZC_DUMP"));
			FILE *f = fopen(path, "wb");

			if (f) { fwrite(rb, 4, npix, f); fclose(f); }
			snprintf(path, sizeof(path), "%s-depth.bin", getenv("ZC_DUMP"));
			f = fopen(path, "wb");
			if (f) { fwrite(rb + npix * 4, 4, npix, f); fclose(f); }
			snprintf(path, sizeof(path), "%s-stencil.bin", getenv("ZC_DUMP"));
			f = fopen(path, "wb");
			if (f) {
				for (size_t i = 0; i < npix; i++)
					fputc(stencil_at(rb, npix, i), f);
				fclose(f);
			}
		}

		printf("case=%d %ux%u steps=%d color=%016llx depth=%016llx stencil=%016llx",
		       ci, c.w, c.h, c.nsteps, (unsigned long long)hc,
		       (unsigned long long)hd, (unsigned long long)hs);

		if (check_mode) {
			trace_on = ci == trace_case;
			if (trace_on)
				printf("script of case %d (%ux%u, %d steps)\n", ci, c.w, c.h, c.nsteps);
			if (model_script(&c, mcol, mdep, mdex, mstn) < 0) {
				skipped++;
				printf(" skipped\n");
			} else {
				size_t ncol = 0, nstn = 0, first = npix;

				for (size_t i = 0; i < npix; i++) {
					int cdiff = memcmp(&rb[i * 4], &mcol[i * 4], 4) != 0;
					int sdiff = stencil_at(rb, npix, i) != mstn[i];

					ncol += cdiff;
					nstn += sdiff;
					if ((cdiff || sdiff) && first == npix)
						first = i;
				}
				if (ncol == 0 && nstn == 0) {
					ok++;
					printf(" model ok\n");
				} else {
					bad++;
					if (trace_on)
						printf("  model final at (%d,%d): color=%u stencil=%u depth=%a | gpu: color=%u stencil=%u depth=%a\n",
						       trace_x, trace_y, mcol[(trace_y * c.w + trace_x) * 4 + 2],
						       mstn[trace_y * c.w + trace_x], mdep[trace_y * c.w + trace_x],
						       rb[(trace_y * c.w + trace_x) * 4 + 2], stencil_at(rb, npix, trace_y * c.w + trace_x),
						       ((const float *)rb)[npix + trace_y * c.w + trace_x]);
					printf(" MODEL MISMATCH color_px=%zu stencil_px=%zu first=(%zu,%zu) "
					       "got rgba=%u,%u,%u,%u stencil=%u depth=%a expected rgba=%u,%u,%u,%u stencil=%u depth=%a\n",
					       ncol, nstn, first % c.w, first / c.w,
					       rb[first * 4 + 2], rb[first * 4 + 1], rb[first * 4 + 0], rb[first * 4 + 3],
					       stencil_at(rb, npix, first), ((const float *)rb)[npix + first],
					       mcol[first * 4 + 2], mcol[first * 4 + 1], mcol[first * 4 + 0], mcol[first * 4 + 3],
					       mstn[first], mdep[first]);
				}
			}
		} else {
			printf("\n");
		}

		CHECK(vkDeviceWaitIdle(dev));
		vkDestroyFramebuffer(dev, fb, NULL);
		vkDestroyImageView(dev, cview, NULL);
		vkDestroyImageView(dev, dview, NULL);
		vkDestroyImage(dev, color, NULL);
		vkDestroyImage(dev, depth, NULL);
		vkFreeMemory(dev, cmem, NULL);
		vkFreeMemory(dev, dmem, NULL);
	}

	if (check_mode)
		printf("summary: cases=%d model_ok=%d mismatch=%d skipped=%d\n",
		       cases, ok, bad, skipped);
	fflush(stdout);
	return check_mode ? (bad ? 2 : 0) : 0;
}
