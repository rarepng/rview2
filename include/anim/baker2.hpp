#pragma once
#include <anim/flatskelly.hpp>
#include <fastgltf/core.hpp>
#include <fastgltf/types.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cmath>
#include <queue>
#include <memory>
#include <utility>
#include <vector>

namespace AssetBaker {

	inline void ParseNodeTransform(const fastgltf::Node& node, glm::mat4& outMat) {
		std::visit(fastgltf::visitor{[&](const fastgltf::TRS& trs) {
										 glm::vec3 T = glm::make_vec3(trs.translation.data());
										 glm::quat R = glm::make_quat(trs.rotation.data());
										 glm::vec3 S = glm::make_vec3(trs.scale.data());
										 outMat = glm::translate(glm::mat4(1.0f), T) * glm::mat4_cast(R) * glm::scale(glm::mat4(1.0f), S);
									 },
									 [&](const auto& matrix) { memcpy(glm::value_ptr(outMat), matrix.data(), sizeof(glm::mat4)); }},
				   node.transform);
	}

	inline void BakeSkeleton(const fastgltf::Asset& asset, ParsedSkeleton& skel, size_t skinIndex = 0) {
		if (asset.nodes.empty())
			return;

		uint32_t gltfNodeCount = static_cast<uint32_t>(asset.nodes.size());
		uint32_t jointCount = 0;

		if (asset.skins.size() > skinIndex) {
			jointCount = static_cast<uint32_t>(asset.skins[skinIndex].joints.size());
		}

		skel.allocate(gltfNodeCount, jointCount, gltfNodeCount);

		auto gltfToTopo = std::make_unique<int32_t[]>(gltfNodeCount);
		auto isChild = std::make_unique<bool[]>(gltfNodeCount);

		for (uint32_t i = 0; i < gltfNodeCount; ++i) {
			gltfToTopo[i] = -1;
			isChild[i] = false;
		}

		for (const auto& node : asset.nodes) {
			for (auto child : node.children)
				isChild[child] = true;
		}

		std::queue<size_t> q;

		for (size_t i = 0; i < gltfNodeCount; ++i) {
			if (!isChild[i])
				q.push(i);
		}

		uint32_t topoIdx = 0;

		while (!q.empty()) {
			size_t nodeIdx = q.front();
			q.pop();

			gltfToTopo[nodeIdx] = topoIdx;
			skel.gltfToTopoMap[nodeIdx] = topoIdx;

			glm::mat4 localMat(1.0f);
			ParseNodeTransform(asset.nodes[nodeIdx], localMat);
			skel.localTransforms[topoIdx] = localMat;

			for (auto childIdx : asset.nodes[nodeIdx].children) {
				q.push(childIdx);
			}

			topoIdx++;
		}

		skel.nodeCount = topoIdx;

		for (size_t i = 0; i < gltfNodeCount; ++i) {
			int32_t parentTopo = gltfToTopo[i];

			if (parentTopo >= 0) {
				for (auto childIdx : asset.nodes[i].children) {
					int32_t childTopo = gltfToTopo[childIdx];

					if (childTopo >= 0)
						skel.parentIndices[childTopo] = parentTopo;
				}
			}
		}

		if (jointCount > 0) {
			const auto& skin = asset.skins[skinIndex];

			for (size_t j = 0; j < jointCount; ++j) {
				size_t gltfNodeIdx = skin.joints[j];
				skel.jointToNodeMap[j] = gltfToTopo[gltfNodeIdx];
			}

			if (skin.inverseBindMatrices.has_value()) {
				const auto& acc = asset.accessors[skin.inverseBindMatrices.value()];

				auto tempMat = std::make_unique<glm::mat4[]>(acc.count);
				fastgltf::copyFromAccessor<glm::mat4>(asset, acc, tempMat.get());

				size_t copyCount = std::min(static_cast<size_t>(acc.count), static_cast<size_t>(jointCount));
				std::memcpy(skel.inverseBindMatrices.get(), tempMat.get(), copyCount * sizeof(glm::mat4));
			}
		}

		skel.UpdateGlobalMatrices();
	}

	struct smap {
		std::vector<std::vector<uint32_t>> num;
		std::vector<uint8_t> moved;
		std::vector<int32_t> skin;
		std::vector<int32_t> own;
	};

	inline smap mskins(const fastgltf::Asset& asset, ParsedSkeleton& skel) {
		smap out;
		out.num.resize(asset.skins.size());
		out.moved.resize(asset.skins.size());
		out.skin.assign(asset.meshes.size(), -1);
		out.own.assign(asset.meshes.size(), -1);

		if (asset.nodes.empty() || asset.skins.empty())
			return out;

		std::vector<uint32_t> node;
		std::vector<glm::mat4> inv;
		std::vector<int32_t> prev;
		std::vector<int32_t> last(asset.nodes.size(), -1);

		const auto add = [&](uint32_t n, const glm::mat4& m) {
			const auto j = static_cast<int32_t>(node.size());
			prev.push_back(std::exchange(last[n], j));
			node.push_back(n);
			inv.push_back(m);
			return j;
		};

		const auto find = [&](uint32_t n, const glm::mat4& m) {
			const auto same = [](float a, float b) { return std::abs(a - b) <= 1e-5f; };
			int32_t j = last[n];

			while (j >= 0 && !std::equal(glm::value_ptr(m), glm::value_ptr(m) + 16, glm::value_ptr(inv[j]), same))
				j = prev[j];

			return j;
		};

		for (uint32_t j = 0; j < skel.jointCount; ++j)
			out.num[0].push_back(static_cast<uint32_t>(add(skel.jointToNodeMap[j], skel.inverseBindMatrices[j])));

		for (size_t s = 1; s < asset.skins.size(); ++s) {
			const auto& skin = asset.skins[s];
			const auto* acc = skin.inverseBindMatrices.has_value() ? &asset.accessors[skin.inverseBindMatrices.value()] : nullptr;
			std::vector<glm::mat4> bind(std::max<size_t>(skin.joints.size(), acc ? acc->count : 0), glm::mat4(1.0f));

			if (acc)
				fastgltf::copyFromAccessor<glm::mat4>(asset, *acc, bind.data());

			for (size_t j = 0; j < skin.joints.size(); ++j) {
				const auto n = static_cast<uint32_t>(skel.gltfToTopoMap[skin.joints[j]]);
				const int32_t have = find(n, bind[j]);
				const auto to = static_cast<uint32_t>(have >= 0 ? have : add(n, bind[j]));
				out.num[s].push_back(to);
				out.moved[s] |= to != j;
			}
		}

		for (size_t n = 0; n < asset.nodes.size(); ++n) {
			const auto& nd = asset.nodes[n];

			if (!nd.meshIndex.has_value())
				continue;

			const size_t m = nd.meshIndex.value();

			if (m >= asset.meshes.size() || out.skin[m] >= 0 || out.own[m] >= 0)
				continue;

			if (nd.skinIndex.has_value() && nd.skinIndex.value() < asset.skins.size())
				out.skin[m] = static_cast<int32_t>(nd.skinIndex.value());
			else
				out.own[m] = add(static_cast<uint32_t>(skel.gltfToTopoMap[n]), glm::mat4(1.0f));
		}

		if (node.size() == skel.jointCount)
			return out;

		skel.jointCount = static_cast<uint32_t>(node.size());
		skel.jointToNodeMap = std::make_unique<uint32_t[]>(node.size());
		skel.inverseBindMatrices = std::make_unique<glm::mat4[]>(node.size());
		skel.finalJointMatrices = std::make_unique<glm::mat4[]>(node.size());
		std::ranges::copy(node, skel.jointToNodeMap.get());
		std::ranges::copy(inv, skel.inverseBindMatrices.get());
		skel.UpdateGlobalMatrices();

		return out;
	}
}