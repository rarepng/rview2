#pragma once
#include <client/race/sim.hpp>
#include <string>
#include <vector>

namespace race {

	struct conf {
		std::string track = "resources/race/zebrav4.json";
		tuning tun{};
		std::vector<uint32_t> rmodels;
		std::vector<rpiece> rpieces;
	};

	bool cfload(const char* path, conf& c) noexcept;
	bool cfsave(const char* path, const conf& c) noexcept;

}
