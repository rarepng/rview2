#include <client/arpg/game.hpp>
#include <imgui.h>
#include <algorithm>
#include <cstdio>




namespace {

	const char* elemname(uint32_t e) noexcept {
		static constexpr const char* k[arpg::NELEM] = {"physical", "fire", "cold", "lightning"};
		return e < arpg::NELEM ? k[e] : k[0];
	}

	const char* basename(uint32_t b) noexcept {
		static constexpr const char* k[3] = {"weapon", "chest", "ring"};
		return b < 3 ? k[b] : k[0];
	}

	const char* rarname(uint32_t r) noexcept {
		static constexpr const char* k[3] = {"normal", "magic", "rare"};
		return r < 3 ? k[r] : k[0];
	}

	ImVec4 rarcol(uint32_t r) noexcept {
		switch (r) {
			case arpg::RMAGIC:
				return ImVec4(90.0f / 255.0f, 140.0f / 255.0f, 255.0f / 255.0f, 1.0f);
			case arpg::RRARE:
				return ImVec4(255.0f / 255.0f, 220.0f / 255.0f, 60.0f / 255.0f, 1.0f);
			default:
				return ImVec4(200.0f / 255.0f, 200.0f / 255.0f, 200.0f / 255.0f, 1.0f);
		}
	}

	bool fmtaff(char* buf, size_t n, uint32_t kind, int32_t val) noexcept {
		const int v = static_cast<int>(val);
		switch (kind) {
			case arpg::ALIFE:
				std::snprintf(buf, n, "+%d life", v);
				return true;
			case arpg::ADMG:
				std::snprintf(buf, n, "+%d%% damage", v);
				return true;
			case arpg::ASPEED:
				std::snprintf(buf, n, "+%d%% action speed", v);
				return true;
			case arpg::AFIRE:
				std::snprintf(buf, n, "+%d%% fire resistance", v);
				return true;
			case arpg::ACOLD:
				std::snprintf(buf, n, "+%d%% cold resistance", v);
				return true;
			case arpg::ALIGHT:
				std::snprintf(buf, n, "+%d%% lightning resistance", v);
				return true;
			default:
				return false;
		}
	}

	bool islive(const arpg::snap& s, uint32_t h) noexcept {
		const uint32_t g = arpg::hgen(h);
		return g != 0 && s.items.gen[arpg::hslot(h)] == g;
	}

	void itemhead(const arpg::snap& s, uint32_t h) noexcept {
		const uint32_t slot = arpg::hslot(h);
		const uint8_t rar = s.items.rar[slot];
		const uint8_t base = s.items.base[slot];
		const uint8_t flags = s.items.flags[slot];
		const char* note = (flags & arpg::INOTE) != 0 ? " notable" : "";

		char buf[128];
		if (base == arpg::BWEAPON) {
			std::snprintf(buf, sizeof(buf), "%s %s (%s)%s", rarname(rar), basename(base), elemname(flags & arpg::IELEM), note);
		} else {
			std::snprintf(buf, sizeof(buf), "%s %s%s", rarname(rar), basename(base), note);
		}
		ImGui::TextColored(rarcol(rar), "%s", buf);
	}

	void itemaffs(const arpg::snap& s, uint32_t h) noexcept {
		const uint32_t slot = arpg::hslot(h);
		const uint32_t na = s.items.naff[slot] <= 4 ? s.items.naff[slot] : 4u;
		if (na == 0)
			return;

		ImGui::Indent();
		for (uint32_t j = 0; j < na; ++j) {
			char buf[64];
			if (fmtaff(buf, sizeof(buf), s.items.akind[slot * 4 + j], s.items.aval[slot * 4 + j]))
				ImGui::TextUnformatted(buf);
		}
		ImGui::Unindent();
	}

	uint8_t eqslot(const arpg::snap& s, uint8_t base) noexcept {
		if (base == arpg::BWEAPON)
			return 0;
		if (base == arpg::BCHEST)
			return 1;
		return (islive(s, s.bag.eq[2]) && !islive(s, s.bag.eq[3])) ? 3 : 2;
	}

	void pbuild(const arpg::snap& s, const arpg::tuning& tun, arpgui::asks& out) noexcept {
		if (ImGui::Begin("build")) {
			ImGui::Text("points %u", static_cast<unsigned>(s.points));
			ImGui::Text("life %d   damage %+d%%   action speed %+d%%   weapon %s",
						static_cast<int>(s.ps.maxlife),
						static_cast<int>(s.ps.dmg),
						static_cast<int>(s.ps.asp),
						elemname(s.ps.welem));
			ImGui::Text("resist  fire %d%%  cold %d%%  lightning %d%%",
						static_cast<int>(s.ps.res[arpg::EFIRE]),
						static_cast<int>(s.ps.res[arpg::ECOLD]),
						static_cast<int>(s.ps.res[arpg::ELIGHT]));
			ImGui::Text("pierce  fire %d%%  cold %d%%  lightning %d%%",
						static_cast<int>(s.ps.pen[arpg::EFIRE]),
						static_cast<int>(s.ps.pen[arpg::ECOLD]),
						static_cast<int>(s.ps.pen[arpg::ELIGHT]));

			constexpr float cw = 480.0f;
			constexpr float ch = 240.0f;
			ImGui::InvisibleButton("tree", ImVec2(cw, ch));
			const bool clicked = ImGui::IsItemClicked();
			const bool hovered = ImGui::IsItemHovered();
			const ImVec2 p0 = ImGui::GetItemRectMin();
			ImDrawList* dl = ImGui::GetWindowDrawList();
			const uint32_t tree = s.build.tree;


			for (uint32_t n = 0; n < arpg::NNODE; ++n) {
				const ImVec2 pn(p0.x + tun.node[n].ux * cw, p0.y + tun.node[n].uy * ch);
				const bool an = (tree & (1u << n)) != 0;
				const uint32_t nbr = tun.node[n].nbr;

				for (uint32_t m = n + 1; m < arpg::NNODE; ++m) {
					if ((nbr & (1u << m)) == 0)
						continue;
					const ImVec2 pm(p0.x + tun.node[m].ux * cw, p0.y + tun.node[m].uy * ch);
					const bool both = an && (tree & (1u << m)) != 0;
					const ImU32 col = both ? IM_COL32(90, 200, 120, 255) : IM_COL32(70, 70, 70, 255);
					dl->AddLine(pn, pm, col, 2.0f);
				}
			}


			const ImVec2 mp = ImGui::GetIO().MousePos;
			uint32_t hit = arpg::NNODE;
			for (uint32_t n = 0; n < arpg::NNODE; ++n) {
				const auto& nd = tun.node[n];
				const ImVec2 pn(p0.x + nd.ux * cw, p0.y + nd.uy * ch);
				const float r = nd.kind == arpg::NDNOTABLE ? 11.0f : 7.0f;
				const bool allocd = (tree & (1u << n)) != 0;
				const bool can = !allocd && s.points > 0 && (tree == 0 || (nd.nbr & tree) != 0);
				const ImU32 col = allocd ? IM_COL32(90, 200, 120, 255) : (can ? IM_COL32(220, 200, 90, 255) : IM_COL32(100, 100, 100, 255));
				dl->AddCircleFilled(pn, r, col);

				const float dx = mp.x - pn.x;
				const float dy = mp.y - pn.y;
				if (dx * dx + dy * dy <= r * r)
					hit = n;
			}

			if (hovered && hit < arpg::NNODE) {
				const auto& nd = tun.node[hit];
				char b1[64], b2[64];
				const bool h1 = fmtaff(b1, sizeof(b1), nd.stat, nd.value);
				const bool h2 = fmtaff(b2, sizeof(b2), nd.stat2, nd.value2);
				if (h1 || h2) {
					ImGui::BeginTooltip();
					if (h1)
						ImGui::TextUnformatted(b1);
					if (h2)
						ImGui::TextUnformatted(b2);
					ImGui::EndTooltip();
				}
			}

			if (clicked && hit < arpg::NNODE && (tree & (1u << hit)) == 0) {
				arpg::cmd c{};
				c.kind = static_cast<uint8_t>(arpg::ckind::alloc);
				c.arg = static_cast<uint8_t>(hit);
				arpgui::ask(out, c);
			}

			for (uint32_t i = 0; i < arpg::NWISH; ++i) {
				ImGui::PushID(static_cast<int>(i));
				if ((s.build.wishes & (1u << i)) != 0) {
					ImGui::Text("wish %u  pierce %s %d%%, %s resistance -%d%%",
								static_cast<unsigned>(i + 1),
								elemname(s.build.wpen[i]),
								static_cast<int>(tun.wpenv),
								elemname(s.build.wdown[i]),
								static_cast<int>(tun.wdownv));
				} else {
					ImGui::AlignTextToFramePadding();
					ImGui::Text("wish %u", static_cast<unsigned>(i + 1));
					ImGui::SameLine();
					if (ImGui::Button("take")) {
						arpg::cmd c{};
						c.kind = static_cast<uint8_t>(arpg::ckind::wish);
						c.arg = static_cast<uint8_t>(i);
						arpgui::ask(out, c);
					}
					if (i == 0 && (s.quests & arpg::QKILLS) == 0) {
						ImGui::SameLine();
						ImGui::TextUnformatted("(needs quest 1)");
					}
				}
				ImGui::PopID();
			}
		}
		ImGui::End();
	}

	void pbag(const arpg::snap& s, arpgui::asks& out) noexcept {
		if (ImGui::Begin("bag")) {
			ImGui::TextUnformatted("gear");
			ImGui::PushID("gear");
			for (uint32_t g = 0; g < 4; ++g) {
				ImGui::PushID(static_cast<int>(g));
				const uint32_t h = s.bag.eq[g];
				const char* slotname = basename(arpg::eqbase(g));
				if (islive(s, h)) {
					ImGui::AlignTextToFramePadding();
					ImGui::TextUnformatted(slotname);
					ImGui::SameLine();
					itemhead(s, h);
					ImGui::SameLine();
					if (ImGui::Button("unequip")) {
						arpg::cmd c{};
						c.kind = static_cast<uint8_t>(arpg::ckind::unequip);
						c.arg = static_cast<uint8_t>(g);
						arpgui::ask(out, c);
					}
					itemaffs(s, h);
				} else {
					ImGui::Text("%s  -", slotname);
				}
				ImGui::PopID();
			}
			ImGui::PopID();

			ImGui::Separator();

			uint32_t n = 0;
			for (uint32_t i = 0; i < arpg::NINV; ++i) {
				if (s.bag.inv[i] != 0)
					++n;
			}
			ImGui::Text("inventory %u / %u", static_cast<unsigned>(n), static_cast<unsigned>(arpg::NINV));

			ImGui::PushID("inv");
			for (uint32_t i = 0; i < arpg::NINV; ++i) {
				const uint32_t h = s.bag.inv[i];
				if (!islive(s, h))
					continue;
				ImGui::PushID(static_cast<int>(i));
				ImGui::AlignTextToFramePadding();
				itemhead(s, h);
				ImGui::SameLine();
				if (ImGui::Button("equip")) {
					arpg::cmd c{};
					c.kind = static_cast<uint8_t>(arpg::ckind::equip);
					c.arg = eqslot(s, s.items.base[arpg::hslot(h)]);
					c.ref = h;
					arpgui::ask(out, c);
				}
				ImGui::SameLine();
				if (ImGui::Button("destroy")) {
					arpg::cmd c{};
					c.kind = static_cast<uint8_t>(arpg::ckind::destroy);
					c.ref = h;
					arpgui::ask(out, c);
				}
				itemaffs(s, h);
				ImGui::PopID();
			}
			ImGui::PopID();
		}
		ImGui::End();
	}

	void pshop(const arpg::snap& s, const arpg::tuning& tun, arpgui::asks& out) noexcept {
		if (ImGui::Begin("vendor")) {
			if (s.scene == arpg::SINST) {
				ImGui::TextUnformatted("the vendor is in the hub");
			} else {
				ImGui::Text("sand %lld", static_cast<long long>(s.sand));

				const uint32_t ns = tun.nstock <= arpg::NSTOCK ? tun.nstock : arpg::NSTOCK;
				bool any = false;
				for (uint32_t k = 0; k < ns; ++k) {
					const uint32_t h = s.bag.stock[k];
					if (!islive(s, h))
						continue;
					any = true;
					ImGui::PushID(static_cast<int>(k));
					ImGui::AlignTextToFramePadding();
					itemhead(s, h);
					ImGui::SameLine();
					ImGui::Text("%d sand", static_cast<int>(s.bag.price[k]));
					ImGui::SameLine();
					ImGui::BeginDisabled(s.sand < s.bag.price[k]);
					if (ImGui::Button("buy")) {
						arpg::cmd c{};
						c.kind = static_cast<uint8_t>(arpg::ckind::buy);
						c.arg = static_cast<uint8_t>(k);
						c.ref = h;
						arpgui::ask(out, c);
					}
					ImGui::EndDisabled();
					itemaffs(s, h);
					ImGui::PopID();
				}

				if (!any)
					ImGui::TextUnformatted("sold out");

				const uint32_t vp = tun.vper ? tun.vper : 1u;
				const uint32_t sec = (vp - s.wtick % vp) / arpg::HZ_STATIC;
				ImGui::Text("new stock in %u s", static_cast<unsigned>(sec));
			}
		}
		ImGui::End();
	}

	constexpr const char* kbases[3] = {"weapon", "chest", "ring"};
	constexpr const char* krars[3] = {"normal", "magic", "rare"};
	constexpr const char* kelems[arpg::NELEM] = {"physical", "fire", "cold", "lightning"};
	constexpr const char* kaffs[arpg::NAFF] = {"-", "life", "damage %", "action speed %", "fire res %", "cold res %", "lightning res %", "unused"};
	constexpr const char* kgear[4] = {"weapon", "chest", "ring", "ring 2"};

	bool combo8(const char* label, uint8_t& v, const char* const* items, int n) noexcept {
		int cur = v < n ? v : 0;
		if (!ImGui::Combo(label, &cur, items, n))
			return false;
		v = static_cast<uint8_t>(cur);
		return true;
	}

	void chload(arpg::chitem& it, const arpg::snap& s, uint32_t h, uint8_t to) noexcept {
		const uint32_t k = arpg::hslot(h);
		it.to = to;
		it.base = s.items.base[k];
		it.rar = s.items.rar[k];
		it.elem = static_cast<uint8_t>(s.items.flags[k] & arpg::IELEM);
		it.note = static_cast<uint8_t>((s.items.flags[k] & arpg::INOTE) != 0);
		it.naff = s.items.naff[k] < 4 ? s.items.naff[k] : uint8_t{4};
		for (uint32_t j = 0; j < 4; ++j) {
			it.akind[j] = s.items.akind[k * 4 + j];
			it.aval[j] = s.items.aval[k * 4 + j];
		}
	}

	void chrow(arpgui::cheatui& st, const arpg::snap& s, uint32_t h, uint8_t to) noexcept {
		if (!islive(s, h))
			return;
		ImGui::PushID(to);
		if (ImGui::SmallButton("edit"))
			chload(st.item, s, h, to);
		ImGui::SameLine();
		if (to >= arpg::CHEQ)
			ImGui::TextDisabled("%-6s", kgear[to - arpg::CHEQ]);
		else
			ImGui::TextDisabled("bag %2u", static_cast<unsigned>(to));
		ImGui::SameLine();
		itemhead(s, h);
		ImGui::PopID();
	}

	void chbody(const arpg::snap& s, const arpg::tuning& tun, arpgui::cheatui& st, arpgui::asks& out) noexcept {
		using arpg::cheatop;
		const auto send = [&out](cheatop op, uint32_t ref = 0) noexcept { arpgui::ask(out, arpg::chcmd(op, ref)); };

		ImGui::Text("sand %lld", static_cast<long long>(s.sand));
		ImGui::SetNextItemWidth(160.0f);
		ImGui::InputScalar("##sand", ImGuiDataType_S64, &st.sand);
		const auto sand = [&](bool add) noexcept {
			arpg::cmd c = arpg::chcmd(cheatop::sand, add ? 1u : 0u);
			arpg::bootput(c, static_cast<uint64_t>(st.sand));
			arpgui::ask(out, c);
		};
		ImGui::SameLine();
		if (ImGui::Button("set##sand"))
			sand(false);
		ImGui::SameLine();
		if (ImGui::Button("add##sand"))
			sand(true);

		const auto mode = [&](const char* label, uint8_t bit) noexcept {
			bool on = (s.cheat & bit) != 0;
			if (ImGui::Checkbox(label, &on))
				send(cheatop::mode, bit | (on ? uint32_t{bit} << 8 : 0u));
		};
		mode("god mode", arpg::CHGOD);
		ImGui::SameLine();
		mode("one-hit kills", arpg::CHONEHIT);

		ImGui::BeginDisabled(s.scrub == arpg::SCBACK);

		if (ImGui::CollapsingHeader("player", ImGuiTreeNodeFlags_DefaultOpen)) {
			ImGui::Text("level %u   xp %u   points %u", static_cast<unsigned>(s.level), static_cast<unsigned>(s.xp), static_cast<unsigned>(s.points));
			ImGui::SetNextItemWidth(160.0f);
			ImGui::InputScalar("##xp", ImGuiDataType_U32, &st.xp);
			ImGui::SameLine();
			if (ImGui::Button("add xp"))
				send(cheatop::xp, st.xp);
			ImGui::SameLine();
			ImGui::BeginDisabled(s.level >= arpg::NLEVEL);
			if (ImGui::Button("max level")) {
				const uint32_t top = tun.lvlxp[arpg::NLEVEL - 1];
				send(cheatop::xp, top > s.xp ? top - s.xp : 0u);
			}
			ImGui::EndDisabled();
			if (ImGui::Button("+1 point"))
				send(cheatop::points, 1u);
			ImGui::SameLine();
			ImGui::BeginDisabled(s.build.norder == 0);
			if (ImGui::Button("respec"))
				send(cheatop::respec);
			ImGui::EndDisabled();

			ImGui::Text("life %d / %d", static_cast<int>(s.life), static_cast<int>(s.maxlife));
			ImGui::SetNextItemWidth(160.0f);
			ImGui::InputScalar("##life", ImGuiDataType_S32, &st.life);
			ImGui::SameLine();
			if (ImGui::Button("set##life"))
				send(cheatop::life, static_cast<uint32_t>(st.life));
			ImGui::SameLine();
			if (ImGui::Button(s.dstate == arpg::DALIVE ? "heal###heal" : "revive###heal"))
				send(cheatop::life, static_cast<uint32_t>(INT32_MAX));
			ImGui::SameLine();
			if (ImGui::Button("kill##life"))
				send(cheatop::life, 0u);
		}

		if (ImGui::CollapsingHeader("world", ImGuiTreeNodeFlags_DefaultOpen)) {
			ImGui::BeginDisabled(s.scene != arpg::SINST || s.nen == 0);
			if (ImGui::Button("kill all"))
				send(cheatop::killall);
			ImGui::EndDisabled();
			ImGui::SameLine();
			if (ImGui::Button("finish quests"))
				send(cheatop::quests);
			ImGui::SameLine();
			if (ImGui::Button("restock vendor"))
				send(cheatop::restock);
		}

		if (ImGui::CollapsingHeader("items", ImGuiTreeNodeFlags_DefaultOpen)) {
			arpg::chitem& it = st.item;
			const bool gear = it.to >= arpg::CHEQ && it.to < arpg::CHEQ + 4;
			if (gear)
				it.base = arpg::eqbase(it.to - arpg::CHEQ);

			if (it.to == arpg::CHNEW) {
				ImGui::TextUnformatted("new item, into the first free bag slot");
			} else {
				if (gear)
					ImGui::Text("editing gear: %s", kgear[it.to - arpg::CHEQ]);
				else
					ImGui::Text("editing bag slot %u", static_cast<unsigned>(it.to));
				ImGui::SameLine();
				if (ImGui::SmallButton("new item instead"))
					it.to = arpg::CHNEW;
			}

			ImGui::BeginDisabled(gear);
			combo8("base", it.base, kbases, 3);
			ImGui::EndDisabled();
			combo8("rarity", it.rar, krars, 3);
			ImGui::BeginDisabled(it.base != arpg::BWEAPON);
			combo8("element", it.elem, kelems, static_cast<int>(arpg::NELEM));
			ImGui::EndDisabled();
			bool note = it.note != 0;
			if (ImGui::Checkbox("notable", &note))
				it.note = static_cast<uint8_t>(note);

			constexpr uint8_t none = 0, four = 4;
			ImGui::SliderScalar("affixes", ImGuiDataType_U8, &it.naff, &none, &four);
			for (uint32_t j = 0; j < it.naff && j < 4; ++j) {
				ImGui::PushID(static_cast<int>(j));
				ImGui::SetNextItemWidth(160.0f);
				combo8("##kind", it.akind[j], kaffs, static_cast<int>(arpg::NAFF));
				ImGui::SameLine();
				ImGui::SetNextItemWidth(90.0f);
				ImGui::DragScalar("##value", ImGuiDataType_S16, &it.aval[j], 0.25f);
				if (const arpg::taffix& a = tun.aff[it.akind[j] % arpg::NAFF]; a.weight != 0) {
					ImGui::SameLine();
					ImGui::TextDisabled("rolls %d..%d", static_cast<int>(a.lo), static_cast<int>(a.hi));
				}
				ImGui::PopID();
			}

			const bool full = it.to == arpg::CHNEW && std::ranges::find(s.bag.inv, 0u) == s.bag.inv.end();
			ImGui::BeginDisabled(full);
			if (ImGui::Button(it.to == arpg::CHNEW ? "give###put" : "write###put"))
				arpgui::ask(out, arpg::chput(it));
			ImGui::EndDisabled();
			if (full) {
				ImGui::SameLine();
				ImGui::TextDisabled("the bag is full");
			}

			ImGui::Separator();
			for (uint32_t g = 0; g < 4; ++g)
				chrow(st, s, s.bag.eq[g], static_cast<uint8_t>(arpg::CHEQ + g));
			for (uint32_t i = 0; i < arpg::NINV; ++i)
				chrow(st, s, s.bag.inv[i], static_cast<uint8_t>(i));
			if (ImGui::Button("empty the bag"))
				send(cheatop::clearinv);
		}

		ImGui::EndDisabled();
	}

}

namespace arpgui {

	void panels(const arpg::snap& s, const arpg::tuning& tun, const shown& w, asks& out) noexcept {
		if (w.build)
			pbuild(s, tun, out);
		if (w.bag)
			pbag(s, out);
		if (w.shop)
			pshop(s, tun, out);
	}

	void cheats(const arpg::snap& s, const arpg::tuning& tun, cheatui& st, asks& out) noexcept {
		if (!st.open)
			return;
		ImGui::SetNextWindowSize(ImVec2(480.0f, 640.0f), ImGuiCond_FirstUseEver);
		if (ImGui::Begin("cheats (F2)", &st.open)) {
			if ((s.cheat & arpg::CHALLOW) != 0)
				chbody(s, tun, st, out);
			else
				ImGui::TextDisabled("this run's boot command did not allow cheats");
		}
		ImGui::End();
	}

}
