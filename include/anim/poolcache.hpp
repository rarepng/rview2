#pragma once
#include <model_manager.hpp>
#include <anim/anim2.hpp>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace model_manager {
	inline constexpr uint32_t PCMAGIC = 0x43505652, PCVER = 1;
	inline constexpr uint64_t PCALIGN = 4096, PCBUF = 1 << 20, PCMUL = 0x9E3779B97F4A7C15;

	struct pchead {
		uint32_t magic, ver;
		uint64_t key, hash, mods, sig;
		uint32_t njoints, nnodes, nframes, nchans, nfloats;
		float rate, duration;
		uint32_t pad;
		char name[128];
	};

	struct pcchan {
		uint32_t node, path, interp, nkeys, times, vals;
	};

	static_assert(sizeof(pchead) == 200);
	static_assert(sizeof(pcchan) == 24);
	static_assert(std::is_trivially_copyable_v<pchead>);
	static_assert(std::is_trivially_copyable_v<pcchan>);
	static_assert(sizeof(DualQuatScale) == 48);

	constexpr uint64_t pcstart(const pchead& h) noexcept {
		const uint64_t end = sizeof(pchead) + uint64_t{h.nnodes} * (sizeof(int32_t) + sizeof(glm::mat4)) +
							 uint64_t{h.njoints} * (sizeof(uint32_t) + sizeof(glm::mat4)) + uint64_t{h.nchans} * sizeof(pcchan) +
							 uint64_t{h.nfloats} * sizeof(float);
		return (end + PCALIGN - 1) & ~(PCALIGN - 1);
	}

	constexpr uint64_t pcsize(const pchead& h) noexcept {
		return pcstart(h) + uint64_t{h.nframes} * h.njoints * sizeof(DualQuatScale) + sizeof(h.key);
	}

	constexpr uint64_t pcmix(uint64_t x, uint64_t word) noexcept {
		return std::rotl(x ^ word, 29) * PCMUL;
	}

	inline uint64_t pchash(uint64_t h, const void* p, size_t n) noexcept {
		uint64_t a = h;
		uint64_t b = h + PCMUL;
		uint64_t c = h + 2 * PCMUL;
		uint64_t d = h + 3 * PCMUL;

		const auto eat = [&](const std::byte* from) {
			std::array<uint64_t, 4> w;
			std::memcpy(w.data(), from, sizeof(w));
			a = pcmix(a, w[0]);
			b = pcmix(b, w[1]);
			c = pcmix(c, w[2]);
			d = pcmix(d, w[3]);
		};

		const std::byte* at = static_cast<const std::byte*>(p);
		size_t left = n;

		for (; left >= 32; left -= 32, at += 32)
			eat(at);

		if (left != 0) {
			std::array<std::byte, 32> rest{};
			std::memcpy(rest.data(), at, left);
			eat(rest.data());
		}

		const uint64_t x = pcmix(pcmix(pcmix(pcmix(n, a), b), c), d);
		return x ^ (x >> 32);
	}

	inline uint64_t pcskel(const ParsedSkeleton& s) noexcept {
		const std::array<uint32_t, 2> counts{s.nodeCount, s.jointCount};

		uint64_t h = pchash(0, counts.data(), sizeof(counts));
		h = pchash(h, s.parentIndices.get(), s.nodeCount * sizeof(int32_t));
		h = pchash(h, s.jointToNodeMap.get(), s.jointCount * sizeof(uint32_t));
		h = pchash(h, s.localTransforms.get(), s.nodeCount * sizeof(glm::mat4));
		return pchash(h, s.inverseBindMatrices.get(), s.jointCount * sizeof(glm::mat4));
	}

	template <typename T> inline std::span<const std::byte> pcraw(const T* p, size_t n) noexcept {
		return std::as_bytes(std::span(p, n));
	}

	inline uint32_t pcnode(const DODRawChannel& c, const ParsedSkeleton& s) noexcept {
		return static_cast<uint32_t>(s.gltfToTopoMap[c.targetNode]);
	}

	inline std::span<const std::byte> pcvals(const DODRawChannel& c) noexcept {
		const size_t n = c.interp == InterpolationType::CubicSpline ? 3uz * c.keyCount : c.keyCount;
		return c.path == AnimPathType::Rotation ? pcraw(c.quatValues, n) : pcraw(c.vec3Values, n);
	}

	inline uint64_t pcpool(uint64_t shash, const DODRawClip& clip, const ParsedSkeleton& s) noexcept {
		uint64_t h = pchash(shash, &clip.duration, sizeof(clip.duration));
		uint64_t thash = 0;
		const float* last = nullptr;

		for (const DODRawChannel& c : std::span(clip.channels, clip.channelCount)) {
			if (c.times != last)
				thash = pchash(0, c.times, c.keyCount * sizeof(float));

			last = c.times;

			const auto vals = pcvals(c);
			const std::array<uint64_t, 6> words{
				pcnode(c, s), static_cast<uint64_t>(c.path), static_cast<uint64_t>(c.interp), c.keyCount, thash, pchash(0, vals.data(), vals.size())};
			h = pchash(h, words.data(), sizeof(words));
		}

		return h;
	}

	inline uint64_t pckey(uint64_t hash, float rate, uint64_t mods) noexcept {
		const std::array<uint64_t, 3> words{hash, std::bit_cast<uint32_t>(rate), mods};
		return pchash(0, words.data(), sizeof(words));
	}

	struct iodel {
		static void operator()(SDL_IOStream* io) noexcept {
			SDL_CloseIO(io);
		}
	};

	using iofile = std::unique_ptr<SDL_IOStream, iodel>;

	inline std::string pcpath(uint64_t key) {
		return std::format(".cache/{:016x}.pool", key);
	}

	inline iofile pcopen(uint64_t key, pchead& out) {
		iofile io{SDL_IOFromFile(pcpath(key).c_str(), "rb")};
		uint64_t last = 0;

		const auto get = [&io](void* to, size_t n) {
			for (size_t got = 0; got < n;) {
				const size_t r = SDL_ReadIO(io.get(), static_cast<std::byte*>(to) + got, n - got);

				if (r == 0)
					return false;

				got += r;
			}

			return true;
		};

		if (!io || !get(&out, sizeof(out)) || out.magic != PCMAGIC || out.ver != PCVER || out.key != key ||
			std::cmp_not_equal(SDL_GetIOSize(io.get()), pcsize(out)) ||
			SDL_SeekIO(io.get(), -static_cast<Sint64>(sizeof(last)), SDL_IO_SEEK_END) < 0 || !get(&last, sizeof(last)) || last != key)
			return {};

		return io;
	}

	inline bool pcwrite(const AnimPoolData& pool, uint64_t hash, uint64_t mods, const DODRawClip& clip, const ParsedSkeleton& s) {
		static std::atomic<uint32_t> ntmp{0};
		static std::atomic<bool> told{false};
		static constexpr std::array<std::byte, PCALIGN> zeros{};

		std::vector<pcchan> chans;
		std::vector<std::span<const std::byte>> tracks;
		chans.reserve(clip.channelCount);
		tracks.reserve(2uz * clip.channelCount);

		uint32_t nfloats = 0;
		const float* last = nullptr;

		const auto add = [&](std::span<const std::byte> part) {
			tracks.push_back(part);
			return std::exchange(nfloats, nfloats + static_cast<uint32_t>(part.size() / sizeof(float)));
		};

		for (const DODRawChannel& c : std::span(clip.channels, clip.channelCount)) {
			const uint32_t times = c.times == last ? chans.back().times : add(pcraw(c.times, c.keyCount));
			const uint32_t vals = add(pcvals(c));

			chans.push_back({pcnode(c, s), static_cast<uint32_t>(c.path), static_cast<uint32_t>(c.interp), c.keyCount, times, vals});
			last = c.times;
		}

		pchead head{.magic = PCMAGIC,
					.ver = PCVER,
					.key = pool.ckey,
					.hash = hash,
					.mods = mods,
					.sig = pool.skeletonSignature,
					.njoints = pool.jointCount,
					.nnodes = pool.nodeCount,
					.nframes = pool.frameCount,
					.nchans = clip.channelCount,
					.nfloats = nfloats,
					.rate = pool.sampleRate,
					.duration = pool.duration,
					.pad = 0,
					.name = {}};
		pool.name.copy(head.name, sizeof(head.name) - 1);

		const std::string tmp = std::format(".cache/{:016x}.{}.tmp", pool.ckey, ntmp.fetch_add(1, std::memory_order_relaxed));

		iofile io;
		uint64_t at = 0;
		std::vector<std::byte> buf;
		buf.reserve(PCBUF);

		const auto out = [&](std::span<const std::byte> part) { return SDL_WriteIO(io.get(), part.data(), part.size()) == part.size(); };

		const auto flush = [&] {
			const bool ok = out(buf);
			buf.clear();
			return ok;
		};

		const auto put = [&](std::span<const std::byte> part) {
			at += part.size();

			if (buf.size() + part.size() > PCBUF && !flush())
				return false;

			if (part.size() >= PCBUF)
				return out(part);

			buf.append_range(part);
			return true;
		};

		const auto save = [&] {
			return SDL_CreateDirectory(".cache") && (io = iofile{SDL_IOFromFile(tmp.c_str(), "wb")}) && put(pcraw(&head, 1)) &&
				   put(pcraw(s.parentIndices.get(), head.nnodes)) && put(pcraw(s.jointToNodeMap.get(), head.njoints)) &&
				   put(pcraw(s.localTransforms.get(), head.nnodes)) && put(pcraw(s.inverseBindMatrices.get(), head.njoints)) &&
				   put(pcraw(chans.data(), chans.size())) && std::ranges::all_of(tracks, put) && put(std::span(zeros).first(pcstart(head) - at)) &&
				   put(pcraw(pool.finalJointDQs.data(), pool.finalJointDQs.size())) && put(pcraw(&pool.ckey, 1)) && flush() &&
				   SDL_CloseIO(io.release()) && SDL_RenamePath(tmp.c_str(), pcpath(pool.ckey).c_str());
		};

		if (save())
			return true;

		const std::string why = SDL_GetError();
		io.reset();
		SDL_RemovePath(tmp.c_str());

		pchead old;

		if (pcopen(pool.ckey, old))
			return true;

		if (!told.exchange(true, std::memory_order_relaxed))
			SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "pool %s gets no cache file: %s", pool.name.c_str(), why.c_str());

		return false;
	}
}
