#include <fastgltf/core.hpp>
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#include <algorithm>
#include <bit>
#include <inplace_vector>
#include <vector>
#include <iostream>
#include <cstring>
#include <ranges>
#include <format>
#include <filesystem>
#include <string>
#include <string_view>
#include <core/rvk.hpp>
#include <vktex.hpp>
#include <model_manager.hpp>
#include <rend/envlight.hpp>


//todo: use the proper pools, descriptors, layouts and buffers
//after fixing the intellisense problems caused by modules..
namespace rview::rvk::tex {
	std::vector<VkFormat> image_formats(const fastgltf::Asset& model) {
		std::vector<VkFormat> formats(model.images.size(), VK_FORMAT_R8G8B8A8_UNORM);

		const auto mark_color = [&](const auto& slot) {
			if (!slot.has_value())
				return;
			if (const auto& img = model.textures[slot->textureIndex].imageIndex; img.has_value())
				formats[*img] = VK_FORMAT_R8G8B8A8_SRGB;
		};

		for (const auto& mat : model.materials) {
			mark_color(mat.pbrData.baseColorTexture);
			mark_color(mat.emissiveTexture);
		}

		return formats;
	}

	texdata utex(uctx& ctx, const uint8_t* pixels, int w, int h, VkFormat format) {
		texdata out_tex{};
		const VkDeviceSize rbytes = static_cast<VkDeviceSize>(w) * 4;
		const VkDeviceSize rows = static_cast<VkDeviceSize>(h);

		VkImageCreateInfo imgInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		imgInfo.imageType = VK_IMAGE_TYPE_2D;
		imgInfo.format = format;
		imgInfo.extent = {static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
		imgInfo.mipLevels = 1;
		imgInfo.arrayLayers = 1;
		imgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imgInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

		VmaAllocationCreateInfo vmaAllocInfo{.usage = VMA_MEMORY_USAGE_GPU_ONLY};
		vmaCreateImage(ctx.mvkobjs.alloc, &imgInfo, &vmaAllocInfo, &out_tex.img, &out_tex.alloc, nullptr);

		VkImageMemoryBarrier b1{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
		b1.srcAccessMask = 0;
		b1.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		b1.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		b1.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		b1.image = out_tex.img;
		b1.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		vkCmdPipelineBarrier(ctx.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b1);

		VkBufferImageCopy region{};
		region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};

		for (VkDeviceSize y = 0; y < rows;) {
			const VkDeviceSize left = rows - y;
			const VkDeviceSize fit = ctx.belt->room() / rbytes;
			const VkDeviceSize n = fit < left ? fit & ~63ull : left;

			if (n == 0) {
				ctx.flush_and_reset();
				continue;
			}

			const VkDeviceSize bytes = n * rbytes;
			const VkDeviceSize beltOffset = ctx.belt->reserve(bytes);
			std::memcpy(ctx.belt->mappedData + beltOffset, pixels + y * rbytes, bytes);
			vmaFlushAllocation(ctx.mvkobjs.alloc, ctx.belt->allocation, beltOffset, bytes);

			region.bufferOffset = beltOffset;
			region.imageOffset = {0, static_cast<int32_t>(y), 0};
			region.imageExtent = {static_cast<uint32_t>(w), static_cast<uint32_t>(n), 1};
			vkCmdCopyBufferToImage(ctx.cmd, ctx.belt->buffer, out_tex.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

			y += n;
		}

		VkImageMemoryBarrier b2 = b1;
		b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		b2.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

		if (ctx.mvkobjs.transferQidx != ctx.mvkobjs.graphicsQidx) {
			b2.srcQueueFamilyIndex = ctx.mvkobjs.transferQidx;
			b2.dstQueueFamilyIndex = ctx.mvkobjs.graphicsQidx;
			b2.dstAccessMask = 0;

			vkCmdPipelineBarrier(ctx.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b2);
		} else {
			b2.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			b2.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			b2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

			vkCmdPipelineBarrier(ctx.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b2);
		}
		VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		viewInfo.image = out_tex.img;
		viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = format;
		viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		vkCreateImageView(ctx.mvkobjs.vkdevice.device, &viewInfo, nullptr, &out_tex.imgview);

		return out_tex;
	}
	[[nodiscard]] static VkImageCreateInfo make_image_info(uint32_t w, uint32_t h, VkFormat format) noexcept {
		return VkImageCreateInfo{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
								 .imageType = VK_IMAGE_TYPE_2D,
								 .format = format,
								 .extent = {.width = w, .height = h, .depth = 1},
								 .mipLevels = 1,
								 .arrayLayers = 1,
								 .samples = VK_SAMPLE_COUNT_1_BIT,
								 .tiling = VK_IMAGE_TILING_LINEAR,
								 .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
								 .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
	}
	BatchResult load_batch(rdev& rdata, std::vector<texdata>& out_textures, fastgltf::Asset& model, TextureErrorCallback on_error) {
		if (model.images.empty())
			return {0, true};

		out_textures.clear();

		out_textures.resize(model.images.size());

		const std::vector<VkFormat> formats = image_formats(model);

		uint32_t graphicsQIndex = rdata.vkdevice.get_queue_index(vkb::QueueType::graphics).value();

		VkCommandPoolCreateInfo poolInfo = {
			.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, .queueFamilyIndex = graphicsQIndex};

		VkCommandPool threadLocalPool;

		if (vkCreateCommandPool(rdata.vkdevice.device, &poolInfo, nullptr, &threadLocalPool) != VK_SUCCESS) {
			return {0, false};
		}

		VkCommandBufferAllocateInfo allocInfo = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
												 .commandPool = threadLocalPool,
												 .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
												 .commandBufferCount = 1};

		VkCommandBuffer cmd;

		if (vkAllocateCommandBuffers(rdata.vkdevice.device, &allocInfo, &cmd) != VK_SUCCESS) {
			vkDestroyCommandPool(rdata.vkdevice.device, threadLocalPool, nullptr);
			return {0, false};
		}

		VkCommandBufferBeginInfo begin_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
											   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
		vkBeginCommandBuffer(cmd, &begin_info);

		struct Staging {
			VkBuffer b;
			VmaAllocation a;
		};
		std::vector<Staging> trash_bin;
		trash_bin.reserve(model.images.size());

		bool all_good = true;

		for (auto [i, img_asset] : std::views::enumerate(model.images)) {

			out_textures[i].img = VK_NULL_HANDLE;
			out_textures[i].imgview = VK_NULL_HANDLE;
			out_textures[i].imgsampler = VK_NULL_HANDLE;

			int w, h, c;
			stbi_uc* pixels = nullptr;

			std::visit(fastgltf::visitor{[](auto&) {},
										 [&](fastgltf::sources::BufferView& view) {
											 auto& bv = model.bufferViews[view.bufferViewIndex];
											 auto& buf = model.buffers[bv.bufferIndex];
											 std::visit(fastgltf::visitor{[](auto&) {},
																		  [&](fastgltf::sources::Array& vec) {
																			  auto* data_ptr =
																				  reinterpret_cast<const stbi_uc*>(vec.bytes.data() + bv.byteOffset);
																			  pixels = stbi_load_from_memory(
																				  data_ptr, static_cast<int>(bv.byteLength), &w, &h, &c, 4);
																		  }},
														buf.data);
										 },
										 [&](fastgltf::sources::Array& vec) {
											 auto* data_ptr = reinterpret_cast<const stbi_uc*>(vec.bytes.data());
											 pixels = stbi_load_from_memory(data_ptr, static_cast<int>(vec.bytes.size()), &w, &h, &c, 4);
										 }},
					   img_asset.data);

			//todo:reconsider this, maybe the whole module
			if (!pixels) {
				if (on_error)
					on_error("Failed decode index " + std::to_string(i));

				all_good = false;
				continue;
			}

			VkDeviceSize size = w * h * 4;
			auto info = make_image_info(w, h, formats[i]);
			VmaAllocationCreateInfo alloc_info = {.usage = VMA_MEMORY_USAGE_GPU_ONLY};
			vmaCreateImage(rdata.alloc, &info, &alloc_info, &out_textures[i].img, &out_textures[i].alloc, nullptr);

			// Staging here
			VkBufferCreateInfo stage_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
			VmaAllocationCreateInfo stage_alloc_info = {.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
														.usage = VMA_MEMORY_USAGE_AUTO};
			VkBuffer stage_buf;
			VmaAllocation stage_alloc;
			vmaCreateBuffer(rdata.alloc, &stage_info, &stage_alloc_info, &stage_buf, &stage_alloc, nullptr);

			void* data;
			vmaMapMemory(rdata.alloc, stage_alloc, &data);
			std::memcpy(data, pixels, size);
			vmaUnmapMemory(rdata.alloc, stage_alloc);
			stbi_image_free(pixels);

			trash_bin.push_back({stage_buf, stage_alloc});

			VkImageMemoryBarrier b1 = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
									   .srcAccessMask = 0,
									   .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
									   .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
									   .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
									   .image = out_textures[i].img,
									   .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
			vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b1);

			VkBufferImageCopy copy_region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {(uint32_t)w, (uint32_t)h, 1}};
			vkCmdCopyBufferToImage(cmd, stage_buf, out_textures[i].img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy_region);

			VkImageMemoryBarrier b2 = b1;
			b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			b2.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			b2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b2);

			VkImageViewCreateInfo v_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
											.image = out_textures[i].img,
											.viewType = VK_IMAGE_VIEW_TYPE_2D,
											.format = info.format,
											.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
			vkCreateImageView(rdata.vkdevice.device, &v_info, nullptr, &out_textures[i].imgview);

			VkSamplerCreateInfo s_info = {
				.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR, .maxAnisotropy = 1.0f};
			vkCreateSampler(rdata.vkdevice.device, &s_info, nullptr, &out_textures[i].imgsampler);
		}

		vkEndCommandBuffer(cmd);

		VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
		VkFence fence;
		VkFenceCreateInfo f_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		vkCreateFence(rdata.vkdevice.device, &f_info, nullptr, &fence);

		{
			{
				std::lock_guard<std::mutex> lock(rview::core::gqmtx);
				vkQueueSubmit(rdata.graphicsQ, 1, &submit, fence);
			}
		}

		vkWaitForFences(rdata.vkdevice.device, 1, &fence, VK_TRUE, UINT64_MAX);
		vkDestroyFence(rdata.vkdevice.device, fence, nullptr);

		// vkFreeCommandBuffers(rdata.vkdevice.device, rdata.cpools_graphics.at(1), 1, &cmd);
		vkDestroyCommandPool(rdata.vkdevice.device, threadLocalPool, nullptr);

		for (auto& t : trash_bin)
			vmaDestroyBuffer(rdata.alloc, t.b, t.a);

		return BatchResult{(uint32_t)model.images.size(), all_good};
	}

	bool update_descriptor_set(rdev& rdata, std::vector<texdata>& textures) {

		if (textures.empty())
			return true;

		std::vector<VkDescriptorImageInfo> infos(textures.size());
		std::vector<VkWriteDescriptorSet> writes(textures.size());

		for (size_t i = 0; i < textures.size(); ++i) {
			textures[i].bindless_idx = rview::core::globalTextureCounter.fetch_add(1, std::memory_order_relaxed);

			infos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			infos[i].imageView = textures[i].imgview ? textures[i].imgview : rview::core::defaults.purple.view;
			infos[i].sampler = textures[i].imgsampler ? textures[i].imgsampler : rdata.samplerz[0];

			writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[i].dstSet = rview::core::globalBindlessSet;
			writes[i].dstBinding = 0;
			writes[i].dstArrayElement = textures[i].bindless_idx;
			writes[i].descriptorCount = 1;
			writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			writes[i].pImageInfo = &infos[i];
		}

		{ vkUpdateDescriptorSets(rdata.vkdevice.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr); }

		return true;
	}

	static uint32_t prgbe(const float* p) noexcept {
		const auto clip = [](float c) { return std::clamp(c, 0.0f, 65408.0f); };
		const float r = clip(p[0]), g = clip(p[1]), b = clip(p[2]);
		const float m = std::max(std::max(r, g), std::max(b, 0x1p-16f));
		const uint32_t e = (std::bit_cast<uint32_t>(m) + 0x4000u) >> 23;
		const float s = std::bit_cast<float>(0x83000000u - (e << 23));
		const auto q = [s](float c) { return static_cast<uint32_t>(c * s + 0.5f); };
		return (e - 111u) << 27 | q(b) << 18 | q(g) << 9 | q(r);
	}

	bool lenv(rdev& rdata, VkCommandBuffer cmd, texdata& out_env_map) {

		int w, h, channels;
		const char* targetPath = "resources/bg.hdr";

		SDL_Log("[rview2] [Debug] attempting to load env map from: %s", targetPath);

		size_t fileSize = 0;
		void* fileData = SDL_LoadFile(targetPath, &fileSize);

		if (!fileData) {
			SDL_LogError(
				SDL_LOG_CATEGORY_APPLICATION, "[rview2] [Error] file DOES NOT EXIST or SDL_LoadFile failed for %s:\n %s", targetPath, SDL_GetError());
			return false;
		}

		float* pixels = stbi_loadf_from_memory(static_cast<const stbi_uc*>(fileData), static_cast<int>(fileSize), &w, &h, &channels, 3);

		SDL_free(fileData);

		if (!pixels) {
			SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[rview2] [Error] stbi_loadf_from_memory failed:\n %s", stbi_failure_reason());
			return false;
		}

		SDL_Log("[rview2] [Success] loaded HDR: %dx%d", w, h);

		uint32_t mipLevels = static_cast<uint32_t>(std::floor(std::log2(std::max(w, h)))) + 1;
		rview::core::hdrmiplod = mipLevels;

		VkDeviceSize imageSize = 0;
		std::inplace_vector<VkBufferImageCopy, 16> copies;
		for (uint32_t i = 0; i < mipLevels; i++) {
			const uint32_t mw = std::max((uint32_t)w >> i, 1u), mh = std::max((uint32_t)h >> i, 1u);
			copies.push_back({.bufferOffset = imageSize, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1}, .imageExtent = {mw, mh, 1}});
			imageSize += VkDeviceSize{mw} * mh * sizeof(uint32_t);
		}

		VkImageCreateInfo imageInfo{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
									.imageType = VK_IMAGE_TYPE_2D,
									.format = VK_FORMAT_E5B9G9R9_UFLOAT_PACK32,
									.extent = {(uint32_t)w, (uint32_t)h, 1},
									.mipLevels = mipLevels,
									.arrayLayers = 1,
									.samples = VK_SAMPLE_COUNT_1_BIT,
									.tiling = VK_IMAGE_TILING_OPTIMAL,
									.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
									.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};

		VmaAllocationCreateInfo alloc_info = {.usage = VMA_MEMORY_USAGE_GPU_ONLY};
		vmaCreateImage(rdata.alloc, &imageInfo, &alloc_info, &out_env_map.img, &out_env_map.alloc, nullptr);

		VkBuffer stage_buf;
		VmaAllocation stage_alloc;
		VmaAllocationInfo smem;
		VkBufferCreateInfo stage_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = imageSize, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
		VmaAllocationCreateInfo stage_alloc_info = {.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
															 VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT,
													.usage = VMA_MEMORY_USAGE_AUTO};
		vmaCreateBuffer(rdata.alloc, &stage_info, &stage_alloc_info, &stage_buf, &stage_alloc, &smem);

		uint32_t* dst = static_cast<uint32_t*>(smem.pMappedData);
		for (bool picked = false; const VkBufferImageCopy& lvl : copies) {
			const size_t mw = lvl.imageExtent.width, mh = lvl.imageExtent.height;
			for (size_t i = 0; i < mw * mh; i++)
				dst[i] = prgbe(pixels + i * 3);
			dst += mw * mh;

			if (!picked && mw <= 256) {
				epick(pixels, lvl.imageExtent.width, lvl.imageExtent.height);
				picked = true;
			}

			const size_t nw = std::max(mw / 2, 1uz), nh = std::max(mh / 2, 1uz);
			const size_t sx = mw > 1 ? 3uz : 0uz, sy = mh > 1 ? mw * 3 : 0uz;
			float* out = pixels;
			for (size_t y = 0; y < nh; y++)
				for (size_t x = 0; x < nw; x++, out += 3) {
					const float* in = pixels + (y * mw + x) * 6;
					template for (constexpr size_t c : {0uz, 1uz, 2uz}) {
						out[c] = (in[c] + in[sx + c] + in[sy + c] + in[sx + sy + c]) * 0.25f;
					}
				}
		}
		vmaFlushAllocation(rdata.alloc, stage_alloc, 0, VK_WHOLE_SIZE);
		escale({pixels[0], pixels[1], pixels[2]});
		stbi_image_free(pixels);

		VkCommandBufferBeginInfo begin_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
											   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
		vkBeginCommandBuffer(cmd, &begin_info);

		VkImageMemoryBarrier barrier0 = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
										 .srcAccessMask = 0,
										 .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
										 .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
										 .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
										 .image = out_env_map.img,
										 .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 1}};
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier0);

		vkCmdCopyBufferToImage(cmd, stage_buf, out_env_map.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mipLevels, copies.data());

		VkImageMemoryBarrier barrierLast = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
											.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
											.dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
											.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
											.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
											.image = out_env_map.img,
											.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 1}};
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrierLast);

		vkEndCommandBuffer(cmd);

		VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
		VkFence fence;
		VkFenceCreateInfo f_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		vkCreateFence(rdata.vkdevice.device, &f_info, nullptr, &fence);

		vkQueueSubmit(rdata.graphicsQ, 1, &submit, fence);
		vkWaitForFences(rdata.vkdevice.device, 1, &fence, VK_TRUE, UINT64_MAX);
		vkDestroyFence(rdata.vkdevice.device, fence, nullptr);
		vmaDestroyBuffer(rdata.alloc, stage_buf, stage_alloc);

		VkImageViewCreateInfo v_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
										.image = out_env_map.img,
										.viewType = VK_IMAGE_VIEW_TYPE_2D,
										.format = VK_FORMAT_E5B9G9R9_UFLOAT_PACK32,
										.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 1}};
		vkCreateImageView(rdata.vkdevice.device, &v_info, nullptr, &out_env_map.imgview);

		VkSamplerCreateInfo s_info = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
									  .magFilter = VK_FILTER_LINEAR,
									  .minFilter = VK_FILTER_LINEAR,
									  .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
									  .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
									  .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
									  .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
									  .maxAnisotropy = 16.0f,
									  .minLod = 0.0f,
									  .maxLod = static_cast<float>(mipLevels),
									  .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE};
		vkCreateSampler(rdata.vkdevice.device, &s_info, nullptr, &out_env_map.imgsampler);

		VkDescriptorImageInfo descimageInfo{};
		descimageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		descimageInfo.imageView = out_env_map.imgview;
		descimageInfo.sampler = out_env_map.imgsampler;

		VkWriteDescriptorSet descriptorWrite{};
		descriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		descriptorWrite.dstSet = rview::core::globalBindlessSet;
		descriptorWrite.dstBinding = 3;
		descriptorWrite.dstArrayElement = 0;
		descriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		descriptorWrite.descriptorCount = 1;
		descriptorWrite.pImageInfo = &descimageInfo;

		vkUpdateDescriptorSets(rdata.vkdevice.device, 1, &descriptorWrite, 0, nullptr);
		return true;
	}

	void cleanup(rdev& rdata, texdata& tex) {
		if (tex.imgsampler)
			vkDestroySampler(rdata.vkdevice.device, tex.imgsampler, nullptr);

		if (tex.imgview)
			vkDestroyImageView(rdata.vkdevice.device, tex.imgview, nullptr);

		if (tex.img)
			vmaDestroyImage(rdata.alloc, tex.img, tex.alloc);
	}

	//useless
	void cleanuptpl(rdev& rdata, VkDescriptorSetLayout& layout, VkDescriptorPool& pool) {
		vkDestroyDescriptorPool(rdata.vkdevice.device, pool, nullptr);
	}
}