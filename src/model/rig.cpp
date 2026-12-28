#include <model_manager.hpp>
#include <anim/rig.hpp>
#include <simdjson.h>
#include <algorithm>
#include <unordered_map>
#include <utility>

namespace model_manager {

	// VRM afaik

	static constexpr std::array<std::string_view, NHBONES> HNAMES{"hips",		   "spine",			"chest",		 "upperChest",	  "neck",
																  "head",		   "jaw",			"leftEye",		 "rightEye",	  "leftShoulder",
																  "leftUpperArm",  "leftLowerArm",	"leftHand",		 "rightShoulder", "rightUpperArm",
																  "rightLowerArm", "rightHand",		"leftUpperLeg",	 "leftLowerLeg",  "leftFoot",
																  "leftToes",	   "rightUpperLeg", "rightLowerLeg", "rightFoot",	  "rightToes"};
	static_assert(HNAMES.back() == "rightToes");

	static constexpr std::array<std::pair<std::string_view, std::string_view>, 14> PNAMES{{
		{"a", "aa"},
		{"i", "ih"},
		{"u", "ou"},
		{"e", "ee"},
		{"o", "oh"},
		{"blink_l", "blinkLeft"},
		{"blink_r", "blinkRight"},
		{"joy", "happy"},
		{"sorrow", "sad"},
		{"fun", "relaxed"},
		{"lookup", "lookUp"},
		{"lookdown", "lookDown"},
		{"lookleft", "lookLeft"},
		{"lookright", "lookRight"},
	}};

	static constexpr char low(char c) {
		return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
	}

	static bool same(std::string_view a, std::string_view b) {
		return std::ranges::equal(a, b, {}, low, low);
	}

	std::unique_ptr<vrig> rparse(std::string_view json, const fastgltf::Asset& asset, const ParsedSkeleton& skel, std::span<const uint32_t> mbase) {
		namespace dom = simdjson::dom;

		dom::parser parser;
		dom::element doc;

		if (parser.parse(json.data(), json.size()).get(doc))
			return nullptr;

		const auto v1 = doc["extensions"]["VRMC_vrm"];
		const auto v0 = doc["extensions"]["VRM"];
		dom::object bones1;
		dom::array bones0;
		const bool back = v1["humanoid"]["humanBones"].get(bones1) != simdjson::SUCCESS;

		if (back && v0["humanoid"]["humanBones"].get(bones0))
			return nullptr;

		auto rig = std::make_unique<vrig>();
		rig->node.fill(-1);
		rig->rest.fill(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
		rig->up.fill(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
		rig->back = back;

		const auto bone = [&](std::string_view name, dom::element e) {
			const auto h = std::ranges::find(HNAMES, name);
			uint64_t n = 0;

			if (h == HNAMES.end() || e["node"].get(n) || n >= asset.nodes.size())
				return;

			const int32_t at = skel.gltfToTopoMap[n];

			if (at < 0)
				return;

			const auto i = static_cast<size_t>(h - HNAMES.begin());
			const int32_t parent = skel.parentIndices[at];
			rig->node[i] = at;
			rig->rest[i] = rrot(skel.localTransforms[at]);

			if (parent >= 0)
				rig->up[i] = rrot(skel.globalTransforms[parent]);
		};

		if (back) {
			for (dom::element e : bones0) {
				std::string_view name;

				if (!e["bone"].get(name))
					bone(name, e);
			}
		} else {
			for (const auto [name, e] : bones1)
				bone(name, e);
		}

		std::vector<uint32_t> nt(mbase.size());

		for (size_t m = 0; m < nt.size(); ++m) {
			for (const auto& p : asset.meshes[m].primitives) {
				if (p.type == fastgltf::PrimitiveType::Triangles)
					nt[m] = std::max(nt[m], static_cast<uint32_t>(p.targets.size()));
			}
		}

		const auto expr = [&](std::string_view name, dom::element e, const char* key, double full, auto&& mesh) {
			const auto first = static_cast<uint32_t>(rig->bind.size());
			dom::array binds;
			bool bin = false;

			if (e["isBinary"].get(bin))
				bin = false;

			if (!e[key].get(binds)) {
				for (dom::element b : binds) {
					uint64_t m = 0;
					uint64_t t = 0;
					double w = full;

					if (!mesh(b, m) || m >= nt.size() || b["index"].get(t) || t >= nt[m])
						continue;

					if (b["weight"].get(w))
						w = full;

					rig->bind.push_back({mbase[m] + static_cast<uint32_t>(t), static_cast<float>(w / full)});
				}
			}

			rig->ctl.push_back({std::string(name), first, static_cast<uint32_t>(rig->bind.size()) - first, bin});
		};

		if (back) {
			dom::array groups;

			if (!v0["blendShapeMaster"]["blendShapeGroups"].get(groups)) {
				for (dom::element g : groups) {
					std::string_view preset;
					std::string_view name;

					if (g["presetName"].get(preset) || preset.empty() || same(preset, "unknown")) {
						if (g["name"].get(name))
							name = {};
					} else {
						const auto p = std::ranges::find_if(PNAMES, [&](const auto& n) { return same(n.first, preset); });
						name = p == PNAMES.end() ? preset : p->second;
					}

					expr(name, g, "binds", 100.0, [](dom::element b, uint64_t& m) { return !b["mesh"].get(m); });
				}
			}
		} else {
			const auto nmesh = [&asset](dom::element b, uint64_t& m) {
				uint64_t n = 0;

				if (b["node"].get(n) || n >= asset.nodes.size() || !asset.nodes[n].meshIndex.has_value())
					return false;

				m = asset.nodes[n].meshIndex.value();
				return true;
			};

			for (const char* set : {"preset", "custom"}) {
				dom::object names;

				if (!v1["expressions"][set].get(names)) {
					for (const auto [name, e] : names)
						expr(name, e, "morphTargetBinds", 1.0, nmesh);
				}
			}
		}

		rig->nexpr = static_cast<uint32_t>(rig->ctl.size());

		dom::array meshes;

		if (doc["meshes"].get(meshes))
			return rig;

		std::unordered_map<std::string_view, uint32_t> seen;
		std::vector<std::pair<uint32_t, uint32_t>> found;
		size_t m = 0;

		for (dom::element e : meshes) {
			if (m >= nt.size())
				break;

			dom::array names;

			if (!e["extras"]["targetNames"].get(names) || !e["primitives"].at(0)["extras"]["targetNames"].get(names)) {
				uint32_t t = 0;

				for (dom::element s : names) {
					if (t >= nt[m])
						break;

					std::string_view name;

					if (!s.get(name)) {
						const auto [it, fresh] = seen.try_emplace(name, static_cast<uint32_t>(rig->ctl.size()));

						if (fresh)
							rig->ctl.push_back({std::string(name), 0, 0, false});

						++rig->ctl[it->second].n;
						found.emplace_back(it->second, mbase[m] + t);
					}

					++t;
				}
			}

			++m;
		}

		auto at = static_cast<uint32_t>(rig->bind.size());

		for (size_t c = rig->nexpr; c < rig->ctl.size(); ++c) {
			rig->ctl[c].first = at;
			at += std::exchange(rig->ctl[c].n, 0u);
		}

		rig->bind.resize(at);

		for (const auto [c, slot] : found) {
			mctl& k = rig->ctl[c];
			rig->bind[k.first + k.n++] = {slot, 1.0f};
		}

		return rig;
	}

	int32_t rfind(const vrig& rig, std::string_view name) {
		const auto it = std::ranges::find_if(rig.ctl, [&](const mctl& c) { return same(c.name, name); });
		return it == rig.ctl.end() ? -1 : static_cast<int32_t>(it - rig.ctl.begin());
	}

	void rset(uint32_t pool, uint32_t node, const glm::quat& q) {
		AnimPoolData* p = g_animPoolRegistry.GetPoolMutable(pool);

		if (p && node < p->localTracks.size())
			p->localTracks[node].R = q;
	}

	std::span<float> rweights(Entity e) {
		if (!g_registry.is_valid(e))
			return {};

		const uint32_t d = g_registry.get_dense_index(e);
		const uint32_t n = g_registry.morph_weight_counts[d];

		if (n == 0)
			return {};

		return {g_registry.flat_morph_weights.data() + g_registry.morph_weight_offsets[d], n};
	}

	void rfk(uint32_t pool, uint32_t frame) {
		AnimPoolData* p = g_animPoolRegistry.GetPoolMutable(pool);

		if (p && p->globalJointOffset != 0xFFFFFFFF && p->localTracks.size() >= p->nodeCount)
			EvaluateFK_And_CompressDQS(p, p->localTracks.data(), frame);
	}
}
