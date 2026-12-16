/* vk_s8copy.c — upload the depth and the stencil aspect of a depth-stencil
 * image from a staging buffer, read both back, and print what arrived.
 *
 *   vk_s8copy [D24|D32] [stencil] [+label]
 *
 * With the environment variable S8_PRE set, the image is first cleared with
 * vkCmdClearDepthStencilImage (depth 0.25, stencil 0x11) through an attachment
 * layout round trip, so the upload happens to an image that was already used.
 *
 * Buffer layout per the spec: for D32_SFLOAT_S8_UINT the depth aspect is 4
 * bytes per texel and the stencil aspect 1 byte; for D24_UNORM_S8_UINT the
 * depth aspect is copied as X8_D24_UNORM_PACK32 (4 bytes) and the stencil
 * aspect as S8_UINT (1 byte).  S8_PACK4=1 uploads and reads the stencil
 * aspect of D24_UNORM_S8_UINT as 4-byte texels instead, to see what the
 * driver does with that.
 */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#ifndef W
#define W 64
#endif
#ifndef H
#define H 64
#endif
#define N (W * H)

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { \
	fprintf(stderr, "vulkan error %d at %s:%d\n", _r, __FILE__, __LINE__); \
	exit(1); } } while (0)

static VkPhysicalDevice pdev;

static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags props)
{
	VkPhysicalDeviceMemoryProperties mp;

	vkGetPhysicalDeviceMemoryProperties(pdev, &mp);
	for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
		if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props)
			return i;
	return 0;
}

static void make_buffer(VkDevice dev, VkDeviceSize size, VkBufferUsageFlags usage,
			VkBuffer *buf, VkDeviceMemory *mem, void **map)
{
	VkBufferCreateInfo ci = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = size,
		.usage = usage,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
	};
	VkMemoryRequirements req;

	CHECK(vkCreateBuffer(dev, &ci, NULL, buf));
	vkGetBufferMemoryRequirements(dev, *buf, &req);
	VkMemoryAllocateInfo mai = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = req.size,
		.memoryTypeIndex = mem_type(req.memoryTypeBits,
					    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
					    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
	};
	CHECK(vkAllocateMemory(dev, &mai, NULL, mem));
	CHECK(vkBindBufferMemory(dev, *buf, *mem, 0));
	CHECK(vkMapMemory(dev, *mem, 0, VK_WHOLE_SIZE, 0, map));
}

int main(int argc, char **argv)
{
	const int d32 = !(argc > 1 && !strcmp(argv[1], "D24"));
	const int pack4 = !d32 && getenv("S8_PACK4");
	const VkFormat ds = d32 ? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D24_UNORM_S8_UINT;
	VkApplicationInfo app = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.apiVersion = VK_API_VERSION_1_0,
	};
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	VkInstance inst;
	uint32_t n = 0;
	VkPhysicalDevice pdevs[4];
	VkDevice dev;
	VkQueue queue;
	VkCommandPool cpool;
	VkCommandBuffer cmd;
	VkFence fence;

	CHECK(vkCreateInstance(&ici, NULL, &inst));
	n = 4;
	CHECK(vkEnumeratePhysicalDevices(inst, &n, pdevs));
	pdev = pdevs[0];
	VkPhysicalDeviceProperties props;

	vkGetPhysicalDeviceProperties(pdev, &props);
	uint32_t qn = 0, qf = 0;

	vkGetPhysicalDeviceQueueFamilyProperties(pdev, &qn, NULL);
	VkQueueFamilyProperties *qp = malloc(qn * sizeof(*qp));

	vkGetPhysicalDeviceQueueFamilyProperties(pdev, &qn, qp);
	for (uint32_t i = 0; i < qn; i++)
		if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qf = i; break; }
	free(qp);

	float prio = 1.0f;
	VkDeviceQueueCreateInfo qci = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = qf, .queueCount = 1, .pQueuePriorities = &prio,
	};
	VkDeviceCreateInfo dci = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.queueCreateInfoCount = 1, .pQueueCreateInfos = &qci,
	};
	CHECK(vkCreateDevice(pdev, &dci, NULL, &dev));
	vkGetDeviceQueue(dev, qf, 0, &queue);

	VkImage image;
	VkDeviceMemory imem;
	VkImageCreateInfo imci = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = ds,
		.extent = { W, H, 1 },
		.mipLevels = 1, .arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
			 VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	VkMemoryRequirements req;

	CHECK(vkCreateImage(dev, &imci, NULL, &image));
	vkGetImageMemoryRequirements(dev, image, &req);
	VkMemoryAllocateInfo imai = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = req.size,
		.memoryTypeIndex = mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
	};
	CHECK(vkAllocateMemory(dev, &imai, NULL, &imem));
	CHECK(vkBindImageMemory(dev, image, imem, 0));

	VkRenderPass rp = VK_NULL_HANDLE;
	VkFramebuffer fb = VK_NULL_HANDLE;
	VkImageView dview = VK_NULL_HANDLE;

	if (getenv("S8_RP")) {
		VkAttachmentDescription att = {
			.format = ds, .samples = VK_SAMPLE_COUNT_1_BIT,
			.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
			.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE,
			.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
			.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
		};
		VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
		VkSubpassDescription sub = {
			.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
			.pDepthStencilAttachment = &ref,
		};
		VkSubpassDependency deps[2] = {
			{ .srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
			  .srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			  .dstStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			  .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
			  .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT },
			{ .srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL,
			  .srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			  .dstStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			  .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
			  .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT },
		};
		VkRenderPassCreateInfo rpci = {
			.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
			.attachmentCount = 1, .pAttachments = &att,
			.subpassCount = 1, .pSubpasses = &sub,
			.dependencyCount = 2, .pDependencies = deps,
		};
		VkImageViewCreateInfo vci = {
			.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
			.viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ds, .image = image,
			.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1 },
		};

		CHECK(vkCreateRenderPass(dev, &rpci, NULL, &rp));
		CHECK(vkCreateImageView(dev, &vci, NULL, &dview));
		VkFramebufferCreateInfo fci = {
			.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
			.renderPass = rp, .attachmentCount = 1, .pAttachments = &dview,
			.width = W, .height = H, .layers = 1,
		};
		CHECK(vkCreateFramebuffer(dev, &fci, NULL, &fb));
	}

	VkBuffer stage, rb;
	VkDeviceMemory smem, rmem;
	void *smap, *rmap;

	const VkDeviceSize base = getenv("S8_OFF") ? strtoull(getenv("S8_OFF"), NULL, 0) : 0;

	make_buffer(dev, base + N * 16, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &stage, &smem, &smap);
	memset(smap, 0, base + N * 16);
	smap = (char *)smap + base;
	make_buffer(dev, N * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb, &rmem, &rmap);
	memset(smap, 0, N * 16);
	memset(rmap, 0xEE, N * 16);

	VkBufferImageCopy up[2];
	uint32_t nup = 0;
	const uint8_t s_val = argc > 2 ? (uint8_t)strtoul(argv[2], NULL, 0) : 0x73;

	if (d32) {
		for (int i = 0; i < N; i++)
			((float *)smap)[i] = 0.5f;
		memset((uint8_t *)smap + N * 4, s_val, N);
		up[nup++] = (VkBufferImageCopy) {
			.bufferOffset = base, .bufferRowLength = W, .bufferImageHeight = H,
			.imageSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 },
			.imageExtent = { W, H, 1 },
		};
		up[nup++] = (VkBufferImageCopy) {
			.bufferOffset = base + N * 4, .bufferRowLength = W, .bufferImageHeight = H,
			.imageSubresource = { VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1 },
			.imageExtent = { W, H, 1 },
		};
	} else {
		/* depth in bytes 0..2; stencil 1 byte per texel, or in byte 3 with S8_PACK4 */
		for (int i = 0; i < N; i++)
			((uint32_t *)smap)[i] = 0x007fffff;
		for (int i = 0; i < N; i++)
			((uint32_t *)smap)[N + i] = (uint32_t)s_val << 24;
		if (!pack4)
			memset((uint8_t *)smap + N * 4, s_val, N);
		up[nup++] = (VkBufferImageCopy) {
			.bufferOffset = base, .bufferRowLength = W, .bufferImageHeight = H,
			.imageSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 },
			.imageExtent = { W, H, 1 },
		};
		up[nup++] = (VkBufferImageCopy) {
			.bufferOffset = base + N * 4, .bufferRowLength = pack4 ? W : 0,
			.imageSubresource = { VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1 },
			.imageExtent = { W, H, 1 },
		};
	}

	VkBufferImageCopy down[2] = {
		{
			.bufferOffset = 0, .bufferRowLength = W, .bufferImageHeight = H,
			.imageSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 },
			.imageExtent = { W, H, 1 },
		}, {
			.bufferOffset = N * 4, .bufferRowLength = (d32 || !pack4) ? 0 : W,
			.bufferImageHeight = H,
			.imageSubresource = { VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1 },
			.imageExtent = { W, H, 1 },
		},
	};

	VkCommandPoolCreateInfo pci = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = qf,
	};
	VkCommandBufferAllocateInfo cai = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = VK_NULL_HANDLE, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 1,
	};

	CHECK(vkCreateCommandPool(dev, &pci, NULL, &cpool));
	cai.commandPool = cpool;
	CHECK(vkAllocateCommandBuffers(dev, &cai, &cmd));
	VkCommandBufferBeginInfo cbb = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };

	CHECK(vkBeginCommandBuffer(cmd, &cbb));

	VkImageMemoryBarrier b = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = image,
		.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1 },
		.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
		.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
	};

	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			     0, 0, NULL, 0, NULL, 1, &b);
	if (fb) {
		VkClearValue cv = { .depthStencil = { 0.75f, 0x22 } };
		VkRenderPassBeginInfo bi = {
			.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
			.renderPass = rp, .framebuffer = fb,
			.renderArea = { { 0, 0 }, { W, H } }, .clearValueCount = 1, .pClearValues = &cv,
		};

		b.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		b.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
				  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
				     VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
				     VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
				     0, 0, NULL, 0, NULL, 1, &b);
		vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
		vkCmdEndRenderPass(cmd);
		b.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		b.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
				     VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
				     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
	}
	if (getenv("S8_PRE")) {
		VkClearDepthStencilValue pre = { 0.25f, 0x11 };
		VkImageSubresourceRange all = b.subresourceRange;

		vkCmdClearDepthStencilImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
					    &pre, 1, &all);
		b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		b.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		b.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
				  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
				     VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
				     VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
				     0, 0, NULL, 0, NULL, 1, &b);
		b.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		b.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
				     VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
				     VK_PIPELINE_STAGE_TRANSFER_BIT,
				     0, 0, NULL, 0, NULL, 1, &b);
	}
	vkCmdCopyBufferToImage(cmd, stage, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, nup, up);
	b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			     0, 0, NULL, 0, NULL, 1, &b);
	vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 2, down);
	VkMemoryBarrier mb = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
		.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_HOST_READ_BIT,
	};

	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
			     0, 1, &mb, 0, NULL, 0, NULL);
	CHECK(vkEndCommandBuffer(cmd));
	VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };

	CHECK(vkCreateFence(dev, &fci, NULL, &fence));
	VkSubmitInfo sub = {
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd,
	};
	CHECK(vkQueueSubmit(queue, 1, &sub, fence));
	CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX));

	/* stencil readback: 1 byte per texel, or the fourth byte with S8_PACK4 */
	const uint8_t *sb = (const uint8_t *)rmap + N * 4;
	int s_ok = 0, s_ee = 0, s_other = 0;

	for (int i = 0; i < N; i++) {
		uint8_t v = pack4 ? sb[i * 4 + 3] : sb[i];

		if (v == s_val) s_ok++;
		else if (v == 0xEE) s_ee++;
		else s_other++;
	}
	int z_ok = 0, z_ee = 0;

	for (int i = 0; i < N; i++) {
		uint32_t v = ((const uint32_t *)rmap)[i];

		if (v == 0xEEEEEEEEu) z_ee++;
		else if (d32 ? (v == 0x3f000000u) : ((v & 0xffffff) == 0x7fffff)) z_ok++;
	}
	printf("%s %s uploaded stencil 0x%02x depth %s from buffer offset %llu%s:",
	       d32 ? "D32_SFLOAT_S8_UINT" : "D24_UNORM_S8_UINT", fb ? "after a render pass," : getenv("S8_PRE") ? "after a whole-image clear," : "fresh image,",
	       s_val, d32 ? "0.5" : "0x7fffff", (unsigned long long)base, argc > 3 ? argv[3] : "");
	printf(" depth ok=%d untouched=%d other=%d | stencil ok=%d untouched=%d other=%d%s\n",
	       z_ok, z_ee, N - z_ok - z_ee, s_ok, s_ee, s_other,
	       s_other ? " (first other value shown below)" : "");
	if (s_other) {
		printf("first 16 stencil values:");
		for (int i = 0; i < 16; i++) printf(" %02x", d32 ? sb[i] : sb[i * 4 + 3]);
		printf("\n");
	}
	printf("first 4 depth texels:");
	for (int i = 0; i < 4; i++) printf(" %08x", ((const uint32_t *)rmap)[i]);
	printf("\n");
	return 0;
}
