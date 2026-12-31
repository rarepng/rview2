#pragma once
#include <anim/poolcache.hpp>
#include <vkvbo.hpp>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <inplace_vector>
#include <mutex>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace model_manager {
	struct pfin {
		uint64_t key = 0;
		GpuBuffer vbo{};
	};

	inline lfmpmc<pfin, 1024> g_framesin;
	inline std::atomic<bool> g_pfbusy{false};

	inline void pfload(rdev& mvkobjs, std::span<const uint64_t> keys) {
		ZoneScopedN("pfload");

		if (!gjobs.isrun())
			return;

		const auto give = [&mvkobjs](const pfin& in) {
			while (!g_framesin.push(in)) {
				if (!gjobs.isrun()) {
					vmaDestroyBuffer(mvkobjs.alloc, in.vbo.buffer, in.vbo.alloc);
					return;
				}

				rview::core::cpu_relax();
			}
		};

		StagingBelt* belt = nullptr;

		try {
			belt = wpop(mvkobjs.alloc);
		} catch (const std::exception& e) {
			SDL_LogCritical(SDL_LOG_CATEGORY_APPLICATION, "pool frames can't be loaded: %s", e.what());

			for (const uint64_t key : keys)
				give({key, {}});

			return;
		}

		const VkDevice dev = mvkobjs.vkdevice.device;

		VkCommandPoolCreateInfo poolinfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
		poolinfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		poolinfo.queueFamilyIndex = mvkobjs.transferQidx;
		VkCommandPool cpool;
		vkCreateCommandPool(dev, &poolinfo, nullptr, &cpool);

		VkCommandBufferAllocateInfo allocinfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
		allocinfo.commandPool = cpool;
		allocinfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocinfo.commandBufferCount = 1;
		VkCommandBuffer cmd;
		vkAllocateCommandBuffers(dev, &allocinfo, &cmd);

		VkFenceCreateInfo fenceinfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		VkFence fence;
		vkCreateFence(dev, &fenceinfo, nullptr, &fence);

		VkCommandBufferBeginInfo begininfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		begininfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		vkBeginCommandBuffer(cmd, &begininfo);

		uctx ctx{mvkobjs, belt, cmd, fence, mvkobjs.transferQ};
		std::vector<pfin> ready;
		ready.reserve(keys.size());

		const auto ship = [&] {
			if (ready.empty())
				return;

			std::vector<VkBufferMemoryBarrier2> rels;
			VkMemoryBarrier2 all{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
			VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};

			if (mvkobjs.transferQidx != mvkobjs.graphicsQidx) {
				VkBufferMemoryBarrier2 rel{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
				rel.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
				rel.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
				rel.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
				rel.dstAccessMask = VK_ACCESS_2_NONE;
				rel.srcQueueFamilyIndex = mvkobjs.transferQidx;
				rel.dstQueueFamilyIndex = mvkobjs.graphicsQidx;
				rel.offset = 0;
				rel.size = VK_WHOLE_SIZE;

				rels = ready | std::views::transform([&rel](const pfin& in) {
						   auto b = rel;
						   b.buffer = in.vbo.buffer;
						   return b;
					   }) |
					   std::ranges::to<std::vector>();

				dep.bufferMemoryBarrierCount = static_cast<uint32_t>(rels.size());
				dep.pBufferMemoryBarriers = rels.data();
			} else {
				all.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
				all.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
				all.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
				all.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;

				dep.memoryBarrierCount = 1;
				dep.pMemoryBarriers = &all;
			}

			vkCmdPipelineBarrier2(ctx.cmd, &dep);
			ctx.flush_and_reset();

			std::ranges::for_each(ready, give);
			ready.clear();
		};

		for (const uint64_t key : keys) {
			if (!gjobs.isrun())
				break;

			pchead head;
			iofile io = pcopen(key, head);

			if (io) {
				const uint64_t bytes = uint64_t{head.nframes} * head.njoints * sizeof(DualQuatScale);

				if (bytes > belt->room())
					ship();

				GpuBuffer vbo{};

				if (!vkvbo::init(mvkobjs.alloc, vbo, (bytes + 255) & ~255uz, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT)) {
					give({key, {}});
					continue;
				}

				if (ctx.ufile(vbo.buffer, io.get(), pcstart(head), bytes)) {
					ready.push_back({key, vbo});
					continue;
				}

				ctx.flush_and_reset();
				vmaDestroyBuffer(mvkobjs.alloc, vbo.buffer, vbo.alloc);
				io.reset();
			}

			const std::string path = pcpath(key);
			SDL_LogCritical(
				SDL_LOG_CATEGORY_APPLICATION, "no frames in %s, its pools keep their bind pose until the GLB is loaded again", path.c_str());
			SDL_RemovePath(path.c_str());
			give({key, {}});
		}

		ship();

		vkDestroyFence(dev, fence, nullptr);
		vkFreeCommandBuffers(dev, cpool, 1, &cmd);
		vkDestroyCommandPool(dev, cpool, nullptr);

		wpush(belt);
	}

	inline void pflush(rdev& mvkobjs) {
		if (g_wanted.empty() || g_pfbusy.load(std::memory_order_acquire))
			return;

		g_pfbusy.store(true, std::memory_order_relaxed);
		auto* keys = new std::vector<uint64_t>(std::exchange(g_wanted, {}));

		gjobs.enqueue(
			[keys, &mvkobjs]() noexcept {
				pfload(mvkobjs, *keys);
				delete keys;
				g_pfbusy.store(false, std::memory_order_release);
			},
			jprio::io);
	}

	inline void parrive(rdev& mvkobjs, VkCommandBuffer c) {
		g_pnow = SDL_GetTicks();

		constexpr size_t most = 64;
		std::inplace_vector<VkDescriptorBufferInfo, most> infos;
		std::inplace_vector<VkWriteDescriptorSet, most> writes;
		std::inplace_vector<VkBufferMemoryBarrier2, most> gets;

		pfin in;

		for (auto i = 0uz; i < most && g_framesin.pop(in); ++i) {
			pframes& f = g_frames.find(in.key)->second;

			if (in.vbo.buffer == VK_NULL_HANDLE) {
				f.state = pfstate::lost;
				continue;
			}

			{
				std::lock_guard<std::mutex> lock(rview::core::global_buffers.mtx);

				if (!rview::core::global_buffers.free_slots.empty()) {
					f.slot = rview::core::global_buffers.free_slots.front();
					rview::core::global_buffers.free_slots.pop();
				} else {
					f.slot = rview::core::globalBufferCounter.fetch_add(1, std::memory_order_relaxed);
				}
			}

			f.vbo = in.vbo;
			f.drawn = g_pnow;
			f.state = pfstate::card;

			VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
			write.dstSet = rview::core::globalBindlessSet;
			write.dstBinding = 19;
			write.dstArrayElement = f.slot;
			write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			write.descriptorCount = 1;
			write.pBufferInfo = &infos.unchecked_push_back({f.vbo.buffer, 0, f.vbo.size});
			writes.unchecked_push_back(write);

			VkBufferMemoryBarrier2 get{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
			get.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
			get.srcAccessMask = VK_ACCESS_2_NONE;
			get.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			get.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
			get.srcQueueFamilyIndex = mvkobjs.transferQidx;
			get.dstQueueFamilyIndex = mvkobjs.graphicsQidx;
			get.buffer = f.vbo.buffer;
			get.offset = 0;
			get.size = VK_WHOLE_SIZE;
			gets.unchecked_push_back(get);
		}

		if (writes.empty())
			return;

		vkUpdateDescriptorSets(mvkobjs.vkdevice.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);

		if (mvkobjs.transferQidx == mvkobjs.graphicsQidx)
			return;

		VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
		dep.bufferMemoryBarrierCount = static_cast<uint32_t>(gets.size());
		dep.pBufferMemoryBarriers = gets.data();
		vkCmdPipelineBarrier2(c, &dep);
	}

	inline void psweep() {
		if (rview::core::global_frame_counter.load(std::memory_order_relaxed) % 64 != 0)
			return;

		std::erase_if(g_pinned, [](uint32_t handle) {
			AnimPoolData* pool = g_animPoolRegistry.GetPoolMutable(handle);

			if (!pool)
				return true;

			if (pframes* f = pfind(*pool))
				pwant(*f);

			return false;
		});

		std::erase_if(g_frames, [](auto& entry) {
			pframes& f = entry.second;

			if (f.state == pfstate::card && g_pnow - f.drawn > poolkeep && g_orphanedAnimBuffers.push({f.vbo, f.slot})) {
				f.vbo = {};
				f.slot = 0xFFFFFFFF;
				f.state = pfstate::disk;
			}

			return f.pools == 0 && (f.state == pfstate::disk || f.state == pfstate::lost);
		});
	}
}
