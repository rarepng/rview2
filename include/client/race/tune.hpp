#pragma once
#include <client/race/sim.hpp>
#include <string>

namespace race {

	struct conf {
		std::string track = "resources/race/zebrav4.json";
		tuning tun{};
	};

	bool cfload(const char* path, conf& c) noexcept;
	bool cfsave(const char* path, const conf& c) noexcept;

}
