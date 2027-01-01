#define GLM_ENABLE_EXPERIMENTAL
#define VMA_IMPLEMENTATION
#include <backends/imgui_impl_sdl3.h>
#include <core/rvk.hpp>
#include <bit>
#include <cstdint>
#include <vkrenderer.hpp>
#include <imgui.h>
#include <vk_mem_alloc.h>
#include <cstdlib>
#include <ctime>
#include <future>
#include <iostream>
#include <ranges>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/rotate_vector.hpp>
#include <glm/gtx/spline.hpp>
#include <dbg/demo.hpp>
#include <vk/vkstuff.hpp>
#include <vksyncobjects.hpp>
#include <SDL3/SDL_vulkan.h>
#include <vktex.hpp>
#include <playout.hpp>
#include <ubo.hpp>
#include <obs_bridge.hpp>
#include <client/hooks.hpp>
#include <anim/poolcard.hpp>
#include <rend/pics.hpp>
#include <rend/top.hpp>
#include <rend/structs.hpp>
#include <rend/switches.hpp>
#include <rend/poses.hpp>
#include <rend/bodies.hpp>

// i ccba
inline void jdump() noexcept {
	size_t hq = gjobs.hpqueue.eqpos.load() - gjobs.hpqueue.dqpos.load();
	size_t lq = gjobs.lpqueue.eqpos.load() - gjobs.lpqueue.dqpos.load();

	SDL_Log("jobs: queued high %zu low %zu | parked general %d high-only %d of %zu workers | loads in flight %d | full hits %llu",
			hq,
			lq,
			gjobs.nidle.load(),
			gjobs.hnidle.load(),
			gjobs.workers.size(),
			gaiojobs.load(),
			static_cast<unsigned long long>(gjobs.nfull.load()));
}

void vkrenderer::immediate_submit(rvkbucket& mvkobjs, std::function<void(VkCommandBuffer cbuffer)>&& fn) {
	VkCommandBufferAllocateInfo allocInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	allocInfo.commandPool = mvkobjs.cpools_graphics.at(0);
	allocInfo.commandBufferCount = 1;

	VkCommandBuffer cbuffer;
	vkAllocateCommandBuffers(mvkobjs.vkdevice.device, &allocInfo, &cbuffer);

	VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(cbuffer, &beginInfo);

	fn(cbuffer);

	vkEndCommandBuffer(cbuffer);

	VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submitInfo.commandBufferCount = 1;
	submitInfo.pCommandBuffers = &cbuffer;

	VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	VkFence tempFence;
	vkCreateFence(mvkobjs.vkdevice.device, &fenceInfo, nullptr, &tempFence);

	{
		std::lock_guard<std::mutex> lock(rview::core::gqmtx);
		vkQueueSubmit(mvkobjs.graphicsQ, 1, &submitInfo, tempFence);
	}

	vkWaitForFences(mvkobjs.vkdevice.device, 1, &tempFence, VK_TRUE, UINT64_MAX);
	vkDestroyFence(mvkobjs.vkdevice.device, tempFence, nullptr);

	vkFreeCommandBuffers(mvkobjs.vkdevice.device, mvkobjs.cpools_graphics.at(0), 1, &cbuffer);
}

// gotta move these somewhere more reasonable someday
bool init_global_samplers(rdev& objs) {
	VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	info.magFilter = VK_FILTER_LINEAR;
	info.minFilter = VK_FILTER_LINEAR;
	info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	info.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	info.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	info.minLod = 0.0f;
	info.maxLod = VK_LOD_CLAMP_NONE;
	info.maxAnisotropy = 16.0f;
	info.anisotropyEnable = VK_TRUE;

	if (vkCreateSampler(objs.vkdevice.device, &info, nullptr, &objs.samplerz[0]) != VK_SUCCESS) {
		return false;
	}

	gexitq.enqueue(tdphase::device, [device = objs.vkdevice.device, sampler = objs.samplerz[0]]() { vkDestroySampler(device, sampler, nullptr); });


	info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;

	if (vkCreateSampler(objs.vkdevice.device, &info, nullptr, &objs.samplerz[1]) != VK_SUCCESS) {
		return false;
	}

	gexitq.enqueue(tdphase::device, [device = objs.vkdevice.device, sampler = objs.samplerz[1]]() { vkDestroySampler(device, sampler, nullptr); });

	return true;
}

bool init_dummy_textures(rvkbucket& objs, VkCommandPool& cmdPool) {

	auto find_memory_type = [&](uint32_t typeFilter, VkMemoryPropertyFlags properties) -> uint32_t {
		VkPhysicalDeviceMemoryProperties memProperties;
		vkGetPhysicalDeviceMemoryProperties(objs.vkdevice.physical_device, &memProperties);

		for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
			if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & properties) == properties) {
				return i;
			}
		}

		return 0;
	};
	auto create_buffer =
		[&](VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags properties, VkBuffer& buffer, VkDeviceMemory& bufferMemory) {
			VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
			bufferInfo.size = size;
			bufferInfo.usage = usage;
			bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

			vkCreateBuffer(objs.vkdevice.device, &bufferInfo, nullptr, &buffer);

			VkMemoryRequirements memReqs;
			vkGetBufferMemoryRequirements(objs.vkdevice.device, buffer, &memReqs);

			VkMemoryAllocateInfo allocInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
			allocInfo.allocationSize = memReqs.size;
			allocInfo.memoryTypeIndex = find_memory_type(memReqs.memoryTypeBits, properties);

			vkAllocateMemory(objs.vkdevice.device, &allocInfo, nullptr, &bufferMemory);
			vkBindBufferMemory(objs.vkdevice.device, buffer, bufferMemory, 0);
		};

	auto record_barrier = [](VkCommandBuffer cmd,
							 VkImage image,
							 VkImageLayout oldLayout,
							 VkImageLayout newLayout,
							 VkAccessFlags srcAccess,
							 VkAccessFlags dstAccess,
							 VkPipelineStageFlags srcStage,
							 VkPipelineStageFlags dstStage) {
		VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
		barrier.oldLayout = oldLayout;
		barrier.newLayout = newLayout;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = image;
		barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		barrier.subresourceRange.baseMipLevel = 0;
		barrier.subresourceRange.levelCount = 1;
		barrier.subresourceRange.baseArrayLayer = 0;
		barrier.subresourceRange.layerCount = 1;
		barrier.srcAccessMask = srcAccess;
		barrier.dstAccessMask = dstAccess;

		vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
	};

	auto create_1x1_texture = [&](uint32_t pixelData) -> rview::core::DummyTexture {
		rview::core::DummyTexture tex{};

		VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		imageInfo.imageType = VK_IMAGE_TYPE_2D;
		imageInfo.extent = {1, 1, 1};
		imageInfo.mipLevels = 1;
		imageInfo.arrayLayers = 1;
		imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;

		vkCreateImage(objs.vkdevice.device, &imageInfo, nullptr, &tex.image);

		VkMemoryRequirements memReqs;
		vkGetImageMemoryRequirements(objs.vkdevice.device, tex.image, &memReqs);

		VkMemoryAllocateInfo allocInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
		allocInfo.allocationSize = memReqs.size;
		allocInfo.memoryTypeIndex = find_memory_type(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

		vkAllocateMemory(objs.vkdevice.device, &allocInfo, nullptr, &tex.memory);
		vkBindImageMemory(objs.vkdevice.device, tex.image, tex.memory, 0);

		VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		viewInfo.image = tex.image;
		viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
		viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		viewInfo.subresourceRange.baseMipLevel = 0;
		viewInfo.subresourceRange.levelCount = 1;
		viewInfo.subresourceRange.baseArrayLayer = 0;
		viewInfo.subresourceRange.layerCount = 1;

		vkCreateImageView(objs.vkdevice.device, &viewInfo, nullptr, &tex.view);

		VkBuffer stagingBuf;
		VkDeviceMemory stagingMem;
		VkDeviceSize imageSize = 4;

		create_buffer(imageSize,
					  VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
					  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
					  stagingBuf,
					  stagingMem);

		// Map & Copy Data
		void* data;
		vkMapMemory(objs.vkdevice.device, stagingMem, 0, imageSize, 0, &data);
		memcpy(data, &pixelData, (size_t)imageSize);
		vkUnmapMemory(objs.vkdevice.device, stagingMem);

		vkrenderer::immediate_submit(objs, [&](VkCommandBuffer cmd) {
			record_barrier(cmd,
						   tex.image,
						   VK_IMAGE_LAYOUT_UNDEFINED,
						   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
						   0,
						   VK_ACCESS_TRANSFER_WRITE_BIT,
						   VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
						   VK_PIPELINE_STAGE_TRANSFER_BIT);

			VkBufferImageCopy region{};
			region.bufferOffset = 0;
			region.bufferRowLength = 0;
			region.bufferImageHeight = 0;
			region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
			region.imageOffset = {0, 0, 0};
			region.imageExtent = {1, 1, 1};

			vkCmdCopyBufferToImage(cmd, stagingBuf, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

			record_barrier(cmd,
						   tex.image,
						   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
						   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
						   VK_ACCESS_TRANSFER_WRITE_BIT,
						   VK_ACCESS_SHADER_READ_BIT,
						   VK_PIPELINE_STAGE_TRANSFER_BIT,
						   VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
		});

		vkDestroyBuffer(objs.vkdevice.device, stagingBuf, nullptr);
		vkFreeMemory(objs.vkdevice.device, stagingMem, nullptr);

		gexitq.enqueue(tdphase::device, [device = objs.vkdevice.device, img = tex.image, view = tex.view, mem = tex.memory]() {
			vkDestroyImageView(device, view, nullptr);
			vkDestroyImage(device, img, nullptr);
			vkFreeMemory(device, mem, nullptr);
		});

		return tex;
	};

	rview::core::defaults.purple = create_1x1_texture(0xDD00DDDD); // error texture
	rview::core::defaults.white = create_1x1_texture(0xFFFFFFFF);
	rview::core::defaults.normal = create_1x1_texture(0xFFFF8080);
	rview::core::defaults.black = create_1x1_texture(0xFF000000);

	std::array<VkDescriptorImageInfo, 4> dummyInfos{};
	std::array<VkWriteDescriptorSet, 4> dummyWrites{};

	dummyInfos[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	dummyInfos[0].imageView = rview::core::defaults.purple.view;
	dummyInfos[0].sampler = objs.samplerz[0];

	dummyInfos[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	dummyInfos[1].imageView = rview::core::defaults.white.view;
	dummyInfos[1].sampler = objs.samplerz[0];

	dummyInfos[2].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	dummyInfos[2].imageView = rview::core::defaults.normal.view;
	dummyInfos[2].sampler = objs.samplerz[0];

	dummyInfos[3].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	dummyInfos[3].imageView = rview::core::defaults.black.view;
	dummyInfos[3].sampler = objs.samplerz[0];

	for (uint32_t i = 0; i < 4; ++i) {
		dummyWrites[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		dummyWrites[i].dstSet = rview::core::globalBindlessSet;
		dummyWrites[i].dstBinding = 0;
		dummyWrites[i].dstArrayElement = i;
		dummyWrites[i].descriptorCount = 1;
		dummyWrites[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		dummyWrites[i].pImageInfo = &dummyInfos[i];
	}

	vkUpdateDescriptorSets(objs.vkdevice.device, 4, dummyWrites.data(), 0, nullptr);
	rview::core::globalTextureCounter.store(4, std::memory_order_release);

	return true;
}
float map2(glm::vec3 x) {
	return std::max(x.y, 0.0f);
}


static VkQueryPool g_gpuQueryPool = VK_NULL_HANDLE;
static float g_gpuTimestampPeriod = 0.0f;
static bool g_gpuQueryUsed[rview::core::MAX_FRAMES_IN_FLIGHT] = {};
static constexpr uint32_t NSTAMP = 17;
static uint32_t g_gpuStamps[rview::core::MAX_FRAMES_IN_FLIGHT] = {};
static mpass g_gpuPasses[rview::core::MAX_FRAMES_IN_FLIGHT][NSTAMP - 1] = {};
static uint64_t g_lastVmemSample = 0;

static void wpics(rvkbucket& mvkobjs) {
	VkDescriptorImageInfo zinfo{};
	zinfo.sampler = mvkobjs.samplerz[0];
	zinfo.imageView = mvkobjs.rddepthimageview;
	zinfo.imageLayout = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;

	VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
	write.dstSet = rview::core::globalBindlessSet;
	write.dstBinding = 0;
	write.dstArrayElement = TEXDEPTH;
	write.descriptorCount = 1;
	write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	write.pImageInfo = &zinfo;

	vkUpdateDescriptorSets(mvkobjs.vkdevice.device, 1, &write, 0, nullptr);
}


bool vkrenderer::init(rvkbucket& mvkobjs) {
	std::srand(static_cast<int>(time(NULL)));

	// if (!std::apply(
	// [](auto &&...f) {
	// return (... && f());
	// }, std::tuple{[&mvkobjs]() {
	// 	return initvma(mvkobjs) && getqueue(mvkobjs) &&
	// 	       createswapchain(mvkobjs) && createdepthbuffer(mvkobjs) &&
	// 	       createcommandpool(mvkobjs) && createcommandbuffer(mvkobjs) &&
	// 	       createsyncobjects(mvkobjs) && createpools(mvkobjs) && ibelts(mvkobjs) &&
	// 		   playout::init_bindless(mvkobjs) &&
	// 		   ubo::init_global(mvkobjs) &&
	// 		   initglobalmats(mvkobjs) &&
	// 	       init_global_samplers(mvkobjs) &&
	// 	       init_dummy_textures(mvkobjs,
	// 	                           mvkobjs.cpools_graphics.at(0)) &&
	// 	       rview::rvk::tex::lenv(mvkobjs, mvkobjs.exrtex.at(0));
	// 			//  ubo::init_global(mvkobjs);
	// 	// might switch to passing mvk idk, maybe replace the whole mvkobjs
	// 	// bucket with something more functional
	// }}))
	// 	return false;

	g_commit_queue.reserve(64);

	if (!initvma(mvkobjs))
		return false;

	if (!getqueue(mvkobjs))
		return false;

	{
		VmaAllocatorInfo allocInfo{};
		vmaGetAllocatorInfo(mvkobjs.alloc, &allocInfo);
		const VkPhysicalDeviceProperties* physProps = nullptr;
		vmaGetPhysicalDeviceProperties(mvkobjs.alloc, &physProps);

		uint32_t qfCount = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(allocInfo.physicalDevice, &qfCount, nullptr);
		std::vector<VkQueueFamilyProperties> qfProps(qfCount);
		if (qfCount > 0) {
			vkGetPhysicalDeviceQueueFamilyProperties(allocInfo.physicalDevice, &qfCount, qfProps.data());
		}

		const float period = physProps ? physProps->limits.timestampPeriod : 0.0f;
		const uint32_t validBits = (mvkobjs.graphicsQidx < qfCount) ? qfProps[mvkobjs.graphicsQidx].timestampValidBits : 0u;

		if (period > 0.0f && validBits > 0u) {
			VkQueryPoolCreateInfo qpci{};
			qpci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
			qpci.queryType = VK_QUERY_TYPE_TIMESTAMP;
			qpci.queryCount = static_cast<uint32_t>(NSTAMP * rview::core::MAX_FRAMES_IN_FLIGHT);
			if (vkCreateQueryPool(mvkobjs.vkdevice.device, &qpci, nullptr, &g_gpuQueryPool) == VK_SUCCESS) {
				g_gpuTimestampPeriod = period;
			} else {
				g_gpuQueryPool = VK_NULL_HANDLE;
			}
		}
	}

	if (mvkobjs.wind && !createswapchain(mvkobjs))
		return false;

	if (!createdepthbuffer(mvkobjs))
		return false;

	if (!createcommandpool(mvkobjs))
		return false;

	if (!createcommandbuffer(mvkobjs))
		return false;

	if (!createsyncobjects(mvkobjs))
		return false;

	if (!ibelts(mvkobjs))
		return false;

	model_manager::reserve_mega_buffers(rview::anim::megabuffers);

	if (!playout::init_bindless(mvkobjs))
		return false;

	if (!iregs(mvkobjs))
		return false;

	if (!initglobalmats(mvkobjs))
		return false;

	model_manager::ijoints(mvkobjs);

	if (!playout::init_pipelines(mvkobjs))
		return false;

	if (!init_global_samplers(mvkobjs))
		return false;

	wpics(mvkobjs);

	if (!init_dummy_textures(mvkobjs, mvkobjs.cpools_graphics.at(0)))
		return false;

	if (!rview::rvk::tex::lenv(mvkobjs, mvkobjs.cbuffers_graphics.at(1).at(rview::core::currentFrame), rview::core::exrtex.at(0)))
		return false;

	vkDeviceWaitIdle(mvkobjs.vkdevice.device);

	if (!ubo::init_global(mvkobjs))
		return false;

	if (!imorphs(mvkobjs))
		return false;

	if (!initglobalidrectUNINDEXED(mvkobjs))
		return false;

	if (mvkobjs.feed && !create_obs_target(mvkobjs))
		return false;

	vkDeviceWaitIdle(mvkobjs.vkdevice.device);




	mvkobjs.height = mvkobjs.ext.height;
	mvkobjs.width = mvkobjs.ext.width;

	if (mvkobjs.wind) {
		if (initui(mvkobjs)) {
			ImGuiIO& io = ImGui::GetIO();
			io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
		} else
			return false;
	}

	mframetimer.start();

	return true;
}
bool vkrenderer::ibelts(rdev& mvkobjs) {
	for (auto& belt : mvkobjs.sbelts) {
		if (!belt.init(mvkobjs.alloc, fbelt))
			return false;
	}

	return true;
}
bool vkrenderer::initscene(rvkbucket& mvkobjs) {

	if constexpr (rdebug::is_active || rdebug::has_tracy) {
		rdebug::init(mvkobjs.inst, mvkobjs.vkdevice.physical_device, mvkobjs.vkdevice, mvkobjs.graphicsQ, mvkobjs.cbuffers_graphics.at(0).at(0));
	}

	client::boot(mvkobjs);

	return true;
}
bool vkrenderer::initglobalmats(rdev& mvkobjs) {
	size_t bufferSize = rview::core::MAX_GLOBAL_MATERIALS * sizeof(MaterialData);
	VkBufferCreateInfo binfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	binfo.size = bufferSize;
	binfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;

	VmaAllocationCreateInfo vmaallocinfo{};
	vmaallocinfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
	vmaallocinfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

	VmaAllocationInfo allocResult;

	if (vmaCreateBuffer(
			mvkobjs.alloc, &binfo, &vmaallocinfo, &rview::core::global_materials.buffer, &rview::core::global_materials.alloc, &allocResult) !=
		VK_SUCCESS) {
		return false;
	}

	rview::core::global_materials.mapped_data = allocResult.pMappedData;
	MaterialData* mats = static_cast<MaterialData*>(allocResult.pMappedData);

	for (uint32_t i = 0; i < rview::core::MAX_GLOBAL_MATERIALS; ++i) {
		mats[i].albedoIdx = 0xFFFFFFFF;
		mats[i].normalIdx = 0xFFFFFFFF;
		mats[i].ormIdx = 0xFFFFFFFF;
		mats[i].emissiveIdx = 0xFFFFFFFF;
		mats[i].transmissionIdx = 0xFFFFFFFF;
		mats[i].sheenIdx = 0xFFFFFFFF;
		mats[i].clearcoatIdx = 0xFFFFFFFF;
		mats[i].thicknessIdx = 0xFFFFFFFF;

		mats[i].baseColorFactor = glm::vec4(1.0f);
		mats[i].emissiveFactor = glm::vec3(0.0f);
		mats[i].normalScale = 1.0f;
		mats[i].roughnessFactor = 1.0f;
		mats[i].metallicFactor = 0.0f;

		mats[i].occlusionIdx = 0xFFFFFFFF;
		mats[i].occlusionStrength = 1.0f;

		mats[i].alphaMode = ALPHASOLID;
		mats[i].alphaCutoff = 0.5f;
	}

	for (uint32_t i = 0; i < rview::core::MAX_GLOBAL_MATERIALS; ++i) {
		rview::core::global_materials.free_slots.push(i);
	}

	VkDescriptorBufferInfo ssboInfo{rview::core::global_materials.buffer, 0, bufferSize};
	VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
	write.dstSet = rview::core::globalBindlessSet;
	write.dstBinding = 4;
	write.dstArrayElement = 0;
	write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	write.descriptorCount = 1;
	write.pBufferInfo = &ssboInfo;

	vkUpdateDescriptorSets(mvkobjs.vkdevice.device, 1, &write, 0, nullptr);
	return true;
}
bool vkrenderer::initglobalidrectUNINDEXED(rdev& mvkobjs) {
	uint32_t maxDrawCommands = MAXDRAWS;

	for (uint32_t i = 0; i < rview::core::MAX_FRAMES_IN_FLIGHT; i++) {

		if (!vkvbo::init(mvkobjs.alloc,
						 rview::core::g_indirectCommandBuffers[i],
						 maxDrawCommands * sizeof(VkDrawIndirectCommand),
						 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT)) {
			return false;
		}

		VkDescriptorBufferInfo cmdInfo{rview::core::g_indirectCommandBuffers[i].buffer, 0, VK_WHOLE_SIZE};
		VkWriteDescriptorSet cmdWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		cmdWrite.dstSet = rview::core::globalBindlessSet;
		cmdWrite.dstBinding = 15;
		cmdWrite.dstArrayElement = i;
		cmdWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		cmdWrite.descriptorCount = 1;
		cmdWrite.pBufferInfo = &cmdInfo;
		vkUpdateDescriptorSets(mvkobjs.vkdevice.device, 1, &cmdWrite, 0, nullptr);
	}


	if (!vkvbo::init(mvkobjs.alloc,
					 rview::core::g_indirectCountBuffers,
					 sizeof(uint32_t) * rview::core::MAX_FRAMES_IN_FLIGHT,
					 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT)) {
		return false;
	}

	VkDescriptorBufferInfo countInfo{rview::core::g_indirectCountBuffers.buffer, 0, VK_WHOLE_SIZE};
	VkWriteDescriptorSet countWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
	countWrite.dstSet = rview::core::globalBindlessSet;
	countWrite.dstBinding = 16;
	countWrite.dstArrayElement = 0; // The driver can't clamp this, it's just 0!
	countWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	countWrite.descriptorCount = 1;
	countWrite.pBufferInfo = &countInfo;
	vkUpdateDescriptorSets(mvkobjs.vkdevice.device, 1, &countWrite, 0, nullptr);

	return true;
}
static bool ginstances(VmaAllocator alloc, VkDevice dev, uint32_t f, uint32_t count) {
	const VkDeviceSize cap = std::max(1024u, std::bit_ceil(count));
	GpuBuffer& insts = rview::core::globalInstanceBuffers[f];
	GpuBuffer& states = rview::core::globalEntityStateBuffers[f];

	vmaDestroyBuffer(alloc, insts.buffer, insts.alloc);
	vmaDestroyBuffer(alloc, states.buffer, states.alloc);
	insts = {};
	states = {};

	if (!vkvbo::init(alloc, insts, cap * sizeof(GPUInstanceData), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
		!vkvbo::minit(alloc, states, cap * sizeof(GPUEntityState), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT))
		return false;

	const VkDescriptorBufferInfo infos[] = {{insts.buffer, 0, VK_WHOLE_SIZE}, {states.buffer, 0, VK_WHOLE_SIZE}};
	const auto bwrite = [f](uint32_t binding, const VkDescriptorBufferInfo& info) {
		VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		w.dstSet = rview::core::globalBindlessSet;
		w.dstBinding = binding;
		w.dstArrayElement = f;
		w.descriptorCount = 1;
		w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		w.pBufferInfo = &info;
		return w;
	};
	const VkWriteDescriptorSet writes[] = {bwrite(7, infos[0]), bwrite(20, infos[1])};

	vkUpdateDescriptorSets(dev, 2, writes, 0, nullptr);

	return true;
}

static void bury(rvkbucket& objs) noexcept {
	for (auto& dead : vkrenderer::g_asset_graves) {
		rays::sfree(objs, dead.as, dead.asbuf);

		if (dead.vbo.buffer != VK_NULL_HANDLE)
			vmaDestroyBuffer(objs.alloc, dead.vbo.buffer, dead.vbo.alloc);

		for (auto& tex : dead.textures) {
			vmaDestroyImage(objs.alloc, tex.img, tex.alloc);
			vkDestroyImageView(objs.vkdevice.device, tex.imgview, nullptr);
		}
	}

	vkrenderer::g_asset_graves.clear();
	vkrenderer::g_burying.store(false, std::memory_order_release);
}

uint32_t vkrenderer::uinstances(VmaAllocator alloc, VkDevice dev, uint32_t read_frame, bool want) {
	const uint32_t f = rview::core::currentFrame;
	const uint32_t active_instances = g_scene.entity_count.load(std::memory_order_relaxed);
	const GpuBuffer& states = rview::core::globalEntityStateBuffers[f];

	if (active_instances * sizeof(GPUEntityState) > states.size && !ginstances(alloc, dev, f, active_instances))
		return 0;

	// void* mappedData;
	// vmaMapMemory(mvkobjs.alloc, rview::core::globalInstanceBuffers[rview::core::currentFrame].alloc, &mappedData);
	// GPUInstanceData* gpuInsts = static_cast<GPUInstanceData*>(mappedData);
	GPUEntityState* gpuEntities = static_cast<GPUEntityState*>(states.mapped);
	uint32_t n = 0;

	// g_scene.tints[0] = 0xFF0000FFu; // dbg
	const auto put = [&](uint32_t i, auto on) {
		const uint32_t id = g_scene.modelIDs[i];

		if (id >= rview::core::g_modelOffset)
			return;

		GPUEntityState e;
		e.position = g_scene.worldPositions[i];
		e.tint = g_scene.tints[i];
		e.rotation = g_scene.rotations[i];
		e.scale = g_scene.scales[i];
		e.flags = g_scene.flags[i] & ((1u << EPOSE) - 1);
		e.modelID = id;
		e.morphWeightOffset = model_manager::g_registry.morph_weight_offsets[i];

		uint32_t poolHandle = g_scene.poolHandles[i];
		bool hasSkin = id < skinned.size() && skinned[id];
		poses::pkey k{.model = id};

		if (!hasSkin) {
			e.isSkinned = 0;
			e.jointOffset = 0;
		} else {
			auto& reg = model_manager::g_animPoolRegistry;
			auto* pool = reg.GetPoolMutable(poolHandle);

			if (!pool)
				pool = &reg.pools[model_manager::FALLBACK_POOL_HANDLE];

			auto& s = model_manager::g_registry.shown[i];
			const bool baked = (pool->pipelineFlags & model_manager::ANIM_FLAG_GPU_BAKED) != 0;
			auto* pf = baked ? model_manager::pfind(*pool) : nullptr;
			const bool oncard = baked && (pf ? model_manager::pwant(*pf) : pool->bakedBindlessID != 0xFFFFFFFF);

			if (oncard || !baked) {
				e.isSkinned = oncard ? 2 | (model_manager::pslot(*pool) << 16) : 1;
				e.jointOffset = oncard ? pool->currentFrameIndex[read_frame] * pool->jointCount : pool->globalJointOffset;
				k.pool = poolHandle;

				if (s.pool != poolHandle || s.model != id || s.off != 0xFFFFFFFF)
					s = {poolHandle, id, 0xFFFFFFFF, s.place};
			} else {
				e.isSkinned = 1;
				e.jointOffset = model_manager::UNIVERSAL_SAFE_JOINT_OFFSET;

				const bool holds = pf && pf->state == model_manager::pfstate::coming && s.model == id;

				if (auto* old = holds ? reg.GetPoolMutable(s.pool) : nullptr) {
					if (const uint32_t slot = model_manager::pslot(*old); slot != 0xFFFFFFFF) {
						if (s.off == 0xFFFFFFFF)
							s.off = old->currentFrameIndex[read_frame] * old->jointCount;

						if (old->frames)
							old->frames->drawn = model_manager::g_pnow;

						e.isSkinned = 2 | (slot << 16);
						e.jointOffset = s.off;
						k.pool = s.pool;
						k.off = s.off;
					} else if ((old->pipelineFlags & model_manager::ANIM_FLAG_GPU_BAKED) == 0) {
						e.jointOffset = old->globalJointOffset;
						k.pool = s.pool;
					}
				}
			}
		}

		if constexpr (on) {
			auto& r = model_manager::g_registry;

			const uint32_t nw = r.morph_weight_counts[i];
			const float* w = nullptr;
			bool own = false;

			if (nw != 0) {
				w = r.flat_morph_weights.data() + r.morph_weight_offsets[i];
				own = (std::ranges::fold_left(w, w + nw, 0u, [](uint32_t a, float b) { return a | std::bit_cast<uint32_t>(b); }) << 1) != 0;
			}

			if (hasSkin || own) {
				const uint32_t at = r.dense_to_sparse[i];
				const uint32_t who = (r.generations[at] << 20) | at;
				uint32_t& place = r.shown[i].place;
				uint64_t stamp = (e.isSkinned & 0xFFFF) == 1 ? poses::g_frame : uint64_t{e.isSkinned} << 32 | e.jointOffset;

				if (own) {
					k = {.model = id, .own = who};
					stamp = std::ranges::fold_left(
						w, w + nw, stamp, [](uint64_t a, float b) { return (a ^ std::bit_cast<uint32_t>(b)) * 0x9E3779B97F4A7C15; });
				}

				poses::show(place, k, who, e.position, e.scale, n, stamp);
				e.flags |= place << EPOSE;
			}
		}

		gpuEntities[n++] = e;
	};

	if (want)
		model_manager::g_registry.eachvis([&](uint32_t i) { put(i, std::cw<true>); });
	else
		model_manager::g_registry.eachvis([&](uint32_t i) { put(i, std::cw<false>); });

	if (n == 0)
		return 0;

	size_t total_morph_bytes = model_manager::g_registry.flat_morph_weights.size() * sizeof(float);
	if (total_morph_bytes > 0) {
		std::memcpy(g_morphWeightBuffers[f].mapped, model_manager::g_registry.flat_morph_weights.data(), total_morph_bytes);
	}

	vmaFlushAllocation(alloc, states.alloc, 0, n * sizeof(GPUEntityState));
	vmaFlushAllocation(alloc, g_morphWeightBuffers[f].alloc, 0, total_morph_bytes);

	return n;
}
static VKAPI_ATTR VkResult VKAPI_CALL gmalloc(VkDevice dev, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* cb, VkDeviceMemory* mem) {
	const uint64_t t0 = gm.gabegin();
	const VkResult res = vkAllocateMemory(dev, info, cb, mem);
	gm.gaend(t0, info->allocationSize);
	return res;
}
bool vkrenderer::initvma(rdev& mvkobjs) {
	VmaAllocatorCreateInfo allocinfo{};
	allocinfo.vulkanApiVersion = rview::core::platform::is_android ? VK_API_VERSION_1_3 : VK_API_VERSION_1_4;
	allocinfo.physicalDevice = mvkobjs.vkdevice.physical_device;
	allocinfo.device = mvkobjs.vkdevice.device;
	allocinfo.instance = mvkobjs.inst.instance;
	VmaVulkanFunctions vma_functions{};
	vma_functions.vkGetInstanceProcAddr = mvkobjs.inst.fp_vkGetInstanceProcAddr;
	vma_functions.vkGetDeviceProcAddr = mvkobjs.inst.fp_vkGetDeviceProcAddr;
	vma_functions.vkAllocateMemory = gmalloc;
	allocinfo.pVulkanFunctions = &vma_functions;
	allocinfo.preferredLargeHeapBlockSize = 64ull << 20;

	//dbg only require VK_EXT_MEMORY_BUDGET_EXTENSION_NAME
	// allocinfo.flags = VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
	allocinfo.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
	if (vmaCreateAllocator(&allocinfo, &mvkobjs.alloc) != VK_SUCCESS) {
		return false;
	}

	return true;
}
bool vkrenderer::getqueue(rvkbucket& mvkobjs) {
	rays::load(mvkobjs);
	mvkobjs.graphicsQ = mvkobjs.vkdevice.get_queue(vkb::QueueType::graphics).value();
	mvkobjs.graphicsQidx = mvkobjs.vkdevice.get_queue_index(vkb::QueueType::graphics).value();
	if (mvkobjs.surface) {
		mvkobjs.presentQ = mvkobjs.vkdevice.get_queue(vkb::QueueType::present).value();
		mvkobjs.presentQidx = mvkobjs.vkdevice.get_queue_index(vkb::QueueType::present).value();
	}
	auto transfer_queue_ret = mvkobjs.vkdevice.get_queue(vkb::QueueType::transfer);

	mvkobjs.transferQ = mvkobjs.graphicsQ;
	mvkobjs.transferQidx = mvkobjs.graphicsQidx;

	if (transfer_queue_ret.has_value()) {
		const uint32_t tidx = mvkobjs.vkdevice.get_queue_index(vkb::QueueType::transfer).value();
		std::array<VkQueueFamilyProperties, 16> fams{};
		uint32_t nfams = static_cast<uint32_t>(fams.size());
		vkGetPhysicalDeviceQueueFamilyProperties(mvkobjs.vkdevice.physical_device, &nfams, fams.data());

		const uint32_t gran = fams[tidx].minImageTransferGranularity.height;

		if (gran != 0 && 64 % gran == 0) {
			mvkobjs.transferQ = transfer_queue_ret.value();
			mvkobjs.transferQidx = tidx;
		}
	}

	rview::core::tqmtx = mvkobjs.transferQ == mvkobjs.graphicsQ ? &rview::core::gqmtx : &rview::core::uqmtx;

	mvkobjs.computeQ = mvkobjs.graphicsQ;
	mvkobjs.computeQidx = mvkobjs.graphicsQidx;

	if (const auto compute_queue_ret = mvkobjs.vkdevice.get_queue(vkb::QueueType::compute)) {
		mvkobjs.computeQ = compute_queue_ret.value();
		mvkobjs.computeQidx = mvkobjs.vkdevice.get_queue_index(vkb::QueueType::compute).value();
	}

	rview::core::bqmtx = mvkobjs.computeQ == mvkobjs.graphicsQ	 ? &rview::core::gqmtx
						 : mvkobjs.computeQ == mvkobjs.transferQ ? rview::core::tqmtx
																 : &rview::core::cqmtx;

	if (rays::on) {
		for (const uint32_t f : {mvkobjs.graphicsQidx, mvkobjs.computeQidx, mvkobjs.transferQidx}) {
			if (!std::ranges::contains(rays::fams, f))
				rays::fams.push_back(f);
		}
	}

	SDL_Log("[rview2] uploads: queue family %u, graphics: %u, builds: %u", mvkobjs.transferQidx, mvkobjs.graphicsQidx, mvkobjs.computeQidx);
	return true;
}
bool vkrenderer::createdepthbuffer(rvkbucket& mvkobjs) {
	VkExtent3D depthimageextent = {mvkobjs.ext.width, mvkobjs.ext.height, 1};

	if constexpr (rview::core::platform::is_android) {
		VkFormat depth_formats[] = {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D16_UNORM};
		mvkobjs.rddepthformat = VK_FORMAT_UNDEFINED;
		for (auto& format : depth_formats) {
			VkFormatProperties props;
			vkGetPhysicalDeviceFormatProperties(mvkobjs.vkdevice.physical_device, format, &props);
			if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
				mvkobjs.rddepthformat = format;
				break;
			}
		}
		if (mvkobjs.rddepthformat == VK_FORMAT_UNDEFINED)
			return false;
	} else {
		mvkobjs.rddepthformat = VK_FORMAT_D32_SFLOAT;
	}

	VkImageCreateInfo depthimginfo{};
	depthimginfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	depthimginfo.imageType = VK_IMAGE_TYPE_2D;
	depthimginfo.format = mvkobjs.rddepthformat;
	depthimginfo.extent = depthimageextent;
	depthimginfo.mipLevels = 1;
	depthimginfo.arrayLayers = 1;
	depthimginfo.samples = VK_SAMPLE_COUNT_1_BIT;
	depthimginfo.tiling = VK_IMAGE_TILING_OPTIMAL;
	depthimginfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

	VmaAllocationCreateInfo depthallocinfo{};
	depthallocinfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;
	depthallocinfo.requiredFlags = VkMemoryPropertyFlags(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

	if (vmaCreateImage(mvkobjs.alloc, &depthimginfo, &depthallocinfo, &mvkobjs.rddepthimage, &mvkobjs.rddepthimagealloc, nullptr) != VK_SUCCESS) {
		return false;
	}

	VkImageViewCreateInfo depthimgviewinfo{};
	depthimgviewinfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	depthimgviewinfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
	depthimgviewinfo.image = mvkobjs.rddepthimage;
	depthimgviewinfo.format = mvkobjs.rddepthformat;
	depthimgviewinfo.subresourceRange.baseMipLevel = 0;
	depthimgviewinfo.subresourceRange.levelCount = 1;
	depthimgviewinfo.subresourceRange.baseArrayLayer = 0;
	depthimgviewinfo.subresourceRange.layerCount = 1;
	depthimgviewinfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;

	if (vkCreateImageView(mvkobjs.vkdevice, &depthimgviewinfo, nullptr, &mvkobjs.rddepthimageview) != VK_SUCCESS) {
		return false;
	}

	return true;
}
bool vkrenderer::createswapchain(rvkbucket& mvkobjs) {
	if constexpr (rview::core::platform::is_android) {
		if (!mvkobjs.surface)
			return true;
	}
	vkb::SwapchainBuilder swapchainbuild{mvkobjs.vkdevice};

	VkSurfaceCapabilitiesKHR surcap;
	vkGetPhysicalDeviceSurfaceCapabilitiesKHR(mvkobjs.vkdevice.physical_device, mvkobjs.surface, &surcap);

	swapchainbuild.set_composite_alpha_flags((VkCompositeAlphaFlagBitsKHR)(surcap.supportedCompositeAlpha & 8 ? 8 : 1));
	if constexpr (rview::core::platform::is_android) {
		swapchainbuild.use_default_format_selection();
	} else {
		swapchainbuild.set_desired_format({VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR});
	}

	auto swapchainbuilret = swapchainbuild.set_old_swapchain(mvkobjs.schain).set_desired_present_mode(VK_PRESENT_MODE_MAILBOX_KHR).build();
	if (!swapchainbuilret) {
		return false;
	}

	vkb::destroy_swapchain(mvkobjs.schain);
	mvkobjs.schain = swapchainbuilret.value();
	mvkobjs.schainimgs = mvkobjs.schain.get_images().value();
	mvkobjs.schainimgviews = mvkobjs.schain.get_image_views().value();
	mvkobjs.ext = mvkobjs.schain.extent;
	mvkobjs.cformat = mvkobjs.schain.image_format;
	return true;
}
bool vkrenderer::recreateswapchain(rvkbucket& mvkobjs) {
	SDL_GetWindowSize(mvkobjs.wind, &mvkobjs.width, &mvkobjs.height);

	if (mvkobjs.width == 0 || mvkobjs.height == 0) {
		return true;
	}

	{
		std::lock_guard<std::mutex> lock(rview::core::gqmtx);
		vkQueueWaitIdle(mvkobjs.graphicsQ);

		if (mvkobjs.presentQ != mvkobjs.graphicsQ) {
			vkQueueWaitIdle(mvkobjs.presentQ);
		}
	}

	vkDestroyImageView(mvkobjs.vkdevice.device, mvkobjs.rddepthimageview, nullptr);
	vmaDestroyImage(mvkobjs.alloc, mvkobjs.rddepthimage, mvkobjs.rddepthimagealloc);

	mvkobjs.schain.destroy_image_views(mvkobjs.schainimgviews);

	if (!createswapchain(mvkobjs)) {
		return false;
	}

	if (!createdepthbuffer(mvkobjs)) {
		return false;
	}

	wpics(mvkobjs);
	setsize(mvkobjs, mvkobjs.width, mvkobjs.height);
	return true;
}
bool vkrenderer::createcommandpool(rvkbucket& mvkobjs) {
	if (!commandpool::createsametype(mvkobjs, mvkobjs.cpools_graphics, vkb::QueueType::graphics)) [[unlikely]] {
		return false;
	}
	return true;
}
bool vkrenderer::createcommandbuffer(rvkbucket& mvkobjs) {
	for (auto [cpool, cbuffers] : std::views::zip(mvkobjs.cpools_graphics, mvkobjs.cbuffers_graphics)) {
		if (!commandbuffer::create(mvkobjs, cpool, cbuffers)) [[unlikely]] {
			return false;
		}
	}

	return true;
}
bool vkrenderer::createsyncobjects(rvkbucket& mvkobjs) {
	if (!vksyncobjects::init(mvkobjs))
		return false;

	return true;
}
bool vkrenderer::initui(rvkbucket& mvkobjs) {
	if (!ui::init(mvkobjs))
		return false;

	return true;
}
bool vkrenderer::imorphs(rdev& mvkobjs) {
	size_t bufferSize = rview::anim::maxmorphs * sizeof(float);

	for (uint32_t i = 0; i < rview::core::MAX_FRAMES_IN_FLIGHT; ++i) {
		if (!vkvbo::minit(mvkobjs.alloc, g_morphWeightBuffers[i], bufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT))
			return false;

		VkDescriptorBufferInfo ssboInfo{g_morphWeightBuffers[i].buffer, 0, VK_WHOLE_SIZE};
		VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		write.dstSet = rview::core::globalBindlessSet;
		write.dstBinding = 18;
		write.dstArrayElement = i;
		write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		write.descriptorCount = 1;
		write.pBufferInfo = &ssboInfo;

		vkUpdateDescriptorSets(mvkobjs.vkdevice.device, 1, &write, 0, nullptr);
	}

	return true;
}
void vkrenderer::cleanup(rvkbucket& mvkobjs) {

	cancelall();

	while (gaiojobs.load(std::memory_order_acquire) > 0) {
		SDL_Event e;

		while (SDL_PollEvent(&e)) {
			if (mvkobjs.wind)
				ImGui_ImplSDL3_ProcessEvent(&e); // main thread NEVER help.
		}

		// gjobs.hexec(); // idk if this was a good idea..
		rview::core::cpu_relax();
	}

	gjobs.sjoin();

	client::quit(mvkobjs);

	vkDeviceWaitIdle(mvkobjs.vkdevice.device);

	if constexpr (rdebug::has_tracy) {
		TracyVkDestroy(rdebug::tracyCTX);
	}

	if (mvkobjs.wind)
		ui::cleanup(mvkobjs);

	vksyncobjects::cleanup(mvkobjs);

	for (auto& x : mvkobjs.dpools)
		rpool::destroy(mvkobjs.vkdevice.device, x);

	playout::cleanup_pipelines(mvkobjs);

	model_manager::StagingModelData temp;

	while (pending_staging_models.pop(temp)) {}

	model_manager::OrphanedAnimBuffer orphaned_anim;

	while (model_manager::g_orphanedAnimBuffers.pop(orphaned_anim)) {
		if (orphaned_anim.vbo.buffer != VK_NULL_HANDLE) {
			vmaDestroyBuffer(mvkobjs.alloc, orphaned_anim.vbo.buffer, orphaned_anim.vbo.alloc);
		}
	}

	//temp
	mvkobjs.cleanupQ.flush();

	vkDestroyImageView(mvkobjs.vkdevice.device, mvkobjs.rddepthimageview, nullptr);
	vmaDestroyImage(mvkobjs.alloc, mvkobjs.rddepthimage, mvkobjs.rddepthimagealloc);


	// NO VMA!!!! (idk if it's better or not but i couldnt figure out how to make it work without creating a dedicated separate device and pool)
	if (mvkobjs.obs_target.img) {
		vkDestroyImageView(mvkobjs.vkdevice.device, mvkobjs.obs_target.view, nullptr);
		vkDestroyImage(mvkobjs.vkdevice.device, mvkobjs.obs_target.img, nullptr);
		vkFreeMemory(mvkobjs.vkdevice.device, mvkobjs.obs_target.memory, nullptr);
		vkDestroySemaphore(mvkobjs.vkdevice.device, mvkobjs.obs_target.tl, nullptr);
	}

	if constexpr (rview::core::platform::is_windows) {
		// cleanup_obs_bridge();
		if (mvkobjs.feed)
			obs_bridge::cleanup();
	}

	if (rview::core::exrtex.at(0).img) {
		vkDestroyImageView(mvkobjs.vkdevice.device, rview::core::exrtex.at(0).imgview, nullptr);
		vkDestroySampler(mvkobjs.vkdevice.device, rview::core::exrtex.at(0).imgsampler, nullptr);
		vmaDestroyImage(mvkobjs.alloc, rview::core::exrtex.at(0).img, rview::core::exrtex.at(0).alloc);
	}

	vmaDestroyBuffer(mvkobjs.alloc, rview::core::global_materials.buffer, rview::core::global_materials.alloc);
	vmaDestroyBuffer(mvkobjs.alloc, rview::core::g_rawIndexSSBO.buffer, rview::core::g_rawIndexSSBO.alloc);
	vmaDestroyBuffer(mvkobjs.alloc, rview::core::g_primitiveRegistrySSBO.buffer, rview::core::g_primitiveRegistrySSBO.alloc);
	vmaDestroyBuffer(mvkobjs.alloc, rview::core::g_modelRegistrySSBO.buffer, rview::core::g_modelRegistrySSBO.alloc);
	vmaDestroyBuffer(mvkobjs.alloc, g_morphDeltaSSBO.buffer, g_morphDeltaSSBO.alloc);

	for (auto&& x : rview::core::globalCameraUBO)
		vmaDestroyBuffer(mvkobjs.alloc, x.buffer, x.alloc);

	for (auto&& x : rview::core::g_indirectCommandBuffers)
		vmaDestroyBuffer(mvkobjs.alloc, x.buffer, x.alloc);

	vmaDestroyBuffer(mvkobjs.alloc, rview::core::g_indirectCountBuffers.buffer, rview::core::g_indirectCountBuffers.alloc);

	for (auto&& x : rview::core::globalInstanceBuffers)
		vmaDestroyBuffer(mvkobjs.alloc, x.buffer, x.alloc);

	for (auto&& x : rview::core::globalEntityStateBuffers)
		vmaDestroyBuffer(mvkobjs.alloc, x.buffer, x.alloc);

	for (auto&& x : model_manager::g_gpu_joint_buffers) {
		if (x.buffer)
			vmaDestroyBuffer(mvkobjs.alloc, x.buffer, x.alloc);
	}

	for (auto&& x : g_morphWeightBuffers) {
		if (x.buffer)
			vmaDestroyBuffer(mvkobjs.alloc, x.buffer, x.alloc);
	}

	for (auto& [id, asset] : model_manager::g_cpuModels) {
		if (asset.geometryVBO.buffer) {
			vmaDestroyBuffer(mvkobjs.alloc, asset.geometryVBO.buffer, asset.geometryVBO.alloc);
		}
	}

	vkDestroyDescriptorPool(mvkobjs.vkdevice.device, rview::core::global_materials.dedicated_pool, VK_NULL_HANDLE);

	for (const auto& i : model_manager::g_cpuModels) {
		for (const auto& j : i.second.textures) {
			vmaDestroyImage(mvkobjs.alloc, j.img, j.alloc);
			vkDestroyImageView(mvkobjs.vkdevice.device, j.imgview, nullptr);
		}
	}

	iclean();
	poses::clean();
	bodies::clean();
	rays::sclean(mvkobjs);
	rays::tclean(mvkobjs);
	bury(mvkobjs);

	for (auto& dead : g_asset_death_row) {
		rays::sfree(mvkobjs, dead.as, dead.asbuf);

		if (dead.vbo.buffer != VK_NULL_HANDLE) {
			vmaDestroyBuffer(mvkobjs.alloc, dead.vbo.buffer, dead.vbo.alloc);
		}

		for (auto& tex : dead.textures) {
			vmaDestroyImage(mvkobjs.alloc, tex.img, tex.alloc);
			vkDestroyImageView(mvkobjs.vkdevice.device, tex.imgview, nullptr);
		}
	}

	g_asset_death_row.clear();

	for (uint32_t i = 1; i < model_manager::AnimPoolRegistry::MAX_POOLS; ++i) {
		if (model_manager::g_animPoolRegistry.is_active[i]) {
			auto& pool = model_manager::g_animPoolRegistry.pools[i];

			if (pool.bakedAnimVBO.buffer != VK_NULL_HANDLE) {
				vmaDestroyBuffer(mvkobjs.alloc, pool.bakedAnimVBO.buffer, pool.bakedAnimVBO.alloc);
				pool.bakedAnimVBO.buffer = VK_NULL_HANDLE;
			}
		}
	}

	for (model_manager::pfin in; model_manager::g_framesin.pop(in);)
		vmaDestroyBuffer(mvkobjs.alloc, in.vbo.buffer, in.vbo.alloc);

	for (const auto& [_, pf] : model_manager::g_frames)
		vmaDestroyBuffer(mvkobjs.alloc, pf.vbo.buffer, pf.vbo.alloc);

	model_manager::g_frames.clear();

	model_manager::g_cpuModels.clear();
	gexitq.fdie();
	std::ranges::for_each(mvkobjs.sbelts, [&mvkobjs](auto& x) { x.free(mvkobjs.alloc); });

	StagingBelt* workerBelt = nullptr;
	while (g_worker_belts.pop(workerBelt)) {
		workerBelt->free(mvkobjs.alloc);
		delete workerBelt;
	}

	if constexpr (rdebug::is_active) {
		char* statsString = nullptr;
		vmaBuildStatsString(mvkobjs.alloc, &statsString, true);

		if (statsString) {
			std::cout << "=== VMA REPORT !! ===" << std::endl;
			std::cout << statsString << std::endl;
			std::cout << "=======================" << std::endl;
			vmaFreeStatsString(mvkobjs.alloc, statsString);
		}
	}

	vmaDestroyAllocator(mvkobjs.alloc);
	mvkobjs.schain.destroy_image_views(mvkobjs.schainimgviews);
	vkb::destroy_swapchain(mvkobjs.schain);
	if (g_gpuQueryPool != VK_NULL_HANDLE) {
		vkDestroyQueryPool(mvkobjs.vkdevice.device, g_gpuQueryPool, nullptr);
		g_gpuQueryPool = VK_NULL_HANDLE;
		g_gpuTimestampPeriod = 0.0f;
		for (bool& u : g_gpuQueryUsed)
			u = false;
	}
	vkb::destroy_device(mvkobjs.vkdevice);
	vkb::destroy_surface(mvkobjs.inst.instance, mvkobjs.surface);
	vkb::destroy_instance(mvkobjs.inst);
}

void vkrenderer::setsize(rvkbucket& mvkobjs, unsigned int w, unsigned int h) {
	mvkobjs.width = w;
	mvkobjs.height = h;

	if (!w || !h)
		persviewproj.at(1) = glm::perspectiveZO(glm::radians(static_cast<float>(mvkobjs.schain.extent.width)),
												static_cast<float>(mvkobjs.schain.extent.height) / static_cast<float>(mvkobjs.height),
												2.0f,
												1.0f);
	else
		persviewproj.at(1) =
			glm::perspectiveZO(rview::core::fov, static_cast<float>(mvkobjs.width) / static_cast<float>(mvkobjs.height), 2000.0f, 0.002f);
}
bool vkrenderer::create_obs_target(rvkbucket& mvkobjs) {
	if (!mvkobjs.feed)
		return true;

	if constexpr (rview::core::platform::is_windows) {
		VkPhysicalDeviceIDProperties idProps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
		VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
		props2.pNext = &idProps;
		vkGetPhysicalDeviceProperties2(mvkobjs.vkdevice.physical_device, &props2);

		if (!idProps.deviceLUIDValid) {
			std::cerr << "Vulkan side: Device lacks valid LUID." << std::endl;
			return false;
		}

		mvkobjs.obs_target.shared_handle =
			obs_bridge::create_d3d_shared_texture(mvkobjs.obs_target.width, mvkobjs.obs_target.height, idProps.deviceLUID);

		if (!mvkobjs.obs_target.shared_handle)
			return false;

		if (!obs_bridge::create_fence(mvkobjs.vkdevice.device, &mvkobjs.obs_target.tl))
			return false;

		VkExternalMemoryHandleTypeFlagBitsKHR handleType =
			obs_bridge::use_d3d12 ? VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT_KHR : VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;

		VkExternalMemoryImageCreateInfo extMemInfo{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
		extMemInfo.handleTypes = handleType;

		VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		imageInfo.pNext = &extMemInfo;
		imageInfo.imageType = VK_IMAGE_TYPE_2D;
		imageInfo.format = VK_FORMAT_B8G8R8A8_SRGB;
		imageInfo.extent = {mvkobjs.obs_target.width, mvkobjs.obs_target.height, 1};
		imageInfo.mipLevels = 1;
		imageInfo.arrayLayers = 1;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.usage =
			VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

		if (vkCreateImage(mvkobjs.vkdevice.device, &imageInfo, nullptr, &mvkobjs.obs_target.img) != VK_SUCCESS) {
			return false;
		}

		VkMemoryRequirements memReqs;
		vkGetImageMemoryRequirements(mvkobjs.vkdevice.device, mvkobjs.obs_target.img, &memReqs);

		void* os_import_info = obs_bridge::get_vulkan_import_info(mvkobjs.obs_target.shared_handle);

		VkMemoryDedicatedAllocateInfo dedicatedAllocInfo{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
		dedicatedAllocInfo.pNext = os_import_info;
		dedicatedAllocInfo.image = mvkobjs.obs_target.img;
		dedicatedAllocInfo.buffer = VK_NULL_HANDLE;

		auto find_memory_type = [&](uint32_t typeFilter, VkMemoryPropertyFlags properties) -> uint32_t {
			VkPhysicalDeviceMemoryProperties memProperties;
			vkGetPhysicalDeviceMemoryProperties(mvkobjs.vkdevice.physical_device, &memProperties);

			for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
				if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & properties) == properties) {
					return i;
				}
			}

			return 0;
		};

		VkMemoryAllocateInfo allocInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
		allocInfo.pNext = &dedicatedAllocInfo;
		allocInfo.allocationSize = memReqs.size;
		allocInfo.memoryTypeIndex = find_memory_type(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

		if (vkAllocateMemory(mvkobjs.vkdevice.device, &allocInfo, nullptr, &mvkobjs.obs_target.memory) != VK_SUCCESS) {
			return false;
		}

		vkBindImageMemory(mvkobjs.vkdevice.device, mvkobjs.obs_target.img, mvkobjs.obs_target.memory, 0);

		VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		viewInfo.image = mvkobjs.obs_target.img;
		viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = VK_FORMAT_B8G8R8A8_SRGB;
		viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		viewInfo.subresourceRange.baseMipLevel = 0;
		viewInfo.subresourceRange.levelCount = 1;
		viewInfo.subresourceRange.baseArrayLayer = 0;
		viewInfo.subresourceRange.layerCount = 1;

		if (vkCreateImageView(mvkobjs.vkdevice.device, &viewInfo, nullptr, &mvkobjs.obs_target.view) != VK_SUCCESS) {
			return false;
		}
	} else {
		VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		imageInfo.imageType = VK_IMAGE_TYPE_2D;
		imageInfo.format = VK_FORMAT_B8G8R8A8_SRGB;
		imageInfo.extent = {mvkobjs.obs_target.width, mvkobjs.obs_target.height, 1};
		imageInfo.mipLevels = 1;
		imageInfo.arrayLayers = 1;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.usage =
			VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

		if (vkCreateImage(mvkobjs.vkdevice.device, &imageInfo, nullptr, &mvkobjs.obs_target.img) != VK_SUCCESS)
			return false;

		VkMemoryRequirements memReqs;
		vkGetImageMemoryRequirements(mvkobjs.vkdevice.device, mvkobjs.obs_target.img, &memReqs);

		VkPhysicalDeviceMemoryProperties memProperties;
		vkGetPhysicalDeviceMemoryProperties(mvkobjs.vkdevice.physical_device, &memProperties);

		const auto fits = [&](uint32_t i) {
			return (memReqs.memoryTypeBits & (1u << i)) && (memProperties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		};

		uint32_t mtype = 0;

		while (mtype < memProperties.memoryTypeCount && !fits(mtype))
			++mtype;

		if (mtype == memProperties.memoryTypeCount)
			return false;

		VkMemoryDedicatedAllocateInfo dedicatedAllocInfo{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
		dedicatedAllocInfo.image = mvkobjs.obs_target.img;

		VkMemoryAllocateInfo allocInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
		allocInfo.pNext = &dedicatedAllocInfo;
		allocInfo.allocationSize = memReqs.size;
		allocInfo.memoryTypeIndex = mtype;

		if (vkAllocateMemory(mvkobjs.vkdevice.device, &allocInfo, nullptr, &mvkobjs.obs_target.memory) != VK_SUCCESS)
			return false;

		if (vkBindImageMemory(mvkobjs.vkdevice.device, mvkobjs.obs_target.img, mvkobjs.obs_target.memory, 0) != VK_SUCCESS)
			return false;

		VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		viewInfo.image = mvkobjs.obs_target.img;
		viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = VK_FORMAT_B8G8R8A8_SRGB;
		viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		viewInfo.subresourceRange.baseMipLevel = 0;
		viewInfo.subresourceRange.levelCount = 1;
		viewInfo.subresourceRange.baseArrayLayer = 0;
		viewInfo.subresourceRange.layerCount = 1;

		if (vkCreateImageView(mvkobjs.vkdevice.device, &viewInfo, nullptr, &mvkobjs.obs_target.view) != VK_SUCCESS)
			return false;
	}

	return true;
}
// Vulkan to DX (MASSIVE FAILURE)
// bool vkrenderer::create_obs_target(rvkbucket& mvkobjs) {
//     VkExternalMemoryImageCreateInfo extMemInfo{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
//     extMemInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_HEAP_BIT_KHR;
//     VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
//     imageInfo.pNext = &extMemInfo;
//     imageInfo.imageType = VK_IMAGE_TYPE_2D;
//     imageInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
//     imageInfo.extent = { mvkobjs.obs_target.width, mvkobjs.obs_target.height, 1 };
//     imageInfo.mipLevels = 1;
//     imageInfo.arrayLayers = 1;
//     imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
//     imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
//     imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
//     if (vkCreateImage(mvkobjs.vkdevice.device, &imageInfo, nullptr, &mvkobjs.obs_target.img) != VK_SUCCESS) {
//         return false;
//     }
//     auto find_memory_type = [&](uint32_t typeFilter, VkMemoryPropertyFlags properties) -> uint32_t {
//         VkPhysicalDeviceMemoryProperties memProperties;
//         vkGetPhysicalDeviceMemoryProperties(mvkobjs.vkdevice.physical_device, &memProperties);
//         for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
//             if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & properties) == properties) {
//                 return i;
//             }
//         }
//         return 0;
//     };
// 	VkMemoryRequirements memReqs;
// 	vkGetImageMemoryRequirements(mvkobjs.vkdevice.device, mvkobjs.obs_target.img, &memReqs);
// 	VkMemoryDedicatedAllocateInfo dedicatedAllocInfo{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
// 	dedicatedAllocInfo.image = mvkobjs.obs_target.img;
// 	dedicatedAllocInfo.buffer = VK_NULL_HANDLE;
// 	void* os_export_info = vkrenderer::get_os_export_memory_info();
// 	VkExportMemoryAllocateInfo exportAllocInfo{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
// 	exportAllocInfo.pNext = os_export_info;
// 	exportAllocInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_HEAP_BIT_KHR;
// 	dedicatedAllocInfo.pNext = &exportAllocInfo;
// 	VkMemoryAllocateInfo allocInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
// 	allocInfo.pNext = &dedicatedAllocInfo;
// 	allocInfo.allocationSize = memReqs.size;
// 	allocInfo.memoryTypeIndex = find_memory_type(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
// 	if (vkAllocateMemory(mvkobjs.vkdevice.device, &allocInfo, nullptr, &mvkobjs.obs_target.memory) != VK_SUCCESS) {
// 		return false;
// 	}
// 	vkBindImageMemory(mvkobjs.vkdevice.device, mvkobjs.obs_target.img, mvkobjs.obs_target.memory, 0);
//     VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
//     viewInfo.image = mvkobjs.obs_target.img;
//     viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
//     viewInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
//     viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
//     viewInfo.subresourceRange.baseMipLevel = 0;
//     viewInfo.subresourceRange.levelCount = 1;
//     viewInfo.subresourceRange.baseArrayLayer = 0;
//     viewInfo.subresourceRange.layerCount = 1;
//     if (vkCreateImageView(mvkobjs.vkdevice.device, &viewInfo, nullptr, &mvkobjs.obs_target.view) != VK_SUCCESS) {
//         return false;
//     }
// 	mvkobjs.obs_target.shared_handle = vkrenderer::extract_vulkan_win32_handle(mvkobjs.vkdevice.device, mvkobjs.obs_target.memory);
//     if (!mvkobjs.obs_target.shared_handle) {
//         std::cerr << "[Fatal] Vulkan side: Failed to extract NT handle." << std::endl;
//         return false;
//     }
//     VkPhysicalDeviceIDProperties idProps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
//     VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
//     props2.pNext = &idProps;
//     vkGetPhysicalDeviceProperties2(mvkobjs.vkdevice.physical_device, &props2);
//     if (!idProps.deviceLUIDValid) {
//         std::cerr << "[Fatal] Vulkan side: Device lacks valid LUID." << std::endl;
//         return false;
//     }
//     if (!init_obs_bridge(mvkobjs.obs_target.shared_handle, mvkobjs.obs_target.width, mvkobjs.obs_target.height, idProps.deviceLUID)) {
//         return false;
//     }
//     return true;
// }

void vkrenderer::sdlevent(rvkbucket& mvkobjs, const SDL_Event& e) {
	switch (e.type) {
		case SDL_EVENT_WINDOW_MINIMIZED:
			[[unlikely]] {
				SDL_Event min_event;
				while (SDL_WaitEvent(&min_event)) {
					if (min_event.type == SDL_EVENT_WINDOW_RESTORED) {
						if constexpr (rview::core::platform::is_android) {
							if (!mvkobjs.surface) {
								SDL_Vulkan_CreateSurface(mvkobjs.wind, mvkobjs.inst, nullptr, &mvkobjs.surface);
							}
							recreateswapchain(mvkobjs);
						}
						break;
					}

					if (min_event.type == SDL_EVENT_QUIT) {
						mvkobjs.mshutdown = true;
						break;
					}
				}
				break;
			}
		case SDL_EVENT_QUIT:
			mvkobjs.mshutdown = true;
			break;
	}

	client::event(mvkobjs, e);
}
// && to avoid copy-constructor deleted errors
void vkrenderer::commitspawn(rdev& mvkobjs, VkCommandBuffer c, model_manager::StagingModelData&& drop) {
	gm.lspawn(drop.loadID);
	if (mvkobjs.transferQidx != mvkobjs.graphicsQidx) {
		std::vector<VkBufferMemoryBarrier2> acquires(drop.buffersToAcquire.size());
		for (size_t i = 0; i < drop.buffersToAcquire.size(); ++i) {
			acquires[i].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
			acquires[i].srcStageMask = VK_PIPELINE_STAGE_2_NONE;
			acquires[i].srcAccessMask = 0;
			acquires[i].dstStageMask =
				VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			acquires[i].dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
			acquires[i].srcQueueFamilyIndex = rays::on ? VK_QUEUE_FAMILY_IGNORED : mvkobjs.transferQidx;
			acquires[i].dstQueueFamilyIndex = rays::on ? VK_QUEUE_FAMILY_IGNORED : mvkobjs.graphicsQidx;
			acquires[i].buffer = drop.buffersToAcquire[i];
			acquires[i].offset = 0;
			acquires[i].size = VK_WHOLE_SIZE;
		}

		std::vector<VkImageMemoryBarrier2> imgAcquires(drop.imagesToAcquire.size());
		for (size_t i = 0; i < drop.imagesToAcquire.size(); ++i) {
			imgAcquires[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
			imgAcquires[i].srcStageMask = VK_PIPELINE_STAGE_2_NONE;
			imgAcquires[i].srcAccessMask = 0;
			imgAcquires[i].dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			imgAcquires[i].dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
			imgAcquires[i].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			imgAcquires[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			imgAcquires[i].srcQueueFamilyIndex = mvkobjs.transferQidx;
			imgAcquires[i].dstQueueFamilyIndex = mvkobjs.graphicsQidx;
			imgAcquires[i].image = drop.imagesToAcquire[i];
			imgAcquires[i].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		}

		VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
		dep.bufferMemoryBarrierCount = static_cast<uint32_t>(acquires.size());
		dep.pBufferMemoryBarriers = acquires.data();
		dep.imageMemoryBarrierCount = static_cast<uint32_t>(imgAcquires.size());
		dep.pImageMemoryBarriers = imgAcquires.data();

		vkCmdPipelineBarrier2(c, &dep);
	}
	uint32_t modelID = drop.assignedModelID;
	uint32_t defaultPool = drop.defaultPool;
	const model_manager::vrig* rig = nullptr;

	auto it = model_manager::g_cpuModels.find(modelID);
	if (it != model_manager::g_cpuModels.end()) {
		it->second.refCount += drop.requested_instances;

		if (modelID >= skinned.size())
			skinned.resize(modelID + 1);

		skinned[modelID] = it->second.isSkinned;

		if (rays::on)
			rays::sborn(modelID, it->second);

		if (defaultPool != model_manager::FALLBACK_POOL_HANDLE)
			rig = it->second.rig.get();

		if (auto* pool = model_manager::g_animPoolRegistry.GetPoolMutable(defaultPool)) {
			if (auto* pf = model_manager::pfind(*pool))
				model_manager::pwant(*pf);
		}

		if (model_manager::pinpools) {
			for (const uint32_t handle : it->second.defaultClips)
				model_manager::ppin(handle, true);
		}
	}

	for (uint32_t i = 0; i < drop.requested_instances; ++i) {
		model_manager::Entity new_ent = model_manager::g_registry.create_entity(modelID);
		if (!model_manager::g_registry.is_valid(new_ent))
			continue;

		uint32_t dense_idx = model_manager::g_registry.get_dense_index(new_ent);
		g_scene.poolHandles[dense_idx] = defaultPool;

		if (rig)
			model_manager::g_rigs.push_back({new_ent, defaultPool, rig});

		if (drop.demo_modifier) {
			drop.demo_modifier(i, drop.requested_instances, new_ent, drop.spawn_position);
		} else {
			model_manager::g_registry.position(new_ent) = drop.spawn_position;
		}
	}
}

void vkrenderer::spawnall(rdev& mvkobjs, VkCommandBuffer c) {
	for (auto& drop : g_activeDrops) {
		drop.stagingData.requested_instances = drop.instanceCount;
		drop.stagingData.spawn_position = drop.spawnPos;
		commitspawn(mvkobjs, c, std::move(drop.stagingData));
	}

	g_activeDrops.clear();
}

void vkrenderer::cancelspawn(uint32_t id) {
	uint32_t dropID = g_activeDrops[id].dropID;
	gctokens[dropID].store(true, std::memory_order_release);
	g_activeDrops.erase(g_activeDrops.begin() + id);
}

void vkrenderer::cancelall() {
	for (auto& drop : g_activeDrops) {
		gctokens[drop.dropID].store(true, std::memory_order_release);
	}

	g_activeDrops.clear();
}


float vkrenderer::navmesh(float x, float z) {
	return 0.0f;
}

glm::vec3 vkrenderer::navmeshnormal(float x, float z) {
	return glm::vec3{0.0f, 1.0f, 0.0f};
}

bool vkrenderer::iregs(rdev& mvkobjs) {
	constexpr uint32_t cap = AssetRegistry::MAXPRIMS;
	constexpr VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;

	g_assets.primitives.reserve(cap);
	g_assets.models.reserve(cap);
	model_manager::g_cpuModels.reserve(4096);

	if (!vkvbo::init(mvkobjs.alloc, rview::core::g_primitiveRegistrySSBO, cap * sizeof(PrimitiveMetadata), usage))
		return false;

	if (!vkvbo::init(mvkobjs.alloc, rview::core::g_modelRegistrySSBO, cap * sizeof(ModelMetadata), usage))
		return false;

	rview::core::g_primCapacity = cap;
	rview::core::g_modelCapacity = cap;

	playout::update_asset_descriptors(mvkobjs);

	return true;
}

void vkrenderer::sync_assets_to_gpu(VkCommandBuffer cmd, rdev& mvkobjs) {
	if (!g_assets.requiresUpload.load(std::memory_order_acquire))
		return;

	// never wait, try next frame
	std::unique_lock<std::mutex> lock(g_assets.registryMutex, std::try_to_lock);

	if (!lock.owns_lock())
		return;

	g_assets.requiresUpload.store(false, std::memory_order_release);

	StagingBelt& belt = mvkobjs.sbelts[rview::core::currentFrame];
	std::array<VkBufferMemoryBarrier2, 2> barriers;
	uint32_t nbars = 0;

	const auto gup = [&](const auto& src, const GpuBuffer& dst, uint32_t& off) {
		constexpr VkDeviceSize esize = sizeof(src[0]);
		const uint32_t count = static_cast<uint32_t>(src.size());

		if (off >= count)
			return true;

		const VkDeviceSize n = std::min<VkDeviceSize>(count - off, belt.room() / esize);

		if (n > 0) {
			const VkDeviceSize bytes = n * esize;
			const VkDeviceSize beltOffset = belt.reserve(bytes);
			std::memcpy(belt.mappedData + beltOffset, src.data() + off, bytes);
			vmaFlushAllocation(mvkobjs.alloc, belt.allocation, beltOffset, bytes);

			const VkBufferCopy tailRegion{beltOffset, off * esize, bytes};
			vkCmdCopyBuffer(cmd, belt.buffer, dst.buffer, 1, &tailRegion);
			off += static_cast<uint32_t>(n);

			VkBufferMemoryBarrier2 b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
			b.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			b.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
			b.buffer = dst.buffer;
			b.size = VK_WHOLE_SIZE;
			barriers[nbars++] = b;
		}

		if (off < count)
			g_assets.requiresUpload.store(true, std::memory_order_release);

		return off == count;
	};

	if (gup(g_assets.primitives, rview::core::g_primitiveRegistrySSBO, rview::core::g_primOffset))
		gup(g_assets.models, rview::core::g_modelRegistrySSBO, rview::core::g_modelOffset);

	if (nbars > 0) {
		VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
		dep.bufferMemoryBarrierCount = nbars;
		dep.pBufferMemoryBarriers = barriers.data();
		vkCmdPipelineBarrier2(cmd, &dep);
	}
}
template <bool W> bool vkrenderer::draw(rvkbucket& mvkobjs) {
	ZoneScoped;
	mscope mfs;
	static size_t faketick{0};
	faketick++;
	if (faketick % 2000 == 0)
		greaper.enqueue([]() noexcept { jdump(); });

	if constexpr (W && rview::core::platform::is_android) {
		if (!mvkobjs.surface || !mvkobjs.schain.swapchain) {
			SDL_Event e;
			while (SDL_PollEvent(&e)) {
				ImGui_ImplSDL3_ProcessEvent(&e);
				sdlevent(mvkobjs, e);
			}
			rview::core::cpu_relax();
			return true; // skip
		}
	}


	VkDeviceSize countOffset = rview::core::currentFrame * sizeof(uint32_t);
	gm.stage(mstage::fence);
	if (vkWaitForFences(mvkobjs.vkdevice.device, 1, &mvkobjs.fencez.at(rview::core::currentFrame), VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
		return false;
	}

	if (g_gpuQueryPool != VK_NULL_HANDLE && g_gpuQueryUsed[rview::core::currentFrame]) {
		uint64_t ts[NSTAMP] = {};
		const uint32_t n = g_gpuStamps[rview::core::currentFrame];
		VkResult qres = vkGetQueryPoolResults(mvkobjs.vkdevice.device,
											  g_gpuQueryPool,
											  static_cast<uint32_t>(NSTAMP * rview::core::currentFrame),
											  n,
											  sizeof(ts),
											  ts,
											  sizeof(uint64_t),
											  VK_QUERY_RESULT_64_BIT);
		bool ok = qres == VK_SUCCESS;

		for (uint32_t i = 1; ok && i < n; ++i)
			ok = ts[i] >= ts[i - 1];

		if (ok) {
			const auto ns = [](uint64_t d) static {
				return static_cast<uint64_t>(static_cast<double>(d) * static_cast<double>(g_gpuTimestampPeriod));
			};

			gm.gpu(ns(ts[n - 1] - ts[0]));

			for (uint32_t i = 1; i < n; ++i)
				gm.pass(g_gpuPasses[rview::core::currentFrame][i - 1], ns(ts[i] - ts[i - 1]));
		}
		g_gpuQueryUsed[rview::core::currentFrame] = false;
	}

	gm.stage(mstage::setup);
	// good spot as any
	mvkobjs.sbelts[rview::core::currentFrame].reset();

	auto& currentgraph = rview::core::frameGraphs[rview::core::currentFrame];
	currentgraph.clear();


	// mvkobjs.frameInstances.clear();


	VkCommandBuffer c = mvkobjs.cbuffers_graphics.at(0).at(rview::core::currentFrame);



	if (vkResetCommandBuffer(c, 0) != VK_SUCCESS)
		return false;

	VkCommandBufferBeginInfo cmdbgninfo{};
	cmdbgninfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	cmdbgninfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

	if (vkBeginCommandBuffer(c, &cmdbgninfo) != VK_SUCCESS)
		return false;

	if (g_gpuQueryPool != VK_NULL_HANDLE) {
		vkCmdResetQueryPool(c, g_gpuQueryPool, static_cast<uint32_t>(NSTAMP * rview::core::currentFrame), NSTAMP);
		vkCmdWriteTimestamp(c, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_gpuQueryPool, static_cast<uint32_t>(NSTAMP * rview::core::currentFrame));
		g_gpuStamps[rview::core::currentFrame] = 1;
	}


	double tick = static_cast<double>(SDL_GetTicksNS()) / 1e9;
	rview::core::tickdiff = tick - vkrenderer::mlasttick;
	rview::core::frametime = mframetimer.stop();
	mframetimer.start();

	uint32_t imgidx = 0;

	if constexpr (W) {
		if (mvkobjs.schain.extent.width == 0 || mvkobjs.schain.extent.height == 0)
			return true;

		gm.stage(mstage::acquire);
		const VkResult res = vkAcquireNextImageKHR(
			mvkobjs.vkdevice.device, mvkobjs.schain.swapchain, UINT64_MAX, mvkobjs.semaphorez[0][rview::core::currentFrame], VK_NULL_HANDLE, &imgidx);

		if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_ERROR_SURFACE_LOST_KHR) {
			if constexpr (rview::core::platform::is_android) {
				if (res == VK_ERROR_SURFACE_LOST_KHR) {
					vkb::destroy_surface(mvkobjs.inst.instance, mvkobjs.surface);
					mvkobjs.surface = VK_NULL_HANDLE;

					SDL_Event push_min;
					push_min.type = SDL_EVENT_WINDOW_MINIMIZED;
					SDL_PushEvent(&push_min);
					return true;
				}
			}
			return recreateswapchain(mvkobjs);
		} else {
			if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
				return false;
			}
		}
	}

	gm.stage(mstage::events);
	SDL_Event e;

	while (SDL_PollEvent(&e)) {
		if constexpr (W)
			ImGui_ImplSDL3_ProcessEvent(&e);
		sdlevent(mvkobjs, e);
	}

	gm.stage(mstage::intake);
	// maybe this is not worth it...
	model_manager::ProgressUpdate update;

	while (model_manager::g_progress_queue.pop(update)) {
		SDL_Log("[load %u] step %d", update.requestID, static_cast<int>(update.step));
		for (auto& drop : g_activeDrops) {
			if (drop.dropID == update.requestID) {
				drop.currentStep = update.step;
				break;
			}
		}
	}

	model_manager::StagingModelData ephemeralstage;

	while (pending_staging_models.pop(ephemeralstage)) {
		SDL_Log("[load %u] main thread received", ephemeralstage.dropID);
		if (ephemeralstage.skipui) {
			g_commit_queue.push_back(std::move(ephemeralstage));
		} else {
			for (auto& drop : g_activeDrops) {
				if (drop.dropID == ephemeralstage.dropID) {
					drop.stagingData = std::move(ephemeralstage);
					drop.parseFinished = true;
					break;
				}
			}
		}
	}

	gm.stage(mstage::commit);
	//couldnt think of somewhere better to leave this
	if (!g_commit_queue.empty()) {
		commitspawn(mvkobjs, c, std::move(g_commit_queue.front()));

		auto* deadStaging = new model_manager::StagingModelData(std::move(g_commit_queue.front()));
		g_commit_queue.erase(g_commit_queue.begin());

		greaper.enqueue([deadStaging]() noexcept { delete deadStaging; });
	}

	gm.stage(mstage::deathrow);
	model_manager::OrphanedAnimBuffer orphaned;

	while (model_manager::g_orphanedAnimBuffers.pop(orphaned)) {
		vkrenderer::CondemnedAsset dead;
		dead.vbo = orphaned.vbo;
		dead.bindlessID = orphaned.bindlessID;
		vkrenderer::g_asset_death_row.push_back(std::move(dead));
	}

	static constexpr uint32_t MAXDEAD = 16;
	const bool burying = g_burying.load(std::memory_order_acquire);

	for (int i = (int)g_asset_death_row.size() - 1, left = burying ? 0 : MAXDEAD; i >= 0; --i) {
		auto& dead = g_asset_death_row[i];

		if (dead.framesRemaining == 0) {
			if (left == 0)
				continue;

			--left;

			if (dead.bindlessID != 0xFFFFFFFF) {
				std::lock_guard<std::mutex> lock(rview::core::global_buffers.mtx);
				rview::core::global_buffers.free_slots.push(dead.bindlessID);
			}

			g_asset_graves.push_back(std::move(dead));
			g_asset_death_row[i] = std::move(g_asset_death_row.back());
			g_asset_death_row.pop_back();
		} else {
			dead.framesRemaining--;
		}
	}

	if (!burying && !g_asset_graves.empty()) {
		g_burying.store(true, std::memory_order_relaxed);
		gjobs.enqueue([&mvkobjs]() noexcept { bury(mvkobjs); });
	}

	gm.stage(mstage::kills);
	const bool anim_quiet = model_manager::AnimQuiet();
	gm.quiet(anim_quiet);

	if (anim_quiet) {
		const size_t norphans = model_manager::g_orphans.size();

		for (auto& kill : g_kill_queue) {
			std::erase_if(model_manager::g_rigs, [&kill](const model_manager::rinst& r) { return r.ent.handle == kill.entity.handle; });
			model_manager::g_registry.destroy_entity(kill.entity);
			auto it = model_manager::g_cpuModels.find(kill.modelID);

			if (it != model_manager::g_cpuModels.end()) {
				it->second.refCount--;

				if (it->second.refCount == 0) {
					model_manager::g_orphans.append_range(it->second.defaultClips);

					{
						std::lock_guard<std::mutex> lock(rview::core::global_materials.mtx);

						for (uint32_t matID : it->second.materialIDs) {
							rview::core::global_materials.free_slots.push(matID);
						}
					}

					vkrenderer::CondemnedAsset deadAsset;
					deadAsset.vbo = it->second.geometryVBO;
					deadAsset.textures = std::move(it->second.textures);

					if (!rays::sdies(kill.modelID, deadAsset))
						g_asset_death_row.push_back(std::move(deadAsset));

					auto* deadCPUAsset = new model_manager::CPUModelAsset(std::move(it->second));
					model_manager::g_cpuModels.erase(it);

					greaper.enqueue([deadCPUAsset]() noexcept { delete deadCPUAsset; });
				}
			}
		}

		g_kill_queue.clear();

		if (model_manager::g_orphans.size() != norphans || rview::core::global_frame_counter.load(std::memory_order_relaxed) % 64 == 0)
			model_manager::porphans();
	}

	client::frame(mvkobjs);
	swflip();
	const pswitch sw = g_switch;
	const elight sl = g_light;

	gm.stage(mstage::statechg);
	rview::core::global_frame_counter.fetch_add(1, std::memory_order_relaxed);

	model_manager::ProcessDeferredStateChanges(rview::core::global_frame_counter.load(std::memory_order_relaxed));
	model_manager::g_animPoolRegistry.SyncNames();

	gm.stage(mstage::quiet);
	if (anim_quiet) {
		model_manager::PoolMigrationReq migReq;
		std::vector<uint32_t>* bakeBatch = nullptr;
		constexpr size_t BAKE_BATCH = 32;

		auto flushBakeBatch = [&]() {
			if (!bakeBatch)
				return;

			auto* batch = bakeBatch;
			bakeBatch = nullptr;

			gjobs.enqueue(
				[batch, &mvkobjs]() noexcept {
					ZoneScopedN("uibake");
					try {
						size_t stagingBytes = 0;

						for (uint32_t handle : *batch) {
							if (auto* p = model_manager::g_animPoolRegistry.GetPoolMutable(handle))
								stagingBytes += p->finalJointDQs.size() * sizeof(DualQuatScale);
						}

						model_manager::ChunkUploader uploader(mvkobjs, stagingBytes);

						for (uint32_t handle : *batch) {
							auto* p = model_manager::g_animPoolRegistry.GetPoolMutable(handle);
							if (!p)
								continue;

							// ===================
							//    HEAVY BAKING   |
							// ===================

							size_t byteSize = p->finalJointDQs.size() * sizeof(DualQuatScale);
							if (byteSize == 0)
								continue;

							size_t alignedSize = (byteSize + 255) & ~255;
							GpuBuffer targetVBO;
							vkvbo::init(mvkobjs.alloc, targetVBO, alignedSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
							uploader.upload(targetVBO, p->finalJointDQs.data(), byteSize);
							p->bakedAnimVBO = targetVBO;
						}

						uploader.flush();
					} catch (const std::exception& e) {
						std::cerr << "anim bake failed: " << e.what() << "\n";
					}

					for (uint32_t handle : *batch) {
						while (!model_manager::g_poolUploadQueue.push({handle})) {
							rview::core::cpu_relax();
						}
					}

					delete batch;
				},
				jprio::low);
		};

		while (model_manager::g_poolMigrationQueue.pop(migReq)) {
			auto* pool = model_manager::g_animPoolRegistry.GetPoolMutable(migReq.poolHandle);

			if (!pool || pool->migrationState != model_manager::PoolMigrationState::STABLE)
				continue;

			if (migReq.targetDomain == model_manager::ExecutionDomain::GPU_BAKED && pool->bakedAnimVBO.buffer == VK_NULL_HANDLE) {
				pool->migrationState = model_manager::PoolMigrationState::MIGRATING_TO_GPU;

				if (!bakeBatch) {
					bakeBatch = new std::vector<uint32_t>();
					bakeBatch->reserve(BAKE_BATCH);
				}

				bakeBatch->push_back(migReq.poolHandle);

				if (bakeBatch->size() == BAKE_BATCH)
					flushBakeBatch();
			} else if (migReq.targetDomain == model_manager::ExecutionDomain::CPU_BAKED && pool->bakedAnimVBO.buffer != VK_NULL_HANDLE) {
				if (pool->globalJointOffset < model_manager::MAX_SAFE_JOINTS) {
					const uint32_t jointOffset = model_manager::g_animPoolRegistry.jointAlloc.allocate(pool->jointCount);

					if (jointOffset == 0xFFFFFFFF)
						continue;

					pool->globalJointOffset = jointOffset;
				}

				++model_manager::g_cpu_baked_pools;

				vkrenderer::CondemnedAsset deadAsset;
				deadAsset.vbo = pool->bakedAnimVBO;
				deadAsset.bindlessID = pool->bakedBindlessID;
				vkrenderer::g_asset_death_row.push_back(std::move(deadAsset));

				pool->bakedAnimVBO.buffer = VK_NULL_HANDLE;
				pool->bakedBindlessID = 0xFFFFFFFF;
				pool->pipelineFlags = model_manager::ANIM_FLAG_CPU_BAKED;
				pool->domain = model_manager::ExecutionDomain::CPU_BAKED;
			}
		}

		flushBakeBatch();

		model_manager::PoolPurgeReq purgeReq;
		static std::vector<model_manager::PoolPurgeReq> busyPurges;
		busyPurges.clear();

		while (model_manager::g_poolPurgeQueue.pop(purgeReq)) {
			auto* pool = model_manager::g_animPoolRegistry.GetPoolMutable(purgeReq.poolHandle);

			if (pool && pool->migrationState != model_manager::PoolMigrationState::STABLE) {
				busyPurges.push_back(purgeReq);
				continue;
			}

			if (pool && pool->retainCpuData) {
				pool->retainCpuData = false;

				model_manager::PurgePoolCPUDataAsync(*pool);
			}
		}

		for (const auto& busy : busyPurges) {
			model_manager::g_poolPurgeQueue.push(busy);
		}

		model_manager::PoolUploadReq upReq;

		while (model_manager::g_poolUploadQueue.pop(upReq)) {
			auto* pool = model_manager::g_animPoolRegistry.GetPoolMutable(upReq.poolHandle);
			if (!pool || pool->migrationState != model_manager::PoolMigrationState::MIGRATING_TO_GPU)
				continue;

			if (pool->condemned || pool->bakedAnimVBO.buffer == VK_NULL_HANDLE) {
				pool->migrationState = model_manager::PoolMigrationState::STABLE;

				if (pool->condemned)
					model_manager::g_animPoolRegistry.DestroyPools(&upReq.poolHandle, 1);

				continue;
			}

			uint32_t newID;
			{
				std::lock_guard<std::mutex> lock(rview::core::global_buffers.mtx);
				if (!rview::core::global_buffers.free_slots.empty()) {
					newID = rview::core::global_buffers.free_slots.front();
					rview::core::global_buffers.free_slots.pop();
				} else {
					newID = rview::core::globalBufferCounter.fetch_add(1, std::memory_order_relaxed);
				}
			}
			pool->bakedBindlessID = newID;

			VkDescriptorBufferInfo bufInfo{pool->bakedAnimVBO.buffer, 0, pool->bakedAnimVBO.size};
			VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
			write.dstSet = rview::core::globalBindlessSet;
			write.dstBinding = 19;
			write.dstArrayElement = pool->bakedBindlessID;
			write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			write.descriptorCount = 1;
			write.pBufferInfo = &bufInfo;

			{ vkUpdateDescriptorSets(mvkobjs.vkdevice.device, 1, &write, 0, nullptr); }

			if (mvkobjs.transferQidx != mvkobjs.graphicsQidx) {
				VkBufferMemoryBarrier2 abarrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
				abarrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
				abarrier.srcAccessMask = VK_ACCESS_2_NONE;
				abarrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
				abarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
				abarrier.srcQueueFamilyIndex = mvkobjs.transferQidx;
				abarrier.dstQueueFamilyIndex = mvkobjs.graphicsQidx;
				abarrier.buffer = pool->bakedAnimVBO.buffer;
				abarrier.offset = 0;
				abarrier.size = VK_WHOLE_SIZE;

				VkDependencyInfo dinfo{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
				dinfo.bufferMemoryBarrierCount = 1;
				dinfo.pBufferMemoryBarriers = &abarrier;

				vkCmdPipelineBarrier2(c, &dinfo);
			}

			if (!pool->finalJointDQs.empty())
				model_manager::reap(std::move(pool->finalJointDQs));

			model_manager::g_animPoolRegistry.jointAlloc.free(pool->globalJointOffset, pool->jointCount);
			pool->globalJointOffset = model_manager::UNIVERSAL_SAFE_JOINT_OFFSET;

			pool->pipelineFlags = model_manager::ANIM_FLAG_GPU_BAKED;
			pool->domain = model_manager::ExecutionDomain::GPU_BAKED;
			pool->migrationState = model_manager::PoolMigrationState::STABLE;
		}
	}

	gm.stage(mstage::poolprep);
	model_manager::parrive(mvkobjs, c);
	rays::sarrive(mvkobjs, c);
	uint32_t write_frame = rview::core::currentFrame;
	uint32_t read_frame = (rview::core::currentFrame + rview::core::MAX_FRAMES_IN_FLIGHT - 1) % rview::core::MAX_FRAMES_IN_FLIGHT;

	model_manager::MarkPoolsInUse();

	if (model_manager::g_anim_jobs_pending[read_frame].load(std::memory_order_acquire) == 0) {
		model_manager::CatchUpPools(read_frame);
		model_manager::uattachments();
		model_manager::reval(read_frame);
		model_manager::ujoints(mvkobjs.alloc, read_frame);
	}

	gm.stage(mstage::dispatch);
	model_manager::g_anim_time_accumulator += rview::core::tickdiff;

	if (model_manager::g_anim_jobs_pending[write_frame].load(std::memory_order_acquire) == 0) {
		model_manager::djobs(model_manager::g_anim_time_accumulator, write_frame);
		model_manager::g_anim_time_accumulator = 0.0f;
	}

	gm.stage(mstage::instances);
	const bool shadows = rays::on && sw.light && sw.shadows && sl.amount > 0.0f && g_env.n > 0;
	const bool traced = shadows || (rays::on && sw.view == pview::rays);
	const bool nview = sw.view == pview::normal || sw.view == pview::lift;
	const bool wantdepth = shadows || nview;
	const bool wantskin = sw.avatars || wantdepth || traced;
	const VkPipeline skinp = wantskin ? pline::pget(mvkobjs, playout::skpline, playout::mkskin) : VK_NULL_HANDLE;
	poses::bufs* const pbufs = wantskin ? poses::get(mvkobjs) : nullptr;
	poses::open(skinp != VK_NULL_HANDLE ? pbufs : nullptr,
				persviewproj[1] * persviewproj[0],
				rview::core::camwpos,
				traced ? static_cast<float>(g_aknobs.reach) : 0.0f);
	const uint32_t ninst = uinstances(mvkobjs.alloc, mvkobjs.vkdevice.device, read_frame, wantskin);
	poses::close(mvkobjs.alloc);
	bodies::pick(mvkobjs, traced);
	model_manager::psweep();
	isweep();
	poses::sweep();
	bodies::sweep();
	model_manager::pflush(mvkobjs);
	rays::sflush(mvkobjs, sw.structs || traced);
	rays::ssweep(sw.structs || traced);
	gm.stage(mstage::assetsync);
	sync_assets_to_gpu(c, mvkobjs);
	gm.stage(mstage::record);

	const rpic pic = [&] {
		if constexpr (W)
			return rpic{mvkobjs.schainimgs.at(imgidx), mvkobjs.schainimgviews.at(imgidx), mvkobjs.schain.extent, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
		else
			return rpic{mvkobjs.obs_target.img, mvkobjs.obs_target.view, mvkobjs.ext, VK_IMAGE_LAYOUT_GENERAL};
	}();
	gm.fsize(pic.ext.width, pic.ext.height);

	{
		smat4 rel = persviewproj[0];
		rel[3] = svec4{0.0f, 0.0f, 0.0f, 1.0f};
		const svec2 ext{static_cast<float>(pic.ext.width), static_cast<float>(pic.ext.height)};

		cams cam{.view = persviewproj[0],
				 .projection = persviewproj[1],
				 .camPos = rview::core::camwpos,
				 ._pad = 0.0f,
				 .invrel = glm::inverse(persviewproj[1] * rel),
				 .screen = svec4{ext, 1.0f / ext},
				 .eamount = g_env.n != 0 ? sl.amount : 0.0f,
				 .nlight = g_env.n,
				 .nray = std::min(sl.dirs, g_env.n),
				 ._pad2 = 0};
		std::ranges::copy(g_env.dir, cam.edir);
		std::ranges::copy(g_env.col, cam.ecol);
		std::memcpy(rview::core::globalCameraUBO[rview::core::currentFrame].mapped_data, &cam, sizeof(cam));

		vmaFlushAllocation(mvkobjs.alloc, rview::core::globalCameraUBO[rview::core::currentFrame].alloc, 0, VK_WHOLE_SIZE);
	}

	// let that sync in
	rimg(rres::colour, pic.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT);
	rimg(rres::depth, mvkobjs.rddepthimage, VK_IMAGE_ASPECT_DEPTH_BIT);
	rbuf(rres::draws, rview::core::g_indirectCommandBuffers[rview::core::currentFrame].buffer);
	rbuf(rres::ndraws, rview::core::g_indirectCountBuffers.buffer);
	rbuf(rres::insts, rview::core::globalInstanceBuffers[rview::core::currentFrame].buffer);

	rays::ttop* const top = traced ? rays::tget(mvkobjs) : nullptr;
	const VkPipeline rowp = traced ? pline::pget(mvkobjs, playout::rowpline, playout::mkrows) : VK_NULL_HANDLE;
	const VkPipeline rayp = traced && sw.view == pview::rays ? pline::pget(mvkobjs, playout::rayview, playout::mkrays) : VK_NULL_HANDLE;
	const bool rready = top != nullptr && rowp != VK_NULL_HANDLE;

	const rpict* const norm = wantdepth ? iget(mvkobjs, normpic, pic.ext) : nullptr;
	const VkPipeline normp = wantdepth ? pline::pget(mvkobjs, playout::normpline, playout::mknorm) : VK_NULL_HANDLE;
	const bool dready = norm != nullptr && normp != VK_NULL_HANDLE;

	const VkPipeline litp = sw.light ? pline::pget(mvkobjs, playout::litpline, playout::mklit) : VK_NULL_HANDLE;
	const VkPipeline maskp = shadows ? pline::pget(mvkobjs, playout::maskpline, playout::mkmask) : VK_NULL_HANDLE;
	const rpict* const mask = shadows ? iget(mvkobjs, maskpic, pic.ext) : nullptr;
	const bool mready = rready && dready && litp != VK_NULL_HANDLE && maskp != VK_NULL_HANDLE && mask != nullptr;

	const bool bends = poses::g_nlist != 0;
	const VkDeviceAddress paddr = bends ? pbufs->lists[rview::core::currentFrame].address + poses::STARTS : 0;
	const VkDeviceAddress saddr = bends ? pbufs->skins.address : 0;
	const VkDeviceAddress haddr = bends ? pbufs->lists[rview::core::currentFrame].address + poses::HOMES : 0;
	const rneed sneed = bends ? rneed{rres::skins, ruse::vread} : rneed{rres::insts, ruse::vread};

	if (bends) {
		rshare(rres::skins, pbufs->skins.buffer);

		currentgraph.add_pass(mpass::skin, {{rres::skins, ruse::cwrite}}, [c, skinp] { poses::run(c, skinp); });
	}

	if (mready || (rready && rayp != VK_NULL_HANDLE)) {
		rshare(rres::rows, top->rows.buffer);

		if (!bodies::g_ups.empty())
			currentgraph.add_pass(mpass::bodies, {{rres::skins, ruse::bread}, {rres::bodies, ruse::bwrite}}, [c] { bodies::run(c); });

		currentgraph.add_pass(mpass::rows, {{rres::rows, ruse::cwrite}}, [c, top, rowp, ninst, haddr] {
			rays::trows(c, *top, rowp, ninst, rview::core::currentFrame, haddr, poses::g_nlist);
		});

		currentgraph.add_pass(mpass::top,
							  {{rres::rows, ruse::bread}, {rres::top, ruse::bwrite}, {rres::bodies, ruse::sread}},
							  [c, top, ninst] { rays::tbuild(c, *top, ninst); });
	}

	const auto vscope = [&mvkobjs, &pic, c](VkImageView view, VkAttachmentLoadOp load, bool z) {
		VkViewport viewport{};
		viewport.x = 0.0f;
		viewport.y = static_cast<float>(pic.ext.height);
		viewport.width = static_cast<float>(pic.ext.width);
		viewport.height = -static_cast<float>(pic.ext.height);
		viewport.minDepth = 0.0f;
		viewport.maxDepth = 1.0f;

		VkRect2D scissor{};
		scissor.offset = {0, 0};
		scissor.extent = pic.ext;

		VkRenderingAttachmentInfo color_attach{};
		color_attach.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		color_attach.imageView = view;
		color_attach.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
		color_attach.loadOp = load;
		color_attach.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		color_attach.clearValue = {{{0.0f, 0.0f, 0.0f, 0.0f}}};

		VkRenderingAttachmentInfo depth_attach{};
		depth_attach.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		depth_attach.imageView = mvkobjs.rddepthimageview;
		depth_attach.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
		depth_attach.loadOp = load;
		depth_attach.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		depth_attach.clearValue = {.depthStencil = {0.0f, 0}};

		VkRenderingInfo render_info{};
		render_info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
		render_info.renderArea = scissor;
		render_info.layerCount = 1;
		render_info.colorAttachmentCount = 1;
		render_info.pColorAttachments = &color_attach;
		render_info.pDepthAttachment = z ? &depth_attach : nullptr;

		vkCmdBeginRendering(c, &render_info);
		vkCmdSetViewport(c, 0, 1, &viewport);
		vkCmdSetScissor(c, 0, 1, &scissor);
	};

	const auto bscope = [&vscope, &pic](VkAttachmentLoadOp load, bool z) { vscope(pic.view, load, z); };

	currentgraph.add_pass(
		mpass::cull, {{rres::ndraws, ruse::cwrite}, {rres::draws, ruse::cwrite}, {rres::insts, ruse::cwrite}}, [c, countOffset, ninst, paddr] {
			vkCmdFillBuffer(c, rview::core::g_indirectCountBuffers.buffer, countOffset, sizeof(uint32_t), 0);

			VkBufferMemoryBarrier2 fillBarrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
			fillBarrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			fillBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			fillBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			fillBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
			fillBarrier.buffer = rview::core::g_indirectCountBuffers.buffer;
			fillBarrier.size = sizeof(uint32_t);

			VkDependencyInfo fillDep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
			fillDep.bufferMemoryBarrierCount = 1;
			fillDep.pBufferMemoryBarriers = &fillBarrier;
			vkCmdPipelineBarrier2(c, &fillDep);

			if (ninst == 0)
				return;

			vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, rview::core::globalcullpline);
			vkCmdBindDescriptorSets(
				c, VK_PIPELINE_BIND_POINT_COMPUTE, rview::core::globalPipelineLayout, 0, 1, &rview::core::globalBindlessSet, 0, nullptr);

			vkpushconstants pc{};
			pc.stride = ninst;
			pc.frameIndex = rview::core::currentFrame;
			pc.nposes = poses::g_nlist;
			pc.starts = paddr;
			vkCmdPushConstants(c,
							   rview::core::globalPipelineLayout,
							   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
							   0,
							   sizeof(vkpushconstants),
							   &pc);

			vkCmdDispatch(c, (ninst + 63) / 64, 1, 1);
		});

	const auto dlist = [&vscope, c, countOffset, saddr](VkImageView view, VkPipeline p, uint32_t mode = 0) {
		vscope(view, VK_ATTACHMENT_LOAD_OP_CLEAR, true);

		vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
		vkCmdBindDescriptorSets(
			c, VK_PIPELINE_BIND_POINT_GRAPHICS, rview::core::globalPipelineLayout, 0, 1, &rview::core::globalBindlessSet, 0, nullptr);

		vkpushconstants pc_mdi{};
		pc_mdi.frameIndex = rview::core::currentFrame;
		pc_mdi.mode = mode;
		pc_mdi.skins = saddr;
		vkCmdPushConstants(c,
						   rview::core::globalPipelineLayout,
						   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
						   0,
						   sizeof(vkpushconstants),
						   &pc_mdi);

		vkCmdDrawIndirectCount(c,
							   rview::core::g_indirectCommandBuffers[rview::core::currentFrame].buffer,
							   0,
							   rview::core::g_indirectCountBuffers.buffer,
							   countOffset,
							   MAXDRAWS,
							   sizeof(VkDrawIndirectCommand));

		vkCmdEndRendering(c);
	};

	if (mready || (dready && nview)) {
		rimg(rres::normal, norm->img, VK_IMAGE_ASPECT_COLOR_BIT);

		currentgraph.add_pass(mpass::depth,
							  {{rres::normal, ruse::target},
							   {rres::depth, ruse::ztest},
							   {rres::draws, ruse::indirect},
							   {rres::ndraws, ruse::indirect},
							   sneed,
							   {rres::insts, ruse::vread}},
							  [&dlist, view = norm->view, normp] { dlist(view, normp); });
	}

	if (mready) {
		rimg(rres::mask, mask->img, VK_IMAGE_ASPECT_COLOR_BIT);

		currentgraph.add_pass(
			mpass::mask,
			{{rres::depth, ruse::cread},
			 {rres::normal, ruse::cread},
			 {rres::top, ruse::cray},
			 {rres::bodies, ruse::cray},
			 {rres::mask, ruse::cwrite}},
			[c, maskp, ext = pic.ext, taddr = rays::lohi(top->addr)] {
				vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, maskp);
				vkCmdBindDescriptorSets(
					c, VK_PIPELINE_BIND_POINT_COMPUTE, rview::core::globalPipelineLayout, 0, 1, &rview::core::globalBindlessSet, 0, nullptr);

				vkpushconstants pc_mask{};
				pc_mask.frameIndex = rview::core::currentFrame;
				pc_mask.top = taddr;
				vkCmdPushConstants(c,
								   rview::core::globalPipelineLayout,
								   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
								   0,
								   sizeof(vkpushconstants),
								   &pc_mask);

				vkCmdDispatch(c, (ext.width + 7) / 8, (ext.height + 7) / 8, 1);
			});
	}

	const VkPipeline mainp = litp != VK_NULL_HANDLE ? litp : playout::skinnedpline;

	currentgraph.add_pass(mpass::main,
						  {{rres::colour, ruse::target},
						   {rres::depth, ruse::ztest},
						   {rres::draws, ruse::indirect},
						   {rres::ndraws, ruse::indirect},
						   sneed,
						   {rres::insts, ruse::vread},
						   mready ? rneed{rres::mask, ruse::pread} : rneed{rres::insts, ruse::vread}},
						  [&dlist, &pic, mainp, mode = mready ? LITMASK : 0u] { dlist(pic.view, mainp, mode); });

	const bool plain = sw.view != pview::off && sw.view != pview::rays;
	const VkPipeline viewp = plain ? pline::pget(mvkobjs, playout::viewpline, playout::mkview) : rready ? rayp : VK_NULL_HANDLE;

	const bool mview = sw.view == pview::mask;
	const rneed vneed = plain ? rneed{mview ? rres::mask : nview ? rres::normal : rres::depth, ruse::pread} : rneed{rres::top, ruse::pray};
	const rneed bneed = plain ? vneed : rneed{rres::bodies, ruse::pray};
	const rneed pneed = plain || !bends ? vneed : rneed{rres::skins, ruse::pread};

	if (viewp != VK_NULL_HANDLE && (mready || !mview) && (dready || !nview)) {
		currentgraph.add_pass(
			mpass::view,
			{{rres::colour, ruse::target}, vneed, bneed, pneed},
			[&bscope, c, viewp, saddr, paddr, mode = std::to_underlying(sw.view), taddr = plain ? glm::uvec2{} : rays::lohi(top->addr)] {
				bscope(VK_ATTACHMENT_LOAD_OP_LOAD, false);

				vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, viewp);
				vkCmdBindDescriptorSets(
					c, VK_PIPELINE_BIND_POINT_GRAPHICS, rview::core::globalPipelineLayout, 0, 1, &rview::core::globalBindlessSet, 0, nullptr);

				vkpushconstants pc_view{};
				pc_view.frameIndex = rview::core::currentFrame;
				pc_view.mode = mode;
				pc_view.nposes = poses::g_nlist;
				pc_view.top = taddr;
				pc_view.skins = saddr;
				pc_view.starts = paddr;
				vkCmdPushConstants(c,
								   rview::core::globalPipelineLayout,
								   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
								   0,
								   sizeof(vkpushconstants),
								   &pc_view);

				vkCmdDraw(c, 3, 1, 0, 0);
				vkCmdEndRendering(c);
			});
	}

	if constexpr (W) {
		currentgraph.add_pass(mpass::ui, {{rres::colour, ruse::target}, {rres::depth, ruse::ztest}}, [&mvkobjs, &bscope, c] {
			bscope(VK_ATTACHMENT_LOAD_OP_LOAD, true);

			gm.stage(mstage::ui);
			// TODO MOVE to separate async pipeline >:( i probably wont ever but eh.. the thought that counts ig
			ui::beginframe();
			client::ui(mvkobjs, c);
			ui::render(mvkobjs, c);
			gm.stage(mstage::graph);

			vkCmdEndRendering(c);
		});
	}

	currentgraph.add_pass(mpass::last, {}, [&, c] {
		VkImageMemoryBarrier2 barrier{};
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
		barrier.image = pic.img;
		barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
		barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
		barrier.dstStageMask = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
		barrier.dstAccessMask = 0;
		barrier.oldLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
		barrier.newLayout = pic.last;
		barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		barrier.subresourceRange.baseMipLevel = 0;
		barrier.subresourceRange.levelCount = 1;
		barrier.subresourceRange.baseArrayLayer = 0;
		barrier.subresourceRange.layerCount = 1;

		if constexpr (!W && rview::core::platform::is_windows) {
			barrier.srcQueueFamilyIndex = mvkobjs.graphicsQidx;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
		}

		VkDependencyInfo dependency_info{};
		dependency_info.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dependency_info.imageMemoryBarrierCount = 1;
		dependency_info.pImageMemoryBarriers = &barrier;

		vkCmdPipelineBarrier2(c, &dependency_info);
	});

	gm.stage(mstage::graph);
	currentgraph.execute(c, [c](mpass id, auto&& run) {
		{
			TracyVkZoneTransient(rdebug::tracyCTX, gpuzone, c, mpassname[std::to_underlying(id)], rdebug::has_tracy);
			run();
		}

		uint32_t& n = g_gpuStamps[rview::core::currentFrame];

		if (g_gpuQueryPool != VK_NULL_HANDLE && n < NSTAMP) {
			g_gpuPasses[rview::core::currentFrame][n - 1] = id;
			vkCmdWriteTimestamp(
				c, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_gpuQueryPool, static_cast<uint32_t>(NSTAMP * rview::core::currentFrame + n));
			++n;
		}
	});

	if constexpr (rdebug::has_tracy) {
		TracyVkCollect(rdebug::tracyCTX, c);
	}

	if (vkEndCommandBuffer(c) != VK_SUCCESS)
		return false;


	// wtf
	muigentimer.start();
	rview::core::rduigeneratetime = muigentimer.stop();




	VkSubmitInfo submitinfo{};
	submitinfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;

	std::array<VkPipelineStageFlags, 1> waitstage = {
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
		// ,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT
	};
	submitinfo.pWaitDstStageMask = waitstage.data();
	std::array<VkSemaphore, 1> waitsemas{
		mvkobjs.semaphorez.at(0).at(rview::core::currentFrame)
		//   ,mvkobjs.semaphorez.at(2).at(rview::core::currentFrame)
	};
	submitinfo.waitSemaphoreCount = W ? 1 : 0;
	submitinfo.pWaitSemaphores = waitsemas.data();

	submitinfo.signalSemaphoreCount = W ? 1 : 0;
	submitinfo.pSignalSemaphores = &mvkobjs.semaphorez.at(1).at(imgidx);

	const uint64_t v = mvkobjs.obs_target.tv;
	const uint64_t done = v + 1;
	VkTimelineSemaphoreSubmitInfo tlinfo{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
	tlinfo.waitSemaphoreValueCount = 1;
	tlinfo.pWaitSemaphoreValues = &v;
	tlinfo.signalSemaphoreValueCount = 1;
	tlinfo.pSignalSemaphoreValues = &done;

	if constexpr (!W && rview::core::platform::is_windows) {
		waitsemas[0] = mvkobjs.obs_target.tl;
		submitinfo.waitSemaphoreCount = 1;
		submitinfo.signalSemaphoreCount = 1;
		submitinfo.pSignalSemaphores = &mvkobjs.obs_target.tl;
		submitinfo.pNext = &tlinfo;
	}

	submitinfo.commandBufferCount = 1;
	submitinfo.pCommandBuffers = &c;

	vkResetFences(mvkobjs.vkdevice.device, 1, &mvkobjs.fencez.at(rview::core::currentFrame));

	{
		gm.stage(mstage::lockwait);
		VkResult res;

		{
			std::lock_guard<std::mutex> lock(rview::core::gqmtx);
			gm.stage(mstage::submit);
			res = vkQueueSubmit(mvkobjs.graphicsQ, 1, &submitinfo, mvkobjs.fencez.at(rview::core::currentFrame));
		}

		//   vkQueueWaitIdle(mvkobjs.graphicsQ);
		if (res != VK_SUCCESS) {
			std::cout << "QUEUE ERROR : " << res << std::endl;
			return false;
		}
	}

	if constexpr (!W && rview::core::platform::is_windows) {
		gm.stage(mstage::present);
		obs_bridge::send_spout(done);
		mvkobjs.obs_target.tv = v + 2;
	}

	if (g_gpuQueryPool != VK_NULL_HANDLE) {
		g_gpuQueryUsed[rview::core::currentFrame] = true;
	}

	gm.stage(mstage::tail);

	if constexpr (W) {
		VkPresentInfoKHR presentinfo{};
		presentinfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
		presentinfo.waitSemaphoreCount = 1;
		presentinfo.pWaitSemaphores = &mvkobjs.semaphorez.at(1).at(imgidx);

		presentinfo.swapchainCount = 1;
		presentinfo.pSwapchains = &mvkobjs.schain.swapchain;

		presentinfo.pImageIndices = &imgidx;

		gm.stage(mstage::lockwait);
		VkResult res;

		{
			std::lock_guard<std::mutex> lock(rview::core::gqmtx);
			gm.stage(mstage::present);
			res = vkQueuePresentKHR(mvkobjs.presentQ, &presentinfo);
		}

		gm.stage(mstage::tail);

		if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR) {
			return recreateswapchain(mvkobjs);
		} else {
			if (res != VK_SUCCESS) {
				return false;
			}
		}
	}

	{
		const uint64_t now = mnow();
		if (g_lastVmemSample == 0 || mms(now - g_lastVmemSample) >= 100.0) {
			g_lastVmemSample = now;
			const VkPhysicalDeviceMemoryProperties* memprops = nullptr;
			vmaGetMemoryProperties(mvkobjs.alloc, &memprops);
			if (memprops) {
				VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
				vmaGetHeapBudgets(mvkobjs.alloc, budgets);
				uint64_t sumused = 0;
				uint64_t sumbudget = 0;
				const uint32_t heapCount = memprops->memoryHeapCount < VK_MAX_MEMORY_HEAPS ? memprops->memoryHeapCount : VK_MAX_MEMORY_HEAPS;
				for (uint32_t i = 0; i < heapCount; ++i) {
					if (!(memprops->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT))
						continue;
					sumused += budgets[i].usage;
					sumbudget += budgets[i].budget;
				}
				gm.vmem(sumused, sumbudget);
			}
		}
	}

	vkrenderer::mlasttick = tick;
	rview::core::currentFrame = (rview::core::currentFrame + 1) % rview::core::MAX_FRAMES_IN_FLIGHT;

	return true;
}

template bool vkrenderer::draw<true>(rvkbucket& mvkobjs);
template bool vkrenderer::draw<false>(rvkbucket& mvkobjs);
