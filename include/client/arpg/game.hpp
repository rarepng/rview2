#pragma once
#include <client/arpg/sim.hpp>
#include <client/arpg/view3d.hpp>


namespace arpgui {


	inline float lerp(float a, float b, float t) noexcept {
		return a + (b - a) * t;
	}
	void draw(const arpg::snap& s, float t, const arpg::tuning& tun, const arpg3d::ViewConfig& cfg) noexcept;

	struct shown {
		bool build;
		bool bag;
		bool shop;
	};

	struct asks {
		std::array<arpg::cmd, 8> c;
		uint32_t n;
	};

	inline void ask(asks& a, const arpg::cmd& c) noexcept {
		if (a.n < a.c.size())
			a.c[a.n++] = c;
	}

	void panels(const arpg::snap& s, const arpg::tuning& tun, const shown& w, asks& out) noexcept;

	struct cheatui {
		bool open = false;
		long long sand = 10000;
		uint32_t xp = 1000;
		int32_t life = 1;
		arpg::chitem item{};
	};

	void cheats(const arpg::snap& s, const arpg::tuning& tun, cheatui& st, asks& out) noexcept;

}