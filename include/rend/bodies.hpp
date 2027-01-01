#pragma once
#include <algorithm>
#include <atomic>
#include <core/rvk.hpp>
#include <core/scene.hpp>
#include <cstdint>
#include <ranges>
#include <rend/poses.hpp>
#include <rend/rays.hpp>
#include <rend/structs.hpp>
#include <rend/switches.hpp>
#include <span>
#include <utility>
#include <vector>
#include <vkrenderer.hpp>
#include <vkvbo.hpp>
#include "../../shaders/shared.h"

namespace bodies {
	inline constexpr uint32_t MOSTNEW = 256;
	inline constexpr VkDeviceSize SCRATCH = 16 * 1024 * 1024;
	inline constexpr uint64_t AGAIN = 1'000;

	struct body {
		VkAccelerationStructureKHR as = VK_NULL_HANDLE;
		GpuBuffer buf{};
		VkDeviceAddress addr = 0;
		uint32_t model = poses::NONE;
		bool coming = false;
		bool ready = false;
		uint64_t used = 0;
		uint64_t stamp = 0;
	};

	struct order {
		uint32_t place = 0;
		uint32_t model = poses::NONE;
		VkDeviceSize size = 0;
		VkAccelerationStructureKHR as = VK_NULL_HANDLE;
		GpuBuffer buf{};
		VkDeviceAddress addr = 0;
	};

	struct batch {
		std::vector<order> orders;
		VkDeviceSize nscratch = 0;
		GpuBuffer scratch{};
	};

	inline std::vector<body> g_bodies(1);
	inline std::vector<uint32_t> g_ups;
	inline std::vector<VkAccelerationStructureGeometryKHR> g_geoms;
	inline std::vector<VkAccelerationStructureBuildRangeInfoKHR> g_ranges;
	inline std::vector<VkAccelerationStructureBuildGeometryInfoKHR> g_infos;
	inline std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> g_pranges;
	inline batch g_next;
	inline std::atomic<batch*> g_made{nullptr};
	inline bool g_making = false;
	inline bool g_tight = false;
	inline GpuBuffer g_scratch{};
	inline VkDeviceSize g_bytes = 0;
	inline uint32_t g_nbodies = 0;
	inline uint64_t g_again = 0;
	inline uint64_t g_last = 0;

	inline void make(rdev& objs, batch& b) noexcept {
		constexpr VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

		for (order& o : b.orders) {
			if (gjobs.isrun() && rays::smake(objs, o.size, o.as, o.buf))
				o.addr = rays::saddr(objs, o.as);
		}

		if (b.nscratch != 0)
			vkvbo::init(objs.alloc, b.scratch, b.nscratch, usage);
	}

	inline void sdrop() noexcept {
		if (g_scratch.buffer != VK_NULL_HANDLE)
			vkrenderer::g_asset_death_row.push_back({.vbo = std::exchange(g_scratch, {})});
	}

	inline void drop(body& b) noexcept {
		if (b.as == VK_NULL_HANDLE)
			return;

		vkrenderer::g_asset_death_row.push_back({.as = b.as, .asbuf = b.buf});
		g_bytes -= b.buf.size;
		--g_nbodies;
		b.as = VK_NULL_HANDLE;
		b.buf = {};
		b.addr = 0;
	}

	inline void arrive() noexcept {
		batch* const made = g_made.load(std::memory_order_acquire);

		if (made == nullptr)
			return;

		g_made.store(nullptr, std::memory_order_relaxed);
		g_making = false;

		for (const order& o : made->orders) {
			body& b = g_bodies[o.place];
			b.coming = false;

			if (o.as != VK_NULL_HANDLE && b.model == o.model && b.as == VK_NULL_HANDLE) {
				b.as = o.as;
				b.buf = o.buf;
				b.addr = o.addr;
				b.ready = false;
				++g_nbodies;
				continue;
			}

			g_bytes -= o.size;

			if (o.as != VK_NULL_HANDLE)
				vkrenderer::g_asset_death_row.push_back({.as = o.as, .asbuf = o.buf});
			else
				g_again = poses::g_ticks + AGAIN;
		}

		if (made->scratch.buffer != VK_NULL_HANDLE) {
			sdrop();
			g_scratch = made->scratch;
		} else if (made->nscratch != 0) {
			g_again = poses::g_ticks + AGAIN;
		}

		delete made;
	}

	inline void pick(rdev& objs, bool want) noexcept {
		arrive();
		g_ups.clear();

		if (!want || poses::g_nlist == 0)
			return;

		g_last = poses::g_ticks;

		if (g_bodies.size() < poses::g_poses.size()) {
			g_bodies.resize(poses::g_poses.size());
			g_ups.reserve(g_bodies.capacity());
		}

		for (const uint32_t place : poses::g_shown)
			poses::g_homes[place] = 0;

		const uint64_t mosttris = uint64_t{g_aknobs.structtris} * 1000;
		const VkDeviceSize mostbytes = VkDeviceSize{g_aknobs.structmb} * 1048576;
		const bool due = !g_making && poses::g_ticks >= g_again;

		const auto ready = [](uint64_t wish) noexcept -> const rays::smodel* {
			const poses::pose& p = poses::g_poses[wish & 0xFFFF];

			return p.posed == NOPOSE ? nullptr : rays::sready(p.key.model);
		};

		if (g_acount.nblocks <= poses::g_room) {
			uint64_t ntris = 0;
			VkDeviceSize nbytes = 0;

			for (const uint64_t wish : poses::g_wishes) {
				if (const rays::smodel* const m = ready(wish)) {
					ntris += m->ntris;
					nbytes += m->buf.size;
				}
			}

			if (ntris > mosttris || nbytes > mostbytes)
				std::ranges::sort(poses::g_wishes);
		}

		uint64_t ntris = 0;
		VkDeviceSize nbytes = 0;
		VkDeviceSize nscratch = 0;

		for (const uint64_t wish : poses::g_wishes) {
			const rays::smodel* const m = ready(wish);

			if (m == nullptr || nbytes + m->buf.size > mostbytes)
				continue;

			if (ntris + m->ntris > mosttris && (nbytes != 0 || mosttris == 0))
				continue;

			ntris += m->ntris;
			nbytes += m->buf.size;
			nscratch = std::max(nscratch, m->nscratch);

			const auto place = static_cast<uint32_t>(wish & 0xFFFF);
			const uint32_t model = poses::g_poses[place].key.model;
			body& b = g_bodies[place];

			if (b.model != model || (b.as != VK_NULL_HANDLE && b.buf.size != m->buf.size)) {
				drop(b);
				b.model = model;
			}

			b.used = poses::g_ticks;

			if (b.as != VK_NULL_HANDLE) {
				if (m->nscratch + rays::salign <= g_scratch.size) {
					poses::g_homes[place] = b.addr;

					if (!b.ready || b.stamp != poses::g_poses[place].stamp) {
						g_ups.push_back(place);
						g_acount.nups += m->ntris;
					}
				}

				continue;
			}

			if (!due || b.coming || g_next.orders.size() >= MOSTNEW)
				continue;

			if (g_bytes + m->buf.size > mostbytes) {
				g_tight = true;
				continue;
			}

			g_next.orders.reserve(MOSTNEW);
			g_next.orders.push_back({.place = place, .model = model, .size = m->buf.size});
			g_bytes += m->buf.size;
			b.coming = true;
		}

		const VmaAllocation list = poses::g_bufs->lists[rview::core::currentFrame].alloc;
		vmaFlushAllocation(objs.alloc, list, poses::HOMES, poses::g_poses.size() * sizeof(VkDeviceAddress));

		g_acount.ntris = static_cast<uint32_t>(ntris);

		const VkDeviceSize need = std::max(SCRATCH, nscratch) + rays::salign;

		if (due && nbytes != 0 && g_scratch.size < need)
			g_next.nscratch = need;

		if ((g_next.orders.empty() && g_next.nscratch == 0) || !gjobs.isrun())
			return;

		g_making = true;
		gjobs.enqueue(
			[made = new batch(std::exchange(g_next, {})), &objs]() noexcept {
				make(objs, *made);
				g_made.store(made, std::memory_order_release);
			},
			jprio::low);
	}

	inline void run(VkCommandBuffer c) noexcept {
		constexpr VkPipelineStageFlags2 build = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
		constexpr VkAccessFlags2 wrote = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;

		g_geoms.clear();
		g_ranges.clear();
		g_infos.clear();
		g_pranges.clear();

		for (const uint32_t place : g_ups) {
			const poses::pose& p = poses::g_poses[place];
			const rays::smodel& m = *rays::sready(p.key.model);
			const auto parts = m.parts | std::views::take(MAXMODELPRIMS);
			const auto prims = std::span(g_assets.primitives).subspan(g_assets.models[p.key.model].firstPrimitiveIndex);
			body& b = g_bodies[place];

			for (const auto [part, prim] : std::views::zip(parts, prims)) {
				const VkDeviceAddress verts = poses::g_bufs->skins.address + (p.posed + prim.vfirst) * sizeof(svert);

				g_geoms.push_back(rays::sgeo(part, verts, sizeof(svert), m.address + part.idx));
				g_ranges.push_back({.primitiveCount = rays::sprims(part)});
			}

			g_infos.push_back({
				.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
				.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
				.flags = rays::sflags(true),
				.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR,
				.srcAccelerationStructure = b.ready ? b.as : m.as,
				.dstAccelerationStructure = b.as,
				.geometryCount = static_cast<uint32_t>(parts.size()),
				.scratchData = {.deviceAddress = m.nscratch},
			});

			b.ready = true;
			b.stamp = p.stamp;
		}

		for (auto at = 0uz; auto& info : g_infos) {
			info.pGeometries = g_geoms.data() + at;
			g_pranges.push_back(g_ranges.data() + at);
			at += info.geometryCount;
		}

		const VkDeviceAddress base = rays::sup(g_scratch.address, rays::salign);
		const VkDeviceSize room = g_scratch.size - rays::salign;
		const auto n = static_cast<uint32_t>(g_infos.size());
		VkDeviceSize used = 0;
		uint32_t first = 0;

		for (uint32_t i = 0; i < n; ++i) {
			VkDeviceAddress& scratch = g_infos[i].scratchData.deviceAddress;
			const VkDeviceSize need = scratch;

			if (used + need > room) {
				rays::fbuild(c, i - first, g_infos.data() + first, g_pranges.data() + first);
				rays::sbarrier<build, wrote, build, wrote | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR>(c);
				first = i;
				used = 0;
			}

			scratch = base + used;
			used += need;
		}

		rays::fbuild(c, n - first, g_infos.data() + first, g_pranges.data() + first);
	}

	inline void sweep() noexcept {
		static uint32_t at = 0;
		const uint32_t last = static_cast<uint32_t>(g_bodies.size()) - 1;

		for (uint32_t n = std::min(poses::SWEEP, last); n > 0; --n) {
			at = at < last ? at + 1 : 1;
			body& b = g_bodies[at];

			if (b.as == VK_NULL_HANDLE || b.used == poses::g_ticks)
				continue;

			if (g_tight || poses::g_ticks - b.used >= g_aknobs.posekeep)
				drop(b);
		}

		g_tight = false;

		if (g_bytes == 0 && !g_making && poses::g_ticks - g_last >= structkeep)
			sdrop();

		g_acount.nbodies = g_nbodies;
		g_acount.bodymb = static_cast<float>(rays::smb(g_bytes));
	}

	inline void clean() noexcept {
		arrive();
		std::ranges::for_each(g_bodies, drop);
		sdrop();
	}
}
