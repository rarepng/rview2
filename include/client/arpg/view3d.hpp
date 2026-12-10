#pragma once
#include <client/arpg/sim.hpp>
#include <core/rvk.hpp>
#include <glm/glm.hpp>
#include <imgui.h>

namespace arpg3d {

    struct ViewConfig {
		float camY = 18.0f;
		float camZ = 12.0f;
		float fovDeg = 45.0f;
		float nearZ = 0.5f;
		float farZ = 200.0f;
		float rewindFovAdd = 6.0f;
		float rewindDollyY = 2.2f;
float rewindDollyZ = 1.4f;
		float wallShakeAmp = 0.45f;
		float releaseSlowMoScale = 0.25f;
		float releaseRampSec = 0.18f;
		float paradoxPopSec = 0.45f;
		float paradoxPopScale = 0.35f;
		float lootPullSec = 0.16f;
		bool showArenaBorder = true;
		bool showMoveCrosshair = true;
		bool showEnemyBars = true;
		bool showGhostTether = true;
	};

	enum Slot : uint32_t {
		M_HUB = 0,
		M_INST,
		M_PLAYER,
		M_ENEMY0, // dummy
		M_ENEMY1, // grunt
		M_ENEMY2, // caster
		M_ENEMY3, // brute
		M_ENEMY4, // Dog
		M_PROJ_PL,
		M_PROJ_EN,
		M_SAND,
		M_GEAR_WPN,
		M_GEAR_CHEST,
		M_GEAR_RING,
		M_NOTABLE,
		M_COUNT
	};

	// Called once in game::boot(). Pre-allocates entity pools and starts async .glb loads.
	void boot(rvkbucket& mvkobjs) noexcept;

	// Called once per frame in game::frame() after acquiring snap + alpha.
	// Updates vkrenderer::persviewproj, camwpos, and every pooled entity in g_scene.
	void sync(rvkbucket& mvkobjs, const arpg::snap& s, float alpha, const arpg::tuning& tun) noexcept;

	// Called in game::quit(). Hides pooled entities before shutdown.
	void quit() noexcept;

	// Raycast SDL mouse pixel (mx, my) onto the sim's y = 0 ground plane.
	glm::vec2 screen_to_ground(float mx, float my) noexcept;

	// Project a 3D world point to ImGui screen pixels for hazards & floating HP bars.
	bool world_to_screen(glm::vec3 world, ImVec2& out) noexcept;

    struct LootStreak {
		float x0 = 0.0f, z0 = 0.0f;
		float x1 = 0.0f, z1 = 0.0f;
		uint32_t col = 0;
		float ttl = 0.0f;
		float maxTtl = 0.16f;
	};

	struct FeelState {
		static constexpr uint32_t NSTREAK = 64;
		float ghostAlpha = 0.0f;
		float anchorX = 0.0f;
		float anchorZ = 0.0f;
		std::array<float, arpg::NSPAWN> paradoxPop{};
		std::array<LootStreak, NSTREAK> streaks{};
		uint32_t streakHead = 0;
	};

	void sync(rvkbucket& mvkobjs,
			  const arpg::snap& s,
			  float a,
			  const arpg::tuning& tun,
			  const ViewConfig& cfg,
			  bool newTick,
			  float frameDt) noexcept;

	const FeelState& feel_state() noexcept;

} // namespace arpg3d