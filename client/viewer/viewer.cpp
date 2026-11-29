#include <client/hooks.hpp>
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
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using vkrenderer::g_dropCounter;
using vkrenderer::navmesh;
using vkrenderer::persviewproj;

enum InputKey : uint8_t { Key_W = 0, Key_S, Key_A, Key_D, Key_Q, Key_E, Key_RightClick, Input_Count };
// main thread
static std::bitset<Input_Count> input_state;
static int mousex{0};
static int mousey{0};

void client::boot(rvkbucket& mvkobjs) {
	if constexpr (rdemo::is_active) {
		const auto& scene = rdemo::SCENES[1];

		for (const auto& spawn : scene.spawns) {
			const char* fname = gjstrings.pstring(spawn.filepath);
			uint32_t count = spawn.count;
			glm::vec3 origin = spawn.origin;
			auto modifier = spawn.modifier;

			const uint32_t lid = gm.lnew(fname);
			gaiojobs.fetch_add(1, std::memory_order_release);
			gjobs.enqueue(
				[fname, count, origin, modifier, lid, &mvkobjs]() noexcept {
					SDL_Log("[load %u] job started", 999999);
					sjguard ioguard(gaiojobs);
					mloadscope mls(lid);
					ZoneScopedN("load");

					try {

						model_manager::StagingModelData staging = model_manager::parse_model_to_staging(fname);
						gm.lstep(mstep::parsed);
						staging.loadID = lid;
						SDL_Log("[load %u] parsed: %zu meshes, %zu textures", 999999, staging.meshes.size(), staging.textures.size());
						staging.requested_instances = count;
						staging.spawn_position = origin;
						staging.skipui = true;
						staging.demo_modifier = modifier;

						if (!staging.meshes.empty()) {
							std::vector<uint32_t> uploadedTexIDs(staging.textures.size(), 0xFFFFFFFF);

							staging.assignedModelID = model_manager::commit_staging_to_vulkan(mvkobjs, staging, uploadedTexIDs);
							gm.lstep(mstep::committed);
							SDL_Log("[load %u] committed as model %u", 999999, staging.assignedModelID);
							auto it = model_manager::g_cpuModels.find(staging.assignedModelID);
							staging.defaultPool = (it != model_manager::g_cpuModels.end() && !it->second.defaultClips.empty())
													  ? it->second.defaultClips[0]
													  : model_manager::FALLBACK_POOL_HANDLE;

							while (!vkrenderer::pending_staging_models.push(std::move(staging))) {
								if (!gjobs.isrun())
									break;
								rview::core::cpu_relax();
							}
							gm.lstep(mstep::pushed);
							SDL_Log("[load %u] handed to main thread", 999999);

						} else {
							std::cerr << "Failed to find demo models: " << fname << "\n";
						}
					} catch (const std::exception& e) {
						std::cerr << "Failed to load " << fname << ": " << e.what() << "\n";
					}
				},
				jprio::low);
		}

		return; // will skip boot.json for nows
	}

	simdjson::ondemand::parser p;
	simdjson::padded_string j;

	if constexpr (rview::core::platform::is_android) {
		size_t datasize = 0;
		void* data = SDL_LoadFile("boot.json", &datasize);
		if (!data) {
			std::cerr << "X_X Failed to load boot.json via SDL" << std::endl;
			return;
		}
		j = simdjson::padded_string(static_cast<char*>(data), datasize);
		SDL_free(data);
	} else {
		if (auto error = simdjson::padded_string::load("boot.json").get(j); error) {
			std::cerr << "X_X " << error << std::endl;
			return;
		}
	}

	simdjson::ondemand::document d;

	if (auto error = p.iterate(j).get(d); error)
		return;

	simdjson::ondemand::array models;

	if (d["models"].get(models))
		return;

	for (simdjson::ondemand::object x : models) {
		std::string_view f = x["file"].get_string();
		uint64_t c = x["count"].get_uint64();
		// POSITION NOT OPTIONAL AND MUST BE 3
		// no x["position"].get(pos_arr) == simdjson::SUCCESS
		simdjson::ondemand::array pos_arr = x["position"].get_array();
		auto it = pos_arr.begin();
		float pX = static_cast<float>((*it).get_double());
		++it;
		float pY = static_cast<float>((*it).get_double());
		++it;
		float pZ = static_cast<float>((*it).get_double());
		glm::vec3 start_pos(pX, pY, pZ);
		uint32_t instance_count = static_cast<uint32_t>(c);
		const char* fname = gjstrings.pstring(f);
		gaiojobs.fetch_add(1, std::memory_order_release);

		gjobs.enqueue(
			[fname, instance_count, start_pos, &mvkobjs]() noexcept {
				sjguard ioguard(gaiojobs);

				if (!gjobs.isrun())
					return;

				try {
					model_manager::StagingModelData staging = model_manager::parse_model_to_staging(fname);

					if (!gjobs.isrun())
						return;

					staging.requested_instances = instance_count;
					staging.dropID = 0xFFFFFFFF; // irrelevant
					staging.skipui = true;
					staging.spawn_position = start_pos;

					if (!staging.meshes.empty()) {
						std::vector<uint32_t> uploadedTexIDs(staging.textures.size(), 0xFFFFFFFF);

						staging.assignedModelID = model_manager::commit_staging_to_vulkan(mvkobjs, staging, uploadedTexIDs);

						auto it = model_manager::g_cpuModels.find(staging.assignedModelID);
						staging.defaultPool = (it != model_manager::g_cpuModels.end() && !it->second.defaultClips.empty())
												  ? it->second.defaultClips[0]
												  : model_manager::FALLBACK_POOL_HANDLE;

						while (!vkrenderer::pending_staging_models.push(std::move(staging))) {
							if (!gjobs.isrun())
								break;
							rview::core::cpu_relax();
						}

					} else {
						std::cerr << "Failed to parse boot model: " << fname << "\n";
					}
				} catch (const std::exception& e) {
					std::cerr << "Failed to load " << fname << ": " << e.what() << "\n";
				}
			},
			jprio::low);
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

				if (fname_view.ends_with(".glb") || fname_view.ends_with(".vrm") || fname_view.ends_with(".GLB") || fname_view.ends_with(".VRM")) {

					uint32_t currentDropID =
						g_dropCounter.fetch_add(1, std::memory_order_relaxed) % 8192; // TODO constexpr number of cancellation tokens [[MAGIC]]
					gctokens[currentDropID].store(false, std::memory_order_release);

					float mx, my;
					SDL_GetMouseState(&mx, &my);
					glm::vec4 viewport(0.0f, 0.0f, (float)mvkobjs.width, (float)mvkobjs.height);
					glm::vec3 nearPt = glm::unProject(glm::vec3(mx, viewport.w - my, 0.0f), persviewproj[0], persviewproj[1], viewport);
					glm::vec3 farPt = glm::unProject(glm::vec3(mx, viewport.w - my, 1.0f), persviewproj[0], persviewproj[1], viewport);
					glm::vec3 rayDir = glm::normalize(farPt - nearPt);
					float t = (glm::abs(rayDir.y) > 0.001f) ? (0.0f - rview::core::camwpos.y) / rayDir.y : -1.0f;
					glm::vec3 hitPos = (t > 0.0f && t <= 50.0f) ? (rview::core::camwpos + rayDir * t) : (rview::core::camwpos + rayDir * 50.0f);

					vkrenderer::DropSession session{};
					session.dropID = currentDropID;
					session.spawnPos = hitPos;
					session.filename = std::string(fname_view);
					vkrenderer::g_activeDrops.emplace_back(std::move(session));
					vkrenderer::g_openDropModal = true;

					if (gaiojobs.load(std::memory_order_acquire) == 0) {
						gjstrings.reset();
					}

					const char* fname = gjstrings.pstring(fname_view);
					gaiojobs.fetch_add(1, std::memory_order_release);
					SDL_Log("[load %u] enqueue %s", currentDropID, fname);
					gjobs.enqueue(
						[fname, currentDropID, &mvkobjs]() noexcept {
							SDL_Log("[load %u] job started", currentDropID);
							sjguard ioguard(gaiojobs);

							try {
								model_manager::g_progress_queue.push({currentDropID, model_manager::ParseStep::parsing});

								model_manager::StagingModelData staging = model_manager::parse_model_to_staging(fname, currentDropID);
								SDL_Log("[load %u] parsed: %zu meshes, %zu textures", currentDropID, staging.meshes.size(), staging.textures.size());
								if (gctokens[currentDropID].load(std::memory_order_acquire)) {
									model_manager::g_progress_queue.push({currentDropID, model_manager::ParseStep::cancelled});
									return;
								}

								model_manager::g_progress_queue.push({currentDropID, model_manager::ParseStep::done});

								staging.dropID = currentDropID;
								staging.skipui = false;

								if (!staging.meshes.empty()) {
									std::vector<uint32_t> uploadedTexIDs(staging.textures.size(), 0xFFFFFFFF);

									staging.assignedModelID = model_manager::commit_staging_to_vulkan(mvkobjs, staging, uploadedTexIDs);
									SDL_Log("[load %u] committed as model %u", currentDropID, staging.assignedModelID);
									auto it = model_manager::g_cpuModels.find(staging.assignedModelID);
									staging.defaultPool = (it != model_manager::g_cpuModels.end() && !it->second.defaultClips.empty())
															  ? it->second.defaultClips[0]
															  : model_manager::FALLBACK_POOL_HANDLE;

									while (!vkrenderer::pending_staging_models.push(std::move(staging))) {
										SDL_Log("[load %u] handed to main thread", currentDropID);
										if (!gjobs.isrun())
											break;
										rview::core::cpu_relax();
									}
								}
							} catch (const std::exception& e) {
								std::cerr << "Failed to load " << fname << ": " << e.what() << "\n";
								model_manager::g_progress_queue.push({currentDropID, model_manager::ParseStep::cancelled});
							}
						},
						jprio::low);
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
	movecam(mvkobjs);
	moveplayer();
}

void client::ui(rvkbucket& mvkobjs, VkCommandBuffer c) {
	ui::createdbgframe(mvkobjs);
	ui::createdropwidget(mvkobjs, c);
}

void client::quit(rvkbucket& mvkobjs) {
	rview::io::save_state_to_json();
}
