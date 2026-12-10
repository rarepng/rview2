#pragma once
#include <client/arpg/sim.hpp>

namespace arpgaudio {
	void boot() noexcept;
	void update(const arpg::snap& s, const arpg::tuning& tun, bool newTick) noexcept;
	void quit() noexcept;
}