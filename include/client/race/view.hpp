#pragma once
#include <client/race/sim.hpp>
#include <core/rvk.hpp>
#include <cstdint>
#include <span>

namespace race {

	inline constexpr uint32_t MARKS = 256;

	struct mark {
		uint32_t box;
		uint32_t colour;
	};

	struct vcfg {
		float fov = 72.0f;
		float fovadd = 20.0f;
		float dist = 6.5f;
		float distadd = 2.5f;
		float height = 1.9f;
		float follow = 7.0f;
		float upmix = 0.35f;
		float nearz = 0.2f;
		float farz = 6000.0f;
	};

	void vboot(rvkbucket& mvkobjs, const track& t) noexcept;
	void vframe(rvkbucket& mvkobjs, const snap& s, float alpha, const vcfg& c, float dt) noexcept;
	int32_t vpick(const track& t, float mx, float my) noexcept;
	void vmark(const track& t, std::span<const mark> m) noexcept;
	void vlook(const tbox* b) noexcept;
	void vquit() noexcept;

}
