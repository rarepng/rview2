#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace race {

	inline constexpr uint64_t HBASIS = 14695981039346656037ull;
	inline constexpr uint64_t HMUL = 0x9E3779B97F4A7C15ull;

	inline uint64_t hwords(uint64_t h, const void* p, size_t n) noexcept {
		const auto* b = static_cast<const unsigned char*>(p);

		auto mix = [&h](uint64_t w) noexcept {
			h ^= w;
			h *= HMUL;
			h ^= h >> 32;
		};

		for (; n >= 8; b += 8, n -= 8) {
			uint64_t w = 0;
			std::memcpy(&w, b, 8);
			mix(w);
		}

		if (n > 0) {
			uint64_t w = 0;
			std::memcpy(&w, b, n);
			mix(w);
		}

		return h;
	}

	struct tbox {
		uint32_t model;
		float x, y, z, qx, qy, qz, qw, hx, hy, hz;
	};

	static_assert(sizeof(tbox) == 44);

	struct tpose {
		float x, y, z, qx, qy, qz, qw;
	};

	struct tpoint {
		float x, y, z;
	};

	struct track {
		std::string name;
		std::vector<tbox> box;
		std::vector<tpoint> finish;
		tpose spawn{};
		float fall = 0.0f;
		uint64_t hash = 0;
	};

	bool trload(const char* path, track& t) noexcept;
	void trflat(track& t) noexcept;

}
