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
#include <glm/glm.hpp>
#include <limits>
#include <rend/switches.hpp>
#include <unordered_map>
#include <utility>
#include <vector>
#include <vkrenderer.hpp>
#include <vkvbo.hpp>

namespace poses {
	inline constexpr uint32_t NONE = 0xFFFFFFFF, MAXPOSES = 65535, SWEEP = 1024;
	inline constexpr uint32_t MAXGROUPS = 65535;
	inline constexpr uint64_t SKINREST = 300;
	inline constexpr VkDeviceSize STARTS = MAXPOSES * sizeof(spose);
	inline constexpr VkDeviceSize HOMES = STARTS + (MAXPOSES + 1) * sizeof(uint32_t);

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
		uint32_t who = NONE;
		uint32_t inst = 0;
		uint32_t posed = NOPOSE;
		float bound = 0.0f;
		float dist = 0.0f;
		bool seen = false;
		bool casts = false;
		uint64_t frame = 0;
		uint64_t used = 0;
		uint64_t stamp = 0;
	};

	struct bufs {
		GpuBuffer skins{};
		std::array<GpuBuffer, rview::core::MAX_FRAMES_IN_FLIGHT> lists{};
		uint32_t nblocks = 0;
	};

	inline std::vector<pose> g_poses(1);
	inline std::vector<uint32_t> g_pfree;
	inline std::vector<uint32_t> g_shown;
	inline std::vector<uint64_t> g_wishes;
	inline std::unordered_map<pkey, uint32_t, khash> g_places;
	inline uint64_t g_frame = 0;
	inline uint64_t g_ticks = 0;
	inline uint64_t g_bused = 0;
	inline uint64_t g_bframe = 0;
	inline bufs* g_bufs = nullptr;
	inline std::atomic<bufs*> g_made{nullptr};
	inline bool g_making = false;
	inline bool g_stuck = false;
	inline uint32_t g_mb = NONE;
	inline uint64_t g_mbat = 0;
	inline spose* g_list = nullptr;
	inline uint32_t* g_starts = nullptr;
	inline VkDeviceAddress* g_homes = nullptr;
	inline uint32_t g_room = 0;
	inline uint32_t g_nlist = 0;
	inline uint32_t g_ntaken = 0;
	inline glm::vec3 g_eye{};
	inline std::array<glm::vec4, 4> g_sides{};
	inline float g_reach = 0.0f;

	inline uint32_t vblocks(uint32_t model) noexcept {
		if (model >= g_assets.models.size() || g_assets.models[model].primitiveCount == 0)
			return 0;

		const ModelMetadata& m = g_assets.models[model];
		const PrimitiveMetadata& last = g_assets.primitives[m.firstPrimitiveIndex + m.primitiveCount - 1];

		return (last.vfirst + last.vertexCount + SKINBLOCK - 1) / SKINBLOCK;
	}

	inline float vbound(uint32_t model) noexcept {
		const ModelMetadata& m = g_assets.models[model];
		const glm::vec3 low = glm::abs(glm::vec3{m.aabbMinX, m.aabbMinY, m.aabbMinZ});
		const glm::vec3 high = glm::abs(glm::vec3{m.aabbMaxX, m.aabbMaxY, m.aabbMaxZ});

		return 1.25f * glm::length(glm::max(low, high));
	}

	inline bufs* make(VmaAllocator alloc, uint32_t nblocks) noexcept {
		constexpr VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		const VkBufferUsageFlags skinuse = rays::on ? usage | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR : usage;
		const VkDeviceSize lsize = rays::on ? HOMES + (MAXPOSES + 1) * sizeof(VkDeviceAddress) : HOMES;
		bufs b{.nblocks = nblocks};
		bool ok = vkvbo::init(alloc, b.skins, VkDeviceSize{nblocks} * SKINBLOCK * sizeof(svert), skinuse);

		for (GpuBuffer& l : b.lists)
			ok = ok && vkvbo::minit(alloc, l, lsize, usage);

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

		if (g_aknobs.skinmb != g_mb) {
			g_mb = g_aknobs.skinmb;
			g_mbat = g_bused;
			g_stuck = false;
		}

		if (bufs* const made = g_made.load(std::memory_order_acquire)) {
			g_made.store(nullptr, std::memory_order_relaxed);
			g_making = false;

			if (made->nblocks != 0) {
				drop(std::exchange(g_bufs, made));
				SDL_Log("[rview2] poses: %u MB for the results now, the last frame had %u poses that need %.1f MB", made->nblocks / 1024,
						g_acount.nseen + g_acount.ncasts, g_acount.nblocks / 1024.0);
			} else {
				delete made;
				g_stuck = true;
			}
		}

		if (g_mb == 0) {
			drop(std::exchange(g_bufs, nullptr));
			return nullptr;
		}

		const uint32_t have = g_bufs ? g_bufs->nblocks : 0;
		const uint32_t need = g_acount.nblocks;
		const uint32_t most = g_mb * 1024;
		const uint32_t more = (std::max(need + need / 4, have + have / 2) + 1023) / 1024 * 1024;
		const uint32_t want = have > most ? most : need > have ? std::min(more, most) : have;
		const bool rested = have == 0 || g_bused - g_mbat >= SKINREST;

		if (want != have && rested && !g_stuck && !g_making && gjobs.isrun()) {
			g_making = true;
			gjobs.enqueue([alloc = objs.alloc, want]() noexcept { g_made.store(make(alloc, want), std::memory_order_release); }, jprio::low);
		}

		return g_bufs;
	}

	inline void open(bufs* b, const glm::mat4& vp, const glm::vec3& eye, float reach) noexcept {
		g_frame = rview::core::global_frame_counter.load(std::memory_order_relaxed);
		g_ticks = SDL_GetTicks();
		g_list = b ? static_cast<spose*>(b->lists[rview::core::currentFrame].mapped) : nullptr;
		g_starts = b ? reinterpret_cast<uint32_t*>(g_list + MAXPOSES) : nullptr;
		g_homes = b && rays::on ? reinterpret_cast<VkDeviceAddress*>(g_starts + MAXPOSES + 1) : nullptr;
		g_room = b ? b->nblocks : 0;
		g_nlist = 0;
		g_ntaken = 0;
		g_acount = {.mb = g_room / 1024};
		g_shown.clear();
		g_eye = eye;
		g_reach = reach;

		const glm::mat4 rows = glm::transpose(vp);
		g_sides = {rows[3] + rows[0], rows[3] - rows[0], rows[3] + rows[1], rows[3] - rows[1]};

		for (glm::vec4& side : g_sides)
			side /= glm::length(glm::vec3{side});
	}

	inline uint32_t take(uint32_t place, const pkey& k, uint32_t who) noexcept {
		if (const auto hit = g_places.find(k); hit != g_places.end())
			return hit->second;

		if (pose& p = g_poses[place]; p.key.model == k.model && p.frame != g_frame && p.nuse == 1 && p.who == who) {
			auto node = g_places.extract(p.key);
			node.key() = k;
			g_places.insert(std::move(node));
			p.key = k;

			return place;
		}

		const uint32_t nblocks = vblocks(k.model);
		const bool full = g_pfree.empty() && g_poses.size() > MAXPOSES;

		if (nblocks == 0 || full)
			return 0;

		uint32_t at = static_cast<uint32_t>(g_poses.size());

		if (g_pfree.empty()) {
			g_poses.emplace_back();
			g_pfree.reserve(g_poses.capacity());
			g_shown.reserve(g_poses.capacity());
			g_wishes.reserve(g_poses.capacity());
		} else {
			at = g_pfree.back();
			g_pfree.pop_back();
		}

		g_poses[at] = {.key = k, .nblocks = nblocks, .bound = vbound(k.model), .frame = ~g_frame};
		g_places.emplace(k, at);

		return at;
	}

	inline void show(
		uint32_t& place, const pkey& k, uint32_t who, const glm::vec3& pos, const glm::vec3& scale, uint32_t inst, uint64_t stamp) noexcept {
		++g_acount.ninst;

		if (g_poses[place].key != k)
			place = take(place, k, who);

		if (place == 0)
			return;

		pose& p = g_poses[place];

		if (p.frame != g_frame) {
			++g_acount.nposes;
			p.frame = g_frame;
			p.used = g_ticks;
			p.nuse = 0;
			p.inst = inst;
			p.stamp = stamp;
			p.posed = NOPOSE;
			p.seen = false;
			p.casts = false;
			p.dist = std::numeric_limits<float>::max();
			g_shown.push_back(place);
		}

		const glm::vec3 way = pos - g_eye;

		p.who = who;
		++p.nuse;
		p.dist = std::min(p.dist, glm::dot(way, way));

		if (p.seen)
			return;

		const glm::vec3 size = glm::abs(scale);
		const float r = p.bound * std::max({size.x, size.y, size.z});

		const float in = std::ranges::fold_left(g_sides, std::numeric_limits<float>::max(), [&](float least, const glm::vec4& side) {
			return std::min(glm::dot(glm::vec3{side}, pos) + side.w, least);
		});

		p.seen = in >= -r;
		p.casts |= in >= -r - g_reach;
	}

	inline void close(VmaAllocator alloc) noexcept {
		g_wishes.clear();

		for (const uint32_t place : g_shown) {
			const pose& p = g_poses[place];

			if (!p.casts)
				continue;

			g_acount.nseen += p.seen;
			g_acount.ncasts += !p.seen;
			g_acount.nblocks += p.nblocks;
			g_wishes.push_back(uint64_t{!p.seen} << 47 | uint64_t{std::bit_cast<uint32_t>(p.dist)} << 16 | place);
		}

		if (g_starts == nullptr)
			return;

		if (g_acount.nblocks > g_room)
			std::ranges::sort(g_wishes);

		for (const uint64_t wish : g_wishes) {
			pose& p = g_poses[wish & 0xFFFF];

			if (p.nblocks > g_room - g_ntaken)
				continue;

			g_list[g_nlist++] = {.inst = p.inst, .block = g_ntaken};
			p.posed = g_ntaken * SKINBLOCK;
			g_ntaken += p.nblocks;
		}

		for (const uint32_t place : g_shown)
			g_starts[place] = g_poses[place].posed;

		const VmaAllocation list = g_bufs->lists[rview::core::currentFrame].alloc;
		vmaFlushAllocation(alloc, list, 0, g_nlist * sizeof(spose));
		vmaFlushAllocation(alloc, list, STARTS, g_poses.size() * sizeof(uint32_t));

		g_acount.nslots = g_nlist;
		g_acount.nfull = g_ntaken;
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

			g_places.erase(p.key);
			p = {};
			g_pfree.push_back(at);
		}

		g_acount.nplaces = last - static_cast<uint32_t>(g_pfree.size());

		if (g_bframe == g_frame || g_ticks - g_bused < skinkeep)
			return;

		if (bufs* const made = g_made.load(std::memory_order_acquire)) {
			g_made.store(nullptr, std::memory_order_relaxed);
			g_making = false;
			drop(made);
		}

		if (!g_making) {
			drop(std::exchange(g_bufs, nullptr));
			g_stuck = false;
		}
	}

	inline void clean() noexcept {
		drop(g_made.exchange(nullptr, std::memory_order_acquire));
		drop(std::exchange(g_bufs, nullptr));
	}
}
