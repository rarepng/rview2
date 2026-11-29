#pragma once
#include <client/arpg/sim.hpp>


namespace arpgui {

	struct cam {
		float cx, cy;
		float px, pz;
		float ppm;
	};

	inline float tosx(const cam& c, float x) noexcept {
		return c.cx + (x - c.px) * c.ppm;
	}

	inline float tosy(const cam& c, float z) noexcept {
		return c.cy - (z - c.pz) * c.ppm;
	}

	inline float towx(const cam& c, float sx) noexcept {
		return c.px + (sx - c.cx) / c.ppm;
	}

	inline float towz(const cam& c, float sy) noexcept {
		return c.pz - (sy - c.cy) / c.ppm;
	}

	inline float lerp(float a, float b, float t) noexcept {
		return a + (b - a) * t;
	}

	void draw(const arpg::snap& s, float t, const arpg::tuning& tun, const cam& c) noexcept;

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

}