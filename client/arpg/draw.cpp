#include <client/arpg/game.hpp>
#include <client/arpg/view3d.hpp>
#include <glm/glm.hpp>
#include <imgui.h>
#include <cmath>
#include <cstdio>

namespace {

	constexpr float kPi = 3.14159265358979323846f;

	ImU32 elemcol(uint8_t elem, uint8_t alpha) noexcept {
		switch (elem) {
			case arpg::EPHYS:
				return IM_COL32(200, 200, 200, alpha);
			case arpg::EFIRE:
				return IM_COL32(255, 110, 40, alpha);
			case arpg::ECOLD:
				return IM_COL32(100, 190, 255, alpha);
			case arpg::ELIGHT:
				return IM_COL32(240, 230, 90, alpha);
			default:
				return IM_COL32(200, 200, 200, alpha);
		}
	}

	const char* stopwhy(uint8_t stop) noexcept {
		switch (stop) {
			case arpg::RSEND:
				return "no older history";
			case arpg::RSSAND:
				return "not enough sand";
			case arpg::RSSLOT:
				return "that instance is gone";
			case arpg::RSGROUND:
				return "the ground's log is full";
			default:
				return "";
		}
	}

	// Project world (x, y, z) into ImGui DisplaySize coordinates.
	// Adjusts for HiDPI in case view3d's world_to_screen uses framebuffer extent.
	bool proj3d(float x, float y, float z, ImVec2& out) noexcept {
		if (!arpg3d::world_to_screen(glm::vec3(x, y, z), out))
			return false;
		const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
		if (scale.x > 0.0f)
			out.x /= scale.x;
		if (scale.y > 0.0f)
			out.y /= scale.y;
		return true;
	}

	// Subdivided line on the ground plane so long edges still render cleanly near the camera near-plane
	void draw_ground_edge(ImDrawList* dl, float x0, float z0, float x1, float z1, ImU32 col) noexcept {
		constexpr int kSegs = 16;
		ImVec2 prev{};
		bool hasPrev = false;

		for (int i = 0; i <= kSegs; ++i) {
			const float u = static_cast<float>(i) / static_cast<float>(kSegs);
			ImVec2 cur{};
			if (proj3d(arpgui::lerp(x0, x1, u), 0.02f, arpgui::lerp(z0, z1, u), cur)) {
				if (hasPrev)
					dl->AddLine(prev, cur, col, 1.5f);
				prev = cur;
				hasPrev = true;
			} else {
				hasPrev = false;
			}
		}
	}

	void drawarea(ImDrawList* dl, const arpg::snap& s, const arpg::tuning& tun) noexcept {
		const arpg::ext ex = arpg::areaof(tun, s.scene);
		const ImU32 col = IM_COL32(110, 110, 110, 200);
		draw_ground_edge(dl, -ex.w, -ex.d, ex.w, -ex.d, col);
		draw_ground_edge(dl, ex.w, -ex.d, ex.w, ex.d, col);
		draw_ground_edge(dl, ex.w, ex.d, -ex.w, ex.d, col);
		draw_ground_edge(dl, -ex.w, ex.d, -ex.w, -ex.d, col);
	}

	void drawhaz(ImDrawList* dl, const arpg::snap& s) noexcept {
		if (s.scene != arpg::SINST)
			return;

		const uint32_t n = s.nhz < arpg::NHAZ ? s.nhz : arpg::NHAZ;
		constexpr float hy = 0.03f; // slightly above floor mesh

		for (uint32_t h = 0; h < n; ++h) {
			const float p = arpg::clampf(s.hprog[h], 0.0f, 1.0f);
			const uint8_t alpha = static_cast<uint8_t>(45.0f + 150.0f * p);
			const ImU32 fill = elemcol(s.helem[h], alpha);
			const ImU32 line = elemcol(s.helem[h], 255);

			const float ox = s.hx[h];
			const float oz = s.hz[h];
			const float dx = s.hdx[h];
			const float dz = s.hdz[h];
			const float a = s.ha[h];
			const float b = s.hb[h];

			if (s.hshape[h] == arpg::HZCIRCLE) {
				constexpr int kSegs = 32;
				ImVec2 pts[kSegs];
				bool ok = true;

				for (int i = 0; i < kSegs; ++i) {
					const float ang = (2.0f * kPi * static_cast<float>(i)) / static_cast<float>(kSegs);
					if (!proj3d(ox + a * std::cos(ang), hy, oz + a * std::sin(ang), pts[i])) {
						ok = false;
						break;
					}
				}
				if (!ok)
					continue;

				for (int i = 0; i < kSegs; ++i)
					dl->PathLineTo(pts[i]);
				dl->PathFillConvex(fill);

				for (int i = 0; i < kSegs; ++i)
					dl->PathLineTo(pts[i]);
				dl->PathStroke(line, ImDrawFlags_Closed, 1.5f);
			} else if (s.hshape[h] == arpg::HZLINE) {
				const float nx = -dz;
				const float nz = dx;
				ImVec2 p0, p1, p2, p3;
				if (!proj3d(ox + nx * b, hy, oz + nz * b, p0))
					continue;
				if (!proj3d(ox + dx * a + nx * b, hy, oz + dz * a + nz * b, p1))
					continue;
				if (!proj3d(ox + dx * a - nx * b, hy, oz + dz * a - nz * b, p2))
					continue;
				if (!proj3d(ox - nx * b, hy, oz - nz * b, p3))
					continue;

				dl->AddQuadFilled(p0, p1, p2, p3, fill);
				dl->AddQuad(p0, p1, p2, p3, line, 1.5f);
			} else if (s.hshape[h] == arpg::HZCONE) {
				constexpr int kArc = 16;
				const float base = std::atan2(dz, dx);
				const float half = std::acos(arpg::clampf(b, -1.0f, 1.0f));
				ImVec2 pts[kArc + 2];

				if (!proj3d(ox, hy, oz, pts[0]))
					continue;

				bool ok = true;
				for (int i = 0; i <= kArc; ++i) {
					const float u = base + half - (2.0f * half) * (static_cast<float>(i) / static_cast<float>(kArc));
					if (!proj3d(ox + a * std::cos(u), hy, oz + a * std::sin(u), pts[i + 1])) {
						ok = false;
						break;
					}
				}
				if (!ok)
					continue;

				// Triangle fan handles any cone opening angle safely
				for (int i = 1; i <= kArc; ++i)
					dl->AddTriangleFilled(pts[0], pts[i], pts[i + 1], fill);

				for (int i = 0; i < kArc + 2; ++i)
					dl->PathLineTo(pts[i]);
				dl->PathStroke(line, ImDrawFlags_Closed, 1.5f);
			}
		}
	}

	void draw_rewind_feel(ImDrawList* dl,
						  const arpg::snap& s,
						  float a,
						  const arpg::tuning& tun,
						  const arpg3d::ViewConfig& cfg) noexcept {
		const auto& feel = arpg3d::feel_state();
		const float px = arpgui::lerp(s.p0x, s.p1x, a);
		const float pz = arpgui::lerp(s.p0z, s.p1z, a);

		// 1. Abandoned-future ghost tether
		if (cfg.showGhostTether && feel.ghostAlpha > 0.01f) {
			ImVec2 a2d{};
			ImVec2 p2d{};
			if (proj3d(feel.anchorX, 0.25f, feel.anchorZ, a2d) && proj3d(px, 0.25f, pz, p2d)) {
				const uint8_t al = static_cast<uint8_t>(feel.ghostAlpha * 210.0f);
				const ImU32 glow = IM_COL32(90, 195, 255, al / 3);
				const ImU32 core = IM_COL32(150, 230, 255, al);
				dl->AddLine(a2d, p2d, glow, 5.0f);
				constexpr int kSegs = 12;
				for (int i = 0; i < kSegs; i += 2) {
					const float u0 = static_cast<float>(i) / static_cast<float>(kSegs);
					const float u1 = static_cast<float>(i + 1) / static_cast<float>(kSegs);
					const ImVec2 s0(a2d.x + (p2d.x - a2d.x) * u0, a2d.y + (p2d.y - a2d.y) * u0);
					const ImVec2 s1(a2d.x + (p2d.x - a2d.x) * u1, a2d.y + (p2d.y - a2d.y) * u1);
					dl->AddLine(s0, s1, core, 2.0f);
				}
			}
		}

		// 2. Expanding paradox un-death rings at resurrected enemy feet
		if (cfg.paradoxPopSec > 1e-4f) {
			const uint32_t nen = s.nen < arpg::NENEMY ? s.nen : arpg::NENEMY;
			for (uint32_t e = 0; e < nen; ++e) {
				const uint8_t sid = s.esid[e];
				if (sid >= arpg::NSPAWN)
					continue;
				const float rem = feel.paradoxPop[sid];
				if (rem <= 0.0f)
					continue;
				const float u = 1.0f - (rem / cfg.paradoxPopSec);
				const float ex = arpgui::lerp(s.ex0[e], s.ex1[e], a);
				const float ez = arpgui::lerp(s.ez0[e], s.ez1[e], a);
				const uint8_t k = s.ekind[e];
				const float baseRad = k < arpg::NKIND ? tun.kind[k].radius : 0.4f;
				const float rad = baseRad * (1.0f + 2.2f * u);
				const uint8_t al = static_cast<uint8_t>((1.0f - u) * 230.0f);
				const ImU32 col = IM_COL32(230, 150, 255, al);
				constexpr int kRing = 20;
				ImVec2 prev{};
				bool hasPrev = false;
				for (int i = 0; i <= kRing; ++i) {
					const float ang = (2.0f * kPi * static_cast<float>(i)) / static_cast<float>(kRing);
					ImVec2 pt{};
					const bool ok = proj3d(ex + std::cos(ang) * rad, 0.05f, ez + std::sin(ang) * rad, pt);
					if (ok && hasPrev)
						dl->AddLine(prev, pt, col, 2.5f * (1.0f - 0.5f * u));
					prev = pt;
					hasPrev = ok;
				}
			}
		}

		// 3. Loot reabsorption streaks
		for (const auto& st : feel.streaks) {
			if (st.ttl <= 0.0f)
				continue;
			const float u = 1.0f - (st.ttl / st.maxTtl);
			const float tail = u > 0.35f ? (u - 0.35f) : 0.0f;
			ImVec2 p0{};
			ImVec2 p1{};
			if (proj3d(arpgui::lerp(st.x0, st.x1, tail), 0.2f, arpgui::lerp(st.z0, st.z1, tail), p0) &&
				proj3d(arpgui::lerp(st.x0, st.x1, u), 0.2f, arpgui::lerp(st.z0, st.z1, u), p1)) {
				const uint8_t al = static_cast<uint8_t>((1.0f - u) * 255.0f);
				const ImU32 col = (st.col & 0x00FFFFFFu) | (static_cast<ImU32>(al) << 24);
				dl->AddLine(p0, p1, col, 3.0f * (1.0f - 0.5f * u));
			}
		}
	}

	void drawen_bars(ImDrawList* dl, const arpg::snap& s, float a, const arpg::tuning& tun) noexcept {
		const uint32_t n = s.nen < arpg::NENEMY ? s.nen : arpg::NENEMY;
		const float fh = ImGui::GetFontSize();

		for (uint32_t e = 0; e < n; ++e) {
			const float x = arpgui::lerp(s.ex0[e], s.ex1[e], a);
			const float z = arpgui::lerp(s.ez0[e], s.ez1[e], a);
			const uint8_t k = s.ekind[e];
			const bool isBoss = k < arpg::NKIND && (tun.kind[k].flags & arpg::KBOSS) != 0;
			const float radius = k < arpg::NKIND ? tun.kind[k].radius : 0.4f;

			// Anchor above the enemy's 3D head
			const float headY = isBoss ? 3.2f : (1.6f + radius);
			ImVec2 p{};
			if (!proj3d(x, headY, z, p))
				continue;

			const float halfW = arpg::clampf(radius * 44.0f, 18.0f, 56.0f);
			const float bx0 = p.x - halfW;
			const float bx1 = p.x + halfW;
			const float by1 = p.y;
			const float by0 = by1 - 4.0f;

			dl->AddRectFilled(ImVec2(bx0 - 1.0f, by0 - 1.0f), ImVec2(bx1 + 1.0f, by1 + 1.0f), IM_COL32(20, 20, 20, 220));
			dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx1, by1), IM_COL32(45, 45, 45, 255));

			const int32_t emax = s.emax[e];
			if (emax > 0 && s.elife[e] > 0) {
				const float frac = arpg::clampf(static_cast<float>(s.elife[e]) / static_cast<float>(emax), 0.0f, 1.0f);
				dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx0 + 2.0f * halfW * frac, by1), IM_COL32(80, 210, 80, 255));
			}

			if (s.estacks[e] > 0) {
				char buf[16];
				std::snprintf(buf, sizeof(buf), "+%u", static_cast<unsigned>(s.estacks[e]));
				dl->AddText(ImVec2(bx1 + 4.0f, by0 + 2.0f - fh * 0.5f), IM_COL32(140, 200, 255, 255), buf);
			}
		}
	}

	void draw_move_target(ImDrawList* dl, const arpg::snap& s) noexcept {
		const float dx = s.tx - s.p1x;
		const float dz = s.tz - s.p1z;
		if (dx * dx + dz * dz <= 0.1f * 0.1f)
			return;

		ImVec2 pt{};
		if (!proj3d(s.tx, 0.03f, s.tz, pt))
			return;

		dl->AddLine(ImVec2(pt.x - 5.0f, pt.y), ImVec2(pt.x + 5.0f, pt.y), IM_COL32(255, 255, 255, 220), 1.5f);
		dl->AddLine(ImVec2(pt.x, pt.y - 5.0f), ImVec2(pt.x, pt.y + 5.0f), IM_COL32(255, 255, 255, 220), 1.5f);
	}

	void drawboss(ImDrawList* dl, const arpg::snap& s, const arpg::tuning& tun, const ImVec2& ds) noexcept {
		const uint32_t n = s.nen < arpg::NENEMY ? s.nen : arpg::NENEMY;

		for (uint32_t e = 0; e < n; ++e) {
			const uint8_t k = s.ekind[e];
			if (k >= arpg::NKIND || !(tun.kind[k].flags & arpg::KBOSS))
				continue;

			const float w = 320.0f;
			const float h = 10.0f;
			const float bx0 = (ds.x - w) * 0.5f;
			const float by0 = 40.0f;
			const float bx1 = bx0 + w;
			const float by1 = by0 + h;
			dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx1, by1), IM_COL32(40, 40, 40, 255));

			const int32_t emax = s.emax[e];
			if (emax > 0 && s.elife[e] > 0) {
				const float frac = arpg::clampf(static_cast<float>(s.elife[e]) / static_cast<float>(emax), 0.0f, 1.0f);
				dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx0 + w * frac, by1), IM_COL32(230, 140, 40, 255));
			}

			char buf[64];
			std::snprintf(buf, sizeof(buf), "Dog  %d / %d", static_cast<int>(s.elife[e]), static_cast<int>(emax));
			const ImVec2 sz = ImGui::CalcTextSize(buf);
			dl->AddText(ImVec2((ds.x - sz.x) * 0.5f, by0 - sz.y - 4.0f), IM_COL32(255, 255, 255, 255), buf);
			break;
		}
	}

	void drawover(ImDrawList* dl, const arpg::snap& s, const arpg::tuning& tun, const ImVec2& ds) noexcept {
		if (s.dstate == arpg::DHELD || s.dstate == arpg::DGONE) {
			const ImU32 tint = s.dstate == arpg::DHELD ? IM_COL32(90, 0, 0, 110) : IM_COL32(90, 0, 0, 55);
			const char* msg = s.dstate == arpg::DHELD ? "dead: hold Z to rewind, Enter to accept" : "forfeited";
			dl->AddRectFilled(ImVec2(0.0f, 0.0f), ds, tint);
			const ImVec2 sz = ImGui::CalcTextSize(msg);
			dl->AddText(ImVec2((ds.x - sz.x) * 0.5f, (ds.y - sz.y) * 0.5f), IM_COL32(255, 255, 255, 255), msg);
		}

		if (s.scrub == arpg::SCBACK) {
			dl->AddRectFilled(ImVec2(0.0f, 0.0f), ds, IM_COL32(40, 80, 200, 50));
			const int64_t next = tun.rdouble > 0 ? arpg::dcost(tun, s.depth) : int64_t{0};
			char buf[128];
			std::snprintf(
				buf, sizeof(buf), "<< rewinding   depth %u   next tick %lld sand", static_cast<unsigned>(s.depth), static_cast<long long>(next));
			const ImVec2 sz = ImGui::CalcTextSize(buf);
			dl->AddText(ImVec2((ds.x - sz.x) * 0.5f, 16.0f), IM_COL32(255, 255, 255, 255), buf);
		} else if (s.scrub == arpg::SCHELD) {
			dl->AddRectFilled(ImVec2(0.0f, 0.0f), ds, IM_COL32(200, 40, 40, 60));
			char buf[128];
			std::snprintf(buf, sizeof(buf), "cannot rewind further: %s", stopwhy(s.stop));
			const ImVec2 sz = ImGui::CalcTextSize(buf);
			dl->AddText(ImVec2((ds.x - sz.x) * 0.5f, 16.0f), IM_COL32(255, 255, 255, 255), buf);
		}
	}

	void drawhud(const arpg::snap& s, const arpg::tuning& tun, const ImVec2& ds) noexcept {
		constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize |
										   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;

		ImGui::SetNextWindowPos(ImVec2(12.0f, ds.y - 12.0f), ImGuiCond_Always, ImVec2(0.0f, 1.0f));

		if (ImGui::Begin("hud", nullptr, flags)) {
			char buf[128];

			const float lfrac = s.maxlife > 0 ? arpg::clampf(static_cast<float>(s.life) / static_cast<float>(s.maxlife), 0.0f, 1.0f) : 0.0f;
			std::snprintf(buf, sizeof(buf), "%d / %d", static_cast<int>(s.life), static_cast<int>(s.maxlife));
			ImGui::ProgressBar(lfrac, ImVec2(200.0f, 0.0f), buf);

			std::snprintf(buf, sizeof(buf), "sand %lld", static_cast<long long>(s.sand));
			ImGui::TextUnformatted(buf);

			if (s.level < arpg::NLEVEL) {
				std::snprintf(buf,
							  sizeof(buf),
							  "level %u   xp %u / %u",
							  static_cast<unsigned>(s.level),
							  static_cast<unsigned>(s.xp),
							  static_cast<unsigned>(tun.lvlxp[s.level]));
			} else {
				std::snprintf(buf, sizeof(buf), "level %u   xp %u", static_cast<unsigned>(s.level), static_cast<unsigned>(s.xp));
			}
			ImGui::TextUnformatted(buf);

			if (s.quests & arpg::QKILLS) {
				std::snprintf(buf, sizeof(buf), "kills %u, quest 1 done", static_cast<unsigned>(s.kills));
			} else {
				std::snprintf(buf, sizeof(buf), "kills %u / %u", static_cast<unsigned>(s.kills), static_cast<unsigned>(arpg::QKILLN));
			}
			ImGui::TextUnformatted(buf);
			ImGui::TextUnformatted((s.quests & arpg::QDOG) ? "quest 2 done" : "quest 2: kill Dog");

			ImGui::ProgressBar(arpg::clampf(1.0f - s.cdp, 0.0f, 1.0f), ImVec2(200.0f, 4.0f), "");
			ImGui::ProgressBar(arpg::clampf(1.0f - s.cdc, 0.0f, 1.0f), ImVec2(200.0f, 4.0f), "");

			uint32_t bagn = 0;
			for (uint32_t i = 0; i < arpg::NINV; ++i) {
				if (s.bag.inv[i] != 0)
					++bagn;
			}
			std::snprintf(buf, sizeof(buf), "bag %u / %u", static_cast<unsigned>(bagn), static_cast<unsigned>(arpg::NINV));
			ImGui::TextUnformatted(buf);

			std::snprintf(buf, sizeof(buf), "inst %u   %s", static_cast<unsigned>(s.inst), s.scene == arpg::SINST ? "instance" : "hub");
			ImGui::TextUnformatted(buf);
		}

		ImGui::End();
	}

} // namespace

namespace arpgui {

	void draw(const arpg::snap& s, float t, const arpg::tuning& tun, const arpg3d::ViewConfig& cfg) noexcept {
		const ImVec2 ds = ImGui::GetIO().DisplaySize;
		const float a = s.nolerp ? 1.0f : t;

		if (ImDrawList* dl = ImGui::GetBackgroundDrawList()) {
			if (cfg.showArenaBorder)
				drawarea(dl, s, tun);
			drawhaz(dl, s);
			if (cfg.showMoveCrosshair)
				draw_move_target(dl, s);
			draw_rewind_feel(dl, s, a, tun, cfg);
			if (cfg.showEnemyBars)
				drawen_bars(dl, s, a, tun);
			drawboss(dl, s, tun, ds);
			drawover(dl, s, tun, ds);
		}

		drawhud(s, tun, ds);
	}

} // namespace arpgui