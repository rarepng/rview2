#pragma once
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>
#include <atomic>
#include <core/scene.hpp>
#include <cstdint>
#include <playout.hpp>
#include <rend/rays.hpp>
#include <rend/structs.hpp>
#include <rend/switches.hpp>
#include <vkrenderer.hpp>
#include <vkvbo.hpp>
#include <vulkan/vulkan.h>
#include "../../shaders/shared.h"

namespace rays {
	inline constexpr uint32_t MAXROWS = SceneData::MAX_ENTITIES;
	static_assert(sizeof(srow) == sizeof(VkAccelerationStructureInstanceKHR));

	struct ttop {
		GpuBuffer table{};
		GpuBuffer rows{};
		GpuBuffer buf{};
		GpuBuffer scratch{};
		VkAccelerationStructureKHR as = VK_NULL_HANDLE;
		VkDeviceAddress addr = 0;
		VkDeviceAddress saddr = 0;
		bool fresh = true;
	};

	inline ttop g_ttop;
	inline std::atomic<ttop*> g_tready{nullptr};
	inline std::atomic<bool> g_tasked{false};

	constexpr VkAccelerationStructureGeometryKHR tgeom(VkDeviceAddress rows) noexcept {
		return {
			.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
			.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR,
			.geometry = {.instances = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
									   .arrayOfPointers = VK_FALSE,
									   .data = {.deviceAddress = rows}}},
		};
	}

	constexpr VkAccelerationStructureBuildGeometryInfoKHR tinfo(const VkAccelerationStructureGeometryKHR& geom) noexcept {
		return {
			.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
			.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
			.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
			.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
			.geometryCount = 1,
			.pGeometries = &geom,
		};
	}

	inline void tfree(rdev& objs, ttop& t) {
		sfree(objs, t.as, t.buf);
		sfree(objs, VK_NULL_HANDLE, t.scratch);
		sfree(objs, VK_NULL_HANDLE, t.rows);
		sfree(objs, VK_NULL_HANDLE, t.table);
		t = {};
	}

	inline bool tmake(rdev& objs, ttop& t) noexcept {
		constexpr VkBufferUsageFlags scratchuse = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		constexpr VkBufferUsageFlags tableuse = scratchuse | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		constexpr VkBufferUsageFlags rowuse = scratchuse | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
		constexpr VkBufferUsageFlags topuse = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

		const VkDevice dev = objs.vkdevice.device;
		const VkAccelerationStructureGeometryKHR geom = tgeom(0);
		const VkAccelerationStructureBuildGeometryInfoKHR info = tinfo(geom);

		VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
		fsizes(dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &MAXROWS, &sizes);

		const bool made = vkvbo::init(objs.alloc, t.table, MAXROWS * sizeof(VkDeviceAddress), tableuse) &&
						  vkvbo::init(objs.alloc, t.rows, MAXROWS * sizeof(srow), rowuse) &&
						  vkvbo::init(objs.alloc, t.buf, sizes.accelerationStructureSize, topuse) &&
						  vkvbo::init(objs.alloc, t.scratch, sizes.buildScratchSize + salign, scratchuse);

		const VkAccelerationStructureCreateInfoKHR cinfo{
			.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
			.buffer = t.buf.buffer,
			.size = sizes.accelerationStructureSize,
			.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
		};

		if (!made || fcreate(dev, &cinfo, nullptr, &t.as) != VK_SUCCESS) {
			t.as = VK_NULL_HANDLE;
			tfree(objs, t);
			return false;
		}

		const VkAccelerationStructureDeviceAddressInfoKHR ainfo{
			.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
			.accelerationStructure = t.as,
		};
		const VkDeviceAddress mask = salign - 1;

		t.addr = faddr(dev, &ainfo);
		t.saddr = (t.scratch.address + mask) & ~mask;
		return true;
	}

	inline ttop* tget(rvkbucket& objs) noexcept {
		ttop* const t = g_tready.load(std::memory_order_acquire);

		if (t != nullptr || g_tasked.load(std::memory_order_relaxed) || !gjobs.isrun() || g_tasked.exchange(true, std::memory_order_relaxed))
			return t;

		gjobs.enqueue(
			[o = &objs]() noexcept {
				if (tmake(*o, g_ttop))
					g_tready.store(&g_ttop, std::memory_order_release);
				else
					SDL_Log("[rview2] rays: the top level could not be made, what needs it stays off");
			},
			jprio::low);

		return nullptr;
	}

	inline void ssweep(bool want) {
		static uint64_t last = 0;
		static uint32_t turn = 0;

		if (want) {
			last = SDL_GetTicks();
			return;
		}

		if (last == 0 || (++turn & 63) != 0 || SDL_GetTicks() - last < structkeep || g_sbusy.load(std::memory_order_acquire))
			return;

		auto& row = vkrenderer::g_asset_death_row;
		ttop* const t = g_tready.load(std::memory_order_acquire);
		bool rest = t == nullptr && g_tasked.load(std::memory_order_relaxed);

		for (auto& [id, m] : g_smodels) {
			if (m.state == sstate::waits)
				continue;

			if (m.state == sstate::coming) {
				rest = true;
				continue;
			}

			if (m.state == sstate::card)
				row.push_back({.as = m.as, .asbuf = m.buf});

			m.state = sstate::waits;
			m.as = VK_NULL_HANDLE;
			m.buf = {};
			m.addr = 0;
			smark(id, nullptr);
			g_swaiting.push_back(id);
		}

		g_ssets.clear();

		if (t != nullptr) {
			row.push_back({.as = t->as, .asbuf = t->buf});
			row.push_back({.vbo = t->table});
			row.push_back({.vbo = t->rows});
			row.push_back({.vbo = t->scratch});
			*t = {};
			g_tready.store(nullptr, std::memory_order_relaxed);
			g_tasked.store(false, std::memory_order_relaxed);
		}

		if (!rest)
			last = 0;
	}

	inline void tclean(rdev& objs) {
		g_tready.store(nullptr, std::memory_order_relaxed);
		tfree(objs, g_ttop);
	}

	inline void trows(VkCommandBuffer c, ttop& t, VkPipeline p, uint32_t ninst, uint32_t frame, VkDeviceAddress homes, uint32_t nposes) {
		constexpr VkPipelineStageFlags2 comp = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		constexpr VkPipelineStageFlags2 copy = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
		constexpr VkAccessFlags2 reads = VK_ACCESS_2_SHADER_READ_BIT;
		constexpr VkAccessFlags2 writes = VK_ACCESS_2_TRANSFER_WRITE_BIT;

		if (t.fresh || !g_ssets.empty()) {
			sbarrier<comp, reads, copy, writes>(c);

			if (t.fresh) {
				vkCmdFillBuffer(c, t.table.buffer, 0, VK_WHOLE_SIZE, 0);
				sbarrier<copy, writes, copy, writes>(c);
				t.fresh = false;
			}

			for (const auto& [id, addr] : g_ssets)
				vkCmdUpdateBuffer(c, t.table.buffer, id * sizeof(VkDeviceAddress), sizeof(VkDeviceAddress), &addr);

			sbarrier<copy, writes, comp, reads>(c);
			g_ssets.clear();
		}

		vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, p);
		vkCmdBindDescriptorSets(
			c, VK_PIPELINE_BIND_POINT_COMPUTE, rview::core::globalPipelineLayout, 0, 1, &rview::core::globalBindlessSet, 0, nullptr);

		vkpushconstants pc{};
		pc.stride = ninst;
		pc.frameIndex = frame;
		pc.nposes = nposes;
		pc.rows = lohi(t.rows.address);
		pc.table = lohi(t.table.address);
		pc.homes = homes;
		vkCmdPushConstants(c,
						   rview::core::globalPipelineLayout,
						   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
						   0,
						   sizeof(vkpushconstants),
						   &pc);

		vkCmdDispatch(c, (ninst + 63) / 64, 1, 1);
	}

	inline void tbuild(VkCommandBuffer c, ttop& t, uint32_t ninst) {
		const VkAccelerationStructureGeometryKHR geom = tgeom(t.rows.address);
		VkAccelerationStructureBuildGeometryInfoKHR info = tinfo(geom);
		info.dstAccelerationStructure = t.as;
		info.scratchData.deviceAddress = t.saddr;

		const VkAccelerationStructureBuildRangeInfoKHR range{.primitiveCount = ninst};
		const VkAccelerationStructureBuildRangeInfoKHR* const ranges = &range;
		fbuild(c, 1, &info, &ranges);
	}
}
