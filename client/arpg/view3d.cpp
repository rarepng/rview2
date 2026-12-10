#include <client/arpg/view3d.hpp>
#include <client/arpg/game.hpp>
#include <core/jobs.hpp>
#include <core/rvk.hpp>
#include <core/scene.hpp>
#include <dbg/metrics.hpp>
#include <model_manager.hpp>
#include <vkrenderer.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_video.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace {
	constexpr float kPi = 3.14159265359f;

	struct AssetDesc {
		const char* path;
		float targetRadius; // 0 = raw authored scale/origin (floors); >0 = fit XZ radius & place feet on y=0
		float yawOffset;    // radians to rotate model so its front aligns with +Z
	};

	// Point these at your actual .glb files under resources/
	constexpr std::array<AssetDesc, arpg3d::M_COUNT> g_manifest = {{
		{"resources/p0.glb", 0.0f,  0.0f}, // M_HUB
		{"resources/p0.glb", 0.0f,  0.0f}, // M_INST
		{"resources/p0.glb", 0.40f, 0.0f}, // M_PLAYER
		{"resources/p0.glb", 0.50f, 0.0f}, // M_ENEMY0
		{"resources/p0.glb", 0.45f, 0.0f}, // M_ENEMY1
		{"resources/p0.glb", 0.40f, 0.0f}, // M_ENEMY2
		{"resources/p0.glb", 0.70f, 0.0f}, // M_ENEMY3
		{"resources/p0.glb", 1.20f, 0.0f}, // M_ENEMY4
		{"resources/p0.glb", 0.15f, 0.0f}, // M_PROJ_PL
		{"resources/p0.glb", 0.20f, 0.0f}, // M_PROJ_EN
		{"resources/p0.glb", 0.18f, 0.0f}, // M_SAND
		{"resources/p0.glb", 0.28f, 0.0f}, // M_GEAR_WPN
		{"resources/p0.glb", 0.28f, 0.0f}, // M_GEAR_CHEST
		{"resources/p0.glb", 0.22f, 0.0f}, // M_GEAR_RING
		{"resources/p0.glb", 0.35f, 0.0f}, // M_NOTABLE
	}};

	struct UniqueAsset {
		const char* path = nullptr;
		uint32_t modelID = 0xFFFFFFFF;
		uint32_t poolHandle = model_manager::FALLBACK_POOL_HANDLE;
		uint32_t reqModelCount = 0;
		uint32_t reqPrimCount = 0;
		uint32_t reqRawIndexBytes = 0;
		uint32_t reqMorphBytes = 0;
		bool committed = false; // Vulkan acquire barriers recorded in commitspawn()
		bool gpuReady = false;  // GPU asset SSBOs uploaded in sync_assets_to_gpu()
	};

	struct LoadedMesh {
		uint32_t modelID = 0xFFFFFFFF;
		uint32_t poolHandle = model_manager::FALLBACK_POOL_HANDLE;
		float scale = 1.0f;
		float yBase = 0.0f; // lifts AABB minY onto y = 0 for actors/props
		bool ready = false;
	};

	std::array<UniqueAsset, arpg3d::M_COUNT> g_uniqueAssets{};
	std::array<uint32_t, arpg3d::M_COUNT> g_slotToAsset{};
	uint32_t g_uniqueCount = 0;
	std::array<LoadedMesh, arpg3d::M_COUNT> g_meshes{};

	// Pre-allocated entity pools (created once in boot(), never destroyed mid-game)
	model_manager::Entity g_entHub{};
	model_manager::Entity g_entInst{};
	model_manager::Entity g_entPlayer{};
	model_manager::Entity g_entGhost{};
	std::array<model_manager::Entity, arpg::NENEMY> g_entEnemies{};
	std::array<model_manager::Entity, arpg::NPROJ> g_entProjs{};
	std::array<model_manager::Entity, arpg::NNOTE> g_entNotes{};
	std::array<model_manager::Entity, arpg::NGROUND> g_entGround{};

	bool g_groundSynced = false;
	uint32_t g_lastGver = 0;

	// Rewind feel state (shared with draw.cpp via arpg3d::feel_state())
	arpg3d::FeelState g_feel{};
	float g_rewindBlend = 0.0f;
	float g_shakeAmp = 0.0f;
	float g_shakePhase = 0.0f;
	float g_ghostYaw = 0.0f;
	uint8_t g_prevScrub = arpg::SCOFF;
	bool g_hasPrevGround = false;
	uint32_t g_lastStreakGver = 0;
	std::array<uint8_t, arpg::NGROUND> g_prevGkind{};

	bool g_camReady = false;
	glm::mat4 g_vp{1.0f};
	glm::mat4 g_invVP{1.0f};
	float g_viewW = 900.0f; // framebuffer pixels (matches Vulkan viewport & world_to_screen)
	float g_viewH = 600.0f;
	float g_winW = 900.0f;  // logical window points (matches SDL3 mouse coords & screen_to_ground)
	float g_winH = 600.0f;

	// RGBA8 with R in the low byte (matches red.slang pxmain and IM_COL32)
	constexpr uint32_t rgba8(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) noexcept {
		return uint32_t{r} | (uint32_t{g} << 8) | (uint32_t{b} << 16) | (uint32_t{a} << 24);
	}

	uint32_t lerp_rgba8(uint32_t a, uint32_t b, float t) noexcept {
		const float u = std::clamp(t, 0.0f, 1.0f);
		auto ch = [u](uint32_t c0, uint32_t c1, uint32_t shift) noexcept -> uint8_t {
			const float v0 = static_cast<float>((c0 >> shift) & 0xFFu);
			const float v1 = static_cast<float>((c1 >> shift) & 0xFFu);
			return static_cast<uint8_t>(std::clamp(v0 + (v1 - v0) * u, 0.0f, 255.0f));
		};
		return rgba8(ch(a, b, 0), ch(a, b, 8), ch(a, b, 16), ch(a, b, 24));
	}

	void push_streak(float x0, float z0, float x1, float z1, uint32_t col, float dur) noexcept {
		auto& st = g_feel.streaks[g_feel.streakHead];
		g_feel.streakHead = (g_feel.streakHead + 1u) % arpg3d::FeelState::NSTREAK;
		st = arpg3d::LootStreak{x0, z0, x1, z1, col, dur, dur > 1e-4f ? dur : 1e-4f};
	}

	uint32_t elem_tint(uint8_t elem) noexcept {
		switch (elem) {
			case arpg::EFIRE:
				return rgba8(255, 110, 40);
			case arpg::ECOLD:
				return rgba8(100, 190, 255);
			case arpg::ELIGHT:
				return rgba8(240, 230, 90);
			default:
				return rgba8(230, 230, 230);
		}
	}

	uint32_t rar_tint(uint8_t rar) noexcept {
		switch (rar) {
			case arpg::RMAGIC:
				return rgba8(90, 140, 255);
			case arpg::RRARE:
				return rgba8(255, 220, 60);
			default:
				return rgba8(210, 210, 210);
		}
	}

	arpg3d::Slot enemy_slot(uint8_t kind) noexcept {
		if (kind <= 4) {
			return static_cast<arpg3d::Slot>(arpg3d::M_ENEMY0 + kind);
		}
		return arpg3d::M_ENEMY0;
	}

	arpg3d::Slot gear_slot(uint8_t base) noexcept {
		switch (base) {
			case arpg::BWEAPON:
				return arpg3d::M_GEAR_WPN;
			case arpg::BCHEST:
				return arpg3d::M_GEAR_CHEST;
			default:
				return arpg3d::M_GEAR_RING;
		}
	}

	void hide_ent(model_manager::Entity e) noexcept {
		if (!model_manager::g_registry.is_valid(e)) {
			return;
		}
		model_manager::g_registry.is_visible[model_manager::g_registry.get_dense_index(e)] = false;
	}

	model_manager::Entity make_pooled_ent() noexcept {
		model_manager::Entity e = model_manager::g_registry.create_entity(0xFFFFFFFF);
		hide_ent(e);
		return e;
	}

	void set_ent(model_manager::Entity e, arpg3d::Slot slot, glm::vec3 pos, float yaw, float scaleMul, uint32_t tint) noexcept {
		if (!model_manager::g_registry.is_valid(e)) {
			return;
		}
		const uint32_t d = model_manager::g_registry.get_dense_index(e);
		const LoadedMesh& m = g_meshes[slot];
		if (!m.ready || m.modelID == 0xFFFFFFFF) {
			model_manager::g_registry.is_visible[d] = false;
			return;
		}
		const float s = m.scale * scaleMul;
		g_scene.modelIDs[d] = m.modelID;
		g_scene.poolHandles[d] = m.poolHandle;
		g_scene.worldPositions[d] = glm::vec3(pos.x, pos.y + m.yBase * scaleMul, pos.z);
		g_scene.rotations[d] = glm::angleAxis(yaw + g_manifest[slot].yawOffset, glm::vec3(0.0f, 1.0f, 0.0f));
		g_scene.scales[d] = glm::vec3(s);
		g_scene.tints[d] = tint;
		model_manager::g_registry.is_visible[d] = true;
	}

	// Main-thread callback invoked by vkrenderer::commitspawn() immediately after Vulkan acquire barriers run.
	void on_asset_committed(uint32_t /*idx*/, uint32_t /*total*/, model_manager::Entity e, glm::vec3 tag) {
		if (!model_manager::g_registry.is_valid(e)) {
			return;
		}
		const uint32_t d = model_manager::g_registry.get_dense_index(e);
		const uint32_t modelID = g_scene.modelIDs[d];
		const uint32_t poolHandle = g_scene.poolHandles[d];

		// Tear down the temporary commitspawn anchor entity; arpg3d renders via its pooled entities.
		model_manager::g_registry.destroy_entity(e);

		const uint32_t assetIdx = static_cast<uint32_t>(std::lround(tag.x));
		if (assetIdx >= g_uniqueCount || modelID == 0xFFFFFFFF) {
			return;
		}

		ModelMetadata meta{};
		uint32_t reqRawIndexBytes = 0;
		uint32_t reqMorphBytes = 0;
		uint32_t maxTargetCount = 0;
		bool validMeta = false;
		{
			std::lock_guard<std::mutex> lock(g_assets.registryMutex);
			if (modelID < g_assets.models.size()) {
				meta = g_assets.models[modelID];
				validMeta = (meta.primitiveCount > 0);
				for (uint32_t p = 0; p < meta.primitiveCount; ++p) {
					const uint32_t primIdx = meta.firstPrimitiveIndex + p;
					if (primIdx >= g_assets.primitives.size()) {
						break;
					}
					const PrimitiveMetadata& prim = g_assets.primitives[primIdx];
					if (prim.indexType < 3 && prim.indexCount > 0) {
						const uint32_t elemBytes = (prim.indexType == 0) ? 1u : (prim.indexType == 1 ? 2u : 4u);
						const uint32_t primEnd = prim.indexByteOffset + align_up_4(prim.indexCount * elemBytes);
						reqRawIndexBytes = std::max(reqRawIndexBytes, primEnd);
					}
					if (prim.targetCount > 0) {
						maxTargetCount = std::max(maxTargetCount, prim.targetCount);
						if (prim.morphDeltaIdx != 0xFFFFFFFF) {
							const uint32_t compBytes = (prim.morphFormat == 2) ? 1u : (prim.morphFormat == 1 ? 2u : 4u);
							const uint32_t morphBytes = prim.targetCount * prim.vertexCount * compBytes * 3u * 2u;
							reqMorphBytes = std::max(reqMorphBytes, prim.morphDeltaIdx + morphBytes);
						}
					}
				}
			}
		}

		if (!validMeta) {
			SDL_Log("arpg3d: asset %u (%s) has no renderable primitives", assetIdx, g_uniqueAssets[assetIdx].path);
			return;
		}

		// Pooled entities share morph_weight_offsets == 0; keep a zeroed prefix so morphed models never sample garbage.
		if (maxTargetCount > 0 && model_manager::g_registry.flat_morph_weights.size() < maxTargetCount) {
			model_manager::g_registry.flat_morph_weights.resize(maxTargetCount, 0.0f);
		}

		UniqueAsset& asset = g_uniqueAssets[assetIdx];
		asset.modelID = modelID;
		asset.poolHandle = (poolHandle != 0xFFFFFFFF) ? poolHandle : model_manager::FALLBACK_POOL_HANDLE;
		asset.reqModelCount = modelID + 1;
		asset.reqPrimCount = meta.firstPrimitiveIndex + meta.primitiveCount;
		asset.reqRawIndexBytes = reqRawIndexBytes;
		asset.reqMorphBytes = reqMorphBytes;
		asset.committed = true;
		asset.gpuReady = false;

		if (asset.poolHandle != model_manager::FALLBACK_POOL_HANDLE) {
			if (auto* pool = model_manager::g_animPoolRegistry.GetPoolMutable(asset.poolHandle)) {
				pool->externalTime = true;
			}
		}

		const float halfX = (meta.aabbMaxX - meta.aabbMinX) * 0.5f;
		const float halfZ = (meta.aabbMaxZ - meta.aabbMinZ) * 0.5f;
		const float modelRadius = std::max(halfX, halfZ);

		for (uint32_t slot = 0; slot < arpg3d::M_COUNT; ++slot) {
			if (g_slotToAsset[slot] != assetIdx) {
				continue;
			}
			LoadedMesh& m = g_meshes[slot];
			m.modelID = asset.modelID;
			m.poolHandle = asset.poolHandle;
			if (g_manifest[slot].targetRadius > 0.0f && modelRadius > 1e-4f) {
				m.scale = g_manifest[slot].targetRadius / modelRadius;
				m.yBase = -meta.aabbMinY * m.scale;
			} else {
				// Floor/arena meshes keep authored scale and origin so floor slabs do not lift above y = 0.
				m.scale = 1.0f;
				m.yBase = 0.0f;
			}
			m.ready = false;
		}

		SDL_Log("arpg3d: asset %u (%s) committed (modelID=%u, pool=%u)", assetIdx, asset.path, asset.modelID, asset.poolHandle);
	}

	void poll_gpu_ready() noexcept {
		for (uint32_t i = 0; i < g_uniqueCount; ++i) {
			UniqueAsset& asset = g_uniqueAssets[i];
			if (!asset.committed || asset.gpuReady) {
				continue;
			}
			if (rview::core::g_modelOffset < asset.reqModelCount || rview::core::g_primOffset < asset.reqPrimCount ||
				rview::core::g_rawIndexOffset < asset.reqRawIndexBytes || g_morphDeltaOffset < asset.reqMorphBytes) {
				continue;
			}
			asset.gpuReady = true;
			for (uint32_t slot = 0; slot < arpg3d::M_COUNT; ++slot) {
				if (g_slotToAsset[slot] == i) {
					g_meshes[slot].ready = true;
				}
			}
			// Force ground loot re-sync once loot meshes finish streaming to GPU
			g_groundSynced = false;
		}
	}

	void enqueue_unique_load(rvkbucket& mvkobjs, uint32_t assetIdx, const char* path) noexcept {
		if (!path || !SDL_GetPathInfo(path, nullptr)) {
			SDL_Log("arpg3d: missing %s (asset %u stays hidden)", path ? path : "<null>", assetIdx);
			return;
		}

		gaiojobs.fetch_add(1, std::memory_order_relaxed);
		const uint32_t loadID = gm.lnew(path);
		rvkbucket* pvk = &mvkobjs;

		gjobs.enqueue(
			[pvk, assetIdx, path, loadID]() noexcept {
				sjguard guard(gaiojobs); // decrements gaiojobs on exit
				mloadscope mls(loadID);
				if (!gjobs.isrun()) {
					return;
				}

				auto staging = model_manager::parse_model_to_staging(path);
				gm.lstep(mstep::parsed);
				if (!gjobs.isrun() || staging.meshes.empty()) {
					return;
				}

				// Must be pre-sized: commit_staging_to_vulkan indexes [i] directly.
				std::vector<uint32_t> uploadedTexIDs(staging.textures.size(), 1u);
				const uint32_t mid = model_manager::commit_staging_to_vulkan(*pvk, staging, uploadedTexIDs);
				gm.lstep(mstep::committed);
				if (mid == 0xFFFFFFFF) {
					return;
				}

				uint32_t defaultPool = model_manager::FALLBACK_POOL_HANDLE;
				{
					std::lock_guard<std::mutex> lock(model_manager::g_modelResourceMtx);
					auto it = model_manager::g_cpuModels.find(mid);
					if (it != model_manager::g_cpuModels.end() && !it->second.defaultClips.empty()) {
						defaultPool = it->second.defaultClips[0];
					}
				}

				staging.assignedModelID = mid;
				staging.defaultPool = defaultPool;
				staging.requested_instances = 1; // triggers demo_modifier once after acquire barriers
				staging.spawn_position = glm::vec3(static_cast<float>(assetIdx), 0.0f, 0.0f);
				staging.skipui = true;
				staging.loadID = loadID;
				staging.demo_modifier = &on_asset_committed;

				while (!vkrenderer::pending_staging_models.push(std::move(staging))) {
					if (!gjobs.isrun()) {
						return;
					}
					rview::core::cpu_relax();
				}
				gm.lstep(mstep::pushed);
			},
			jprio::low);
	}
} // namespace

namespace arpg3d {
	const FeelState& feel_state() noexcept {
		return g_feel;
	}

	void boot(rvkbucket& mvkobjs) noexcept {
		g_uniqueAssets = {};
		g_slotToAsset.fill(0xFFFFFFFF);
		g_uniqueCount = 0;
		g_meshes = {};
		g_groundSynced = false;
		g_lastGver = 0;
		g_feel = {};
		g_rewindBlend = 0.0f;
		g_shakeAmp = 0.0f;
		g_shakePhase = 0.0f;
		g_ghostYaw = 0.0f;
		g_prevScrub = arpg::SCOFF;
		g_hasPrevGround = false;
		g_lastStreakGver = 0;
		g_prevGkind.fill(arpg::GEMPTY);
		g_camReady = false;

		// 1. Pre-allocate all pooled entities once
		g_entHub = make_pooled_ent();
		g_entInst = make_pooled_ent();
		g_entPlayer = make_pooled_ent();
		g_entGhost = make_pooled_ent();
		for (auto& e : g_entEnemies) {
			e = make_pooled_ent();
		}
		for (auto& e : g_entProjs) {
			e = make_pooled_ent();
		}
		for (auto& e : g_entNotes) {
			e = make_pooled_ent();
		}
		for (auto& e : g_entGround) {
			e = make_pooled_ent();
		}

		// 2. Deduplicate manifest paths and kick off one async load per unique .glb
		for (uint32_t slot = 0; slot < M_COUNT; ++slot) {
			const char* path = g_manifest[slot].path;
			if (!path) {
				continue;
			}
			uint32_t found = 0xFFFFFFFF;
			for (uint32_t u = 0; u < g_uniqueCount; ++u) {
				if (std::strcmp(g_uniqueAssets[u].path, path) == 0) {
					found = u;
					break;
				}
			}
			if (found == 0xFFFFFFFF) {
				found = g_uniqueCount++;
				g_uniqueAssets[found].path = path;
				enqueue_unique_load(mvkobjs, found, path);
			}
			g_slotToAsset[slot] = found;
		}
	}

	void sync(rvkbucket& mvkobjs,
			  const arpg::snap& s,
			  float alpha,
			  const arpg::tuning& tun,
			  const ViewConfig& cfg,
			  bool newTick,
			  float frameDt) noexcept {
		poll_gpu_ready();

		const float dt = std::clamp(frameDt, 0.0f, 0.1f);
		const float a = s.nolerp ? 1.0f : alpha;
		const float px = arpgui::lerp(s.p0x, s.p1x, a);
		const float pz = arpgui::lerp(s.p0z, s.p1z, a);

		// --- 1. 3D ARPG Camera + Rewind Dolly, FOV Stretch & Wall-Hit Shake ---
		g_viewW = static_cast<float>(mvkobjs.schain.extent.width > 0 ? mvkobjs.schain.extent.width : 1);
		g_viewH = static_cast<float>(mvkobjs.schain.extent.height > 0 ? mvkobjs.schain.extent.height : 1);
		int winW = 0;
		int winH = 0;
		if (mvkobjs.wind && SDL_GetWindowSize(mvkobjs.wind, &winW, &winH) && winW > 0 && winH > 0) {
			g_winW = static_cast<float>(winW);
			g_winH = static_cast<float>(winH);
		} else {
			g_winW = g_viewW;
			g_winH = g_viewH;
		}

		const float targetBlend = (s.scrub == arpg::SCBACK) ? 1.0f : 0.0f;
		g_rewindBlend += (targetBlend - g_rewindBlend) * (1.0f - std::exp(-12.0f * dt));
		if (newTick && s.stop_edge != 0) {
			g_shakeAmp = cfg.wallShakeAmp;
			g_shakePhase = 0.0f;
		}
		g_shakePhase += dt;
		g_shakeAmp *= std::exp(-18.0f * dt);
		if (g_shakeAmp < 1e-4f) {
			g_shakeAmp = 0.0f;
		}

		const float camFov = std::clamp(cfg.fovDeg + g_rewindBlend * cfg.rewindFovAdd, 10.0f, 120.0f);
		const float nearZ = cfg.nearZ > 0.01f ? cfg.nearZ : 0.01f;
		const float farZ = cfg.farZ > nearZ + 1.0f ? cfg.farZ : nearZ + 1.0f;

		const glm::vec3 shakeOff(std::sin(g_shakePhase * 65.0f) * g_shakeAmp, 0.0f, std::cos(g_shakePhase * 52.0f) * g_shakeAmp * 0.6f);
		const glm::vec3 target(px, 0.0f, pz);
		const glm::vec3 camPos =
			target + glm::vec3(0.0f, cfg.camY + g_rewindBlend * cfg.rewindDollyY, cfg.camZ + g_rewindBlend * cfg.rewindDollyZ) + shakeOff;
		const glm::mat4 view = glm::lookAt(camPos, target + shakeOff, glm::vec3(0.0f, 1.0f, 0.0f));
		const glm::mat4 proj = glm::perspectiveZO(glm::radians(camFov), g_viewW / g_viewH, nearZ, farZ);

		g_vp = proj * view;
		g_invVP = glm::inverse(g_vp);
		g_camReady = true;

		vkrenderer::persviewproj[0] = view;
		vkrenderer::persviewproj[1] = proj;
		rview::core::camwpos = camPos;

		// --- 2. Lock skinned animations strictly to s.wtick ---
		const float simDt = 1.0f / static_cast<float>(tun.hz ? tun.hz : arpg::HZ);
		const float tickStep = (s.scrub == arpg::SCBACK) ? -static_cast<float>(s.scrub_steps)
							 : (s.scrub == arpg::SCHELD) ? 0.0f
														 : 1.0f;
		const float worldSec = std::max(0.0f, (static_cast<float>(s.wtick) + (s.nolerp ? 0.0f : a * tickStep)) * simDt);
		for (uint32_t i = 0; i < g_uniqueCount; ++i) {
			const uint32_t handle = g_uniqueAssets[i].poolHandle;
			if (!g_uniqueAssets[i].gpuReady || handle == model_manager::FALLBACK_POOL_HANDLE) {
				continue;
			}
			if (auto* pool = model_manager::g_animPoolRegistry.GetPoolMutable(handle)) {
				pool->externalTime = true;
				pool->currentTime = worldSec;
			}
		}

		// --- 3. Arena floors ---
		if (s.scene == arpg::SHUB) {
			set_ent(g_entHub, M_HUB, glm::vec3(0.0f), 0.0f, 1.0f, rgba8(255, 255, 255));
			hide_ent(g_entInst);
		} else {
			set_ent(g_entInst, M_INST, glm::vec3(0.0f), 0.0f, 1.0f, rgba8(255, 255, 255));
			hide_ent(g_entHub);
		}

		// --- 4. Player + Abandoned-Future Ghost ---
		const float playerYaw = std::atan2(s.fx, s.fz);
		const uint32_t playerTint = (s.dstate == arpg::DALIVE) ? rgba8(255, 255, 255) : rgba8(160, 40, 40);
		set_ent(g_entPlayer, M_PLAYER, glm::vec3(px, 0.0f, pz), playerYaw, 1.0f, playerTint);

		if (s.scrub != arpg::SCOFF) {
			if (g_prevScrub == arpg::SCOFF) {
				g_ghostYaw = playerYaw;
			}
			g_feel.anchorX = s.anchor_x;
			g_feel.anchorZ = s.anchor_z;
			g_feel.ghostAlpha = 1.0f;
		} else if (g_feel.ghostAlpha > 0.0f) {
			g_feel.ghostAlpha = std::max(0.0f, g_feel.ghostAlpha - dt / 0.25f);
		}
		g_prevScrub = s.scrub;

		if (g_feel.ghostAlpha > 0.01f) {
			const uint8_t ga = static_cast<uint8_t>(g_feel.ghostAlpha * 160.0f);
			set_ent(g_entGhost, M_PLAYER, glm::vec3(g_feel.anchorX, 0.0f, g_feel.anchorZ), g_ghostYaw, 1.0f, rgba8(100, 190, 255, ga));
		} else {
			hide_ent(g_entGhost);
		}

		// --- 5. Enemies + Paradox Un-Death Pop ---
		if (newTick && s.undied != 0) {
			for (uint32_t sid = 0; sid < arpg::NSPAWN; ++sid) {
				if ((s.undied >> sid) & 1ull) {
					g_feel.paradoxPop[sid] = cfg.paradoxPopSec;
				}
			}
		}
		for (float& pop : g_feel.paradoxPop) {
			if (pop > 0.0f) {
				pop = std::max(0.0f, pop - dt);
			}
		}

		const uint32_t nen = std::min<uint32_t>(s.nen, arpg::NENEMY);
		for (uint32_t e = 0; e < nen; ++e) {
			const float ex = arpgui::lerp(s.ex0[e], s.ex1[e], a);
			const float ez = arpgui::lerp(s.ez0[e], s.ez1[e], a);
			const float yaw = std::atan2(s.efx[e], s.efz[e]);
			uint32_t tint = rgba8(255, 255, 255);
			if (s.estate[e] == arpg::ESWIND) {
				tint = rgba8(255, 220, 220);
			} else if (s.estate[e] == arpg::ESSTRIKE) {
				tint = rgba8(255, 230, 80);
			}
			float scaleMul = 1.0f;
			const uint8_t sid = s.esid[e];
			if (sid < arpg::NSPAWN && cfg.paradoxPopSec > 1e-4f && g_feel.paradoxPop[sid] > 0.0f) {
				const float u = 1.0f - (g_feel.paradoxPop[sid] / cfg.paradoxPopSec);
				const float pulse = std::sin(u * kPi);
				scaleMul = 1.0f + cfg.paradoxPopScale * pulse;
				tint = lerp_rgba8(tint, rgba8(230, 150, 255), pulse);
			}
			set_ent(g_entEnemies[e], enemy_slot(s.ekind[e]), glm::vec3(ex, 0.0f, ez), yaw, scaleMul, tint);
		}
		for (uint32_t e = nen; e < arpg::NENEMY; ++e) {
			hide_ent(g_entEnemies[e]);
		}

		// --- 6. Projectiles ---
		const uint32_t npr = std::min<uint32_t>(s.npr, arpg::NPROJ);
		for (uint32_t q = 0; q < npr; ++q) {
			const float qx = arpgui::lerp(s.qx0[q], s.qx1[q], a);
			const float qz = arpgui::lerp(s.qz0[q], s.qz1[q], a);
			const float dx = s.qx1[q] - s.qx0[q];
			const float dz = s.qz1[q] - s.qz0[q];
			const float yaw = (dx * dx + dz * dz > 1e-8f) ? std::atan2(dx, dz) : 0.0f;
			const Slot slot = (s.qside[q] == 0) ? M_PROJ_PL : M_PROJ_EN;
			const uint32_t tint = (s.qside[q] == 0) ? elem_tint(s.qelem[q]) : rgba8(255, 140, 40);
			set_ent(g_entProjs[q], slot, glm::vec3(qx, 0.75f, qz), yaw, 1.0f, tint);
		}
		for (uint32_t q = npr; q < arpg::NPROJ; ++q) {
			hide_ent(g_entProjs[q]);
		}

		// --- 7. Notables ---
		const uint32_t nnote = (s.scene == arpg::SINST) ? std::min<uint32_t>(s.nnote, arpg::NNOTE) : 0u;
		for (uint32_t i = 0; i < nnote; ++i) {
			set_ent(g_entNotes[i], M_NOTABLE, glm::vec3(s.bag.nx[i], 0.1f, s.bag.nz[i]), 0.0f, 1.0f, rgba8(255, 70, 255));
		}
		for (uint32_t i = nnote; i < arpg::NNOTE; ++i) {
			hide_ent(g_entNotes[i]);
		}

		// --- 8. Loot Reabsorption Streaks (s.gver diff during SCBACK) ---
		for (auto& st : g_feel.streaks) {
			if (st.ttl > 0.0f) {
				st.ttl = std::max(0.0f, st.ttl - dt);
			}
		}
		if (s.scene != arpg::SINST) {
			g_hasPrevGround = false;
		} else if (!g_hasPrevGround) {
			g_prevGkind = s.ground.gkind;
			g_lastStreakGver = s.gver;
			g_hasPrevGround = true;
		} else if (s.gver != g_lastStreakGver) {
			if (s.scrub == arpg::SCBACK) {
				for (uint32_t i = 0; i < arpg::NGROUND; ++i) {
					const uint8_t prev = g_prevGkind[i];
					const uint8_t curr = s.ground.gkind[i];
					if (prev == curr) {
						continue;
					}
					const float gx = s.ground.gx[i];
					const float gz = s.ground.gz[i];
					if (prev != arpg::GEMPTY && curr == arpg::GEMPTY) {
						// Drop reabsorbed into dying mob: streak toward nearest live enemy
						float tx = px;
						float tz = pz;
						if (nen > 0) {
							float bestD2 = 1e30f;
							for (uint32_t e = 0; e < nen; ++e) {
								const float ex = arpgui::lerp(s.ex0[e], s.ex1[e], a);
								const float ez = arpgui::lerp(s.ez0[e], s.ez1[e], a);
								const float dx = ex - gx;
								const float dz = ez - gz;
								const float d2 = dx * dx + dz * dz;
								if (d2 < bestD2) {
									bestD2 = d2;
									tx = ex;
									tz = ez;
								}
							}
						}
						const uint32_t col = (prev == arpg::GSAND) ? rgba8(255, 215, 90) : rgba8(130, 210, 255);
						push_streak(gx, gz, tx, tz, col, cfg.lootPullSec);
					} else if (prev == arpg::GEMPTY && curr != arpg::GEMPTY) {
						// Drop pulled back out of player bag/sand onto floor
						const uint32_t col = (curr == arpg::GSAND) ? rgba8(255, 225, 110) : rgba8(160, 230, 255);
						push_streak(px, pz, gx, gz, col, cfg.lootPullSec);
					}
				}
			}
			g_prevGkind = s.ground.gkind;
			g_lastStreakGver = s.gver;
		}

		// --- 9. Ground drops (rebuilt when s.gver changes, entering instance, or loot meshes finish streaming) ---
		if (s.scene != arpg::SINST) {
			if (g_groundSynced) {
				for (auto& e : g_entGround) {
					hide_ent(e);
				}
				g_groundSynced = false;
			}
		} else if (!g_groundSynced || s.gver != g_lastGver) {
			for (uint32_t i = 0; i < arpg::NGROUND; ++i) {
				const uint8_t k = s.ground.gkind[i];
				if (k == arpg::GSAND) {
					set_ent(g_entGround[i], M_SAND, glm::vec3(s.ground.gx[i], 0.0f, s.ground.gz[i]), 0.0f, 1.0f, rgba8(230, 190, 60));
				} else if (k == arpg::GGEAR) {
					set_ent(g_entGround[i],
							gear_slot(s.ground.gbase[i]),
							glm::vec3(s.ground.gx[i], 0.0f, s.ground.gz[i]),
							0.0f,
							1.0f,
							rar_tint(s.ground.grar[i]));
				} else {
					hide_ent(g_entGround[i]);
				}
			}
			g_lastGver = s.gver;
			g_groundSynced = true;
		}
	}

	void quit() noexcept {
		hide_ent(g_entHub);
		hide_ent(g_entInst);
		hide_ent(g_entPlayer);
		hide_ent(g_entGhost);
		for (auto& e : g_entEnemies) {
			hide_ent(e);
		}
		for (auto& e : g_entProjs) {
			hide_ent(e);
		}
		for (auto& e : g_entNotes) {
			hide_ent(e);
		}
		for (auto& e : g_entGround) {
			hide_ent(e);
		}
		g_uniqueAssets = {};
		g_slotToAsset.fill(0xFFFFFFFF);
		g_uniqueCount = 0;
		g_meshes = {};
		g_groundSynced = false;
		g_feel = {};
		g_rewindBlend = 0.0f;
		g_shakeAmp = 0.0f;
		g_shakePhase = 0.0f;
		g_prevScrub = arpg::SCOFF;
		g_hasPrevGround = false;
		g_camReady = false;
	}

	glm::vec2 screen_to_ground(float mx, float my) noexcept {
		if (!g_camReady) {
			return {0.0f, 0.0f};
		}
		const float ndcX = (2.0f * mx / g_winW) - 1.0f;
		const float ndcY = 1.0f - (2.0f * my / g_winH); // negative Vulkan viewport height => +Y is screen top
		glm::vec4 pNear = g_invVP * glm::vec4(ndcX, ndcY, 0.0f, 1.0f);
		glm::vec4 pFar = g_invVP * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
		if (std::abs(pNear.w) < 1e-6f || std::abs(pFar.w) < 1e-6f) {
			return {0.0f, 0.0f};
		}
		pNear /= pNear.w;
		pFar /= pFar.w;
		const glm::vec3 dir = glm::vec3(pFar - pNear);
		if (std::abs(dir.y) < 1e-5f) {
			return {0.0f, 0.0f};
		}
		const float t = -pNear.y / dir.y;
		if (t <= 0.0f) {
			return {0.0f, 0.0f};
		}
		return {pNear.x + t * dir.x, pNear.z + t * dir.z};
	}

	bool world_to_screen(glm::vec3 world, ImVec2& out) noexcept {
		if (!g_camReady) {
			return false;
		}
		const glm::vec4 clip = g_vp * glm::vec4(world, 1.0f);
		if (clip.w <= 1e-4f) {
			return false;
		}
		const glm::vec3 ndc = glm::vec3(clip) / clip.w;
		if (ndc.z < 0.0f || ndc.z > 1.0f) {
			return false;
		}
		out.x = (ndc.x * 0.5f + 0.5f) * g_viewW;
		out.y = (0.5f - ndc.y * 0.5f) * g_viewH;
		return true;
	}
} // namespace arpg3d