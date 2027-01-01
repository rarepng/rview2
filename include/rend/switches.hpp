#pragma once
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>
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

enum struct pview : uint32_t { off = 0, depth = VIEWDEPTH, rays = VIEWRAYS, normal = VIEWNORMAL, lift = VIEWLIFT, mask = VIEWMASK, count };
inline constexpr const char* pviewname[] = {"off", "depth", "rays", "normal", "lift", "mask"};
static_assert(std::size(pviewname) == std::to_underlying(pview::count));

struct pswitch {
	pview view = pview::off;
	bool structs = false;
	bool light = false;
	bool shadows = false;
	bool avatars = false;
};
inline pswitch g_switch{};
inline uint64_t pickeep = 10'000;
inline uint64_t structkeep = 10'000;
inline uint64_t skinkeep = 10'000;
inline uint64_t g_flip = 0;

inline bool shadowed() noexcept {
	return rays::on && g_switch.light && g_switch.shadows;
}

struct sname {
	const char* name;
	bool pswitch::* on;
	bool ray;
};
inline constexpr sname snames[] = {{"structures", &pswitch::structs, true},
								   {"light", &pswitch::light, false},
								   {"shadows", &pswitch::shadows, true},
								   {"avatars", &pswitch::avatars, false}};

struct aknobs {
	uint32_t posekeep = 1'000;
	uint32_t skinmb = 256;
	uint32_t reach = 10;
	uint32_t structtris = 1'500;
	uint32_t structmb = 256;
};
inline aknobs g_aknobs{};

struct aname {
	const char* name;
	uint32_t aknobs::* at;
	uint32_t least;
	uint32_t most;
	const char* unit;
};
inline constexpr aname anames[] = {{"posekeep", &aknobs::posekeep, 0, 60'000, "%u ms"},
								   {"skinmb", &aknobs::skinmb, 0, 4'000, "%u MB"},
								   {"reach", &aknobs::reach, 0, 1'000, "%u m"},
								   {"structtris", &aknobs::structtris, 0, 100'000, "%u k"},
								   {"structmb", &aknobs::structmb, 0, 8'000, "%u MB"}};

struct acount {
	uint32_t ninst = 0;
	uint32_t nposes = 0;
	uint32_t nplaces = 0;
	uint32_t nblocks = 0;
	uint32_t nslots = 0;
	uint32_t mb = 0;
	uint32_t nseen = 0;
	uint32_t nfull = 0;
	uint32_t ncasts = 0;
	uint32_t nbodies = 0;
	uint32_t ntris = 0;
	uint32_t nups = 0;
	float bodymb = 0.0f;
};
inline acount g_acount{};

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

		if (const bool keep = arg == "--keep"; keep || arg == "--flip") {
			const std::string_view num = ++i < argc ? argv[i] : "";
			const uint32_t least = keep ? 0 : 1;
			uint32_t n = 0;

			if (const auto got = std::from_chars(num.begin(), num.end(), n); got && got.ptr == num.end() && n >= least && n <= 3600) {
				if (keep)
					pickeep = structkeep = skinkeep = n * 1000;
				else
					g_flip = n * 1000;

				continue;
			}

			SDL_Log("%s: \"%.*s\" is no whole number from %u to 3600", arg.data(), static_cast<int>(num.size()), num.data(), least);
			continue;
		}

		const auto knob = std::ranges::find_if(anames, [&](const aname& a) { return arg.starts_with("--") && arg.substr(2) == a.name; });

		if (knob != std::end(anames)) {
			const std::string_view num = ++i < argc ? argv[i] : "";
			uint32_t n = 0;

			if (const auto got = std::from_chars(num.begin(), num.end(), n); got && got.ptr == num.end() && n >= knob->least && n <= knob->most) {
				g_aknobs.*knob->at = n;
				continue;
			}

			SDL_Log("%s: \"%.*s\" is no whole number from %u to %u", arg.data(), static_cast<int>(num.size()), num.data(), knob->least, knob->most);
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

inline void swflip() noexcept {
	static pswitch other{};
	static uint64_t next = 0;

	if (g_flip == 0)
		return;

	const uint64_t now = SDL_GetTicks();

	if (now < next)
		return;

	if (next != 0)
		std::swap(g_switch, other);

	next = now + g_flip;
}

inline void swui() noexcept {
	ImGui::SetNextWindowCollapsed(true, ImGuiCond_FirstUseEver);

	if (ImGui::Begin("passes")) {
		if (ImGui::BeginCombo("view", pviewname[std::to_underlying(g_switch.view)])) {
			for (const auto [i, name] : std::views::enumerate(pviewname)) {
				const pview v = static_cast<pview>(i);

				if ((v == pview::rays || v == pview::mask) && !rays::on)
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

		if (ImGui::CollapsingHeader("avatars##knobs")) {
			for (const aname& a : anames)
				ImGui::SliderScalar(a.name, ImGuiDataType_U32, &(g_aknobs.*a.at), &a.least, &a.most, a.unit, ImGuiSliderFlags_AlwaysClamp);

			ImGui::Text("%u instances bend, %u poses, %u places", g_acount.ninst, g_acount.nposes, g_acount.nplaces);
			ImGui::Text("%u poses are seen, %u more cast, %.1f MB", g_acount.nseen, g_acount.ncasts, g_acount.nblocks / 1024.0);
			ImGui::Text("%u have room, %.1f of %u MB", g_acount.nslots, g_acount.nfull / 1024.0, g_acount.mb);
			ImGui::Text("%u structures, %.1f of %u MB, %.0f of %u k triangles",
						g_acount.nbodies,
						g_acount.bodymb,
						g_aknobs.structmb,
						g_acount.ntris / 1000.0,
						g_aknobs.structtris);
			ImGui::Text("%.0f k triangles updated", g_acount.nups / 1000.0);
		}
	}

	ImGui::End();
}
