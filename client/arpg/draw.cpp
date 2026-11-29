#include <client/arpg/game.hpp>
#include <imgui.h>
#include <cmath>
#include <cstdio>




namespace {

	float maxf(float a, float b) noexcept {
		return a > b ? a : b;
	}

	ImU32 rarcol(uint8_t rar) noexcept {
		switch (rar) {
			case arpg::RNORMAL:
				return IM_COL32(200, 200, 200, 255);
			case arpg::RMAGIC:
				return IM_COL32(90, 140, 255, 255);
			case arpg::RRARE:
				return IM_COL32(255, 220, 60, 255);
			default:
				return IM_COL32(200, 200, 200, 255);
		}
	}

	ImU32 encol(uint8_t kind) noexcept {
		switch (kind) {
			case 0:
				return IM_COL32(130, 130, 130, 255);
			case 1:
				return IM_COL32(200, 60, 60, 255);
			case 2:
				return IM_COL32(160, 80, 200, 255);
			case 3:
				return IM_COL32(130, 20, 20, 255);
			case 4:
				return IM_COL32(230, 140, 40, 255);
			default:
				return IM_COL32(255, 0, 255, 255);
		}
	}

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

	ImVec2 tosp(const arpgui::cam& c, float x, float z) noexcept {
		return ImVec2(arpgui::tosx(c, x), arpgui::tosy(c, z));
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

	void drawarea(ImDrawList* dl, const arpg::snap& s, const arpg::tuning& tun, const arpgui::cam& c) noexcept {
		const arpg::ext ex = arpg::areaof(tun, s.scene);
		const ImVec2 tl(arpgui::tosx(c, -ex.w), arpgui::tosy(c, ex.d));
		const ImVec2 br(arpgui::tosx(c, ex.w), arpgui::tosy(c, -ex.d));
		dl->AddRect(tl, br, IM_COL32(90, 90, 90, 255), 0.0f, 0, 1.0f);
	}

	void drawground(ImDrawList* dl, const arpg::snap& s, const arpgui::cam& c) noexcept {
		if (s.scene != arpg::SINST)
			return;

		for (uint32_t i = 0; i < arpg::NGROUND; ++i) {
			const uint8_t k = s.ground.gkind[i];
			if (k == arpg::GEMPTY)
				continue;

			const float sx = arpgui::tosx(c, s.ground.gx[i]);
			const float sy = arpgui::tosy(c, s.ground.gz[i]);

			if (k == arpg::GSAND) {
				dl->AddRectFilled(ImVec2(sx - 3.0f, sy - 3.0f), ImVec2(sx + 3.0f, sy + 3.0f), IM_COL32(230, 190, 60, 255));
			} else if (k == arpg::GGEAR) {
				const ImVec2 a(sx - 4.0f, sy - 4.0f);
				const ImVec2 b(sx + 4.0f, sy + 4.0f);
				dl->AddRectFilled(a, b, rarcol(s.ground.grar[i]));
				dl->AddRect(a, b, IM_COL32(20, 20, 20, 255), 0.0f, 0, 1.0f);
			}
		}
	}

	void drawhaz(ImDrawList* dl, const arpg::snap& s, const arpgui::cam& c) noexcept {
		if (s.scene != arpg::SINST)
			return;

		const uint32_t n = s.nhz < arpg::NHAZ ? s.nhz : arpg::NHAZ;

		for (uint32_t h = 0; h < n; ++h) {
			const float p = arpg::clampf(s.hprog[h], 0.0f, 1.0f);
			const uint8_t alpha = static_cast<uint8_t>(40.0f + 150.0f * p);
			const ImU32 fill = elemcol(s.helem[h], alpha);
			const ImU32 line = elemcol(s.helem[h], 255);
			const float ox = s.hx[h];
			const float oz = s.hz[h];
			const float dx = s.hdx[h];
			const float dz = s.hdz[h];
			const float a = s.ha[h];
			const float b = s.hb[h];

			if (s.hshape[h] == arpg::HZCIRCLE) {
				const ImVec2 o = tosp(c, ox, oz);
				const float r = a * c.ppm;
				dl->AddCircleFilled(o, r, fill, 32);
				dl->AddCircle(o, r, line, 32, 1.0f);
			} else if (s.hshape[h] == arpg::HZLINE) {
				const float nx = -dz;
				const float nz = dx;
				const ImVec2 p0 = tosp(c, ox + nx * b, oz + nz * b);
				const ImVec2 p1 = tosp(c, ox + dx * a + nx * b, oz + dz * a + nz * b);
				const ImVec2 p2 = tosp(c, ox + dx * a - nx * b, oz + dz * a - nz * b);
				const ImVec2 p3 = tosp(c, ox - nx * b, oz - nz * b);
				dl->AddQuadFilled(p0, p1, p2, p3, fill);
				dl->AddQuad(p0, p1, p2, p3, line, 1.0f);
			} else if (s.hshape[h] == arpg::HZCONE) {
				const float base = std::atan2(dz, dx);
				const float half = std::acos(arpg::clampf(b, -1.0f, 1.0f));
				ImVec2 pts[18];
				pts[0] = tosp(c, ox, oz);

				for (int i = 0; i <= 16; ++i) {
					const float u = base + half - (2.0f * half) * (static_cast<float>(i) / 16.0f);
					pts[i + 1] = tosp(c, ox + a * std::cos(u), oz + a * std::sin(u));
				}

				for (int i = 0; i < 18; ++i)
					dl->PathLineTo(pts[i]);
				dl->PathFillConvex(fill);

				for (int i = 0; i < 18; ++i)
					dl->PathLineTo(pts[i]);
				dl->PathStroke(line, ImDrawFlags_Closed, 1.0f);
			}
		}
	}

	void drawnote(ImDrawList* dl, const arpg::snap& s, const arpgui::cam& c) noexcept {
		if (s.scene != arpg::SINST)
			return;

		const uint32_t n = s.nnote < arpg::NNOTE ? s.nnote : arpg::NNOTE;

		for (uint32_t i = 0; i < n; ++i) {
			const float sx = arpgui::tosx(c, s.bag.nx[i]);
			const float sy = arpgui::tosy(c, s.bag.nz[i]);
			const ImVec2 p0(sx, sy - 6.0f);
			const ImVec2 p1(sx + 6.0f, sy);
			const ImVec2 p2(sx, sy + 6.0f);
			const ImVec2 p3(sx - 6.0f, sy);
			dl->AddQuadFilled(p0, p1, p2, p3, IM_COL32(255, 70, 255, 255));
			dl->AddQuad(p0, p1, p2, p3, IM_COL32(20, 20, 20, 255), 1.0f);
		}
	}

	void drawproj(ImDrawList* dl, const arpg::snap& s, float a, const arpg::tuning& tun, const arpgui::cam& c) noexcept {
		const uint32_t n = s.npr < arpg::NPROJ ? s.npr : arpg::NPROJ;
		const float r0 = maxf(2.0f, tun.shotradius * c.ppm);
		const float r1 = maxf(3.0f, 0.2f * c.ppm);

		for (uint32_t q = 0; q < n; ++q) {
			const float x = arpgui::lerp(s.qx0[q], s.qx1[q], a);
			const float z = arpgui::lerp(s.qz0[q], s.qz1[q], a);
			const ImVec2 p(arpgui::tosx(c, x), arpgui::tosy(c, z));

			if (s.qside[q] == 0)
				dl->AddCircleFilled(p, r0, IM_COL32(255, 255, 255, 255), 8);
			else
				dl->AddCircleFilled(p, r1, IM_COL32(255, 140, 40, 255), 8);
		}
	}

	void drawen(ImDrawList* dl, const arpg::snap& s, float a, const arpg::tuning& tun, const arpgui::cam& c) noexcept {
		const uint32_t n = s.nen < arpg::NENEMY ? s.nen : arpg::NENEMY;
		const float fh = ImGui::GetFontSize();

		for (uint32_t e = 0; e < n; ++e) {
			const float x = arpgui::lerp(s.ex0[e], s.ex1[e], a);
			const float z = arpgui::lerp(s.ez0[e], s.ez1[e], a);
			const ImVec2 p(arpgui::tosx(c, x), arpgui::tosy(c, z));
			const uint8_t k = s.ekind[e];
			const float r = (k < arpg::NKIND ? tun.kind[k].radius : 0.4f) * c.ppm;

			dl->AddCircleFilled(p, r, encol(k), 16);

			if (s.estate[e] == arpg::ESWIND)
				dl->AddCircle(p, r + 3.0f, IM_COL32(255, 255, 255, 255), 16, 2.0f);
			else if (s.estate[e] == arpg::ESSTRIKE)
				dl->AddCircle(p, r + 3.0f, IM_COL32(255, 230, 80, 255), 16, 2.0f);

			const float bx0 = p.x - r;
			const float bx1 = p.x + r;
			const float by1 = p.y - r - 4.0f;
			const float by0 = by1 - 3.0f;
			dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx1, by1), IM_COL32(40, 40, 40, 255));

			const int32_t emax = s.emax[e];
			if (emax > 0 && s.elife[e] > 0) {
				const float frac = arpg::clampf(static_cast<float>(s.elife[e]) / static_cast<float>(emax), 0.0f, 1.0f);
				dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx0 + 2.0f * r * frac, by1), IM_COL32(80, 200, 80, 255));
			}

			if (s.estacks[e] > 0) {
				char buf[16];
				std::snprintf(buf, sizeof(buf), "+%u", static_cast<unsigned>(s.estacks[e]));
				dl->AddText(ImVec2(bx1 + 3.0f, by0 + 1.5f - fh * 0.5f), IM_COL32(140, 200, 255, 255), buf);
			}
		}
	}

	void drawpl(ImDrawList* dl, const arpg::snap& s, float a, const arpg::tuning& tun, const arpgui::cam& c) noexcept {
		const float px = arpgui::lerp(s.p0x, s.p1x, a);
		const float pz = arpgui::lerp(s.p0z, s.p1z, a);
		const ImVec2 pp(arpgui::tosx(c, px), arpgui::tosy(c, pz));
		const ImVec2 fp(arpgui::tosx(c, px + s.fx), arpgui::tosy(c, pz + s.fz));

		dl->AddCircleFilled(pp, tun.pradius * c.ppm, IM_COL32(60, 220, 230, 255), 16);
		dl->AddLine(pp, fp, IM_COL32(255, 255, 255, 255), 2.0f);

		const float dx = s.tx - s.p1x;
		const float dz = s.tz - s.p1z;
		if (dx * dx + dz * dz > 0.1f * 0.1f) {
			const float tx = arpgui::tosx(c, s.tx);
			const float ty = arpgui::tosy(c, s.tz);
			dl->AddLine(ImVec2(tx - 3.0f, ty), ImVec2(tx + 3.0f, ty), IM_COL32(255, 255, 255, 255), 1.0f);
			dl->AddLine(ImVec2(tx, ty - 3.0f), ImVec2(tx, ty + 3.0f), IM_COL32(255, 255, 255, 255), 1.0f);
		}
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

}

namespace arpgui {

	void draw(const arpg::snap& s, float t, const arpg::tuning& tun, const cam& c) noexcept {
		const ImVec2 ds = ImGui::GetIO().DisplaySize;
		const float a = s.nolerp ? 1.0f : t;

		if (ImDrawList* dl = ImGui::GetBackgroundDrawList()) {
			if (c.ppm > 0.0f) {
				drawarea(dl, s, tun, c);
				drawground(dl, s, c);
				drawhaz(dl, s, c);
				drawnote(dl, s, c);
				drawproj(dl, s, a, tun, c);
				drawen(dl, s, a, tun, c);
				drawpl(dl, s, a, tun, c);
			}
			drawboss(dl, s, tun, ds);
			drawover(dl, s, tun, ds);
		}

		drawhud(s, tun, ds);
	}

}
