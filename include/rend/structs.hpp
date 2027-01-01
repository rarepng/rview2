#pragma once
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <core/scene.hpp>
#include <cstddef>
#include <cstdint>
#include <inplace_vector>
#include <model_manager.hpp>
#include <mutex>
#include <numeric>
#include <optional>
#include <ranges>
#include <rend/rays.hpp>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>
#include <vkrenderer.hpp>
#include <vkvbo.hpp>
#include "../../shaders/shared.h"

namespace rays {
	enum struct sstate : uint8_t { waits, coming, card, lost };

	struct smodel {
		VkDeviceAddress address = 0;
		std::vector<model_manager::rpart> parts;
		sstate state = sstate::waits;
		VkAccelerationStructureKHR as = VK_NULL_HANDLE;
		GpuBuffer buf{};
		VkDeviceAddress addr = 0;
		std::optional<vkrenderer::CondemnedAsset> corpse;
		bool joints = false;
		bool bends = false;
		uint32_t ntris = 0;
		VkDeviceSize nscratch = 0;
	};

	struct sreq {
		uint32_t id = 0;
		VkDeviceAddress address = 0;
		std::vector<model_manager::rpart> parts;
		bool bends = false;
	};

	struct sres {
		uint32_t id = 0;
		VkAccelerationStructureKHR as = VK_NULL_HANDLE;
		GpuBuffer buf{};
		VkDeviceAddress addr = 0;
		uint32_t ntris = 0;
		VkDeviceSize before = 0;
		float ms = 0.0f;
		uint32_t nbatch = 0;
		VkDeviceSize nscratch = 0;
	};

	struct ssum {
		size_t nmodels = 0;
		size_t ntris = 0;
		VkDeviceSize before = 0;
		VkDeviceSize after = 0;
		float ms = 0.0f;
	};

	struct sset {
		uint32_t id;
		VkDeviceAddress addr;
	};

	inline std::unordered_map<uint32_t, smodel> g_smodels;
	inline std::vector<uint32_t> g_swaiting;
	inline std::vector<sset> g_ssets;
	inline std::vector<const smodel*> g_sready;
	inline lfmpmc<sres, 1024> g_sin;
	inline std::atomic<bool> g_sbusy{false};
	inline ssum g_ssum;

	constexpr uint32_t sprims(const model_manager::rpart& p) noexcept {
		return p.nvert == 0 ? 0 : p.nidx / 3;
	}

	constexpr uint32_t stris(std::span<const model_manager::rpart> parts) noexcept {
		return std::ranges::fold_left(
			parts | std::views::take(MAXMODELPRIMS), 0u, [](uint32_t n, const model_manager::rpart& p) { return n + sprims(p); });
	}

	constexpr double smb(VkDeviceSize bytes) noexcept {
		return static_cast<double>(bytes) / 1048576.0;
	}

	constexpr VkDeviceSize sup(VkDeviceSize v, VkDeviceSize to) noexcept {
		return (v + to - 1) & ~(to - 1);
	}

	constexpr VkBuildAccelerationStructureFlagsKHR sflags(bool bends) noexcept {
		constexpr VkBuildAccelerationStructureFlagsKHR still =
			VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;

		return bends ? still | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR : still;
	}

	template <VkPipelineStageFlags2 from, VkAccessFlags2 wrote, VkPipelineStageFlags2 to, VkAccessFlags2 reads>
	inline void sbarrier(VkCommandBuffer c) noexcept {
		static constexpr VkMemoryBarrier2 mem{
			.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
			.srcStageMask = from,
			.srcAccessMask = wrote,
			.dstStageMask = to,
			.dstAccessMask = reads,
		};
		static constexpr VkDependencyInfo dep{
			.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
			.memoryBarrierCount = 1,
			.pMemoryBarriers = &mem,
		};
		vkCmdPipelineBarrier2(c, &dep);
	}

	inline void sfree(rdev& objs, VkAccelerationStructureKHR as, GpuBuffer& buf) {
		if (as != VK_NULL_HANDLE)
			fdestroy(objs.vkdevice.device, as, nullptr);

		if (buf.buffer != VK_NULL_HANDLE)
			vmaDestroyBuffer(objs.alloc, buf.buffer, buf.alloc);
	}

	inline bool smake(rdev& objs, VkDeviceSize size, VkAccelerationStructureKHR& as, GpuBuffer& buf) noexcept {
		constexpr VkBufferUsageFlags usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

		if (!vkvbo::init(objs.alloc, buf, size, usage, fams))
			return false;

		const VkAccelerationStructureCreateInfoKHR info{
			.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
			.buffer = buf.buffer,
			.size = size,
			.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
		};

		if (fcreate(objs.vkdevice.device, &info, nullptr, &as) == VK_SUCCESS)
			return true;

		vmaDestroyBuffer(objs.alloc, buf.buffer, buf.alloc);
		as = VK_NULL_HANDLE;
		buf = {};
		return false;
	}

	inline VkDeviceAddress saddr(rdev& objs, VkAccelerationStructureKHR as) noexcept {
		const VkAccelerationStructureDeviceAddressInfoKHR info{
			.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
			.accelerationStructure = as,
		};

		return faddr(objs.vkdevice.device, &info);
	}

	inline VkAccelerationStructureGeometryKHR sgeo(
		const model_manager::rpart& p, VkDeviceAddress verts, VkDeviceSize stride, VkDeviceAddress indices) noexcept {
		static constexpr VkIndexType itypes[] = {
			VK_INDEX_TYPE_NONE_KHR,
			VK_INDEX_TYPE_UINT16,
			VK_INDEX_TYPE_UINT32,
			VK_INDEX_TYPE_NONE_KHR,
		};
		const VkAccelerationStructureGeometryTrianglesDataKHR triangles{
			.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
			.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
			.vertexData = {.deviceAddress = verts},
			.vertexStride = stride,
			.maxVertex = std::saturating_sub(p.nvert, 1u),
			.indexType = itypes[p.itype],
			.indexData = {.deviceAddress = indices},
		};

		return {
			.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
			.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
			.geometry = {.triangles = triangles},
			.flags = p.alpha == ALPHABLEND ? 0u : VK_GEOMETRY_OPAQUE_BIT_KHR,
		};
	}

	inline void sadd(const sres& in) noexcept {
		if (in.as == VK_NULL_HANDLE)
			return;

		++g_ssum.nmodels;
		g_ssum.ntris += in.ntris;
		g_ssum.before += in.before;
		g_ssum.after += in.buf.size;
		g_ssum.ms = std::max(g_ssum.ms, in.ms);
	}

	inline void snote(uint32_t id, VkDeviceAddress addr) {
		const auto it = std::ranges::find(g_ssets, id, &sset::id);

		if (it == g_ssets.end())
			g_ssets.push_back({id, addr});
		else
			it->addr = addr;
	}

	inline void smark(uint32_t id, const smodel* m) {
		if (id >= g_sready.size())
			g_sready.resize(id + 1);

		g_sready[id] = m;
	}

	inline const smodel* sready(uint32_t id) noexcept {
		return id < g_sready.size() ? g_sready[id] : nullptr;
	}

	inline void sborn(uint32_t id, model_manager::CPUModelAsset& asset) {
		if (const auto [it, born] = g_smodels.try_emplace(id, asset.geometryVBO.address, std::move(asset.parts)); born) {
			const ModelMetadata& meta = g_assets.models[id];
			const auto prims = std::span(g_assets.primitives).subspan(meta.firstPrimitiveIndex, meta.primitiveCount);
			smodel& m = it->second;

			m.joints = asset.isSkinned;
			m.bends = m.joints || std::ranges::any_of(prims, [](const PrimitiveMetadata& p) { return p.targetCount > 0; });
			m.ntris = stris(m.parts);
		}

		g_swaiting.push_back(id);
	}

	inline void sbuild(rdev& objs, std::span<const sreq> work) noexcept {
		ZoneScopedN("sbuild");

		if (!gjobs.isrun())
			return;

		constexpr auto most = 32uz;
		constexpr uint64_t mosttris = 500000;
		constexpr VkPipelineStageFlags2 build = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
		constexpr VkAccessFlags2 wrote = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;

		const VkDevice dev = objs.vkdevice.device;

		VkCommandPoolCreateInfo poolinfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
		poolinfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		poolinfo.queueFamilyIndex = objs.computeQidx;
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

		VkQueryPoolCreateInfo queryinfo{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
		queryinfo.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
		queryinfo.queryCount = most;
		VkQueryPool queries;
		vkCreateQueryPool(dev, &queryinfo, nullptr, &queries);

		const auto give = [&objs](sres in) {
			while (!g_sin.push(in)) {
				if (!gjobs.isrun()) {
					sfree(objs, in.as, in.buf);
					return;
				}

				rview::core::cpu_relax();
			}
		};

		const auto run = [&](auto&& record) -> std::optional<float> {
			VkCommandBufferBeginInfo begininfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
			begininfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			vkBeginCommandBuffer(cmd, &begininfo);
			record();

			if (vkEndCommandBuffer(cmd) != VK_SUCCESS)
				return std::nullopt;

			vkResetFences(dev, 1, &fence);

			VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
			submit.commandBufferCount = 1;
			submit.pCommandBuffers = &cmd;
			uint64_t start = 0;

			{
				std::lock_guard lock(*rview::core::bqmtx);
				start = SDL_GetTicksNS();

				if (vkQueueSubmit(objs.computeQ, 1, &submit, fence) != VK_SUCCESS)
					return std::nullopt;
			}

			if (vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
				return std::nullopt;

			return static_cast<float>(SDL_GetTicksNS() - start) * 1e-6f;
		};

		std::vector<VkAccelerationStructureGeometryKHR> geoms;
		std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
		std::vector<uint32_t> counts;

		for (auto rest = work; !rest.empty() && gjobs.isrun();) {
			const auto nmost = std::min(rest.size(), most);
			uint64_t ntris = stris(rest[0].parts);
			auto n = 1uz;

			while (n < nmost && (ntris += stris(rest[n].parts)) <= mosttris)
				++n;

			const auto batch = rest.first(n);
			rest = rest.subspan(n);

			geoms.clear();
			ranges.clear();
			counts.clear();

			for (const sreq& r : batch) {
				for (const model_manager::rpart& p : r.parts | std::views::take(MAXMODELPRIMS)) {
					const uint32_t nprims = sprims(p);

					geoms.push_back(sgeo(p, r.address + p.pos, 12, r.address + p.idx));
					ranges.push_back({.primitiveCount = nprims});
					counts.push_back(nprims);
				}
			}

			std::inplace_vector<VkAccelerationStructureBuildGeometryInfoKHR, most> infos;
			std::inplace_vector<const VkAccelerationStructureBuildRangeInfoKHR*, most> pranges;
			std::inplace_vector<VkAccelerationStructureKHR, most> firsts;
			std::inplace_vector<GpuBuffer, most> fbufs;
			std::inplace_vector<sres, most> outs;
			VkDeviceSize nscratch = 0;

			for (auto at = 0uz; const sreq& r : batch) {
				const auto ngeoms = std::min<size_t>(r.parts.size(), MAXMODELPRIMS);

				VkAccelerationStructureBuildGeometryInfoKHR info{
					.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
					.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
					.flags = sflags(r.bends),
					.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
					.geometryCount = static_cast<uint32_t>(ngeoms),
					.pGeometries = geoms.data() + at,
				};

				VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
				fsizes(dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, counts.data() + at, &sizes);

				const sres out{
					.id = r.id,
					.ntris = stris(r.parts),
					.before = sizes.accelerationStructureSize,
					.nbatch = static_cast<uint32_t>(n),
					.nscratch = r.bends ? sup(sizes.updateScratchSize, salign) : 0,
				};
				GpuBuffer buf{};

				if (smake(objs, sizes.accelerationStructureSize, info.dstAccelerationStructure, buf)) {
					info.scratchData.deviceAddress = nscratch;
					nscratch += sup(sizes.buildScratchSize, salign);

					infos.unchecked_push_back(info);
					pranges.unchecked_push_back(ranges.data() + at);
					firsts.unchecked_push_back(info.dstAccelerationStructure);
					fbufs.unchecked_push_back(buf);
					outs.unchecked_push_back(out);
				} else {
					give(out);
				}

				at += ngeoms;
			}

			constexpr VkBufferUsageFlags susage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
			GpuBuffer scratch{};

			if (!infos.empty() && vkvbo::init(objs.alloc, scratch, nscratch + salign, susage)) {
				const auto nbuilds = static_cast<uint32_t>(infos.size());
				const VkDeviceAddress base = sup(scratch.address, salign);

				for (auto& info : infos)
					info.scratchData.deviceAddress += base;

				const auto ms = run([&] {
					vkCmdResetQueryPool(cmd, queries, 0, nbuilds);
					sbarrier<VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, build, VK_ACCESS_2_SHADER_READ_BIT>(cmd);
					fbuild(cmd, nbuilds, infos.data(), pranges.data());
					sbarrier<build, wrote, build, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR>(cmd);
					fprops(cmd, nbuilds, firsts.data(), VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, queries, 0);
				});

				constexpr VkQueryResultFlags qflags = VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT;
				std::array<VkDeviceSize, most> tight;

				if (ms && vkGetQueryPoolResults(dev, queries, 0, nbuilds, sizeof(tight), tight.data(), sizeof(VkDeviceSize), qflags) == VK_SUCCESS) {
					for (auto [out, size] : std::views::zip(outs, tight)) {
						out.ms = *ms;

						if (smake(objs, size, out.as, out.buf))
							out.addr = saddr(objs, out.as);
					}

					const auto copied = run([&] {
						for (auto [from, out] : std::views::zip(firsts, outs)) {
							if (out.as == VK_NULL_HANDLE)
								continue;

							const VkCopyAccelerationStructureInfoKHR copy{
								.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR,
								.src = from,
								.dst = out.as,
								.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR,
							};
							fcopy(cmd, &copy);
						}

						sbarrier<build, wrote, build, VK_ACCESS_2_NONE>(cmd);
					});

					if (!copied) {
						for (sres& out : outs) {
							sfree(objs, out.as, out.buf);
							out.as = VK_NULL_HANDLE;
							out.buf = {};
							out.addr = 0;
						}
					}
				}
			}

			for (auto [as, buf] : std::views::zip(firsts, fbufs))
				sfree(objs, as, buf);

			sfree(objs, VK_NULL_HANDLE, scratch);
			std::ranges::for_each(outs, give);
		}

		vkDestroyQueryPool(dev, queries, nullptr);
		vkDestroyFence(dev, fence, nullptr);
		vkDestroyCommandPool(dev, cpool, nullptr);
	}

	inline void sflush(rdev& objs, bool want) {
		if (!want || !on || g_swaiting.empty() || g_sbusy.load(std::memory_order_acquire))
			return;

		std::vector<sreq> work;
		work.reserve(g_swaiting.size());

		for (const uint32_t id : g_swaiting) {
			const auto it = g_smodels.find(id);

			if (it == g_smodels.end() || it->second.state != sstate::waits)
				continue;

			it->second.state = sstate::coming;
			work.push_back({id, it->second.address, it->second.parts, it->second.bends});
		}

		g_swaiting.clear();

		if (work.empty())
			return;

		g_sbusy.store(true, std::memory_order_relaxed);
		auto* reqs = new std::vector<sreq>(std::move(work));

		gjobs.enqueue(
			[reqs, &objs]() noexcept {
				sbuild(objs, *reqs);
				delete reqs;
				g_sbusy.store(false, std::memory_order_release);
			},
			jprio::low);
	}

	inline void sarrive(rdev&, VkCommandBuffer c) {
		sres in;
		auto n = 0uz;

		for (; n < 64 && g_sin.pop(in); ++n) {
			const auto it = g_smodels.find(in.id);
			smodel& m = it->second;

			sadd(in);
			SDL_Log("[rview2] structure of model %u: %u triangles, %.2f ms in a batch of %u, %.3f MB, %.3f MB compacted%s",
					in.id,
					in.ntris,
					in.ms,
					in.nbatch,
					smb(in.before),
					smb(in.buf.size),
					m.bends ? ", can be updated" : "");

			if (m.corpse) {
				m.corpse->as = in.as;
				m.corpse->asbuf = in.buf;
				vkrenderer::g_asset_death_row.push_back(*std::move(m.corpse));
				g_smodels.erase(it);
				continue;
			}

			m.as = in.as;
			m.buf = in.buf;
			m.addr = in.addr;
			m.nscratch = in.nscratch;
			m.state = in.as == VK_NULL_HANDLE ? sstate::lost : sstate::card;

			if (in.as == VK_NULL_HANDLE)
				continue;

			if (!m.joints)
				snote(in.id, in.addr);

			if (m.bends)
				smark(in.id, &m);
		}

		if (n == 0)
			return;

		constexpr VkPipelineStageFlags2 readers = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
												  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		constexpr VkAccessFlags2 reads = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT;
		sbarrier<VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, readers, reads>(c);
	}

	inline bool sdies(uint32_t id, vkrenderer::CondemnedAsset& dead) {
		const auto it = g_smodels.find(id);

		if (it == g_smodels.end())
			return false;

		smodel& m = it->second;

		if (m.state == sstate::coming) {
			m.corpse = std::move(dead);
			return true;
		}

		if (m.as != VK_NULL_HANDLE)
			snote(id, 0);

		dead.as = m.as;
		dead.asbuf = m.buf;
		smark(id, nullptr);
		g_smodels.erase(it);
		return false;
	}

	inline void sclean(rdev& objs) {
		for (sres in; g_sin.pop(in);) {
			sadd(in);
			sfree(objs, in.as, in.buf);
		}

		for (auto& [_, m] : g_smodels) {
			sfree(objs, m.as, m.buf);

			if (m.corpse)
				vkrenderer::g_asset_death_row.push_back(*std::move(m.corpse));
		}

		g_smodels.clear();
		g_sready.clear();
		g_ssets.clear();
		g_swaiting.clear();

		if (g_ssum.nmodels == 0)
			return;

		SDL_Log("[rview2] structures: %zu models, %zu triangles, %.3f MB, %.3f MB compacted, longest batch %.2f ms",
				g_ssum.nmodels,
				g_ssum.ntris,
				smb(g_ssum.before),
				smb(g_ssum.after),
				g_ssum.ms);
	}
}
