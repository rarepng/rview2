#pragma once
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <core/rvk.hpp>
#include <core/scene.hpp>
#include <cstddef>
#include <cstdint>
#include <rend/switches.hpp>
#include <unordered_map>
#include <utility>
#include <vector>
#include <vkrenderer.hpp>
#include <vkvbo.hpp>

namespace poses {
	inline constexpr uint32_t NONE = 0xFFFFFFFF, MAXPOSES = 65535, SWEEP = 1024;
	inline constexpr uint32_t MAXGROUPS = 65535;

	struct pkey {
		uint32_t model = NONE;
		uint32_t pool = NONE;
		uint32_t off = NONE;
		uint32_t own = NONE;

		bool operator==(const pkey&) const = default;
	};

	struct khash {
		static size_t operator()(const pkey& k) noexcept {
			constexpr uint64_t mul = 0x9E3779B97F4A7C15;
			const auto [a, b] = std::bit_cast<std::array<uint64_t, 2>>(k);
			const uint64_t h = (std::rotl(a * mul, 32) ^ b) * mul;

			return h ^ (h >> 32);
		}
	};

	struct pose {
		pkey key{};
		uint32_t nblocks = 0;
		uint32_t nuse = 0;
		uint32_t slot = 0;
		uint64_t frame = 0;
		uint64_t used = 0;
	};

	struct bufs {
		GpuBuffer skins{};
		std::array<GpuBuffer, rview::core::MAX_FRAMES_IN_FLIGHT> lists{};
		uint32_t nblocks = 0;
	};

	inline std::vector<pose> g_poses(1);
	inline std::vector<uint32_t> g_pfree;
	inline std::unordered_map<pkey, uint32_t, khash> g_places;
	inline uint64_t g_frame = 0;
	inline uint64_t g_ticks = 0;
	inline uint64_t g_bused = 0;
	inline uint64_t g_bframe = 0;
	inline bufs* g_bufs = nullptr;
	inline std::atomic<bufs*> g_made{nullptr};
	inline bool g_making = false;
	inline uint32_t g_most = NONE;
	inline spose* g_list = nullptr;
	inline uint32_t g_room = 0;
	inline uint32_t g_nlist = 0;
	inline uint32_t g_ntaken = 0;

	inline uint32_t vblocks(uint32_t model) noexcept {
		if (model >= g_assets.models.size() || g_assets.models[model].primitiveCount == 0)
			return 0;

		const ModelMetadata& m = g_assets.models[model];
		const PrimitiveMetadata& last = g_assets.primitives[m.firstPrimitiveIndex + m.primitiveCount - 1];

		return (last.vfirst + last.vertexCount + SKINBLOCK - 1) / SKINBLOCK;
	}

	inline bufs* make(VmaAllocator alloc, uint32_t nblocks) noexcept {
		constexpr VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		bufs b{.nblocks = nblocks};
		bool ok = vkvbo::init(alloc, b.skins, VkDeviceSize{nblocks} * SKINBLOCK * sizeof(svert), usage);

		for (GpuBuffer& l : b.lists)
			ok = ok && vkvbo::minit(alloc, l, MAXPOSES * sizeof(spose), usage);

		if (ok)
			return new bufs{b};

		vmaDestroyBuffer(alloc, b.skins.buffer, b.skins.alloc);

		for (const GpuBuffer& l : b.lists)
			vmaDestroyBuffer(alloc, l.buffer, l.alloc);

		return new bufs{};
	}

	inline void drop(bufs* b) noexcept {
		if (b == nullptr)
			return;

		vkrenderer::g_asset_death_row.push_back({.vbo = b->skins});

		for (const GpuBuffer& l : b->lists)
			vkrenderer::g_asset_death_row.push_back({.vbo = l});

		delete b;
	}

	inline bufs* get(rvkbucket& objs) noexcept {
		g_bused = SDL_GetTicks();
		g_bframe = rview::core::global_frame_counter.load(std::memory_order_relaxed);

		if (bufs* const made = g_made.load(std::memory_order_acquire)) {
			g_made.store(nullptr, std::memory_order_relaxed);
			g_making = false;

			if (made->nblocks != 0) {
				drop(std::exchange(g_bufs, made));
				SDL_Log("[rview2] poses: %u MB for the results now, the last frame had %u poses that need %.1f MB", made->nblocks / 1024,
						g_acount.nposes, g_acount.nblocks / 1024.0);
			} else {
				delete made;
				g_most = g_bufs ? g_bufs->nblocks : 0;
			}
		}

		const uint32_t have = g_bufs ? g_bufs->nblocks : 0;
		const uint32_t need = g_acount.nblocks;
		const uint32_t most = std::min(g_aknobs.skinmb * 1024, g_most);
		const uint32_t want = have > most ? most : need > have ? std::min((need + need / 4 + 1023) / 1024 * 1024, most) : have;

		if (want != have && !g_making && gjobs.isrun()) {
			g_making = true;
			gjobs.enqueue([alloc = objs.alloc, want]() noexcept { g_made.store(make(alloc, want), std::memory_order_release); }, jprio::low);
		}

		return g_bufs;
	}

	inline void open(bufs* b) noexcept {
		g_frame = rview::core::global_frame_counter.load(std::memory_order_relaxed);
		g_ticks = SDL_GetTicks();
		g_list = b ? static_cast<spose*>(b->lists[rview::core::currentFrame].mapped) : nullptr;
		g_room = b ? b->nblocks : 0;
		g_nlist = 0;
		g_ntaken = 0;
		g_acount = {.mb = g_room / 1024};
	}

	inline uint32_t take(uint32_t place, const pkey& k) noexcept {
		if (k.own == NONE) {
			if (const auto hit = g_places.find(k); hit != g_places.end())
				return hit->second;

			if (pose& p = g_poses[place]; p.key.own == NONE && p.key.model == k.model && p.frame != g_frame && p.nuse == 1) {
				auto node = g_places.extract(p.key);
				node.key() = k;
				g_places.insert(std::move(node));
				p.key = k;

				return place;
			}
		}

		const uint32_t nblocks = vblocks(k.model);
		const bool full = g_pfree.empty() && g_poses.size() > MAXPOSES;

		if (nblocks == 0 || full)
			return 0;

		uint32_t at = static_cast<uint32_t>(g_poses.size());

		if (g_pfree.empty()) {
			g_poses.emplace_back();
			g_pfree.reserve(g_poses.capacity());
		} else {
			at = g_pfree.back();
			g_pfree.pop_back();
		}

		g_poses[at] = {.key = k, .nblocks = nblocks, .frame = ~g_frame};

		if (k.own == NONE)
			g_places.emplace(k, at);

		return at;
	}

	inline uint32_t show(uint32_t& place, const pkey& k, uint32_t inst) noexcept {
		++g_acount.ninst;

		if (g_poses[place].key != k)
			place = take(place, k);

		if (place == 0)
			return 0;

		pose& p = g_poses[place];

		if (p.frame != g_frame) {
			++g_acount.nposes;
			g_acount.nblocks += p.nblocks;
			p.frame = g_frame;
			p.used = g_ticks;
			p.nuse = 0;
			p.slot = 0;

			if (p.nblocks <= g_room - g_ntaken) {
				g_list[g_nlist] = {.inst = inst, .block = g_ntaken};
				g_ntaken += p.nblocks;
				p.slot = ++g_nlist;
			}
		}

		++p.nuse;

		return p.slot;
	}

	inline void close(VmaAllocator alloc) noexcept {
		if (g_nlist != 0)
			vmaFlushAllocation(alloc, g_bufs->lists[rview::core::currentFrame].alloc, 0, g_nlist * sizeof(spose));

		g_acount.nslots = g_nlist;
	}

	inline void run(VkCommandBuffer c, VkPipeline p) noexcept {
		vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, p);
		vkCmdBindDescriptorSets(
			c, VK_PIPELINE_BIND_POINT_COMPUTE, rview::core::globalPipelineLayout, 0, 1, &rview::core::globalBindlessSet, 0, nullptr);

		vkpushconstants pc{};
		pc.frameIndex = rview::core::currentFrame;
		pc.nposes = g_nlist;
		pc.poses = g_bufs->lists[rview::core::currentFrame].address;
		pc.skins = g_bufs->skins.address;

		for (uint32_t at = 0; at < g_ntaken; at += MAXGROUPS) {
			pc.stride = at;
			vkCmdPushConstants(c,
							   rview::core::globalPipelineLayout,
							   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
							   0,
							   sizeof(vkpushconstants),
							   &pc);
			vkCmdDispatch(c, std::min(g_ntaken - at, MAXGROUPS), 1, 1);
		}
	}

	inline void sweep() noexcept {
		static uint32_t at = 0;
		const uint32_t last = static_cast<uint32_t>(g_poses.size()) - 1;

		for (uint32_t n = std::min(SWEEP, last); n > 0; --n) {
			at = at < last ? at + 1 : 1;
			pose& p = g_poses[at];

			if (p.key.model == NONE || p.frame == g_frame || g_ticks - p.used < g_aknobs.posekeep)
				continue;

			if (p.key.own == NONE)
				g_places.erase(p.key);

			p = {};
			g_pfree.push_back(at);
		}

		g_acount.nplaces = last - static_cast<uint32_t>(g_pfree.size());

		if (!g_making && g_bframe != g_frame && g_ticks - g_bused >= skinkeep) {
			drop(std::exchange(g_bufs, nullptr));
			g_most = NONE;
		}
	}

	inline void clean() noexcept {
		drop(g_made.exchange(nullptr, std::memory_order_acquire));
		drop(std::exchange(g_bufs, nullptr));
	}
}
