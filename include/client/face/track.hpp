#pragma once
#include <array>
#include <cstdint>
#include <string_view>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace face {
	inline constexpr int NSHAPES = 52;

	// ARKIT
	inline constexpr std::array<std::string_view, NSHAPES> names{
		"tongueOut",		"browDownLeft",		 "browDownRight",	 "browInnerUp",		"browOuterUpLeft",	  "browOuterUpRight",
		"cheekPuff",		"cheekSquintLeft",	 "cheekSquintRight", "eyeBlinkLeft",	"eyeBlinkRight",	  "eyeLookDownLeft",
		"eyeLookDownRight", "eyeLookInLeft",	 "eyeLookInRight",	 "eyeLookOutLeft",	"eyeLookOutRight",	  "eyeLookUpLeft",
		"eyeLookUpRight",	"eyeSquintLeft",	 "eyeSquintRight",	 "eyeWideLeft",		"eyeWideRight",		  "jawForward",
		"jawLeft",			"jawOpen",			 "jawRight",		 "mouthClose",		"mouthDimpleLeft",	  "mouthDimpleRight",
		"mouthFrownLeft",	"mouthFrownRight",	 "mouthFunnel",		 "mouthLeft",		"mouthLowerDownLeft", "mouthLowerDownRight",
		"mouthPressLeft",	"mouthPressRight",	 "mouthPucker",		 "mouthRight",		"mouthRollLower",	  "mouthRollUpper",
		"mouthShrugLower",	"mouthShrugUpper",	 "mouthSmileLeft",	 "mouthSmileRight", "mouthStretchLeft",	  "mouthStretchRight",
		"mouthUpperUpLeft", "mouthUpperUpRight", "noseSneerLeft",	 "noseSneerRight"};
	static_assert(names.back() == "noseSneerRight");

	enum struct fstate : uint8_t { off, loading, nocam, looking, tracking };

	struct fcfg {
		uint32_t cam{0};
		int w{640};
		int h{480};
		int fps{30};
	};

	struct fpose {
		std::array<float, NSHAPES> shape;
		glm::quat rot;
		glm::vec3 pos;
		std::array<float, 5> ms;
		uint64_t t;
		bool found;
	};

	void start(const fcfg& cfg);
	void stop();
	bool latest(fpose& p);
	void center();
	fstate state();
}
