#pragma once
#include <anim/flatskelly.hpp>
#include <fastgltf/types.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace model_manager {

	enum struct hbone : uint8_t {
		hips,
		spine,
		chest,
		upperChest,
		neck,
		head,
		jaw,
		leftEye,
		rightEye,
		leftShoulder,
		leftUpperArm,
		leftLowerArm,
		leftHand,
		rightShoulder,
		rightUpperArm,
		rightLowerArm,
		rightHand,
		leftUpperLeg,
		leftLowerLeg,
		leftFoot,
		leftToes,
		rightUpperLeg,
		rightLowerLeg,
		rightFoot,
		rightToes,
		count
	};

	inline constexpr size_t NHBONES = static_cast<size_t>(hbone::count);

	struct mbind {
		uint32_t slot;
		float w;
	};

	struct mctl {
		std::string name;
		uint32_t first;
		uint32_t n;
		bool bin;
	};

	struct vrig {
		std::array<int32_t, NHBONES> node;
		std::array<glm::quat, NHBONES> rest;
		std::array<glm::quat, NHBONES> up;
		std::vector<mctl> ctl;
		std::vector<mbind> bind;
		uint32_t nexpr;
		bool back;
	};

	inline glm::quat rrot(const glm::mat4& m) {
		const auto axis = [&m](int i) {
			const glm::vec3 a(m[i]);
			const float l = glm::length(a);
			return l > 0.0001f ? a / l : glm::vec3(i == 0, i == 1, i == 2);
		};

		return glm::normalize(glm::quat_cast(glm::mat3(axis(0), axis(1), axis(2))));
	}

	std::unique_ptr<vrig> rparse(std::string_view json, const fastgltf::Asset& asset, const ParsedSkeleton& skel, std::span<const uint32_t> mbase);
	int32_t rfind(const vrig& rig, std::string_view name);
}
