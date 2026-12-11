#include <client/arpg/debug_ui.hpp>
#include <cstdio>
#include <string_view>

namespace {
	bool drag_f(const char* label, float& v, float speed = 0.05f) noexcept {
		return ImGui::DragFloat(label, &v, speed, 0.0f, 0.0f, "%.4g");
	}

	bool drag_i(const char* label, int32_t& v) noexcept {
		int tmp = static_cast<int>(v);
		if (ImGui::DragInt(label, &tmp, 1.0f)) {
			v = static_cast<int32_t>(tmp);
			return true;
		}
		return false;
	}

	bool drag_u(const char* label, uint32_t& v) noexcept {
		return ImGui::DragScalar(label, ImGuiDataType_U32, &v, 1.0f);
	}

	bool combo_u(const char* label, uint32_t& v, const char* const* items, int count) noexcept {
		int cur = static_cast<int>(v);
		if (cur < 0 || cur >= count)
			cur = 0;
		if (ImGui::Combo(label, &cur, items, count)) {
			v = static_cast<uint32_t>(cur);
			return true;
		}
		return false;
	}

	void tick_hint(const char* name, uint32_t val, uint32_t hz) noexcept {
		const std::string_view sv(name);
		if (sv == "vper" || sv == "rdouble" || sv == "raccel" || sv == "rdrain" || sv == "rcatch") {
			const float sec = static_cast<float>(val) / static_cast<float>(hz ? hz : 1u);
			ImGui::SameLine();
			ImGui::TextDisabled("(~%.2f s)", static_cast<double>(sec));
		}
	}

	bool needs_restart(const arpgui::DebugUiState& st) noexcept {
		if (st.edit.hz != st.boot_hz)
			return true;
		for (uint32_t e = 0; e < arpg::NENC; ++e) {
			if (st.edit.enc[e].n != st.boot_enc_n[e])
				return true;
		}
		return false;
	}

	constexpr const char* kKindNames[arpg::NKIND] = {
		"0: Dummy", "1: Grunt", "2: Caster", "3: Brute", "4: Dog (Boss)", "5: Kind 5", "6: Kind 6", "7: Kind 7"};
	constexpr const char* kElemNames[arpg::NELEM] = {"Physical", "Fire", "Cold", "Lightning"};
	constexpr const char* kShapeNames[3] = {"Circle", "Line", "Cone"};
	constexpr const char* kPlaceNames[2] = {"Boss", "Target"};
	constexpr const char* kRarNames[3] = {"Normal", "Magic", "Rare"};
	constexpr const char* kBaseNames[3] = {"Weapon", "Chest", "Ring"};
	constexpr const char* kAffNames[arpg::NAFF] = {
		"0: None", "1: Life", "2: Damage %", "3: Action Speed %", "4: Fire Res %", "5: Cold Res %", "6: Light Res %", "7: Unused"};
	constexpr const char* kEncNames[arpg::NENC] = {"0: Dummy Grid", "1: Stress 64", "2: Waves", "3: Dog Boss"};
	constexpr const char* kNodeKindNames[2] = {"Minor", "Notable"};
}

#define UI_F(x)                                                                                                                                      \
	if (filter.PassFilter(#x))                                                                                                                       \
		dirty |= drag_f(#x, row.x);
#define UI_I(x)                                                                                                                                      \
	if (filter.PassFilter(#x))                                                                                                                       \
		dirty |= drag_i(#x, row.x);
#define UI_U(x)                                                                                                                                      \
	if (filter.PassFilter(#x))                                                                                                                       \
		dirty |= drag_u(#x, row.x);

#define UI_U_SCALAR(x)                                                                                                                               \
	if (filter.PassFilter(#x)) {                                                                                                                     \
		dirty |= drag_u(#x, row.x);                                                                                                                  \
		tick_hint(#x, row.x, st.edit.hz);                                                                                                            \
	}

#define UI_RAW_F(x) dirty |= drag_f(#x, row.x);
#define UI_RAW_I(x) dirty |= drag_i(#x, row.x);
#define UI_RAW_U(x) dirty |= drag_u(#x, row.x);

namespace arpgui {
	bool debug_ui(DebugUiState& st, arpgsim& sim, simrt<arpgsim>& rt, arpg::tuning& ui_tun, arpg3d::ViewConfig& vcfg) noexcept {
		if (!st.open)
			return false;

		bool dirty = false;
		bool restart_req = false;

		ImGui::SetNextWindowSize(ImVec2(560.0f, 680.0f), ImGuiCond_FirstUseEver);
		if (ImGui::Begin("ARPG Tuning & Debug", &st.open)) {
			bool is_paused = rt.paused.load(std::memory_order_relaxed);
			if (ImGui::Button(is_paused ? "Resume" : "Pause")) {
				is_paused = !is_paused;
				rt.paused.store(is_paused, std::memory_order_release);
				if (!is_paused)
					rt.wake();
			}
			ImGui::SameLine();
			if (ImGui::Button("Step +1")) {
				if (!is_paused) {
					is_paused = true;
					rt.paused.store(true, std::memory_order_release);
				}
				rt.step_ticks.fetch_add(1u, std::memory_order_acq_rel);
				rt.wake();
			}
			ImGui::SameLine();
			ImGui::SetNextItemWidth(160.0f);
			if (ImGui::SliderFloat("Timescale", &st.user_timescale, 0.05f, 3.0f, "%.2fx")) {
				rt.timescale.store(st.user_timescale, std::memory_order_relaxed);
			}
			constexpr float presets[5] = {0.1f, 0.25f, 0.5f, 1.0f, 2.0f};
			constexpr const char* plabels[5] = {"0.1x", "0.25x", "0.5x", "1x", "2x"};
			for (int i = 0; i < 5; ++i) {
				ImGui::SameLine();
				if (ImGui::SmallButton(plabels[i])) {
					st.user_timescale = presets[i];
					rt.timescale.store(st.user_timescale, std::memory_order_relaxed);
				}
			}

			const uint32_t hz_min = 15u;
			const uint32_t hz_max = 480u;
			ImGui::SetNextItemWidth(110.0f);
			if (ImGui::DragScalar("Tick Hz", ImGuiDataType_U32, &st.edit.hz, 1.0f, &hz_min, &hz_max))
				dirty = true;
			ImGui::SameLine();
			const bool restart_hi = needs_restart(st);
			if (restart_hi) {
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.68f, 0.12f, 1.0f));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.95f, 0.78f, 0.20f, 1.0f));
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.05f, 1.0f));
			}
			ImGui::BeginDisabled(!st.valid);
			if (ImGui::Button("Apply & Restart"))
				restart_req = true;
			ImGui::EndDisabled();
			if (restart_hi)
				ImGui::PopStyleColor(3);
			ImGui::SameLine();
			ImGui::TextDisabled("(NHIST=%u -> ~%.1f s)",
								static_cast<unsigned>(arpg::NHIST),
								static_cast<double>(arpg::NHIST) / static_cast<double>(st.edit.hz ? st.edit.hz : 1u));

			if (ImGui::Checkbox("Auto-Apply Live", &st.auto_apply) && st.auto_apply && st.valid)
				st.pending_apply = true;
			if (!st.auto_apply) {
				ImGui::SameLine();
				ImGui::BeginDisabled(!st.valid);
				if (ImGui::Button("Apply Live"))
					st.pending_apply = true;
				ImGui::EndDisabled();
			}
			ImGui::SameLine();
			if (ImGui::Button("Save arpg.json")) {
				if (arpg::tsave("arpg.json", st.edit))
					std::snprintf(st.status, sizeof(st.status), "Saved arpg.json");
				else
					std::snprintf(st.status, sizeof(st.status), "Failed to save arpg.json");
			}
			ImGui::SameLine();
			if (ImGui::Button("Reload arpg.json")) {
				arpg::tuning loaded = st.edit;
				if (arpg::tload("arpg.json", loaded)) {
					st.edit = loaded;
					dirty = true;
					std::snprintf(st.status, sizeof(st.status), "Reloaded arpg.json");
				} else {
					std::snprintf(st.status, sizeof(st.status), "Failed to reload arpg.json");
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Reset Defaults")) {
				arpg::tdefault(st.edit);
				dirty = true;
				std::snprintf(st.status, sizeof(st.status), "Reset to defaults");
			}

			if (st.status[0] != '\0')
				ImGui::TextDisabled("%s", st.status);
			if (!st.valid)
				ImGui::TextColored(ImVec4(1.0f, 0.30f, 0.30f, 1.0f), "Invalid tuning (check log) - not applied");

			ImGui::Separator();

			if (ImGui::BeginTabBar("arpg_debug_tabs")) {
				if (ImGui::BeginTabItem("Scalars")) {
					st.scalar_filter.Draw("Filter", 240.0f);
					ImGui::Separator();
					ImGui::BeginChild("scalars_scroll");
					auto& filter = st.scalar_filter;
					auto& row = st.edit;
					ARPG_TSCALAR(UI_F, UI_I, UI_U_SCALAR)
					ImGui::EndChild();
					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem("Enemies & Boss")) {
					ImGui::Combo("Enemy Kind", &st.sel_kind, kKindNames, static_cast<int>(arpg::NKIND));
					const uint32_t k = static_cast<uint32_t>(st.sel_kind);
					ImGui::Separator();
					ImGui::BeginChild("enemy_scroll");

					if (ImGui::CollapsingHeader("Stats (tkind)", ImGuiTreeNodeFlags_DefaultOpen)) {
						ImGui::PushID("tkind");
						auto& row = st.edit.kind[k];
						ARPG_TKIND(UI_RAW_F, UI_RAW_I, UI_RAW_U)
						bool inert = (row.flags & arpg::KINERT) != 0;
						bool elite = (row.flags & arpg::KELITE) != 0;
						bool boss = (row.flags & arpg::KBOSS) != 0;
						if (ImGui::Checkbox("KINERT", &inert)) {
							row.flags = inert ? (row.flags | arpg::KINERT) : (row.flags & ~arpg::KINERT);
							dirty = true;
						}
						ImGui::SameLine();
						if (ImGui::Checkbox("KELITE", &elite)) {
							row.flags = elite ? (row.flags | arpg::KELITE) : (row.flags & ~arpg::KELITE);
							dirty = true;
						}
						ImGui::SameLine();
						if (ImGui::Checkbox("KBOSS", &boss)) {
							row.flags = boss ? (row.flags | arpg::KBOSS) : (row.flags & ~arpg::KBOSS);
							dirty = true;
						}
						ImGui::PopID();
					}

					if (ImGui::CollapsingHeader("Attack (tattack)", ImGuiTreeNodeFlags_DefaultOpen)) {
						ImGui::PushID("tattack");
						auto& row = st.edit.atk[k];
						dirty |= combo_u("Element", row.elem, kElemNames, static_cast<int>(arpg::NELEM));
#define UI_ATK_U(x)                                                                                                                                  \
	if (std::string_view(#x) != "elem")                                                                                                              \
		dirty |= drag_u(#x, row.x);
						ARPG_TATTACK(UI_RAW_F, UI_RAW_I, UI_ATK_U)
#undef UI_ATK_U
						ImGui::PopID();
					}

					if (ImGui::CollapsingHeader("Elemental Resistances (eres)", ImGuiTreeNodeFlags_DefaultOpen)) {
						ImGui::PushID("eres");
						for (uint32_t e = 0; e < arpg::NELEM; ++e) {
							int v = static_cast<int>(st.edit.eres[k][e]);
							if (ImGui::SliderInt(kElemNames[e], &v, -100, 100, "%d%%")) {
								st.edit.eres[k][e] = static_cast<int32_t>(v);
								dirty = true;
							}
						}
						ImGui::PopID();
					}

					if (ImGui::CollapsingHeader("Boss Hazards Mask (khaz)", ImGuiTreeNodeFlags_DefaultOpen)) {
						ImGui::PushID("khaz");
						for (uint32_t h = 0; h < arpg::NHKIND; ++h) {
							bool on = (st.edit.khaz[k] & (1u << h)) != 0;
							char lbl[32];
							std::snprintf(lbl, sizeof(lbl), "Hazard %u", static_cast<unsigned>(h));
							if (h > 0)
								ImGui::SameLine();
							if (ImGui::Checkbox(lbl, &on)) {
								st.edit.khaz[k] = on ? (st.edit.khaz[k] | (1u << h)) : (st.edit.khaz[k] & ~(1u << h));
								dirty = true;
							}
						}
						ImGui::PopID();
					}

					ImGui::EndChild();
					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem("Hazards")) {
					char hlabel[32];
					std::snprintf(hlabel, sizeof(hlabel), "Hazard %d", st.sel_hk);
					if (ImGui::BeginCombo("Hazard Kind", hlabel)) {
						for (int h = 0; h < static_cast<int>(arpg::NHKIND); ++h) {
							char item[32];
							std::snprintf(item, sizeof(item), "Hazard %d", h);
							if (ImGui::Selectable(item, st.sel_hk == h))
								st.sel_hk = h;
						}
						ImGui::EndCombo();
					}
					ImGui::Separator();
					auto& row = st.edit.hk[static_cast<uint32_t>(st.sel_hk)];
					dirty |= combo_u("shape", row.shape, kShapeNames, 3);
					dirty |= combo_u("place", row.place, kPlaceNames, 2);
					dirty |= combo_u("elem", row.elem, kElemNames, static_cast<int>(arpg::NELEM));
#define UI_HK_U(x)                                                                                                                                   \
	if (std::string_view(#x) != "shape" && std::string_view(#x) != "place" && std::string_view(#x) != "elem")                                        \
		dirty |= drag_u(#x, row.x);
					ARPG_THKIND(UI_RAW_F, UI_RAW_I, UI_HK_U)
#undef UI_HK_U
					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem("Items & Tree")) {
					ImGui::BeginChild("items_tree_scroll");

					if (ImGui::CollapsingHeader("Affixes (aff[1..7])", ImGuiTreeNodeFlags_DefaultOpen)) {
						for (uint32_t a = 1; a < arpg::NAFF; ++a) {
							ImGui::PushID(static_cast<int>(a));
							if (ImGui::TreeNode(kAffNames[a])) {
								auto& row = st.edit.aff[a];
								ARPG_TAFFIX(UI_RAW_F, UI_RAW_I, UI_RAW_U)
								ImGui::TreePop();
							}
							ImGui::PopID();
						}
					}

					if (ImGui::CollapsingHeader("Rarity Weights & Vendor (rarw / vprice / vrarw)", ImGuiTreeNodeFlags_DefaultOpen)) {
						ImGui::PushID("rarw");
						ImGui::TextUnformatted("Drop Rarity Weights");
						for (uint32_t r = 0; r < 3; ++r)
							dirty |= drag_u(kRarNames[r], st.edit.rarw[r]);
						ImGui::PopID();

						ImGui::PushID("vprice");
						ImGui::TextUnformatted("Vendor Base Price");
						for (uint32_t r = 0; r < 3; ++r)
							dirty |= drag_i(kRarNames[r], st.edit.vprice[r]);
						ImGui::PopID();

						ImGui::PushID("vrarw");
						ImGui::TextUnformatted("Vendor Rarity Weights");
						for (uint32_t r = 0; r < 3; ++r)
							dirty |= drag_u(kRarNames[r], st.edit.vrarw[r]);
						ImGui::PopID();
					}

					if (ImGui::CollapsingHeader("Base Affix Masks (bmask)", ImGuiTreeNodeFlags_DefaultOpen)) {
						for (uint32_t b = 0; b < 3; ++b) {
							ImGui::PushID(static_cast<int>(b));
							ImGui::TextUnformatted(kBaseNames[b]);
							for (uint32_t a = 1; a < arpg::NAFF; ++a) {
								bool on = (st.edit.bmask[b] & (1u << a)) != 0;
								if (a > 1 && a != 4)
									ImGui::SameLine();
								if (ImGui::Checkbox(kAffNames[a], &on)) {
									st.edit.bmask[b] = on ? (st.edit.bmask[b] | (1u << a)) : (st.edit.bmask[b] & ~(1u << a));
									dirty = true;
								}
							}
							ImGui::PopID();
						}
					}

					if (ImGui::CollapsingHeader("Level XP Thresholds (lvlxp)")) {
						ImGui::PushID("lvlxp");
						for (uint32_t l = 0; l < arpg::NLEVEL; ++l) {
							char lbl[32];
							std::snprintf(lbl, sizeof(lbl), "Level %u XP", static_cast<unsigned>(l + 1));
							dirty |= drag_u(lbl, st.edit.lvlxp[l]);
						}
						ImGui::PopID();
					}

					if (ImGui::CollapsingHeader("Passive Tree Nodes (node[0..31])", ImGuiTreeNodeFlags_DefaultOpen)) {
						ImGui::SliderInt("Node Index", &st.sel_node, 0, static_cast<int>(arpg::NNODE - 1));
						const uint32_t n = static_cast<uint32_t>(st.sel_node);
						auto& row = st.edit.node[n];
						ImGui::PushID("node_edit");
						dirty |= combo_u("kind", row.kind, kNodeKindNames, 2);
						dirty |= combo_u("stat", row.stat, kAffNames, static_cast<int>(arpg::NAFF));
						dirty |= drag_i("value", row.value);
						dirty |= combo_u("stat2", row.stat2, kAffNames, static_cast<int>(arpg::NAFF));
						dirty |= drag_i("value2", row.value2);
						dirty |= drag_f("ux", row.ux, 0.01f);
						dirty |= drag_f("uy", row.uy, 0.01f);
						if (ImGui::TreeNode("Symmetric Neighbors (nbr)")) {
							for (uint32_t m = 0; m < arpg::NNODE; ++m) {
								if (m == n)
									continue;
								if ((m % 8) != 0)
									ImGui::SameLine();
								bool linked = (row.nbr & (1u << m)) != 0;
								char lbl[16];
								std::snprintf(lbl, sizeof(lbl), "%u", static_cast<unsigned>(m));
								if (ImGui::Checkbox(lbl, &linked)) {
									if (linked) {
										row.nbr |= (1u << m);
										st.edit.node[m].nbr |= (1u << n);
									} else {
										row.nbr &= ~(1u << m);
										st.edit.node[m].nbr &= ~(1u << n);
									}
									dirty = true;
								}
							}
							ImGui::TreePop();
						}
						ImGui::PopID();
					}

					ImGui::EndChild();
					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem("Encounters")) {
					ImGui::Combo("Encounter", &st.sel_enc, kEncNames, static_cast<int>(arpg::NENC));
					const uint32_t e = static_cast<uint32_t>(st.sel_enc);
					const uint32_t sp_min = 0u;
					const uint32_t sp_max = arpg::NSPAWN;
					if (ImGui::DragScalar("Spawn Count (n)", ImGuiDataType_U32, &st.edit.enc[e].n, 0.25f, &sp_min, &sp_max))
						dirty = true;
					ImGui::TextDisabled("Changing spawn count requires Apply & Restart (or reopening a portal).");
					ImGui::Separator();

					ImGui::BeginChild("enc_scroll");
					const uint32_t count = st.edit.enc[e].n <= arpg::NSPAWN ? st.edit.enc[e].n : arpg::NSPAWN;
					for (uint32_t i = 0; i < count; ++i) {
						ImGui::PushID(static_cast<int>(i));
						char hdr[64];
						const uint32_t pk = st.edit.enc[e].pt[i].kind;
						const char* kname = pk < arpg::NKIND ? kKindNames[pk] : "?";
						std::snprintf(hdr, sizeof(hdr), "Point %u (%s)", static_cast<unsigned>(i), kname);
						if (ImGui::TreeNode(hdr)) {
							auto& row = st.edit.enc[e].pt[i];
							dirty |= combo_u("kind", row.kind, kKindNames, static_cast<int>(arpg::NKIND));
#define UI_PT_U(x)                                                                                                                                   \
	if (std::string_view(#x) != "kind")                                                                                                              \
		dirty |= drag_u(#x, row.x);
							ARPG_TPOINT(UI_RAW_F, UI_RAW_I, UI_PT_U)
#undef UI_PT_U
							ImGui::TreePop();
						}
						ImGui::PopID();
					}
					ImGui::EndChild();
					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem("3D View & Rewind Feel")) {
					if (ImGui::Button("Reset View Defaults"))
						vcfg = arpg3d::ViewConfig{};
					ImGui::Separator();

					ImGui::TextUnformatted("Camera");
					ImGui::SliderFloat("camY", &vcfg.camY, 4.0f, 45.0f, "%.2f");
					ImGui::SliderFloat("camZ", &vcfg.camZ, 2.0f, 35.0f, "%.2f");
					ImGui::SliderFloat("fovDeg", &vcfg.fovDeg, 20.0f, 90.0f, "%.1f");
					ImGui::DragFloat("nearZ", &vcfg.nearZ, 0.05f, 0.05f, 10.0f, "%.2f");
					ImGui::DragFloat("farZ", &vcfg.farZ, 1.0f, 20.0f, 1000.0f, "%.1f");

					ImGui::Separator();
					ImGui::TextUnformatted("Rewind Feel");
					ImGui::SliderFloat("rewindFovAdd", &vcfg.rewindFovAdd, -15.0f, 25.0f, "%.2f");
					ImGui::SliderFloat("rewindDollyY", &vcfg.rewindDollyY, -10.0f, 10.0f, "%.2f");
					ImGui::SliderFloat("rewindDollyZ", &vcfg.rewindDollyZ, -10.0f, 10.0f, "%.2f");
					ImGui::SliderFloat("wallShakeAmp", &vcfg.wallShakeAmp, 0.0f, 2.0f, "%.2f");
					ImGui::SliderFloat("releaseSlowMoScale", &vcfg.releaseSlowMoScale, 0.05f, 1.0f, "%.2f");
					ImGui::SliderFloat("releaseRampSec", &vcfg.releaseRampSec, 0.0f, 1.0f, "%.2f");
					ImGui::SliderFloat("paradoxPopSec", &vcfg.paradoxPopSec, 0.0f, 1.5f, "%.2f");
					ImGui::SliderFloat("paradoxPopScale", &vcfg.paradoxPopScale, 0.0f, 1.5f, "%.2f");
					ImGui::SliderFloat("lootPullSec", &vcfg.lootPullSec, 0.02f, 0.6f, "%.2f");

					ImGui::Separator();
					ImGui::TextUnformatted("Debug Toggles");
					ImGui::Checkbox("showArenaBorder", &vcfg.showArenaBorder);
					ImGui::Checkbox("showMoveCrosshair", &vcfg.showMoveCrosshair);
					ImGui::Checkbox("showEnemyBars", &vcfg.showEnemyBars);
					ImGui::Checkbox("showGhostTether", &vcfg.showGhostTether);
					ImGui::EndTabItem();
				}

				ImGui::EndTabBar();
			}
		}
		ImGui::End();

		if (dirty) {
			st.valid = arpgsim::validate(st.edit);
			if (st.auto_apply && st.valid)
				st.pending_apply = true;
		}
		if (st.pending_apply && st.valid && !restart_req) {
			if (sim.push_tuning(st.edit)) {
				const uint32_t cur_hz = ui_tun.hz;
				ui_tun = st.edit;
				ui_tun.hz = cur_hz;
				st.pending_apply = false;
			}
		}

		return restart_req && st.valid;
	}
}

#undef UI_F
#undef UI_I
#undef UI_U
#undef UI_U_SCALAR
#undef UI_RAW_F
#undef UI_RAW_I
#undef UI_RAW_U