#include <model_manager.hpp>
#include <vkvbo.hpp>
#include <algorithm>
#include <fstream>
#include <simdjson.h>
#include <unordered_map>
#include <iostream>
#include <stb_image.h>
#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <anim/anim2.hpp>
#include <anim/poolcache.hpp>

namespace fastgltf {
	template <> struct ElementTraits<std::array<int8_t, 3>> : ElementTraitsBase<std::array<int8_t, 3>, AccessorType::Vec3, int8_t> {};
	template <> struct ElementTraits<std::array<int16_t, 3>> : ElementTraitsBase<std::array<int16_t, 3>, AccessorType::Vec3, int16_t> {};
	template <> struct ElementTraits<std::array<float, 3>> : ElementTraitsBase<std::array<float, 3>, AccessorType::Vec3, float> {};
}

namespace model_manager {

	static std::unordered_map<uint32_t, GpuBuffer> g_modelVBOs;

	std::string get_glb_json_chunk(std::string_view filepath) {
		SDL_IOStream* io = SDL_IOFromFile(filepath.data(), "rb");

		if (!io) {
			SDL_Log("[rview2] Failed to open GLB: %s", SDL_GetError());
			return "";
		}

		uint32_t header[3]; // magic: [0]magic, [1]version, [2]length

		if (SDL_ReadIO(io, header, sizeof(header)) != sizeof(header)) {
			SDL_CloseIO(io);
			return "";
		}

		if (header[0] != 0x46546C67) { // magic gltf
			SDL_CloseIO(io);
			return "";
		}

		uint32_t chunkHeader[2]; // magic: [0]chunkLength, [1]chunkType

		if (SDL_ReadIO(io, chunkHeader, sizeof(chunkHeader)) != sizeof(chunkHeader)) {
			SDL_CloseIO(io);
			return "";
		}

		if (chunkHeader[1] != 0x4E4F534A) { // magic json
			SDL_CloseIO(io);
			return "";
		}

		uint32_t chunkLength = chunkHeader[0];

		std::string json(chunkLength, ' ');

		if (SDL_ReadIO(io, json.data(), chunkLength) != chunkLength) {
			SDL_CloseIO(io);
			return "";
		}

		SDL_CloseIO(io);
		return json;
	}

	StagingModelData parse_model_to_staging(std::string_view filepath, uint32_t dropID) {
		StagingModelData staging;
		staging.name = filepath;
		staging.dropID = dropID;

		if (dropID != 0xFFFFFFFF) {
			ProgressUpdate update;
			update.requestID = dropID;
			update.step = ParseStep::parsing;
			strncpy(update.message, filepath.data(), sizeof(update.message) - 1);
			update.message[sizeof(update.message) - 1] = '\0';
			g_progress_queue.push(update);
		}

		fastgltf::Parser parser(fastgltf::Extensions::KHR_texture_basisu);
		size_t fileSize = 0;
		void* fileData = SDL_LoadFile(filepath.data(), &fileSize);
		if (!fileData) {
			SDL_LogCritical(SDL_LOG_CATEGORY_APPLICATION, "SDL failed to load GLB:\n %s", filepath.data());
			return staging;
		}
		auto dataResult = fastgltf::GltfDataBuffer::FromBytes(reinterpret_cast<const std::byte*>(fileData), fileSize);

		if (dataResult.error() != fastgltf::Error::None) {
			SDL_LogCritical(SDL_LOG_CATEGORY_APPLICATION, "Failed to create GltfDataBuffer:\n %d", static_cast<int>(dataResult.error()));
			SDL_free(fileData);
			return staging;
		}

		// fastgltf::Options::LoadExternalBuffers?
		auto assetResult = parser.loadGltfBinary(dataResult.get(), "", fastgltf::Options::None);

		if (assetResult.error() != fastgltf::Error::None) {
			SDL_LogCritical(SDL_LOG_CATEGORY_APPLICATION, "fastgltf error loading %s:\n %d", filepath.data(), static_cast<int>(assetResult.error()));

			SDL_free(fileData);
			return staging;
		}

		// for debug please ignore
		// auto* leakedAsset = new auto(parser.loadGltfBinary(mappedFile.get(), std::filesystem::absolute(filepath)));
		// fastgltf::Asset& asset = leakedAsset->get();

		fastgltf::Asset& asset = assetResult.get();

		staging.textures.resize(asset.images.size());

		for (auto i = 0uz; i < asset.images.size(); ++i) {
			staging.textures[i].imageIndex = i;
			staging.textures[i].name = std::string(asset.images[i].name);
		}

		struct dctx {
			StagingModelData& staging;
			fastgltf::Asset& asset;
			uint32_t dropID;
			std::atomic<int> pending;
		};

		dctx pics{staging, asset, dropID, static_cast<int>(asset.images.size())};

		auto dpic = [pc = &pics](size_t i) noexcept {
			ZoneScopedN("decodepic");
			sjguard _{pc->pending};

			if (!gjobs.isrun() || (pc->dropID != 0xFFFFFFFF && gctokens[pc->dropID].load(std::memory_order_relaxed)))
				return;

			auto& asset = pc->asset;
			auto& img_asset = asset.images[i];
			auto& st = pc->staging.textures[i];

			int w, h, c;
			stbi_uc* pixels = nullptr;

			std::visit(fastgltf::visitor{[](auto&) {},
										 [&](fastgltf::sources::BufferView& view) {
											 auto& bv = asset.bufferViews[view.bufferViewIndex];
											 auto& buf = asset.buffers[bv.bufferIndex];
											 std::visit(fastgltf::visitor{[](auto&) {},
																		  [&](fastgltf::sources::Array& vec) {
																			  auto* data_ptr =
																				  reinterpret_cast<const stbi_uc*>(vec.bytes.data() + bv.byteOffset);
																			  pixels = stbi_load_from_memory(
																				  data_ptr, static_cast<int>(bv.byteLength), &w, &h, &c, 4);
																		  }},
														buf.data);
										 },
										 [&](fastgltf::sources::Array& vec) {
											 auto* data_ptr = reinterpret_cast<const stbi_uc*>(vec.bytes.data());
											 pixels = stbi_load_from_memory(data_ptr, static_cast<int>(vec.bytes.size()), &w, &h, &c, 4);
										 }},
					   img_asset.data);

			if (pixels) {
				st.width = w;
				st.height = h;
				st.pixels.assign(pixels, pixels + static_cast<size_t>(w) * h * 4);
				stbi_image_free(pixels);
			} else {
				std::cerr << "stbi_load failed to decode: " << st.name << "\n";
			}
		};

		for (auto i = 0uz; i < asset.images.size(); ++i)
			gjobs.enqueue([dpic, i]() noexcept { dpic(i); }, jprio::low);

		gjobs.wjobs(pics.pending);

		if (!gjobs.isrun()) {
			SDL_free(fileData);
			return staging;
		}

		staging.materials.reserve(asset.materials.size());

		uint32_t acounts[ALPHABLEND + 1]{};

		for (const auto& mat : asset.materials) {
			StagingMaterial sm{};
			sm.data.envMapMaxLod = rview::core::hdrmiplod - 1;
			sm.data.baseColorFactor = glm::make_vec4(mat.pbrData.baseColorFactor.data());
			sm.data.roughnessFactor = mat.pbrData.roughnessFactor;
			sm.data.metallicFactor = mat.pbrData.metallicFactor;
			sm.data.emissiveFactor = glm::make_vec3(mat.emissiveFactor.data());
			sm.data.normalScale = mat.normalTexture.has_value() ? mat.normalTexture.value().scale : 1.0f;

			sm.data.albedoIdx = 1;
			sm.data.normalIdx = 2;
			sm.data.ormIdx = 1;
			sm.data.emissiveIdx = 3;
			sm.data.transmissionIdx = 3;
			sm.data.sheenIdx = 3;
			sm.data.clearcoatIdx = 3;
			sm.data.thicknessIdx = 1;

			sm.data.occlusionIdx = 1;
			sm.data.occlusionStrength = 1.0f;

			switch (mat.alphaMode) {
				case fastgltf::AlphaMode::Opaque:
					sm.data.alphaMode = ALPHASOLID;
					break;
				case fastgltf::AlphaMode::Mask:
					sm.data.alphaMode = ALPHACUT;
					break;
				case fastgltf::AlphaMode::Blend:
					sm.data.alphaMode = ALPHABLEND;
					break;
			}
			sm.data.alphaCutoff = mat.alphaCutoff;
			++acounts[sm.data.alphaMode];

			if (mat.pbrData.baseColorTexture.has_value()) {
				sm.localAlbedoImgIdx = asset.textures[mat.pbrData.baseColorTexture.value().textureIndex].imageIndex.value();
				staging.textures[sm.localAlbedoImgIdx].format = VK_FORMAT_R8G8B8A8_SRGB;
			}

			if (mat.normalTexture.has_value()) {
				sm.localNormalImgIdx = asset.textures[mat.normalTexture.value().textureIndex].imageIndex.value();
			}

			if (mat.pbrData.metallicRoughnessTexture.has_value()) {
				sm.localOrmImgIdx = asset.textures[mat.pbrData.metallicRoughnessTexture.value().textureIndex].imageIndex.value();
			}

			if (mat.emissiveTexture.has_value()) {
				sm.localEmissiveImgIdx = asset.textures[mat.emissiveTexture.value().textureIndex].imageIndex.value();
				staging.textures[sm.localEmissiveImgIdx].format = VK_FORMAT_R8G8B8A8_SRGB;
			}

			if (mat.occlusionTexture.has_value() && mat.occlusionTexture.value().texCoordIndex == 0) { // because only TEXCOORD00 for now T_T
				sm.localOcclusionImgIdx = asset.textures[mat.occlusionTexture.value().textureIndex].imageIndex.value();
				sm.data.occlusionStrength = mat.occlusionTexture.value().strength;
			}

			staging.materials.push_back(sm);
		}

		SDL_Log("[rview2] %s: %zu materials, %u cut out, %u see-through",
				std::filesystem::path(filepath).string().c_str(),
				asset.materials.size(),
				acounts[ALPHACUT],
				acounts[ALPHABLEND]);

		std::string jsonChunk = get_glb_json_chunk(filepath);

		if (!jsonChunk.empty()) {
			simdjson::ondemand::parser jsonParser;
			simdjson::padded_string paddedJson(jsonChunk);
			simdjson::ondemand::document doc;

			if (!jsonParser.iterate(paddedJson).get(doc)) {
				simdjson::ondemand::array jsonMats;

				if (!doc["materials"].get_array().get(jsonMats)) {
					size_t matIdx = 0;

					for (auto matObj : jsonMats) {
						if (matIdx >= staging.materials.size())
							break;

						simdjson::ondemand::object extensions;

						if (!matObj["extensions"].get_object().get(extensions)) {
							simdjson::ondemand::object mtoon;

							if (!extensions["VRMC_materials_mtoon"].get_object().get(mtoon)) {
								StagingMaterial& sm = staging.materials[matIdx];
								sm.isMToon = true;

								simdjson::ondemand::array shadeArr;

								if (!mtoon["shadeColorFactor"].get_array().get(shadeArr)) {
									int i = 0;

									for (double val : shadeArr) {
										if (i == 0)
											sm.mtoonShadeColorFactor.r = static_cast<float>(val);

										if (i == 1)
											sm.mtoonShadeColorFactor.g = static_cast<float>(val);

										if (i == 2)
											sm.mtoonShadeColorFactor.b = static_cast<float>(val);

										i++;
									}
								}

								simdjson::ondemand::object shadeTex;

								if (!mtoon["shadeMultiplyTexture"].get_object().get(shadeTex)) {
									uint64_t texIdx;

									if (!shadeTex["index"].get_uint64().get(texIdx)) {
										sm.localShadeImgIdx = asset.textures[texIdx].imageIndex.value();
										staging.textures[sm.localShadeImgIdx].format = VK_FORMAT_R8G8B8A8_SRGB;
									}
								}

								double shift, toony;

								if (!mtoon["shadingShiftFactor"].get_double().get(shift)) {
									sm.mtoonShadingShiftFactor = static_cast<float>(shift);
								}

								if (!mtoon["shadingToonyFactor"].get_double().get(toony)) {
									sm.mtoonShadingToonyFactor = static_cast<float>(toony);
								}
							}
						}

						matIdx++;
					}
				}
			}
		}

		static const std::unordered_map<std::string_view, int> SLOT_MAP = {
			{"POSITION", 0}, {"NORMAL", 1}, {"TANGENT", 2}, {"TEXCOORD_0", 3}, {"JOINTS_0", 4}, {"WEIGHTS_0", 5}};

		AssetBaker::smap skins;

		if (!asset.skins.empty() && !asset.scenes.empty()) {
			staging.isSkinned = true;
			staging.parsed_skel = std::make_shared<ParsedSkeleton>();
			AssetBaker::BakeSkeleton(asset, *staging.parsed_skel, 0);
			skins = AssetBaker::mskins(asset, *staging.parsed_skel);
		}

		staging.meshes.resize(asset.meshes.size());
		staging.strictAlignedTotalBytes = 0;

		std::vector<uint32_t> mbase(asset.meshes.size());
		uint32_t mtotal = 0;

		for (size_t i = 0; i < asset.meshes.size(); ++i) {
			const auto& inMesh = asset.meshes[i];
			const int32_t skin = staging.isSkinned ? skins.skin[i] : -1;
			const int32_t own = staging.isSkinned ? skins.own[i] : -1;
			const std::vector<uint32_t>* jnum = skin >= 0 && skins.moved[skin] ? &skins.num[skin] : nullptr;
			uint32_t ntargets = 0;
			mbase[i] = mtotal;

			for (size_t j = 0; j < inMesh.primitives.size(); ++j) {
				const auto& inPrim = inMesh.primitives[j];

				if (inPrim.type != fastgltf::PrimitiveType::Triangles)
					continue;

				StagingPrimitive outPrim{};
				outPrim.meta = PrimitiveMetadata{};
				outPrim.meta.materialID = inPrim.materialIndex.has_value() ? inPrim.materialIndex.value() : 0xFFFFFFFF;
				outPrim.meta.jointFmt = 0;
				outPrim.meta.weightFmt = 2;

				if (inPrim.indicesAccessor.has_value()) {
					const auto& acc = asset.accessors[inPrim.indicesAccessor.value()];
					outPrim.meta.indexCount = static_cast<uint32_t>(acc.count);

					const bool slim =
						acc.componentType == fastgltf::ComponentType::UnsignedByte || acc.componentType == fastgltf::ComponentType::UnsignedShort;
					outPrim.indexBytes.resize(acc.count * (slim ? sizeof(uint16_t) : sizeof(uint32_t)));

					if (slim) {
						outPrim.meta.indexType = 1;
						fastgltf::copyFromAccessor<uint16_t>(asset, acc, reinterpret_cast<uint16_t*>(outPrim.indexBytes.data()));
					} else {
						outPrim.meta.indexType = 2;
						fastgltf::copyFromAccessor<uint32_t>(asset, acc, reinterpret_cast<uint32_t*>(outPrim.indexBytes.data()));
					}
				} else {
					outPrim.meta.indexType = 3;

					if (auto posAttr = inPrim.findAttribute("POSITION"); posAttr != inPrim.attributes.end()) {
						outPrim.meta.indexCount = static_cast<uint32_t>(asset.accessors[posAttr->accessorIndex].count);
					}
				}

				for (const auto& attr : inPrim.attributes) {
					auto it = SLOT_MAP.find(attr.name);

					if (it == SLOT_MAP.end())
						continue;

					int slot = it->second;

					if (own >= 0 && slot >= 4)
						continue;

					const bool renum = slot == 4 && jnum;
					const auto& acc = asset.accessors[attr.accessorIndex];
					size_t byteSize = acc.count * (renum ? sizeof(glm::u16vec4) : fastgltf::getElementByteSize(acc.type, acc.componentType));
					outPrim.vertexBytes[slot].resize(byteSize);

					staging.strictAlignedTotalBytes += ((byteSize + 255) & ~255);

					if (slot == 0 || slot == 1) {
						fastgltf::copyFromAccessor<glm::vec3>(asset, acc, outPrim.vertexBytes[slot].data());

						if (slot == 0 && acc.count > 0) {
							glm::vec3 pmin(std::numeric_limits<float>::max());
							glm::vec3 pmax(std::numeric_limits<float>::lowest());
							glm::vec3* posArray = reinterpret_cast<glm::vec3*>(outPrim.vertexBytes[slot].data());

							for (size_t v = 0; v < acc.count; ++v) {
								pmin = glm::min(pmin, posArray[v]);
								pmax = glm::max(pmax, posArray[v]);
							}

							outPrim.meta.setAABB(pmin, pmax);
						}
					} else if (slot == 2) {
						fastgltf::copyFromAccessor<glm::vec4>(asset, acc, outPrim.vertexBytes[slot].data());
					} else if (slot == 3) {
						fastgltf::copyFromAccessor<glm::vec2>(asset, acc, outPrim.vertexBytes[slot].data());
					} else if (renum) {
						outPrim.meta.jointFmt = 1;
						fastgltf::copyFromAccessor<glm::u16vec4>(asset, acc, outPrim.vertexBytes[slot].data());

						auto* joints = reinterpret_cast<uint16_t*>(outPrim.vertexBytes[slot].data());

						for (size_t v = 0; v < acc.count * 4; ++v)
							joints[v] = joints[v] < jnum->size() ? static_cast<uint16_t>((*jnum)[joints[v]]) : uint16_t{0};
					} else if (slot == 4) {
						outPrim.meta.jointFmt = (acc.componentType == fastgltf::ComponentType::UnsignedShort) ? 1 : 0;

						if (acc.componentType == fastgltf::ComponentType::UnsignedShort) {
							fastgltf::copyFromAccessor<glm::u16vec4>(asset, acc, outPrim.vertexBytes[slot].data());
						} else if (acc.componentType == fastgltf::ComponentType::UnsignedByte) {
							fastgltf::copyFromAccessor<glm::u8vec4>(asset, acc, outPrim.vertexBytes[slot].data());
						} else {
							fastgltf::copyFromAccessor<glm::u32vec4>(asset, acc, outPrim.vertexBytes[slot].data());
						}
					} else if (slot == 5) {
						if (acc.componentType == fastgltf::ComponentType::Float)
							outPrim.meta.weightFmt = 2;
						else if (acc.componentType == fastgltf::ComponentType::UnsignedShort)
							outPrim.meta.weightFmt = 1;
						else
							outPrim.meta.weightFmt = 0;

						if (acc.componentType == fastgltf::ComponentType::UnsignedShort) {
							fastgltf::copyFromAccessor<glm::u16vec4>(asset, acc, outPrim.vertexBytes[slot].data());
						} else if (acc.componentType == fastgltf::ComponentType::UnsignedByte) {
							fastgltf::copyFromAccessor<glm::u8vec4>(asset, acc, outPrim.vertexBytes[slot].data());
						} else {
							fastgltf::copyFromAccessor<glm::vec4>(asset, acc, outPrim.vertexBytes[slot].data());
						}
					}
				}

				if (own >= 0) {
					const size_t nv = outPrim.vertexBytes[0].size() / sizeof(glm::vec3);
					outPrim.vertexBytes[4].resize(nv * sizeof(glm::u16vec4));
					outPrim.vertexBytes[5].resize(nv * sizeof(glm::u8vec4));
					std::fill_n(reinterpret_cast<glm::u16vec4*>(outPrim.vertexBytes[4].data()), nv, glm::u16vec4(own, 0, 0, 0));
					std::fill_n(reinterpret_cast<glm::u8vec4*>(outPrim.vertexBytes[5].data()), nv, glm::u8vec4(255, 0, 0, 0));
					outPrim.meta.jointFmt = 1;
					outPrim.meta.weightFmt = 0;

					staging.strictAlignedTotalBytes += (outPrim.vertexBytes[4].size() + 255) & ~255;
					staging.strictAlignedTotalBytes += (outPrim.vertexBytes[5].size() + 255) & ~255;

					const ParsedSkeleton& skel = *staging.parsed_skel;
					const glm::mat4& rest = skel.globalTransforms[skel.jointToNodeMap[own]];
					const glm::vec3 lo(outPrim.meta.aabbMinX, outPrim.meta.aabbMinY, outPrim.meta.aabbMinZ);
					const glm::vec3 hi(outPrim.meta.aabbMaxX, outPrim.meta.aabbMaxY, outPrim.meta.aabbMaxZ);
					const glm::vec3 mid(rest * glm::vec4((lo + hi) * 0.5f, 1.0f));
					const glm::vec3 half = (hi - lo) * 0.5f;
					const glm::vec3 ext =
						glm::abs(glm::vec3(rest[0])) * half.x + glm::abs(glm::vec3(rest[1])) * half.y + glm::abs(glm::vec3(rest[2])) * half.z;
					outPrim.meta.setAABB(mid - ext, mid + ext);
				}

				outPrim.meta.targetCount = static_cast<uint32_t>(inPrim.targets.size());
				outPrim.meta.morphBase = mtotal;
				ntargets = std::max(ntargets, outPrim.meta.targetCount);
				outPrim.meta.morphDeltaIdx = 0xFFFFFFFF;
				outPrim.meta.morphFormat = 0;

				if (outPrim.meta.targetCount > 0) {
					size_t vertexCount = 0;

					if (auto posAttr = inPrim.findAttribute("POSITION"); posAttr != inPrim.attributes.end()) {
						vertexCount = asset.accessors[posAttr->accessorIndex].count;
						outPrim.meta.vertexCount = static_cast<uint32_t>(vertexCount);
					}

					if (vertexCount > 0) {
						auto findTargetAttr = [](const auto& targetArray, std::string_view name) -> const fastgltf::Attribute* {
							for (const auto& attr : targetArray) {
								if (attr.name == name)
									return &attr;
							}

							return nullptr;
						};

						if (auto* firstPos = findTargetAttr(inPrim.targets[0], "POSITION")) {
							const auto& acc = asset.accessors[firstPos->accessorIndex];

							if (acc.componentType == fastgltf::ComponentType::Byte || acc.componentType == fastgltf::ComponentType::UnsignedByte) {
								outPrim.meta.morphFormat = 2;
							} else if (acc.componentType == fastgltf::ComponentType::Short ||
									   acc.componentType == fastgltf::ComponentType::UnsignedShort) {
								outPrim.meta.morphFormat = 1;
							}
						}

						size_t bytesPerComponent = (outPrim.meta.morphFormat == 2) ? 1 : ((outPrim.meta.morphFormat == 1) ? 2 : 4);
						size_t targetByteSize = vertexCount * bytesPerComponent * 3;

						outPrim.morphBytes.resize(outPrim.meta.targetCount * targetByteSize * 2, 0);
						uint8_t* writePtr = outPrim.morphBytes.data();

						for (uint32_t t = 0; t < outPrim.meta.targetCount; ++t) {
							const auto& target = inPrim.targets[t];

							if (auto* posTarget = findTargetAttr(target, "POSITION")) {
								const auto& acc = asset.accessors[posTarget->accessorIndex];

								if (outPrim.meta.morphFormat == 2) {
									fastgltf::copyFromAccessor<std::array<int8_t, 3>>(asset, acc, writePtr);
								} else if (outPrim.meta.morphFormat == 1) {
									fastgltf::copyFromAccessor<std::array<int16_t, 3>>(asset, acc, writePtr);
								} else {
									fastgltf::copyFromAccessor<std::array<float, 3>>(asset, acc, writePtr);
								}
							}

							writePtr += targetByteSize;

							if (auto* normTarget = findTargetAttr(target, "NORMAL")) {
								const auto& acc = asset.accessors[normTarget->accessorIndex];

								if (outPrim.meta.morphFormat == 2) {
									fastgltf::copyFromAccessor<std::array<int8_t, 3>>(asset, acc, writePtr);
								} else if (outPrim.meta.morphFormat == 1) {
									fastgltf::copyFromAccessor<std::array<int16_t, 3>>(asset, acc, writePtr);
								} else {
									fastgltf::copyFromAccessor<std::array<float, 3>>(asset, acc, writePtr);
								}
							}

							writePtr += targetByteSize;
						}
					}
				}

				staging.meshes[i].primitives.push_back(std::move(outPrim));
			}

			mtotal += ntargets;
		}

		if (staging.isSkinned) {
			std::vector<glm::mat4> savedRestPose(staging.parsed_skel->nodeCount);
			std::memcpy(savedRestPose.data(), staging.parsed_skel->localTransforms.get(), staging.parsed_skel->nodeCount * sizeof(glm::mat4));

			// staging.bakedClips.resize(std::max<size_t>(10, asset.animations.size())); // TODO fix the magic 10 (from anim too)!!!!!

			staging.parsedPools.resize(asset.animations.size());

			if (!asset.animations.empty()) {
				gm.lstep(mstep::bakebegin);
				gm.linfo(static_cast<uint32_t>(asset.animations.size()), static_cast<uint32_t>(staging.parsed_skel->nodeCount));
				std::atomic<int> pending_clips{static_cast<int>(asset.animations.size())};
				std::vector<bool> allTrueMask(asset.nodes.size(), true);

				struct BakeContext {
					StagingModelData* staging;
					std::vector<bool>* mask;
					std::atomic<int>* pending_clips;
					fastgltf::Asset* asset;
					uint32_t dropID;
					uint64_t shash;
				};

				BakeContext ctx{&staging, &allTrueMask, &pending_clips, &asset, dropID, pcskel(*staging.parsed_skel)};
				BakeContext* pCtx = &ctx;

				if (dropID != 0xFFFFFFFF) {
					ProgressUpdate bakeUpdate;
					bakeUpdate.requestID = dropID;
					bakeUpdate.step = ParseStep::baking;
					strncpy(bakeUpdate.message, "Baking Animations...", sizeof(bakeUpdate.message) - 1);
					g_progress_queue.push(bakeUpdate);
				}

				for (size_t animIdx = 0; animIdx < asset.animations.size(); ++animIdx) {
					uint32_t aIdx = static_cast<uint32_t>(animIdx);

					gjobs.enqueue(
						[pCtx, aIdx]() noexcept {
							ZoneScopedN("bakeclip");
							// ScopedJobGuard guard(*pCtx->pending_clips);

							if (!gjobs.isrun() || (pCtx->dropID != 0xFFFFFFFF && gctokens[pCtx->dropID].load(std::memory_order_relaxed))) {
								pCtx->pending_clips->fetch_sub(1, std::memory_order_release);
								return;
							}

							auto* pArena = new tlarena();
							pArena->init(4 * 1024 * 1024); // magic

							const auto& anim0 = pCtx->asset->animations[aIdx];
							DODRawClip rawClip = extract_raw_clip(*pArena, *pCtx->asset, anim0);
							const ParsedSkeleton& skel = *pCtx->staging->parsed_skel;

							AnimPoolData* baked = new AnimPoolData{};
							baked->name = std::string(rawClip.name);
							baked->skeletonSignature = GenerateSkeletonSignature(*pCtx->staging->parsed_skel);
							baked->duration = rawClip.duration;
							baked->sampleRate = rview::anim::samplerate;
							baked->nodeCount = skel.nodeCount;
							baked->jointCount = skel.jointCount;

							baked->frameCount = static_cast<uint32_t>(baked->duration * baked->sampleRate) + 1;

							if (baked->duration <= 0.0f || baked->frameCount == 0)
								baked->frameCount = 1;

							const uint64_t hash = pcpool(pCtx->shash, rawClip, skel);
							baked->ckey = pckey(hash, baked->sampleRate, 0);

							const auto cached = [baked] {
								pchead head;
								return pcopen(baked->ckey, head) && head.njoints == baked->jointCount && head.nframes == baked->frameCount;
							};

							if (!baked->retainCpuData && cached()) {
								pCtx->staging->parsedPools[aIdx] = std::move(*baked);

								delete baked;
								delete pArena;

								pCtx->pending_clips->fetch_sub(1, std::memory_order_release);
								return;
							}

							baked->finalJointDQs.resize(baked->frameCount * baked->jointCount, DualQuatScale());

							if (baked->retainCpuData) {
								baked->globalTransforms.resize(baked->frameCount * baked->nodeCount, glm::mat4(1.0f));
								baked->localTracks.resize(baked->frameCount * baked->nodeCount);
							}

							auto* restPoseTracks = new std::vector<LocalTRS>(baked->nodeCount);

							for (uint32_t n = 0; n < baked->nodeCount; ++n) {
								glm::mat4 restMat = pCtx->staging->parsed_skel->localTransforms[n];
								LocalTRS trs;
								trs.T = glm::vec3(restMat[3]);
								trs.S = glm::vec3(
									glm::length(glm::vec3(restMat[0])), glm::length(glm::vec3(restMat[1])), glm::length(glm::vec3(restMat[2])));

								glm::mat3 rotMat(trs.S.x > 0.0001f ? glm::vec3(restMat[0]) / trs.S.x : glm::vec3(1, 0, 0),
												 trs.S.y > 0.0001f ? glm::vec3(restMat[1]) / trs.S.y : glm::vec3(0, 1, 0),
												 trs.S.z > 0.0001f ? glm::vec3(restMat[2]) / trs.S.z : glm::vec3(0, 0, 1));
								trs.R = glm::quat_cast(rotMat);
								(*restPoseTracks)[n] = trs;
							}

							uint32_t framesPerBatch = 64;
							uint32_t batchCount = (baked->frameCount + framesPerBatch - 1) / framesPerBatch;
							// std::atomic<int> batchesPending{static_cast<int>(batchCount)};

							struct SubJobCtx {
								AnimPoolData* baked;
								BakeContext* pCtx;
								std::vector<LocalTRS>* restPoseTracks;
								DODRawClip* rawClip;
								std::atomic<int>* batchesPending;
								uint32_t framesPerBatch;
								tlarena* pArena;
								uint64_t hash;
								std::atomic<bool> cut{false};
							};

							auto* pSubCtx = new SubJobCtx{
								baked, pCtx, restPoseTracks, new DODRawClip(rawClip), new std::atomic<int>(batchCount), framesPerBatch, pArena, hash};

							for (uint32_t b = 0; b < batchCount; ++b) {
								gjobs.enqueue(
									[pSubCtx, b, aIdx]() noexcept {
										ZoneScopedN("bakebatch");
										// ScopedJobGuard batchGuard(*pSubCtx->batchesPending);

										if (!gjobs.isrun() || (pSubCtx->pCtx->dropID != 0xFFFFFFFF &&
															   gctokens[pSubCtx->pCtx->dropID].load(std::memory_order_relaxed))) {
											pSubCtx->cut.store(true, std::memory_order_relaxed);
											// return;
										} else {
											// pointer containment unit
											AnimPoolData& bakedref = *pSubCtx->baked;
											const DODRawClip& rawClip = *pSubCtx->rawClip;
											const std::vector<LocalTRS>& restPoseTracks = *pSubCtx->restPoseTracks;
											const ParsedSkeleton& skel = *pSubCtx->pCtx->staging->parsed_skel;
											const auto& mask = *pSubCtx->pCtx->mask;
											const float sampleRate = bakedref.sampleRate;


											std::vector<glm::mat4> localTransforms(bakedref.nodeCount);
											std::vector<glm::mat4> globalTransforms(bakedref.nodeCount);
											std::vector<glm::mat4> finalJointMatrices(bakedref.jointCount);
											std::vector<uint8_t> dirtyNodes(bakedref.nodeCount, 0);
											std::vector<LocalTRS> ltracks(bakedref.nodeCount);

											uint32_t startF = b * pSubCtx->framesPerBatch;
											uint32_t endF = std::min(startF + pSubCtx->framesPerBatch, bakedref.frameCount);

											for (uint32_t f = startF; f < endF; ++f) {

												// TOO COLD TO BE HERE
												// if (pSubCtx->pCtx->dropID != 0xFFFFFFFF &&
												// 	g_cancellation_tokens[pSubCtx->pCtx->dropID].load(std::memory_order_relaxed)) {
												// 	return;
												// }

												float t = static_cast<float>(f) / sampleRate;

												std::memcpy(ltracks.data(), restPoseTracks.data(), bakedref.nodeCount * sizeof(LocalTRS));
												std::memcpy(
													localTransforms.data(), skel.localTransforms.get(), bakedref.nodeCount * sizeof(glm::mat4));
												std::fill(dirtyNodes.begin(), dirtyNodes.end(), 0);

												for (uint32_t c = 0; c < rawClip.channelCount; ++c) {
													const DODRawChannel& chan = rawClip.channels[c];

													if (!mask[chan.targetNode])
														continue;

													int32_t topoIdx = skel.gltfToTopoMap[chan.targetNode];

													if (topoIdx >= 0 && topoIdx < static_cast<int32_t>(bakedref.nodeCount)) {
														LocalTRS& trs = ltracks[topoIdx];

														if (chan.path == AnimPathType::Rotation)
															trs.R = chan.sample_quat(t);
														else if (chan.path == AnimPathType::Scale)
															trs.S = chan.sample_vec3(t);
														else if (chan.path == AnimPathType::Translation)
															trs.T = chan.sample_vec3(t);

														dirtyNodes[topoIdx] = 1;
													}
												}

												for (uint32_t n = 0; n < bakedref.nodeCount; ++n) {
													if (dirtyNodes[n]) {
														const LocalTRS& trs = ltracks[n];
														localTransforms[n] = glm::translate(glm::mat4(1.0f), trs.T) * glm::mat4_cast(trs.R) *
																			 glm::scale(glm::mat4(1.0f), trs.S);
													}
												}

												for (uint32_t i = 0; i < bakedref.nodeCount; ++i) {
													int32_t parent = skel.parentIndices[i];

													if (parent >= 0) {
														globalTransforms[i] = globalTransforms[parent] * localTransforms[i];
													} else {
														globalTransforms[i] = localTransforms[i];
													}
												}

												for (uint32_t j = 0; j < bakedref.jointCount; ++j) {
													uint32_t nodeIdx = skel.jointToNodeMap[j];
													finalJointMatrices[j] = globalTransforms[nodeIdx] * skel.inverseBindMatrices[j];
												}

												uint32_t jointOffset = f * bakedref.jointCount;

												if (bakedref.retainCpuData) {
													uint32_t globalOffset = f * bakedref.nodeCount;
													std::memcpy(
														&bakedref.localTracks[globalOffset], ltracks.data(), bakedref.nodeCount * sizeof(LocalTRS));
													std::memcpy(&bakedref.globalTransforms[globalOffset],
																globalTransforms.data(),
																bakedref.nodeCount * sizeof(glm::mat4));
												}

												for (uint32_t j = 0; j < bakedref.jointCount; ++j) {
													bakedref.finalJointDQs[jointOffset + j] = Mat4ToDualQuatScale(finalJointMatrices[j]);
												}
											}
										}

										if (pSubCtx->batchesPending->fetch_sub(1, std::memory_order_acq_rel) == 1) {

											if (pSubCtx->cut.load(std::memory_order_relaxed) ||
												!pcwrite(*pSubCtx->baked, pSubCtx->hash, 0, *pSubCtx->rawClip, *pSubCtx->pCtx->staging->parsed_skel))
												pSubCtx->baked->ckey = 0;

											if (pSubCtx->baked->ckey != 0 && !pSubCtx->baked->retainCpuData)
												std::vector<DualQuatScale>{}.swap(pSubCtx->baked->finalJointDQs);

											pSubCtx->pCtx->staging->parsedPools[aIdx] = std::move(*pSubCtx->baked);
											pSubCtx->pCtx->pending_clips->fetch_sub(1, std::memory_order_release);

											delete pSubCtx->baked;
											delete pSubCtx->restPoseTracks;
											delete pSubCtx->rawClip;
											delete pSubCtx->batchesPending;
											delete pSubCtx->pArena;
											delete pSubCtx;
										}
									},
									jprio::low);
							}
						},
						jprio::low);
				}

				gjobs.wjobs(pending_clips);
				gm.lstep(mstep::bakeend);
			}

			if (dropID != 0xFFFFFFFF && !gctokens[dropID].load(std::memory_order_acquire)) {
				ProgressUpdate doneUpdate;
				doneUpdate.requestID = dropID;
				doneUpdate.step = ParseStep::done;
				strncpy(doneUpdate.message, "Done", sizeof(doneUpdate.message) - 1);
				g_progress_queue.push(doneUpdate);
			}

			std::memcpy(staging.parsed_skel->localTransforms.get(), savedRestPose.data(), staging.parsed_skel->nodeCount * sizeof(glm::mat4));
			staging.parsed_skel->UpdateGlobalMatrices();

			staging.rig = rparse(jsonChunk, asset, *staging.parsed_skel, mbase);

			if (staging.rig) {
				const ParsedSkeleton& skel = *staging.parsed_skel;

				AnimPoolData pose{};
				pose.name = "pose";
				pose.skeletonSignature = GenerateSkeletonSignature(skel);
				pose.nodeCount = skel.nodeCount;
				pose.jointCount = skel.jointCount;
				pose.frameCount = 1;
				pose.duration = 1.0f;
				pose.pipelineFlags = ANIM_FLAG_CPU_EVAL;
				pose.domain = ExecutionDomain::CPU_EVAL;
				pose.retainCpuData = true;
				pose.baseSkeleton = staging.parsed_skel;
				pose.globalTransforms.resize(skel.nodeCount, glm::mat4(1.0f));
				pose.localTracks.resize(skel.nodeCount);

				for (uint32_t n = 0; n < skel.nodeCount; ++n) {
					const glm::mat4& m = skel.localTransforms[n];
					LocalTRS& trs = pose.localTracks[n];
					trs.T = glm::vec3(m[3]);
					trs.R = rrot(m);
					trs.S = glm::vec3(glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2])));
				}

				staging.parsedPools.insert(staging.parsedPools.begin(), std::move(pose));
			}
		}

		SDL_free(fileData);

		return staging;
	}

	uint32_t cmodel(rdev& mvkobjs, StagingModelData& staging, std::vector<uint32_t>& uploadedTextureBindlessIDs) {
		static std::atomic<uint32_t> taken{0};
		const uint32_t nprims = std::max(1u, std::ranges::fold_left(staging.meshes, 0u, [](uint32_t n, const auto& mesh) {
											 return n + static_cast<uint32_t>(mesh.primitives.size());
										 }));

		if (taken.fetch_add(nprims, std::memory_order_relaxed) + nprims > AssetRegistry::MAXPRIMS) {
			taken.fetch_sub(nprims, std::memory_order_relaxed);
			SDL_LogCritical(SDL_LOG_CATEGORY_APPLICATION,
							"No room for %u more primitives, the limit is %u:\n %s",
							nprims,
							AssetRegistry::MAXPRIMS,
							staging.name.data());
			return 0xFFFFFFFF;
		}

		StagingBelt* activeWorkerBelt = wpop(mvkobjs.alloc);

		VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
		poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		poolInfo.queueFamilyIndex = mvkobjs.transferQidx;
		VkCommandPool transferPool;
		vkCreateCommandPool(mvkobjs.vkdevice.device, &poolInfo, nullptr, &transferPool);

		VkCommandBufferAllocateInfo allocInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
		allocInfo.commandPool = transferPool;
		allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocInfo.commandBufferCount = 1;
		VkCommandBuffer transferCmd;
		vkAllocateCommandBuffers(mvkobjs.vkdevice.device, &allocInfo, &transferCmd);

		VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		VkFence transferFence;
		vkCreateFence(mvkobjs.vkdevice.device, &fenceInfo, nullptr, &transferFence);

		VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		vkBeginCommandBuffer(transferCmd, &beginInfo);

		uctx transferCtx{mvkobjs, activeWorkerBelt, transferCmd, transferFence, mvkobjs.transferQ};

		std::vector<texdata> model_textures;
		std::vector<VkDescriptorImageInfo> imgInfos;
		std::vector<uint32_t> textureBindlessIndices;

		for (size_t i = 0; i < staging.textures.size(); ++i) {
			auto& st = staging.textures[i];
			if (st.pixels.empty())
				continue;

			texdata tex = rview::rvk::tex::utex(transferCtx, st.pixels.data(), st.width, st.height, st.format);
			std::vector<uint8_t>{}.swap(st.pixels);
			if (mvkobjs.transferQidx != mvkobjs.graphicsQidx) {
				staging.imagesToAcquire.push_back(tex.img);
			}

			uint32_t bindlessID = rview::core::globalTextureCounter.fetch_add(1, std::memory_order_relaxed);
			while (bindlessID < 4) {
				bindlessID = rview::core::globalTextureCounter.fetch_add(1, std::memory_order_relaxed);
			}

			uploadedTextureBindlessIDs[i] = bindlessID;

			VkDescriptorImageInfo descInfo{};
			descInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			descInfo.imageView = tex.imgview;
			descInfo.sampler = mvkobjs.samplerz[0];

			imgInfos.push_back(descInfo);
			textureBindlessIndices.push_back(bindlessID);
			model_textures.push_back(tex);
		}

		std::vector<uint32_t> globalMaterialIds;
		globalMaterialIds.reserve(staging.materials.size());

		{
			std::lock_guard<std::mutex> lock(rview::core::global_materials.mtx);
			MaterialData* global_array = static_cast<MaterialData*>(rview::core::global_materials.mapped_data);

			for (auto& sm : staging.materials) {
				uint32_t global_slot = rview::core::global_materials.free_slots.empty() ? 0 : rview::core::global_materials.free_slots.front();

				if (!rview::core::global_materials.free_slots.empty())
					rview::core::global_materials.free_slots.pop();

				// is 0xFFFFFFFF the shader's job or my job?
				sm.data.albedoIdx = (sm.localAlbedoImgIdx != 0xFFFFFFFF) ? uploadedTextureBindlessIDs[sm.localAlbedoImgIdx] : 0xFFFFFFFF;
				sm.data.normalIdx = (sm.localNormalImgIdx != 0xFFFFFFFF) ? uploadedTextureBindlessIDs[sm.localNormalImgIdx] : 0xFFFFFFFF;
				sm.data.ormIdx = (sm.localOrmImgIdx != 0xFFFFFFFF) ? uploadedTextureBindlessIDs[sm.localOrmImgIdx] : 0xFFFFFFFF;
				sm.data.emissiveIdx = (sm.localEmissiveImgIdx != 0xFFFFFFFF) ? uploadedTextureBindlessIDs[sm.localEmissiveImgIdx] : 0xFFFFFFFF;
				sm.data.occlusionIdx = (sm.localOcclusionImgIdx != 0xFFFFFFFF) ? uploadedTextureBindlessIDs[sm.localOcclusionImgIdx] : 0xFFFFFFFF;

				if (sm.isMToon) {
					sm.data.baseColorFactor *= glm::vec4(sm.mtoonShadeColorFactor, 1.0f);
				}

				global_array[global_slot] = sm.data;
				globalMaterialIds.push_back(global_slot);
			}

			vmaFlushAllocation(mvkobjs.alloc, rview::core::global_materials.alloc, 0, VK_WHOLE_SIZE);
		}

		VkDeviceSize vbytes = 0;
		VkDeviceSize ibytes = 0;
		VkDeviceSize mbytes = 0;

		for (const auto& mesh : staging.meshes) {
			for (const auto& prim : mesh.primitives) {
				for (int slot = 0; slot < 6; ++slot)
					vbytes += (prim.vertexBytes[slot].size() + 255) & ~255uz;

				ibytes += (prim.indexBytes.size() + 3) & ~3uz;
				mbytes += (prim.morphBytes.size() + 3) & ~3uz;
			}
		}

		const VkDeviceSize istart = vbytes;
		const VkDeviceSize mstart = (istart + ibytes + 255) & ~255uz;
		const VkDeviceSize tbytes = mstart + mbytes;

		GpuBuffer modelVbo{};

		if (tbytes > 0)
			vkvbo::init(mvkobjs.alloc,
						modelVbo,
						tbytes,
						VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
							(rays::on ? VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR : 0),
						rays::fams);

		std::vector<rpart> parts;
		parts.reserve(nprims);

		std::vector<PrimitiveMetadata> finalPrimitives;
		uint32_t totalPrimitiveCount = 0;
		VkDeviceSize currentBufferOffset = 0;
		VkDeviceSize ioff = 0;
		VkDeviceSize moff = 0;
		uint32_t vblocks = 0;

		std::vector<VkDescriptorBufferInfo> bufferInfos;
		std::vector<uint32_t> bIndices;
		bufferInfos.reserve(staging.meshes.size() * 10 * 6);
		bIndices.reserve(staging.meshes.size() * 10 * 6);

		const auto tslot = [&](VkDeviceSize start, VkDeviceSize size) {
			if (size == 0)
				return 0xFFFFFFFF;

			const uint32_t bIdx = rview::core::globalBufferCounter.fetch_add(1, std::memory_order_relaxed);
			bufferInfos.push_back({modelVbo.buffer, start, size});
			bIndices.push_back(bIdx);
			return bIdx;
		};

		const auto ublock = [&](std::vector<uint8_t>& src, VkDeviceSize start, VkDeviceSize& off) {
			const uint32_t at = static_cast<uint32_t>(off);

			if (!src.empty()) {
				transferCtx.ubytes(modelVbo.buffer, start + off, src.data(), src.size());
				off += (src.size() + 3) & ~3uz;
				std::vector<uint8_t>{}.swap(src);
			}

			return at;
		};

		const uint32_t idxIdx = tslot(istart, ibytes);
		const uint32_t morIdx = tslot(mstart, mbytes);

		for (auto& mesh : staging.meshes) {
			for (auto& prim : mesh.primitives) {
				totalPrimitiveCount++;

				uint32_t localMatIdx = prim.meta.materialID;
				prim.meta.materialID = (localMatIdx != 0xFFFFFFFF && localMatIdx < globalMaterialIds.size())
										   ? globalMaterialIds[localMatIdx]
										   : (globalMaterialIds.empty() ? 0 : globalMaterialIds[0]);

				const uint32_t vstart = static_cast<uint32_t>(currentBufferOffset);
				prim.meta.vertexCount = static_cast<uint32_t>(prim.vertexBytes[0].size() / (3 * sizeof(float)));
				prim.meta.vfirst = vblocks * SKINBLOCK;
				vblocks += (prim.meta.vertexCount + SKINBLOCK - 1) / SKINBLOCK;

				for (int slot = 0; slot < 6; ++slot) {
					if (prim.vertexBytes[slot].empty())
						continue;

					size_t byteSize = prim.vertexBytes[slot].size();
					size_t alignedSize = (byteSize + 255) & ~255;

					transferCtx.ubytes(modelVbo.buffer, currentBufferOffset, prim.vertexBytes[slot].data(), byteSize);
					std::vector<uint8_t>{}.swap(prim.vertexBytes[slot]);
					uint32_t bIdx = rview::core::globalBufferCounter.fetch_add(1, std::memory_order_relaxed);

					bufferInfos.push_back({modelVbo.buffer, currentBufferOffset, byteSize});
					bIndices.push_back(bIdx);

					if (slot == 0)
						prim.meta.posIdx = bIdx;
					else if (slot == 1)
						prim.meta.norIdx = bIdx;
					else if (slot == 2)
						prim.meta.tanIdx = bIdx;
					else if (slot == 3)
						prim.meta.texIdx = bIdx;
					else if (slot == 4)
						prim.meta.joiIdx = bIdx;
					else if (slot == 5)
						prim.meta.weiIdx = bIdx;

					currentBufferOffset += alignedSize;
				}

				prim.meta.idxIdx = idxIdx;
				prim.meta.morIdx = morIdx;
				prim.meta.indexByteOffset = ublock(prim.indexBytes, istart, ioff);
				prim.meta.morphDeltaIdx = prim.morphBytes.empty() ? 0xFFFFFFFF : ublock(prim.morphBytes, mstart, moff);

				finalPrimitives.push_back(prim.meta);
				parts.push_back(rpart(vstart,
									  static_cast<uint32_t>(istart + prim.meta.indexByteOffset),
									  prim.meta.indexCount,
									  prim.meta.vertexCount,
									  prim.meta.indexType,
									  staging.materials.empty()
										  ? ALPHASOLID
										  : staging.materials[localMatIdx < staging.materials.size() ? localMatIdx : 0].data.alphaMode));
			}
		}

		if (tbytes > 0)
			staging.buffersToAcquire.push_back(modelVbo.buffer);

		std::vector<VkDescriptorBufferInfo> animBufferInfos;
		std::vector<uint32_t> animBindlessIndices;

		for (auto& pool : staging.parsedPools) {
			if (pool.ckey == 0 && pool.frameCount > 0 && (pool.pipelineFlags & model_manager::ANIM_FLAG_GPU_BAKED) != 0) {
				size_t byteSize = sizeof(DualQuatScale) * pool.frameCount * pool.jointCount;
				size_t alignedSize = (byteSize + 255) & ~255;

				vkvbo::init(
					mvkobjs.alloc, pool.bakedAnimVBO, alignedSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, rays::fams);

				if (!pool.finalJointDQs.empty())
					transferCtx.ubytes(pool.bakedAnimVBO.buffer, 0, pool.finalJointDQs.data(), byteSize);
				staging.buffersToAcquire.push_back(pool.bakedAnimVBO.buffer);

				pool.bakedBindlessID = rview::core::globalBufferCounter.fetch_add(1, std::memory_order_relaxed);
				animBufferInfos.push_back({pool.bakedAnimVBO.buffer, 0, byteSize});
				animBindlessIndices.push_back(pool.bakedBindlessID);

				if (!pool.retainCpuData)
					std::vector<DualQuatScale>{}.swap(pool.finalJointDQs);
			}
		}

		if (mvkobjs.transferQidx != mvkobjs.graphicsQidx && !staging.buffersToAcquire.empty()) {
			std::vector<VkBufferMemoryBarrier2> bufferReleases(staging.buffersToAcquire.size());
			for (size_t i = 0; i < staging.buffersToAcquire.size(); ++i) {
				bufferReleases[i].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;

				bufferReleases[i].srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
				bufferReleases[i].srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
				bufferReleases[i].dstStageMask = VK_PIPELINE_STAGE_2_NONE;
				bufferReleases[i].dstAccessMask = 0;
				bufferReleases[i].srcQueueFamilyIndex = rays::on ? VK_QUEUE_FAMILY_IGNORED : mvkobjs.transferQidx;
				bufferReleases[i].dstQueueFamilyIndex = rays::on ? VK_QUEUE_FAMILY_IGNORED : mvkobjs.graphicsQidx;
				bufferReleases[i].buffer = staging.buffersToAcquire[i];
				bufferReleases[i].offset = 0;
				bufferReleases[i].size = VK_WHOLE_SIZE;
			}

			VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
			dep.bufferMemoryBarrierCount = static_cast<uint32_t>(bufferReleases.size());
			dep.pBufferMemoryBarriers = bufferReleases.data();
			vkCmdPipelineBarrier2(transferCtx.cmd, &dep);
		} else if (!staging.buffersToAcquire.empty()) {
			VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
			b.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			b.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			b.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;

			VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
			dep.memoryBarrierCount = 1;
			dep.pMemoryBarriers = &b;
			vkCmdPipelineBarrier2(transferCtx.cmd, &dep);
		}

		transferCtx.flush_and_reset();

		vkDestroyFence(mvkobjs.vkdevice.device, transferFence, nullptr);
		vkFreeCommandBuffers(mvkobjs.vkdevice.device, transferPool, 1, &transferCmd);
		vkDestroyCommandPool(mvkobjs.vkdevice.device, transferPool, nullptr);

		wpush(activeWorkerBelt);

		if (!imgInfos.empty()) {
			std::vector<VkWriteDescriptorSet> writes(imgInfos.size());
			for (size_t i = 0; i < imgInfos.size(); ++i) {
				writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[i].dstSet = rview::core::globalBindlessSet;
				writes[i].dstBinding = 0;
				writes[i].dstArrayElement = textureBindlessIndices[i];
				writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
				writes[i].descriptorCount = 1;
				writes[i].pImageInfo = &imgInfos[i];
			}
			vkUpdateDescriptorSets(mvkobjs.vkdevice.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
		}

		if (!bufferInfos.empty()) {
			std::vector<VkWriteDescriptorSet> writes(bufferInfos.size());
			for (size_t i = 0; i < bufferInfos.size(); ++i) {
				writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[i].dstSet = rview::core::globalBindlessSet;
				writes[i].dstBinding = 5;
				writes[i].dstArrayElement = bIndices[i];
				writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				writes[i].descriptorCount = 1;
				writes[i].pBufferInfo = &bufferInfos[i];
			}
			vkUpdateDescriptorSets(mvkobjs.vkdevice.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
		}

		if (!animBufferInfos.empty()) {
			std::vector<VkWriteDescriptorSet> writes(animBufferInfos.size());
			for (size_t i = 0; i < animBufferInfos.size(); ++i) {
				writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[i].dstSet = rview::core::globalBindlessSet;
				writes[i].dstBinding = 19;
				writes[i].dstArrayElement = animBindlessIndices[i];
				writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				writes[i].descriptorCount = 1;
				writes[i].pBufferInfo = &animBufferInfos[i];
			}
			vkUpdateDescriptorSets(mvkobjs.vkdevice.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
		}

		glm::vec3 modelMin(std::numeric_limits<float>::max());
		glm::vec3 modelMax(std::numeric_limits<float>::lowest());

		for (const auto& meta : finalPrimitives) {
			glm::vec3 primMin(meta.aabbMinX, meta.aabbMinY, meta.aabbMinZ);
			glm::vec3 primMax(meta.aabbMaxX, meta.aabbMaxY, meta.aabbMaxZ);
			modelMin = glm::min(modelMin, primMin);
			modelMax = glm::max(modelMax, primMax);
		}

		if (totalPrimitiveCount == 0) {
			modelMin = glm::vec3(0.0f);
			modelMax = glm::vec3(0.0f);
		}

		ModelMetadata newModel{};
		newModel.primitiveCount = totalPrimitiveCount;
		newModel.setAABB(modelMin, modelMax);

		uint32_t assignedModelID = 0;
		{
			std::lock_guard<std::mutex> lock(g_assets.registryMutex);
			assignedModelID = static_cast<uint32_t>(g_assets.models.size());
			newModel.firstPrimitiveIndex = static_cast<uint32_t>(g_assets.primitives.size());
			g_assets.primitives.append_range(finalPrimitives);
			g_assets.models.push_back(newModel);
		}

		std::vector<uint32_t> committedHandles;
		committedHandles.reserve(staging.parsedPools.size());

		for (auto& pool : staging.parsedPools) {
			if (pool.frameCount > 0) {
				GpuBuffer orphanedVBO = pool.bakedAnimVBO;
				uint32_t orphanedID = pool.bakedBindlessID;

				uint32_t handle = g_animPoolRegistry.RegisterPool(std::move(pool));

				if (handle == model_manager::FALLBACK_POOL_HANDLE) {
					if (orphanedVBO.buffer != VK_NULL_HANDLE) {
						g_orphanedAnimBuffers.push({orphanedVBO, orphanedID});
					}
				} else {
					committedHandles.push_back(handle);
				}
			}
		}

		{
			std::lock_guard<std::mutex> resLock(g_modelResourceMtx);
			g_modelVBOs[assignedModelID] = modelVbo;

			CPUModelAsset cpuAsset;
			cpuAsset.isSkinned = staging.isSkinned;
			cpuAsset.rig = std::move(staging.rig);
			cpuAsset.geometryVBO = modelVbo;
			cpuAsset.defaultClips = std::move(committedHandles);
			cpuAsset.textures = std::move(model_textures);
			cpuAsset.materialIDs = globalMaterialIds;
			cpuAsset.parts = std::move(parts);

			g_cpuModels[assignedModelID] = std::move(cpuAsset);
			g_model_filepaths[assignedModelID] = staging.name;
		}

		g_assets.requiresUpload.store(true, std::memory_order_release);

		return assignedModelID;
	}

	void ujoints(VmaAllocator alloc, uint32_t read_frame) {
		if (g_joint_final_matrices.empty() || g_joint_final_matrices[read_frame].empty())
			return;

		uint32_t high_watermark = g_animPoolRegistry.jointAlloc.get_high_watermark();

		if (high_watermark <= MAX_SAFE_JOINTS)
			return;

		uint32_t active_dynamic_joints = high_watermark - MAX_SAFE_JOINTS;
		size_t upload_bytes = active_dynamic_joints * sizeof(DualQuatScale);
		size_t safeBlockOffsetBytes = MAX_SAFE_JOINTS * sizeof(DualQuatScale);

		uint32_t gpu_frame_idx = rview::core::currentFrame;

		if (safeBlockOffsetBytes + upload_bytes > g_gpu_joint_buffers[gpu_frame_idx].size) {
			std::cerr << "CRITICAL: Joint Mega-Buffer overflowed GPU capacity!\n";
			return;
		}

		uint8_t* destPtr = static_cast<uint8_t*>(g_gpu_joint_buffers[gpu_frame_idx].mapped) + safeBlockOffsetBytes;

		std::memcpy(destPtr, g_joint_final_matrices[read_frame].data(), upload_bytes);

		vmaFlushAllocation(alloc, g_gpu_joint_buffers[gpu_frame_idx].alloc, safeBlockOffsetBytes, upload_bytes);
	}


	void ijoints(rdev& mvkobjs) {
		g_gpu_joint_buffers.resize(rview::core::MAX_FRAMES_IN_FLIGHT);

		size_t bufferSize = rview::anim::maxjoints * sizeof(DualQuatScale);

		std::vector<DualQuatScale> safeBlock(MAX_SAFE_JOINTS);

		for (uint32_t i = 0; i < MAX_SAFE_JOINTS; ++i) {
			safeBlock[i].real = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			safeBlock[i].dual = glm::quat(0.0f, 0.0f, 0.0f, 0.0f);
			safeBlock[i].scale = glm::vec4(1.0f, 1.0f, 1.0f, 0.0f);
		}

		size_t safeBlockBytes = MAX_SAFE_JOINTS * sizeof(DualQuatScale);

		for (uint32_t i = 0; i < rview::core::MAX_FRAMES_IN_FLIGHT; ++i) {
			if (!vkvbo::minit(mvkobjs.alloc, g_gpu_joint_buffers[i], bufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
				std::cerr << "Fatal: Failed to allocate GPU joint buffer!\n";
				return;
			}

			std::memcpy(g_gpu_joint_buffers[i].mapped, safeBlock.data(), safeBlockBytes);
			vmaFlushAllocation(mvkobjs.alloc, g_gpu_joint_buffers[i].alloc, 0, safeBlockBytes);

			VkDescriptorBufferInfo ssboInfo{g_gpu_joint_buffers[i].buffer, 0, VK_WHOLE_SIZE};
			VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
			write.dstSet = rview::core::globalBindlessSet;
			write.dstBinding = 2;
			write.dstArrayElement = i;
			write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			write.descriptorCount = 1;
			write.pBufferInfo = &ssboInfo;

			vkUpdateDescriptorSets(mvkobjs.vkdevice.device, 1, &write, 0, nullptr);
		}
	}
}