#include <client/face/drive.hpp>
#include <client/face/track.hpp>
#include <model_manager.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <string_view>
#include <utility>
#include <vector>

namespace face {
	namespace {
		using model_manager::hbone;
		using model_manager::rturn;

		constexpr float DEG = std::numbers::pi_v<float> / 180.0f;

		struct frange {
			std::string_view name;
			float lo;
			float hi;
		};

		constexpr std::array fits{frange{"eyeBlink", 0.2f, 0.6f},
								  frange{"jawOpen", 0.02f, 0.6f},
								  frange{"mouthPucker", 0.2f, 0.9f},
								  frange{"mouthFunnel", 0.2f, 0.9f},
								  frange{"mouthStretch", 0.1f, 0.8f},
								  frange{"mouthSmile", 0.1f, 0.8f}};

		struct sname {
			size_t i{0};

			consteval sname(const char* n) {
				while (names[i] != n)
					++i;
			}
		};

		struct fname : sname {
			float lo;
			float k;

			consteval fname(const char* n) : sname(n) {
				size_t f = 0;

				while (!names[i].starts_with(fits[f].name))
					++f;

				lo = fits[f].lo;
				k = 1.0f / (fits[f].hi - fits[f].lo);
			}
		};

		constexpr auto flip = [] {
			constexpr auto n = std::ranges::count_if(names, [](std::string_view s) { return s.ends_with("Left"); });
			std::array<std::pair<uint8_t, uint8_t>, n> t{};
			auto to = t.begin();

			for (size_t i = 0; i < names.size(); ++i) {
				if (!names[i].ends_with("Left"))
					continue;

				const std::string_view stem = names[i].substr(0, names[i].size() - 4);
				size_t j = 0;

				while (!names[j].starts_with(stem) || names[j].substr(stem.size()) != "Right")
					++j;

				*to++ = {i, j};
			}

			return t;
		}();

		struct pose {
			std::array<float, NSHAPES> shape{};
			glm::quat rot{1.0f, glm::vec3(0.0f)};
			glm::vec3 pos{0.0f};
		};

		struct cindex {
			std::array<uint32_t, NSHAPES> shape;
			uint32_t blink;
			uint32_t blinkl;
			uint32_t blinkr;
			uint32_t aa;
			uint32_t ih;
			uint32_t oh;
			uint32_t ou;
			uint32_t lookl;
			uint32_t lookr;
			uint32_t looku;
			uint32_t lookd;
			bool arkit;
		};

		struct dstate {
			std::array<std::byte, sizeof(model_manager::rinst)> seen;
			std::vector<float> w;
			cindex c;
			pose cur;
			pose goal;
			float left;
			float hold;
			uint64_t t;
		};

		dstate gd{};

		template <char A> glm::quat turn(float deg) {
			const float h = 0.5f * DEG * deg;
			glm::vec3 v(0.0f);
			v[A - 'x'] = std::sin(h);
			return glm::quat(std::cos(h), v);
		}

		bool has(const model_manager::vrig& rig, hbone b) {
			return rig.node[static_cast<size_t>(b)] >= 0;
		}

		void nrig(const model_manager::rinst& r) {
			using enum model_manager::hbone;

			const model_manager::vrig& rig = *r.rig;
			const auto none = static_cast<uint32_t>(rig.ctl.size());
			const auto find = [&](std::string_view n) {
				const int32_t i = model_manager::rfind(rig, n);
				return i < 0 ? none : static_cast<uint32_t>(i);
			};

			cindex& c = gd.c;
			std::ranges::transform(names, c.shape.begin(), find);
			c.arkit = NSHAPES - std::ranges::count(c.shape, none) >= 40;

			const bool eyes = has(rig, leftEye) || has(rig, rightEye);
			const auto vrm = [&](std::string_view n) { return c.arkit ? none : find(n); };
			const auto look = [&](std::string_view n) { return eyes ? none : find(n); };

			c.blinkl = c.arkit ? c.shape[sname("eyeBlinkLeft").i] : find("blinkLeft");
			c.blinkr = c.arkit ? c.shape[sname("eyeBlinkRight").i] : find("blinkRight");
			c.blink = c.blinkl == none && c.blinkr == none ? vrm("blink") : none;
			c.aa = vrm("aa");
			c.ih = vrm("ih");
			c.oh = vrm("oh");
			c.ou = vrm("ou");
			c.lookl = look("lookLeft");
			c.lookr = look("lookRight");
			c.looku = look("lookUp");
			c.lookd = look("lookDown");

			rturn(r, leftUpperArm, turn<'z'>(-70.0f));
			rturn(r, rightUpperArm, turn<'z'>(70.0f));

			gd.w.assign(none + 1, 0.0f);
			std::memcpy(gd.seen.data(), &r, sizeof r);
		}
	}

	void drive(const model_manager::rinst& r, float dt, bool mirror) {
		using enum model_manager::hbone;

		if (std::memcmp(gd.seen.data(), &r, sizeof r) != 0) [[unlikely]]
			nrig(r);

		pose& cur = gd.cur;
		pose& goal = gd.goal;

		const auto go = [&](const pose& to, float sec) {
			goal = to;
			gd.left = sec;

			if (glm::dot(cur.rot, goal.rot) < 0.0f)
				goal.rot = -goal.rot;
		};

		if (fpose p; latest(p) && p.found) {
			if (mirror) {
				for (const auto [a, b] : flip)
					std::swap(p.shape[a], p.shape[b]);

				p.rot.y = -p.rot.y;
				p.rot.z = -p.rot.z;
				p.pos.x = -p.pos.x;
			}

			go({p.shape, p.rot, p.pos}, std::clamp(static_cast<float>(p.t - gd.t) * 1e-9f, 0.015f, 0.1f));
			gd.t = p.t;
			gd.hold = 0.5f;
		} else if (gd.hold > 0.0f && (gd.hold -= dt) <= 0.0f) {
			go({}, 0.5f);
		}

		if (dt < gd.left) {
			const float f = dt / gd.left;

			for (size_t i = 0; i < cur.shape.size(); ++i)
				cur.shape[i] += (goal.shape[i] - cur.shape[i]) * f;

			cur.rot = glm::normalize(glm::lerp(cur.rot, goal.rot, f));
			cur.pos = glm::mix(cur.pos, goal.pos, f);
			gd.left -= dt;
		} else {
			cur = goal;
			gd.left = 0.0f;
		}

		const model_manager::vrig& rig = *r.rig;
		const float cap = has(rig, spine) ? 15.0f : 0.0f;
		const glm::quat lean = turn<'x'>(std::clamp(40.0f * cur.pos.z, -cap, cap)) * turn<'z'>(std::clamp(-12.0f * cur.pos.x, -cap, cap));
		const glm::quat q = glm::conjugate(lean) * cur.rot;
		const glm::vec3 v = glm::vec3(q.x, q.y, q.z) * std::copysign(1.0f, q.w);
		const float l = glm::length(v);
		const float h = std::atan2(l, std::abs(q.w));
		const auto part = [&](float f) { return glm::quat(std::cos(f * h), v * (l > 1e-6f ? std::sin(f * h) / l : f)); };

		const hbone top = has(rig, upperChest) ? upperChest : chest;
		const float sc = has(rig, top) ? 0.2f : 0.0f;
		const float sn = has(rig, neck) ? 0.3f : 0.0f;

		rturn(r, spine, lean);
		rturn(r, top, part(sc));
		rturn(r, neck, part(sn));
		rturn(r, head, part(1.0f - sc - sn));

		const auto s = [&](sname n) { return cur.shape[n.i]; };
		const float gx = 0.5f * (s("eyeLookOutLeft") - s("eyeLookInLeft") + s("eyeLookInRight") - s("eyeLookOutRight"));
		const float gy = 0.5f * (s("eyeLookDownLeft") + s("eyeLookDownRight") - s("eyeLookUpLeft") - s("eyeLookUpRight"));
		const glm::quat eye = turn<'y'>(12.0f * gx) * turn<'x'>(8.0f * gy);

		rturn(r, leftEye, eye);
		rturn(r, rightEye, eye);

		const cindex& c = gd.c;
		float* const w = gd.w.data();
		const auto fit = [&](fname n) { return std::clamp((cur.shape[n.i] - n.lo) * n.k, 0.0f, 1.0f); };

		if (c.arkit) {
			for (size_t i = 0; i < c.shape.size(); ++i)
				w[c.shape[i]] = cur.shape[i];
		} else {
			const float open = fit("jawOpen");
			const float round = std::max(fit("mouthPucker"), fit("mouthFunnel"));
			const float wide = 0.25f * (fit("mouthStretchLeft") + fit("mouthStretchRight") + fit("mouthSmileLeft") + fit("mouthSmileRight"));

			w[c.aa] = open * (1.0f - round) * (1.0f - wide);
			w[c.ih] = open * (1.0f - round) * wide;
			w[c.oh] = open * round;
			w[c.ou] = (1.0f - open) * round;
		}

		const float bl = fit("eyeBlinkLeft");
		const float br = fit("eyeBlinkRight");

		w[c.blinkl] = bl;
		w[c.blinkr] = br;
		w[c.blink] = std::min(bl, br);
		w[c.lookl] = std::max(gx, 0.0f);
		w[c.lookr] = std::max(-gx, 0.0f);
		w[c.lookd] = std::max(gy, 0.0f);
		w[c.looku] = std::max(-gy, 0.0f);

		model_manager::rmorph(r, gd.w);
	}
}
