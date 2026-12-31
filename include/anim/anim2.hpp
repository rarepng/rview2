#pragma once
#define GLM_ENABLE_EXPERIMENTAL
#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>
#include <core/jobs.hpp>
#include <string_view>
#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/types.hpp>
#include <glm/glm.hpp>
#include <glm/gtx/quaternion.hpp>
#include <iostream>

// in to replace vkclip, vkchannel, vknode [[HOPEFULLY]]
namespace fastgltf {
	template <> struct ElementTraits<glm::quat> : ElementTraitsBase<glm::quat, AccessorType::Vec4, float> {};
}

enum struct AnimPathType { Translation, Rotation, Scale };
enum struct InterpolationType { Step, Linear, CubicSpline };

struct DODRawChannel {
	uint32_t targetNode;
	AnimPathType path;
	InterpolationType interp;
	uint32_t keyCount;
	float* times;
	glm::vec3* vec3Values;
	glm::quat* quatValues;

	glm::vec3 sample_vec3(float time) const {
		if (keyCount == 0)
			return glm::vec3(0.0f);

		if (time <= times[0])
			return vec3Values[0];

		if (time >= times[keyCount - 1]) {
			return (interp == InterpolationType::CubicSpline) ? vec3Values[(keyCount - 1) * 3 + 1] : vec3Values[keyCount - 1];
		}

		uint32_t first = 0;
		uint32_t len = keyCount;

		while (len > 0) {
			uint32_t half = len >> 1;
			uint32_t mid = first + half;

			if (times[mid] <= time) {
				first = mid + 1;
				len -= half + 1;
			} else {
				len = half;
			}
		}

		uint32_t prev = (first > 0) ? first - 1 : 0;
		uint32_t next = (prev + 1 < keyCount) ? prev + 1 : prev;

		if (interp == InterpolationType::Step)
			return vec3Values[prev];

		float dt = times[next] - times[prev];

		if (dt <= 0.00001f)
			return vec3Values[prev];

		float t = (time - times[prev]) / dt;

		if (interp == InterpolationType::Linear) {
			return glm::mix(vec3Values[prev], vec3Values[next], t);
		}

		float t2 = t * t;
		float t3 = t2 * t;
		glm::vec3 prevTangent = vec3Values[prev * 3 + 2] * dt;
		glm::vec3 nextTangent = vec3Values[next * 3] * dt;
		glm::vec3 prevP = vec3Values[prev * 3 + 1];
		glm::vec3 nextP = vec3Values[next * 3 + 1];
		return (2.0f * t3 - 3.0f * t2 + 1.0f) * prevP + (t3 - 2.0f * t2 + t) * prevTangent + (-2.0f * t3 + 3.0f * t2) * nextP +
			   (t3 - t2) * nextTangent;
	}

	glm::quat sample_quat(float time) const {
		if (keyCount == 0)
			return glm::identity<glm::quat>();

		if (time <= times[0])
			return quatValues[0];

		if (time >= times[keyCount - 1]) {
			return (interp == InterpolationType::CubicSpline) ? quatValues[(keyCount - 1) * 3 + 1] : quatValues[keyCount - 1];
		}

		uint32_t first = 0;
		uint32_t len = keyCount;

		while (len > 0) {
			uint32_t half = len >> 1;
			uint32_t mid = first + half;

			if (times[mid] <= time) {
				first = mid + 1;
				len -= half + 1;
			} else {
				len = half;
			}
		}

		uint32_t prev = (first > 0) ? first - 1 : 0;
		uint32_t next = (prev + 1 < keyCount) ? prev + 1 : prev;

		if (interp == InterpolationType::Step)
			return quatValues[prev];

		float dt = times[next] - times[prev];

		if (dt <= 0.00001f)
			return quatValues[prev];

		float t = (time - times[prev]) / dt;

		if (interp == InterpolationType::Linear) {
			return glm::slerp(quatValues[prev], quatValues[next], t);
		}

		float t2 = t * t;
		float t3 = t2 * t;
		glm::quat prevTangent = quatValues[prev * 3 + 2] * dt;
		glm::quat nextTangent = quatValues[next * 3] * dt;
		glm::quat prevP = quatValues[prev * 3 + 1];
		glm::quat nextP = quatValues[next * 3 + 1];

		return glm::normalize((2.0f * t3 - 3.0f * t2 + 1.0f) * prevP + (t3 - 2.0f * t2 + t) * prevTangent + (-2.0f * t3 + 3.0f * t2) * nextP +
							  (t3 - t2) * nextTangent);
	}
};

struct DODRawClip {
	std::string_view name;
	float duration;
	uint32_t channelCount;
	DODRawChannel* channels;
};

// avx512 safe?
inline void* arena_alloc_aligned(tlarena& arena, size_t size, size_t alignment = 64) {
	void* raw = arena.allocate(size + alignment);

	if (!raw) {
		std::cout << "ARENA OOM!!" << std::endl;
		throw std::runtime_error("CRITICAL: ARENA OOM.");
	}

	uintptr_t ptr = reinterpret_cast<uintptr_t>(raw);
	uintptr_t offset = alignment - (ptr % alignment);

	if (offset == alignment)
		offset = 0;

	return reinterpret_cast<void*>(ptr + offset);
}

inline DODRawClip extract_raw_clip(tlarena& arena, const fastgltf::Asset& asset, const fastgltf::Animation& anim) {
	DODRawClip clip;
	clip.name = anim.name;
	clip.duration = 0.0f;
	clip.channelCount = 0;

	clip.channels = static_cast<DODRawChannel*>(arena_alloc_aligned(arena, anim.channels.size() * sizeof(DODRawChannel)));

	std::array<std::pair<size_t, float*>, 8> ring;
	ring.fill({SIZE_MAX, nullptr});
	size_t turn = 0;

	for (const auto& inChan : anim.channels) {
		const auto& inSamp = anim.samplers[inChan.samplerIndex];

		DODRawChannel& outChan = clip.channels[clip.channelCount];

		if (inSamp.interpolation == fastgltf::AnimationInterpolation::Step)
			outChan.interp = InterpolationType::Step;
		else if (inSamp.interpolation == fastgltf::AnimationInterpolation::Linear)
			outChan.interp = InterpolationType::Linear;
		else
			outChan.interp = InterpolationType::CubicSpline;

		size_t timeAccIdx = inSamp.inputAccessor;
		const auto& timeAcc = asset.accessors[timeAccIdx];
		outChan.keyCount = static_cast<uint32_t>(timeAcc.count);

		auto hit = std::ranges::find(ring, timeAccIdx, &std::pair<size_t, float*>::first);

		if (hit == ring.end()) {
			hit = ring.begin() + turn++ % ring.size();
			*hit = {timeAccIdx, static_cast<float*>(arena_alloc_aligned(arena, outChan.keyCount * sizeof(float)))};
			fastgltf::copyFromAccessor<float>(asset, timeAcc, hit->second);
		}

		outChan.times = hit->second; // reuse - good idea?

		if (outChan.keyCount > 0 && outChan.times[outChan.keyCount - 1] > clip.duration) {
			clip.duration = outChan.times[outChan.keyCount - 1];
		}

		const auto& valAcc = asset.accessors[inSamp.outputAccessor];
		const size_t perKey = outChan.interp == InterpolationType::CubicSpline ? 3 : 1;

		if (!inChan.nodeIndex.has_value() || inChan.path == fastgltf::AnimationPath::Weights || valAcc.count != timeAcc.count * perKey)
			continue;

		outChan.targetNode = inChan.nodeIndex.value();

		if (inChan.path == fastgltf::AnimationPath::Rotation) {
			outChan.path = AnimPathType::Rotation;
			outChan.quatValues = static_cast<glm::quat*>(arena_alloc_aligned(arena, valAcc.count * sizeof(glm::quat)));
			outChan.vec3Values = nullptr;
			fastgltf::copyFromAccessor<glm::quat>(asset, valAcc, outChan.quatValues);
		} else {
			outChan.path = (inChan.path == fastgltf::AnimationPath::Translation) ? AnimPathType::Translation : AnimPathType::Scale;
			outChan.vec3Values = static_cast<glm::vec3*>(arena_alloc_aligned(arena, valAcc.count * sizeof(glm::vec3)));
			outChan.quatValues = nullptr;
			fastgltf::copyFromAccessor<glm::vec3>(asset, valAcc, outChan.vec3Values);
		}

		++clip.channelCount;
	}

	return clip;
}