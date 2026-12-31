#include <client/hooks.hpp>
#include <client/jboot.hpp>
#include <vkrenderer.hpp>
#include <ui.hpp>
#include <dbg/demo.hpp>
#include <imgui.h>
#include <simdjson.h>
#include <SDL3/SDL.h>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <exception>
#include <mutex>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <rend/switches.hpp>

using vkrenderer::g_dropCounter;
using vkrenderer::navmesh;
using vkrenderer::persviewproj;

enum InputKey : uint8_t { Key_W = 0, Key_S, Key_A, Key_D, Key_Q, Key_E, Key_RightClick, Input_Count };
// main thread
static std::bitset<Input_Count> input_state;
static int mousex{0};
static int mousey{0};
static std::vector<std::string> bfiles;
static int bstate{0};

static bool ismodel(std::string_view f) noexcept {
	return f.ends_with(".glb") || f.ends_with(".vrm") || f.ends_with(".GLB") || f.ends_with(".VRM");
}

static void vdrop(rvkbucket& mvkobjs, std::string_view path, const glm::vec3& pos) {
	uint32_t currentDropID = g_dropCounter.fetch_add(1, std::memory_order_relaxed) % 8192; // TODO constexpr number of cancellation tokens [[MAGIC]]
	gctokens[currentDropID].store(false, std::memory_order_release);

	vkrenderer::DropSession session{};
	session.dropID = currentDropID;
	session.spawnPos = pos;
	session.filename = std::string(path);
	vkrenderer::g_activeDrops.emplace_back(std::move(session));
	vkrenderer::g_openDropModal = true;

	if (gaiojobs.load(std::memory_order_acquire) == 0) {
		gjstrings.reset();
	}

	const char* fname = gjstrings.pstring(path);
	const uint32_t lid = gm.lnew(fname);
	gaiojobs.fetch_add(1, std::memory_order_release);
	SDL_Log("[load %u] enqueue %s", currentDropID, fname);
	gjobs.enqueue(
		[fname, currentDropID, lid, &mvkobjs]() noexcept {
			SDL_Log("[load %u] job started %s", currentDropID, fname);
			sjguard ioguard(gaiojobs);
			mloadscope mls(lid);

			if (!gjobs.isrun())
				return;

			try {
				model_manager::g_progress_queue.push({currentDropID, model_manager::ParseStep::parsing});

				model_manager::StagingModelData staging = model_manager::parse_model_to_staging(fname, currentDropID);
				gm.lstep(mstep::parsed);
				SDL_Log("[load %u] parsed: %zu meshes, %zu textures", currentDropID, staging.meshes.size(), staging.textures.size());
				if (gctokens[currentDropID].load(std::memory_order_acquire)) {
					model_manager::g_progress_queue.push({currentDropID, model_manager::ParseStep::cancelled});
					return;
				}

				model_manager::g_progress_queue.push({currentDropID, model_manager::ParseStep::done});

				staging.dropID = currentDropID;
				staging.skipui = false;
				staging.loadID = lid;

				if (!staging.meshes.empty()) {
					std::vector<uint32_t> uploadedTexIDs(staging.textures.size(), 0xFFFFFFFF);

					staging.assignedModelID = model_manager::cmodel(mvkobjs, staging, uploadedTexIDs);

					if (staging.assignedModelID == 0xFFFFFFFF) {
						model_manager::g_progress_queue.push({currentDropID, model_manager::ParseStep::cancelled});
						return;
					}

					gm.lstep(mstep::committed);
					SDL_Log("[load %u] committed as model %u", currentDropID, staging.assignedModelID);

					{
						std::lock_guard _(model_manager::g_modelResourceMtx);
						auto it = model_manager::g_cpuModels.find(staging.assignedModelID);
						staging.defaultPool = (it != model_manager::g_cpuModels.end() && !it->second.defaultClips.empty())
												  ? it->second.defaultClips[0]
												  : model_manager::FALLBACK_POOL_HANDLE;
					}

					while (!vkrenderer::pending_staging_models.push(std::move(staging))) {
						if (!gjobs.isrun())
							break;
						rview::core::cpu_relax();
					}

					gm.lstep(mstep::pushed);
				}
			} catch (const std::exception& e) {
				std::cerr << "Failed to load " << fname << ": " << e.what() << "\n";
				model_manager::g_progress_queue.push({currentDropID, model_manager::ParseStep::cancelled});
			}
		},
		jprio::load);
}

static void vbench(rvkbucket& mvkobjs) {
	if (bfiles.empty()) [[likely]]
		return;

	switch (bstate) {
		case 0: {
			static uint64_t tbusy{0};
			const uint64_t now = SDL_GetTicksNS();

			if (tbusy == 0 || gaiojobs.load(std::memory_order_acquire) != 0 || !vkrenderer::g_commit_queue.empty())
				tbusy = now;

			if (now - tbusy < 3'000'000'000ull)
				break;

			gm.bclear();

			for (auto [i, f] : std::views::enumerate(bfiles))
				vdrop(mvkobjs, f, glm::vec3((i % 8) * 2 - 7, 0, (i / 8) * -2));

			bstate = 1;
			break;
		}
		case 1:
			if (gaiojobs.load(std::memory_order_acquire) == 0)
				bstate = 2;

			break;
		case 2:
			for (auto& drop : vkrenderer::g_activeDrops | std::views::filter(&vkrenderer::DropSession::parseFinished)) {
				drop.stagingData.requested_instances = 1;
				drop.stagingData.spawn_position = drop.spawnPos;
				vkrenderer::g_commit_queue.push_back(std::move(drop.stagingData));
			}

			vkrenderer::g_activeDrops.clear();
			bstate = 3;
			break;
		default:
			break;
	}
}

void client::boot(rvkbucket& mvkobjs) {
	client::jboot(mvkobjs, "boot.json");

	if (const char* dir = gm.bdrop()) {
		int n = 0;
		char** list = SDL_GlobDirectory(dir, nullptr, 0, &n);
		bfiles = std::views::counted(list, n) | std::views::filter(ismodel) |
				 std::views::transform([dir](const char* f) { return std::string(dir) + "/" + f; }) | std::ranges::to<std::vector>();
		SDL_free(list);
		std::ranges::sort(bfiles);

		if (bfiles.empty()) {
			SDL_Log("drop: no models in %s", dir);
			mvkobjs.mshutdown = true;
		}
	}
}

void client::event(rvkbucket& mvkobjs, const SDL_Event& e) {
	switch (e.type) {
		case SDL_EVENT_KEY_DOWN:
		[[likely]]
		case SDL_EVENT_KEY_UP:
			[[likely]] {
				bool is_down = (e.type == SDL_EVENT_KEY_DOWN);

				switch (e.key.key) {
					case SDLK_W:
						input_state[Key_W] = is_down;
						break;

					case SDLK_S:
						input_state[Key_S] = is_down;
						break;

					case SDLK_A:
						input_state[Key_A] = is_down;
						break;

					case SDLK_D:
						input_state[Key_D] = is_down;
						break;

					case SDLK_Q:
						input_state[Key_Q] = is_down;
						break;

					case SDLK_E:
						input_state[Key_E] = is_down;
						break;

					case SDLK_F4:
						if (is_down) {
							mvkobjs.fullscreen = !mvkobjs.fullscreen;
							SDL_SetWindowFullscreen(mvkobjs.wind, mvkobjs.fullscreen);
						}

						break;

					case SDLK_ESCAPE:
						if (is_down)
							mvkobjs.mshutdown = true;

						break;
				}

				break;
			}

		case SDL_EVENT_MOUSE_BUTTON_DOWN:
			if (e.button.button == SDL_BUTTON_RIGHT)
				input_state[Key_RightClick] = true;

			break;

		case SDL_EVENT_MOUSE_BUTTON_UP:
			if (e.button.button == SDL_BUTTON_RIGHT)
				input_state[Key_RightClick] = false;

			break;

		case SDL_EVENT_DROP_FILE:
			[[unlikely]] {
				std::string_view fname_view(e.drop.data);

				if (ismodel(fname_view)) {
					float mx, my;
					SDL_GetMouseState(&mx, &my);
					glm::vec4 viewport(0.0f, 0.0f, (float)mvkobjs.width, (float)mvkobjs.height);
					glm::vec3 nearPt = glm::unProject(glm::vec3(mx, viewport.w - my, 0.0f), persviewproj[0], persviewproj[1], viewport);
					glm::vec3 farPt = glm::unProject(glm::vec3(mx, viewport.w - my, 1.0f), persviewproj[0], persviewproj[1], viewport);
					glm::vec3 rayDir = glm::normalize(farPt - nearPt);
					float t = (glm::abs(rayDir.y) > 0.001f) ? (0.0f - rview::core::camwpos.y) / rayDir.y : -1.0f;
					glm::vec3 hitPos = (t > 0.0f && t <= 50.0f) ? (rview::core::camwpos + rayDir * t) : (rview::core::camwpos + rayDir * 50.0f);

					vdrop(mvkobjs, fname_view, hitPos);
				}

				break;
			}
		case SDL_EVENT_DROP_COMPLETE:
			break;
		case SDL_EVENT_FINGER_DOWN:
		case SDL_EVENT_FINGER_UP:
			if constexpr (rview::core::platform::is_android) {
				rview::core::g_is_swiping = false;
			}
			break;

		case SDL_EVENT_FINGER_MOTION:
			if constexpr (rview::core::platform::is_android) {
				if (std::abs(e.tfinger.dx) > 0.002f || std::abs(e.tfinger.dy) > 0.002f) {
					rview::core::g_is_swiping = true;
				}

				if (rview::core::g_is_swiping) {
					float touch_sens_x = 180.0f;
					float touch_sens_y = 180.0f;

					// Match your mouse rotation math
					rview::core::azimuth += e.tfinger.dx * touch_sens_x;
					rview::core::elevation -= e.tfinger.dy * touch_sens_y;

					rview::core::elevation = std::clamp(rview::core::elevation, -89.0f, 89.0f);
				}
			}
			break;
	}
}

static void movecam(rvkbucket& mvkobjs) {
	static ImGuiIO* io = &ImGui::GetIO();
	float mx, my;
	const SDL_MouseButtonFlags mouseMask = SDL_GetMouseState(&mx, &my);
	const bool isRightClick = (mouseMask & SDL_BUTTON_MASK(SDL_BUTTON_RIGHT));
	const bool isLeftClick = (mouseMask & SDL_BUTTON_MASK(SDL_BUTTON_LEFT));
	float speed = 2.0f;
	rview::core::camfor = (float(input_state[Key_W]) * speed) - (float(input_state[Key_S]) * speed);
	rview::core::camright = (float(input_state[Key_D]) * speed) - (float(input_state[Key_A]) * speed);
	rview::core::camup = (float(input_state[Key_E]) * speed) - (float(input_state[Key_Q]) * speed);

	static bool wasLooking = false;
	auto* win = reinterpret_cast<SDL_Window*>(mvkobjs.wind);

	if (isRightClick != wasLooking) {
		if (isRightClick) {
			SDL_SetWindowRelativeMouseMode(win, true);

			float ignoreX, ignoreY;
			SDL_GetRelativeMouseState(&ignoreX, &ignoreY);
		} else {
			SDL_SetWindowRelativeMouseMode(win, false);

			SDL_WarpMouseInWindow(win, static_cast<float>(mousex), static_cast<float>(mousey));
		}

		wasLooking = isRightClick;
	}

	if (isRightClick) {
		float rx, ry;
		SDL_GetRelativeMouseState(&rx, &ry);
		rview::core::azimuth += rx * 0.1f;
		rview::core::elevation -= ry * 0.1f;
		rview::core::elevation = std::clamp(rview::core::elevation, -89.0f, 89.0f);
	} else {
		mousex = static_cast<int>(mx);
		mousey = static_cast<int>(my);
	}

	persviewproj.at(0) = vkcam::getview();

	bool can_raycast = (!io->WantCaptureMouse && isLeftClick && !isRightClick);

	if constexpr (rview::core::platform::is_android) {
		can_raycast = can_raycast && !rview::core::g_is_swiping;
	}

	if (can_raycast) {
		glm::vec4 viewport(0.0f, 0.0f, (float)mvkobjs.width, (float)mvkobjs.height);

		glm::vec3 nearPt = glm::unProject(glm::vec3(mx, viewport.w - my, 0.0f), persviewproj.at(0), persviewproj.at(1), viewport);
		glm::vec3 farPt = glm::unProject(glm::vec3(mx, viewport.w - my, 1.0f), persviewproj.at(0), persviewproj.at(1), viewport);

		glm::vec3 d = glm::normalize(farPt - nearPt);

		if (glm::abs(d.y) > 0.01f) {
			float t = (0.0f - nearPt.y) / d.y;

			if (t >= 0.0f) {
				glm::vec3 h = nearPt + t * d;
				h.y = navmesh(h.x, h.z);

				// TODO
				// modelsettings &s = mplayer[selectiondata.midx]
				//                    ->getinst(selectiondata.iidx)
				//                    ->getinstancesettings();
				// s.msworldpos = h;
				// playerlookto = glm::normalize(h - s.msworldpos);

				// if (glm::abs(h.x - s.msworldpos.x) > 2.1f || glm::abs(h.z - s.msworldpos.z) > 2.1f) {
				// 	s.msworldrot.y = glm::degrees(glm::atan(playerlookto.x, playerlookto.z));
				// }
			}
		}
	}
}

static void moveplayer() {
	//this was to add delay to the movement as in gradual movement as in movement in games
	// currently selected
	// modelsettings &s = mplayer[selectiondata.midx]
	//                    ->getinst(selectiondata.iidx)
	//                    ->getinstancesettings();
	// s.msworldpos = playermoveto;
}

void client::frame(rvkbucket& mvkobjs) {
	vbench(mvkobjs);
	movecam(mvkobjs);
	moveplayer();
}

void client::ui(rvkbucket& mvkobjs, VkCommandBuffer c) {
	swui();
	ui::createdbgframe(mvkobjs);
	ui::createdropwidget(mvkobjs, c);
}

void client::quit(rvkbucket& mvkobjs) {
	rview::io::save_state_to_json();
}
