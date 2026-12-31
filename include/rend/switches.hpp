#pragma once
#include <SDL3/SDL_log.h>
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <imgui.h>
#include <iterator>
#include <ranges>
#include <rend/envlight.hpp>
#include <rend/rays.hpp>
#include <string_view>
#include <utility>
#include "../../shaders/shared.h"

enum struct pview : uint32_t { off = 0, depth = VIEWDEPTH, rays = VIEWRAYS, normal = VIEWNORMAL, lift = VIEWLIFT, count };
inline constexpr const char* pviewname[] = {"off", "depth", "rays", "normal", "lift"};
static_assert(std::size(pviewname) == std::to_underlying(pview::count));

struct pswitch {
	pview view = pview::off;
	bool structs = false;
	bool light = false;
};
inline pswitch g_switch{};

struct sname {
	const char* name;
	bool pswitch::* on;
	bool ray;
};
inline constexpr sname snames[] = {{"structures", &pswitch::structs, true}, {"light", &pswitch::light, false}};

inline void swargs(int argc, char** argv) noexcept {
	for (int i = 1; i < argc; ++i) {
		const std::string_view arg{argv[i]};

		if (arg == "--norays")
			rays::never = true;

		if (arg == "--on") {
			const std::string_view name = ++i < argc ? argv[i] : "";
			const auto hit = std::ranges::find(snames, name, [](const sname& s) { return std::string_view{s.name}; });

			if (hit != std::end(snames)) {
				g_switch.*hit->on = true;
				continue;
			}

			SDL_Log("--on: no switch called \"%.*s\", there are:", static_cast<int>(name.size()), name.data());
			for (const sname& s : snames)
				SDL_Log("  %s", s.name);

			continue;
		}

		if (arg == "--dirs") {
			const std::string_view num = ++i < argc ? argv[i] : "";
			uint32_t n = 0;

			if (std::from_chars(num.begin(), num.end(), n).ptr == num.end() && n >= 1 && n <= ENVLIGHTS) {
				g_light.dirs = n;
				continue;
			}

			SDL_Log("--dirs: \"%.*s\" is no number from 1 to %u", static_cast<int>(num.size()), num.data(), ENVLIGHTS);
			continue;
		}

		if (arg != "--view")
			continue;

		const std::string_view name = ++i < argc ? argv[i] : "";
		const auto hit = std::ranges::find(pviewname, name, [](const char* n) { return std::string_view{n}; });

		if (hit != std::end(pviewname)) {
			g_switch.view = static_cast<pview>(hit - std::begin(pviewname));
			continue;
		}

		g_switch.view = pview::off;
		SDL_Log("--view: no view called \"%.*s\", there are:", static_cast<int>(name.size()), name.data());
		for (const char* n : pviewname)
			SDL_Log("  %s", n);
	}
}

inline void swui() noexcept {
	ImGui::SetNextWindowCollapsed(true, ImGuiCond_FirstUseEver);

	if (ImGui::Begin("passes")) {
		if (ImGui::BeginCombo("view", pviewname[std::to_underlying(g_switch.view)])) {
			for (const auto [i, name] : std::views::enumerate(pviewname)) {
				const pview v = static_cast<pview>(i);

				if (v == pview::rays && !rays::on)
					continue;

				if (ImGui::Selectable(name, v == g_switch.view))
					g_switch.view = v;
			}

			ImGui::EndCombo();
		}

		for (const sname& s : snames) {
			ImGui::BeginDisabled(s.ray && !rays::on);
			ImGui::Checkbox(s.name, &(g_switch.*s.on));
			ImGui::EndDisabled();
		}

		if (ImGui::CollapsingHeader("light##knobs")) {
			constexpr uint32_t one = 1;
			ImGui::SliderFloat("amount", &g_light.amount, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderScalar("dirs", ImGuiDataType_U32, &g_light.dirs, &one, &ENVLIGHTS, nullptr, ImGuiSliderFlags_AlwaysClamp);
		}
	}

	ImGui::End();
}
