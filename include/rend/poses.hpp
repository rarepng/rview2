#pragma once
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

namespace poses {
	inline constexpr uint32_t NONE = 0xFFFFFFFF, MAXPOSES = 65535, SWEEP = 1024;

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
		uint64_t frame = 0;
		uint64_t used = 0;
	};

	inline std::vector<pose> g_poses(1);
	inline std::vector<uint32_t> g_pfree;
	inline std::unordered_map<pkey, uint32_t, khash> g_places;
	inline uint64_t g_frame = 0;
	inline uint64_t g_ticks = 0;

	inline uint32_t vblocks(uint32_t model) noexcept {
		if (model >= g_assets.models.size() || g_assets.models[model].primitiveCount == 0)
			return 0;

		const ModelMetadata& m = g_assets.models[model];
		const PrimitiveMetadata& last = g_assets.primitives[m.firstPrimitiveIndex + m.primitiveCount - 1];

		return (last.vfirst + last.vertexCount + SKINBLOCK - 1) / SKINBLOCK;
	}

	inline void open() noexcept {
		g_frame = rview::core::global_frame_counter.load(std::memory_order_relaxed);
		g_ticks = SDL_GetTicks();
		g_acount = {};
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

	inline void show(uint32_t& place, const pkey& k) noexcept {
		++g_acount.ninst;

		if (g_poses[place].key != k)
			place = take(place, k);

		if (place == 0)
			return;

		pose& p = g_poses[place];

		if (p.frame != g_frame) {
			++g_acount.nposes;
			g_acount.nblocks += p.nblocks;
			p.frame = g_frame;
			p.used = g_ticks;
			p.nuse = 0;
		}

		++p.nuse;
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
	}
}
