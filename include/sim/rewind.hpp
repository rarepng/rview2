#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <type_traits>

inline constexpr uint8_t RWOFF = 0, RWBACK = 1, RWHELD = 2;

struct rwramp {
	uint32_t rcatch, rmin, raccel, rstep;
};

struct rwref {
	uint32_t& head;
	uint32_t& count;
	uint32_t& hold;
	uint32_t& frac;
	uint8_t& state;
};

struct rwres {
	uint32_t steps;
	bool began;
	bool stopped;
};

template <typename R, size_t N> void rwpush(std::array<R, N>& ring, const rwref& s, const R& r) noexcept {
	static_assert(std::has_single_bit(N));
	static_assert(std::is_trivially_copyable_v<R>);
	ring[s.head] = r;
	s.head = static_cast<uint32_t>((s.head + 1) & (N - 1));
	s.count += s.count < N;
}

inline void rwoff(const rwref& s) noexcept {
	s.state = RWOFF;
	s.hold = 0;
	s.frac = 0;
}

template <typename R, size_t N, typename B, typename S>
rwres rwback(const std::array<R, N>& ring, const rwref& s, const rwramp& p, B&& begin, S&& step) noexcept {
	static_assert(std::has_single_bit(N));
	static_assert(std::is_trivially_copyable_v<R>);
	const bool began = s.state == RWOFF;
	const auto held = [&](uint32_t steps) noexcept {
		s.state = RWHELD;
		return rwres{steps, began, true};
	};
	if (began) {
		s.state = RWBACK;
		s.hold = 0;
		s.frac = 0;
		if (!begin())
			return held(0);
	}
	if (s.state == RWHELD)
		return {0, began, false};
	++s.hold;
	if (s.hold <= p.rcatch)
		return {0, began, false};
	const uint64_t t = s.hold - p.rcatch;
	const uint64_t rate = std::min(p.rmin + t * 256 / p.raccel, uint64_t{p.rstep} * 256);
	s.frac += static_cast<uint32_t>(rate);
	const uint32_t n = s.frac >> 8;
	s.frac &= 255u;
	for (uint32_t k = 0; k < n; ++k) {
		if (s.count == 0)
			return held(k);
		const uint32_t h = static_cast<uint32_t>((s.head + N - 1) & (N - 1));
		if (!step(ring[h], h))
			return held(k);
		s.head = h;
		--s.count;
	}
	return {n, began, false};
}
