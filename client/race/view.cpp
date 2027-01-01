#include <client/race/view.hpp>
#include <core/jobs.hpp>
#include <core/rvk.hpp>
#include <core/scene.hpp>
#include <dbg/metrics.hpp>
#include <model_manager.hpp>
#include <vkrenderer.hpp>
#include <tracy/Tracy.hpp>
#include <SDL3/SDL_log.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <inplace_vector>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
#include <rend/switches.hpp>

namespace race {

	namespace {

		namespace mm = model_manager;

		enum : uint32_t { STRACK, SBOX, SWHEEL, SDISC, SCOUNT };

		constexpr uint32_t NONE = 0xFFFFFFFF;
		constexpr size_t MAXQ = 16384;
		constexpr size_t MAXF = decltype(racesim::finish)::max_size();
		constexpr size_t MAXN = decltype(racesim::nitro)::max_size();
		constexpr float TILE = 10.0f;
		constexpr float PX = 1.0f / 64.0f;
		constexpr std::array<const char*, SCOUNT> NAMES{"race track", "race box", "race wheel", "race disc"};
		constexpr std::array<float, 4> CU{-PX, PX, PX, -PX};
		constexpr std::array<float, 4> CV{PX, PX, -PX, -PX};
		constexpr std::array<uint32_t, 6> FAN{0, 1, 2, 0, 2, 3};

		constexpr auto PAL = [] {
			constexpr std::array<uint32_t, 8> hex{0x8FA3B8, 0x5B8DB8, 0x6FB8A0, 0xC98F5A, 0xB86F8F, 0x9A86C9, 0xC9BE6A, 0xFFFFFF};
			constexpr std::array<float, 8> shade{1.0f, 0.8f, 0.55f, 0.45f, 1.0f, 1.0f, 1.0f, 1.0f};
			std::array<uint32_t, 64> out{};

			for (uint32_t i = 0; i < 64; ++i) {
				const auto ch = [&](uint32_t shift) {
					return static_cast<uint32_t>(static_cast<float>((hex[i % 8] >> shift) & 0xFFu) * shade[i / 8] + 0.5f);
				};

				out[i] = ch(16) | (ch(8) << 8) | (ch(0) << 16) | 0xFF000000u;
			}

			return out;
		}();

		static_assert(sizeof(glm::vec3) == 12 && sizeof(glm::vec2) == 8);

		std::vector<tbox> gbox;
		std::array<uint32_t, SCOUNT> gload{};
		std::array<uint32_t, SCOUNT> gmodel{};
		std::array<mm::Entity, 9> gent{};
		std::array<mm::Entity, MARKS> gmark{};
		size_t gshown = 0;
		mm::Entity gtrack{};
		std::optional<tbox> glook;
		glm::vec3 camd{};
		glm::vec3 camu{};
		glm::vec3 camp{};

		struct vtx {
			glm::vec3 p, n;
		};

		struct cam {
			glm::vec3 pos, f, r, u;
			float th, aspect;
		};

		cam gcam{};

		struct prop {
			mm::Entity e;
			uint32_t slot, tint;
			glm::vec3 pos, scale;
			glm::quat q;
		};

		std::inplace_vector<prop, 2 * MAXF + MAXN> gprop{};

		glm::vec3 xyz(const auto& v) noexcept {
			return glm::vec3(v.x, v.y, v.z);
		}

		glm::quat rot(const auto& v) noexcept {
			return glm::quat(v.qw, v.qx, v.qy, v.qz);
		}

		glm::vec3 unit(const glm::vec3& v, const glm::vec3& other) noexcept {
			const float l = glm::dot(v, v);
			return l > 1e-6f ? v / std::sqrt(l) : other;
		}

		constexpr uint32_t rgb(uint32_t r, uint32_t g, uint32_t b) noexcept {
			return r | (g << 8) | (b << 16) | 0xFF000000u;
		}

		constexpr uint32_t column(uint32_t model) noexcept {
			switch (model) {
				case 3458:
					return 0;
				case 8557:
					return 1;
				case 8558:
					return 2;
				default:
					return 3 + model % 4;
			}
		}

		uint32_t tiles(float h, float len) noexcept {
			return static_cast<uint32_t>(std::max(1.0f, std::round(2.0f * h / len)));
		}

		void put(std::vector<uint8_t>& b, const auto& v) {
			b.append_range(std::bit_cast<std::array<uint8_t, sizeof(v)>>(v));
		}

		void prim(std::vector<mm::StagingPrimitive>& out, size_t nv, const auto& fill) {
			mm::StagingPrimitive& s = out.emplace_back();
			s.vertexBytes[0].reserve(nv * sizeof(glm::vec3));
			s.vertexBytes[1].reserve(nv * sizeof(glm::vec3));
			s.vertexBytes[3].reserve(nv * sizeof(glm::vec2));
			s.indexBytes.reserve(nv * 3);

			glm::vec3 lo(std::numeric_limits<float>::max());
			glm::vec3 hi = -lo;
			uint32_t at = 0;

			fill([&]<uint32_t N>(uint32_t col, uint32_t row, const vtx(&v)[N]) {
				const float mu = (static_cast<float>(col) + 0.5f) / 8.0f;
				const float mv = (static_cast<float>(row) + 0.5f) / 8.0f;

				for (uint32_t k = 0; k < N; ++k) {
					put(s.vertexBytes[0], v[k].p);
					put(s.vertexBytes[1], v[k].n);
					put(s.vertexBytes[3], glm::vec2(mu + CU[k], mv + CV[k]));
					lo = glm::min(lo, v[k].p);
					hi = glm::max(hi, v[k].p);
				}

				for (const uint32_t k : FAN | std::views::take(3 * (N - 2)))
					put(s.indexBytes, static_cast<uint16_t>(at + k));

				at += N;
			});

			s.meta = {.indexCount = static_cast<uint32_t>(s.indexBytes.size() / 2), .indexType = 1, .materialID = 0, .vertexCount = at};
			s.meta.setAABB(lo, hi);
		}

		void faces(const auto& emit, const tbox& b, float len, uint32_t col, const auto& row) {
			const glm::vec3 c = xyz(b);
			const glm::vec3 h(b.hx, b.hy, b.hz);
			const glm::mat3 r = glm::mat3_cast(rot(b));

			for (int a = 0; a < 3; ++a) {
				for (const float side : {1.0f, -1.0f}) {
					const int u = (a + (side > 0.0f ? 1 : 2)) % 3;
					const int v = 3 - a - u;
					const uint32_t nu = tiles(h[u], len);
					const uint32_t nv = tiles(h[v], len);

					const auto at = [&](uint32_t i, uint32_t j) {
						glm::vec3 l;
						l[a] = h[a] * side;
						l[u] = h[u] * (2.0f * static_cast<float>(i) / static_cast<float>(nu) - 1.0f);
						l[v] = h[v] * (2.0f * static_cast<float>(j) / static_cast<float>(nv) - 1.0f);
						return vtx{c + r * l, r[a] * side};
					};

					for (uint32_t j = 0; j < nv; ++j) {
						for (uint32_t i = 0; i < nu; ++i)
							emit(col, row(a, i, j), {at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)});
					}
				}
			}
		}

		void chunk(std::vector<mm::StagingPrimitive>& out, std::span<const tbox> r) {
			float len = TILE;

			const auto quads = [&] {
				return std::ranges::fold_left(r, 0uz, [&](size_t n, const tbox& b) {
					const size_t x = tiles(b.hx, len);
					const size_t y = tiles(b.hy, len);
					const size_t z = tiles(b.hz, len);
					return n + 2 * (x * y + y * z + z * x);
				});
			};

			size_t n = quads();

			while (n > MAXQ && n > 6 * r.size()) {
				len *= 2.0f;
				n = quads();
			}

			if (n > MAXQ)
				throw std::length_error("too many boxes in one chunk of the track");

			if (len > TILE)
				SDL_Log("race: a chunk of %u boxes gets %.0f m tiles", static_cast<unsigned>(r.size()), static_cast<double>(len));

			prim(out, n * 4, [&](const auto& emit) {
				for (const tbox& b : r) {
					const int thin = b.hy <= b.hx && b.hy <= b.hz ? 1 : b.hx <= b.hz ? 0 : 2;

					faces(emit, b, len, column(b.model), [thin](int a, uint32_t i, uint32_t j) { return (a == thin ? 0u : 2u) + ((i + j) & 1u); });
				}
			});
		}

		void cut(std::vector<mm::StagingPrimitive>& out, std::span<tbox> r, uint32_t left) {
			if (r.empty())
				return;

			if (left == 0) {
				chunk(out, r);
				return;
			}

			glm::vec3 lo = xyz(r.front());
			glm::vec3 hi = lo;

			for (const tbox& b : r) {
				lo = glm::min(lo, xyz(b));
				hi = glm::max(hi, xyz(b));
			}

			const glm::vec3 d = hi - lo;
			const auto axis = d.x >= d.y && d.x >= d.z ? &tbox::x : d.y >= d.z ? &tbox::y : &tbox::z;
			const size_t mid = r.size() / 2;
			std::ranges::nth_element(r, r.begin() + mid, {}, axis);
			cut(out, r.first(mid), left - 1);
			cut(out, r.subspan(mid), left - 1);
		}

		mm::StagingModelData build(uint32_t slot) {
			ZoneScopedN("racebuild");
			mm::StagingModelData m;
			auto& out = m.meshes.emplace_back().primitives;

			const auto ring = [](uint32_t i, uint32_t n) {
				const float t = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i % n) / static_cast<float>(n);
				return glm::vec2(std::cos(t), std::sin(t));
			};

			switch (slot) {
				case STRACK: {
					auto box = std::move(gbox);
					out.reserve(64);
					cut(out, box, 6);
					break;
				}

				case SBOX:
					prim(out, 24, [](const auto& emit) {
						const tbox b{0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.5f, 0.5f, 0.5f};
						faces(emit, b, TILE, 7, [](int, uint32_t, uint32_t) { return 0u; });
					});
					break;

				case SWHEEL:
					prim(out, 160, [&](const auto& emit) {
						const glm::vec3 x(0.5f, 0.0f, 0.0f);
						const glm::vec3 nx(1.0f, 0.0f, 0.0f);

						for (uint32_t i = 0; i < 16; ++i) {
							const uint32_t row = (i & 4u) != 0 ? 2 : 0;
							const glm::vec3 n0(0.0f, ring(i, 16));
							const glm::vec3 n1(0.0f, ring(i + 1, 16));
							const glm::vec3 a = n0 * 0.5f;
							const glm::vec3 b = n1 * 0.5f;
							emit(7, row, {{a - x, n0}, {b - x, n1}, {b + x, n1}, {a + x, n0}});
							emit(7, row, {{x, nx}, {a + x, nx}, {b + x, nx}});
							emit(7, row, {{-x, -nx}, {b - x, -nx}, {a - x, -nx}});
						}
					});
					break;

				case SDISC:
					prim(out, 72, [&](const auto& emit) {
						const glm::vec3 y(0.0f, 1.0f, 0.0f);

						for (uint32_t i = 0; i < 24; ++i) {
							const glm::vec2 a = ring(i, 24) * 0.5f;
							const glm::vec2 b = ring(i + 1, 24) * 0.5f;
							emit(7, 0, {{glm::vec3(0.0f), y}, {glm::vec3(a.y, 0.0f, a.x), y}, {glm::vec3(b.y, 0.0f, b.x), y}});
						}
					});
					break;
			}

			for (const mm::StagingPrimitive& p : out) {
				for (const auto& b : p.vertexBytes)
					m.strictAlignedTotalBytes += (b.size() + 255) & ~255uz;
			}

			mm::StagingTexture& t = m.textures.emplace_back();
			t.imageIndex = 0;
			t.name = "race palette";
			t.width = 64;
			t.height = 64;
			t.pixels.reserve(64 * 64 * 4);

			for (uint32_t i = 0; i < 64 * 64; ++i)
				put(t.pixels, PAL[i / 512 * 8 + i % 64 / 8]);

			mm::StagingMaterial& s = m.materials.emplace_back();
			s.localAlbedoImgIdx = 0;
			s.localEmissiveImgIdx = 0;
			s.data.transmissionIdx = 3;
			s.data.sheenIdx = 3;
			s.data.clearcoatIdx = 3;
			s.data.thicknessIdx = 1;
			s.data.baseColorFactor = glm::vec4(1.0f);
			s.data.emissiveFactor = glm::vec3(slot == STRACK ? 0.25f : 0.0f);
			s.data.normalScale = 1.0f;
			s.data.roughnessFactor = 0.9f;
			s.data.metallicFactor = 0.0f;
			s.data.ior = 1.5f;
			s.data.envMapMaxLod = static_cast<float>(std::saturating_sub(rview::core::hdrmiplod, 1u));
			return m;
		}

		void hide(mm::Entity e) noexcept {
			if (mm::g_registry.is_valid(e))
				mm::g_registry.is_visible[mm::g_registry.get_dense_index(e)] = false;
		}

		void place(mm::Entity e, uint32_t slot, const glm::vec3& pos, const glm::quat& q, const glm::vec3& scale, uint32_t tint) noexcept {
			if (!mm::g_registry.is_valid(e))
				return;

			const uint32_t d = mm::g_registry.get_dense_index(e);
			mm::g_registry.is_visible[d] = gmodel[slot] != NONE;
			g_scene.modelIDs[d] = gmodel[slot];
			g_scene.worldPositions[d] = pos;
			g_scene.rotations[d] = q;
			g_scene.scales[d] = scale;
			g_scene.tints[d] = tint;
		}

		void onmodel(uint32_t, uint32_t, mm::Entity e, glm::vec3 tag) {
			if (!mm::g_registry.is_valid(e))
				return;

			const uint32_t d = mm::g_registry.get_dense_index(e);
			const auto slot = static_cast<uint32_t>(std::lround(tag.x));

			if (slot == STRACK) {
				gtrack = e;
				g_scene.worldPositions[d] = glm::vec3(0.0f);
				return;
			}

			if (slot < SCOUNT)
				gmodel[slot] = g_scene.modelIDs[d];

			if (slot == SBOX) {
				for (const mm::Entity m : gmark | std::views::take(gshown)) {
					if (!mm::g_registry.is_valid(m))
						continue;

					const uint32_t i = mm::g_registry.get_dense_index(m);
					g_scene.modelIDs[i] = gmodel[SBOX];
					mm::g_registry.is_visible[i] = true;
				}
			}

			for (const prop& p : gprop) {
				if (p.slot == slot)
					place(p.e, slot, p.pos, p.q, p.scale, p.tint);
			}

			mm::g_registry.destroy_entity(e);
		}

		void vload(rvkbucket& mvkobjs) {
			for (uint32_t i = 0; i < SCOUNT; ++i) {
				if (!gjobs.isrun())
					return;

				mloadscope mls(gload[i]);
				mm::StagingModelData m = build(i);
				gm.lstep(mstep::parsed);

				std::vector<uint32_t> tex(m.textures.size(), 1u);
				m.assignedModelID = mm::cmodel(mvkobjs, m, tex);
				gm.lstep(mstep::committed);

				if (m.assignedModelID == NONE) {
					SDL_Log("race: %s was not committed", NAMES[i]);
					continue;
				}

				m.requested_instances = 1;
				m.spawn_position = glm::vec3(static_cast<float>(i), 0.0f, 0.0f);
				m.skipui = true;
				m.defaultPool = mm::FALLBACK_POOL_HANDLE;
				m.loadID = gload[i];
				m.demo_modifier = &onmodel;

				while (!vkrenderer::pending_staging_models.push(std::move(m))) {
					if (!gjobs.isrun())
						return;

					rview::core::cpu_relax();
				}

				gm.lstep(mstep::pushed);
			}
		}

	}

	void vboot(rvkbucket& mvkobjs, const track& t) noexcept {
		gbox = t.box;
		gmodel.fill(NONE);
		camp = glm::vec3(1e9f);

		constexpr uint32_t pink = rgb(255, 70, 200);
		constexpr float half = std::numbers::sqrt2_v<float> / 2.0f;
		const glm::quat qid(1.0f, 0.0f, 0.0f, 0.0f);
		const glm::quat qup(half, 0.0f, 0.0f, half);

		for (const tpoint& f : t.finish | std::views::take(MAXF)) {
			gprop.push_back({{}, SBOX, pink, xyz(f) + glm::vec3(0.0f, 7.0f, 0.0f), glm::vec3(0.8f, 14.0f, 0.8f), qid});
			gprop.push_back({{}, SDISC, pink, xyz(f), glm::vec3(2.0f * FRAD, 1.0f, 2.0f * FRAD), qid});
		}

		for (const tpoint& f : t.nitro | std::views::take(MAXN))
			gprop.push_back({{}, SWHEEL, rgb(40, 120, 255), xyz(f) + glm::vec3(0.0f, 0.6f, 0.0f), glm::vec3(2.0f, 0.9f, 0.9f), qup});

		for (mm::Entity& e : std::views::concat(gent, gmark, gprop | std::views::transform(&prop::e))) {
			e = mm::g_registry.create_entity(NONE);
			hide(e);
		}

		mm::g_registry.noshadow(gent[7], true);
		mm::g_registry.noshadow(gent[8], true);

		for (const mm::Entity e : gmark)
			mm::g_registry.noshadow(e, true);

		std::ranges::transform(NAMES, gload.begin(), [](const char* n) { return gm.lnew(n); });
		gaiojobs.fetch_add(1, std::memory_order_relaxed);

		gjobs.enqueue(
			[pvk = &mvkobjs]() noexcept {
				sjguard guard(gaiojobs);

				try {
					vload(*pvk);
				} catch (const std::exception& e) {
					SDL_Log("race: loading the models stopped: %s", e.what());
				}
			},
			jprio::load);
	}

	void vframe(rvkbucket& mvkobjs, const snap& s, float alpha, const vcfg& c, float dt) noexcept {
		ZoneScopedN("raceview");
		const glm::vec3 wup(0.0f, 1.0f, 0.0f);
		const float a = s.nolerp ? 1.0f : alpha;
		const glm::vec3 p = glm::mix(xyz(s.p0), xyz(s.p1), a);
		const glm::quat q = glm::slerp(rot(s.p0), rot(s.p1), a);
		const glm::vec3 up = q * wup;
		const glm::vec3 fwd = q * glm::vec3(0.0f, 0.0f, 1.0f);

		place(gent[0], SBOX, p + up * 0.12f, q, glm::vec3(1.90f, 0.42f, 4.30f), rgb(215, 58, 48));
		place(gent[1], SBOX, p + q * glm::vec3(0.0f, 0.47f, -0.25f), q, glm::vec3(1.40f, 0.34f, 1.90f), rgb(28, 32, 38));

		const glm::quat qf = q * glm::angleAxis(s.delta, wup);

		template for (constexpr uint32_t i : {0u, 1u, 2u, 3u}) {
			const glm::vec3 o(i % 2 == 0 ? 0.86f : -0.86f, AY - REST + s.comp[i], i < 2 ? AZF : AZR);
			const glm::quat w = (i < 2 ? qf : q) * glm::angleAxis(s.spin[i], glm::vec3(1.0f, 0.0f, 0.0f));
			place(gent[2 + i], SWHEEL, p + q * o, w, glm::vec3(0.26f, 0.68f, 0.68f), rgb(70, 70, 74));
		}

		if (s.boost == 0) {
			hide(gent[7]);
			hide(gent[8]);
		} else {
			const float len = 1.1f + 0.4f * std::sin(0.9f * static_cast<float>(s.ttick));

			template for (constexpr uint32_t i : {7u, 8u}) {
				const glm::vec3 o(i == 7 ? 0.45f : -0.45f, 0.05f, -2.15f - len / 2.0f);
				place(gent[i], SBOX, p + q * o, q, glm::vec3(0.22f, 0.22f, len), rgb(120, 190, 255));
			}
		}

		if (s.gdist < 0.0f || shadowed()) {
			hide(gent[6]);
		} else {
			const glm::vec3 n = xyz(s.gnor);
			const auto flat = [&n](const glm::vec3& v) { return v - n * glm::dot(v, n); };
			const glm::vec3 z = unit(flat(fwd), unit(flat(up), fwd));
			const glm::quat r = glm::quat_cast(glm::mat3(glm::cross(n, z), n, z));
			const float k = std::clamp(1.0f - s.gdist / 120.0f, 0.35f, 1.0f);
			place(gent[6], SDISC, xyz(s.gpos) + n * 0.03f, r, glm::vec3(2.3f * k, 1.0f, 4.6f * k), rgb(12, 12, 14));
		}

		const glm::vec3 vel = xyz(s.vel);
		const float sp = glm::length(vel);
		const glm::vec3 dir = sp > 4.0f ? unit(glm::mix(fwd, vel / sp, 0.6f), fwd) : fwd;
		const glm::vec3 u = unit(glm::mix(wup, up, c.upmix), up);

		if (glm::distance(p, camp) <= 30.0f) {
			const float k = -c.follow * std::clamp(dt, 0.0f, 0.1f);
			camd = unit(glm::mix(camd, dir, 1.0f - std::exp(k)), camd);
			camu = unit(glm::mix(camu, u, 1.0f - std::exp(0.6f * k)), camu);
		} else {
			camd = fwd;
			camu = u;
		}

		camp = p;

		glm::vec3 cu = std::abs(glm::dot(camd, camu)) > 0.995f ? up : camu;
		glm::vec3 tgt = p + cu * 0.9f;
		glm::vec3 pos = tgt - camd * (c.dist + c.distadd * std::min(sp / 70.0f, 1.5f)) + cu * c.height;
		float fov = c.fov + c.fovadd * std::clamp(sp / 80.0f, 0.0f, 1.2f);
		tgt += camd * 6.0f;

		if (glook) {
			tgt = xyz(*glook);
			pos = tgt + glm::normalize(glm::vec3(0.6f, 0.5f, 0.6f)) * (12.0f + 2.5f * std::max({glook->hx, glook->hy, glook->hz}));
			cu = wup;
			fov = c.fov;
		}

		const auto [w, h] = mvkobjs.schain.extent;
		const float aspect = static_cast<float>(std::max(w, 1u)) / static_cast<float>(std::max(h, 1u));
		const float fovy = glm::radians(fov);
		const glm::vec3 f = glm::normalize(tgt - pos);
		const glm::vec3 r = glm::normalize(glm::cross(f, cu));
		gcam = {pos, f, r, glm::cross(r, f), std::tan(fovy * 0.5f), aspect};

		vkrenderer::persviewproj[0] = glm::lookAt(pos, tgt, cu);
		vkrenderer::persviewproj[1] = glm::perspectiveZO(fovy, aspect, c.farz, c.nearz);
		rview::core::camwpos = pos;
	}

	int32_t vpick(const track& t, float mx, float my) noexcept {
		ZoneScopedN("racepick");
		const auto& [pos, f, r, u, th, aspect] = gcam;
		const glm::vec3 dir = glm::normalize(f + r * ((2.0f * mx - 1.0f) * th * aspect) + u * ((1.0f - 2.0f * my) * th));
		float best = std::numeric_limits<float>::max();
		int32_t hit = -1;

		for (const auto [i, b] : t.box | std::views::enumerate) {
			const glm::quat q = glm::conjugate(rot(b));
			const glm::vec3 o = q * (pos - xyz(b));
			const glm::vec3 k = 1.0f / (q * dir);
			const glm::vec3 h(b.hx, b.hy, b.hz);
			const glm::vec3 t0 = (-h - o) * k;
			const glm::vec3 t1 = (h - o) * k;
			const glm::vec3 lo = glm::min(t0, t1);
			const glm::vec3 hi = glm::max(t0, t1);
			const float in = std::max({lo.x, lo.y, lo.z});

			if (in > 0.0f && in < best && in <= std::min({hi.x, hi.y, hi.z})) {
				best = in;
				hit = static_cast<int32_t>(i);
			}
		}

		return hit;
	}

	void vmark(const track& t, std::span<const mark> m) noexcept {
		ZoneScopedN("racemark");
		constexpr std::array<uint32_t, 3> tint{rgb(255, 200, 40), rgb(60, 190, 255), rgb(230, 50, 40)};
		gshown = std::min<size_t>(m.size(), MARKS);

		for (const auto& [e, k] : std::views::zip(gmark, m)) {
			const tbox& b = t.box[k.box];
			place(e, SBOX, xyz(b), rot(b), glm::vec3(b.hx, b.hy, b.hz) * 2.0f + 0.1f, tint[k.colour]);
		}

		for (const mm::Entity e : gmark | std::views::drop(gshown))
			hide(e);
	}

	void vlook(const tbox* b) noexcept {
		if (b)
			glook = *b;
		else
			glook.reset();
	}

	void vquit() noexcept {
		for (const mm::Entity e : std::views::concat(gent, gmark, gprop | std::views::transform(&prop::e)))
			hide(e);

		hide(gtrack);
	}

}
