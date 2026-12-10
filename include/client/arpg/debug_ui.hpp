#pragma once
#include <client/arpg/sim.hpp>
#include <client/arpg/view3d.hpp>
#include <sim/simrt.hpp>
#include <imgui.h>
#include <array>
#include <cstdint>

namespace arpgui {
	struct DebugUiState {
		bool open = false;
		bool auto_apply = true;
		bool valid = true;
		bool pending_apply = false;
		float user_timescale = 1.0f;
		int sel_kind = 0;
		int sel_hk = 0;
		int sel_node = 0;
		int sel_enc = 0;
		uint32_t boot_hz = arpg::HZ;
		std::array<uint32_t, arpg::NENC> boot_enc_n{};
		arpg::tuning edit{};
		ImGuiTextFilter scalar_filter{};
		char status[96] = "";

		void sync_boot(const arpg::tuning& t) noexcept {
			boot_hz = t.hz;
			for (uint32_t e = 0; e < arpg::NENC; ++e)
				boot_enc_n[e] = t.enc[e].n;
		}

		void init(const arpg::tuning& t) noexcept {
			edit = t;
			valid = arpgsim::validate(edit);
			pending_apply = false;
			status[0] = '\0';
			sync_boot(t);
		}
	};

	// Returns true when the user requests Apply & Restart with a valid tuning.
	bool debug_ui(DebugUiState& st,
				  arpgsim& sim,
				  simrt<arpgsim>& rt,
				  arpg::tuning& ui_tun,
				  arpg3d::ViewConfig& vcfg) noexcept;
}