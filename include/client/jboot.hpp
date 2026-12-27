#pragma once
#include <vkrenderer.hpp>
#include <SDL3/SDL.h>
#include <glm/glm.hpp>
#include <simdjson.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <string_view>
#include <utility>
#include <vector>
#include <dbg/demo.hpp>

namespace client {
	inline void jboot(rvkbucket& mvkobjs, const char* path) {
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
			void* data = SDL_LoadFile(path, &datasize);
			if (!data) {
				std::cerr << "X_X Failed to load " << path << " via SDL" << std::endl;
				return;
			}
			j = simdjson::padded_string(static_cast<char*>(data), datasize);
			SDL_free(data);
		} else {
			if (auto error = simdjson::padded_string::load(path).get(j); error) {
				std::cerr << "X_X " << error << std::endl;
				return;
			}
		}

		simdjson::ondemand::document d;

		if (auto error = p.iterate(j).get(d); error)
			return;

		if (simdjson::ondemand::object cam; !d["camera"].get(cam)) {
			simdjson::ondemand::array pos;
			double v[6]{};
			size_t n = 0;
			bool ok = !cam["position"].get(pos);

			if (ok) {
				for (auto x : pos)
					ok = ok && n < 3 && !x.get(v[n++]);
			}

			// half a camera is worse than none
			if (ok && n == 3 && !cam["azimuth"].get(v[3]) && !cam["elevation"].get(v[4]) && !cam["fov"].get(v[5])) {
				rview::core::camwpos = glm::vec3(v[0], v[1], v[2]);
				rview::core::azimuth = static_cast<float>(v[3]);
				rview::core::elevation = static_cast<float>(v[4]);
				rview::core::fov = glm::radians(static_cast<float>(v[5]));
				vkrenderer::setsize(mvkobjs, mvkobjs.width, mvkobjs.height);
			} else {
				std::cerr << "X_X " << path << ": camera ignored, it needs position, azimuth, elevation and fov" << std::endl;
			}
		}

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
}
