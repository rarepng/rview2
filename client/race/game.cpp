#include <client/hooks.hpp>
#include <client/race/sim.hpp>
#include <client/race/tune.hpp>
#include <client/race/view.hpp>
#include <sim/simrt.hpp>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <imgui.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <ranges>
#include <utility>

namespace {

	constexpr const char* cfpath = "race.json";
	constexpr race::vcfg gvcfg{};

	enum key : uint32_t {
		kgas = 1u << 0,
		kbrake = 1u << 1,
		kleft = 1u << 2,
		kright = 1u << 3,
		khand = 1u << 4,
		kdive = 1u << 5,
		kclimb = 1u << 6,
		krleft = 1u << 7,
		krright = 1u << 8,
	};

	enum struct phase : uint8_t { none, ready, run, done };

	struct lastin {
		uint8_t held = 0;
		int8_t steer = 0, gas = 0, pitch = 0, roll = 0;

		bool operator==(const lastin&) const = default;
	};

	struct best {
		uint32_t runs = 0, air = 0;
		float vsq = 0.0f;
	};

	racesim gsim;
	simrt<racesim> gsimrt;
	const simsnap<racesim>* gsnap = nullptr;

	phase gphase = phase::none;
	uint32_t gkeys = 0;
	bool grestart = false;
	lastin glast{};
	uint16_t gseq = 0;
	uint64_t gframens = 0;

	race::conf gconf{.track = {}};
	uint32_t gtdirty = 0;
	bool gcopen = false;
	best gbest{};

	constexpr uint32_t keybit(SDL_Keycode k) noexcept {
		switch (k) {
			case SDLK_W:
				return kgas;
			case SDLK_S:
				return kbrake;
			case SDLK_A:
				return kleft;
			case SDLK_D:
				return kright;
			case SDLK_SPACE:
				return khand;
			case SDLK_UP:
				return kdive;
			case SDLK_DOWN:
				return kclimb;
			case SDLK_LEFT:
				return krleft;
			case SDLK_RIGHT:
				return krright;
			default:
				return 0;
		}
	}

	bool pushcmd(race::ckind k, race::cmd c = {}) noexcept {
		c.kind = std::to_underlying(k);
		c.seq = gseq++;
		return gsimrt.push(c);
	}

	void stopsim() noexcept {
		if (gphase != phase::run)
			return;

		gsimrt.stop();
		gphase = phase::done;
		gsnap = nullptr;
	}

	void cwindow(const race::snap& s) noexcept {
		constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;

		ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - 20.0f, 20.0f), ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));

		if (ImGui::Begin("car", nullptr, flags)) {
			for (const auto [i, f] : race::TF | std::views::enumerate) {
				if (ImGui::SliderFloat(f.name, &(gconf.tun.*f.m), f.lo, f.hi, "%.4g", ImGuiSliderFlags_AlwaysClamp))
					gtdirty |= 1u << i;
			}

			if (ImGui::Button("save") && !race::cfsave(cfpath, gconf))
				SDL_Log("race: %s did not save: %s", cfpath, SDL_GetError());

			ImGui::SameLine();

			if (ImGui::Button("defaults")) {
				gconf.tun = {};
				gtdirty = (1u << race::TF.size()) - 1;
			}

			ImGui::SameLine();
			grestart |= ImGui::Button("restart");

			ImGui::Text("top %.0f km/h", static_cast<double>(3.6f * std::sqrt(gbest.vsq)));
			ImGui::Text("longest air %.2f s", static_cast<double>(gbest.air) / race::HZ);

			for (const float x : s.comp)
				ImGui::ProgressBar(x / race::REST);
		}

		ImGui::End();
	}

}

void client::boot(rvkbucket& mvkobjs) {
	SDL_SetWindowTitle(mvkobjs.wind, "race");
	(void)race::cfload(cfpath, gconf);

	race::track t;

	if (!race::trload(gconf.track.c_str(), t)) {
		SDL_Log("race: %s did not load, taking the flat track", gconf.track.c_str());
		race::trflat(t = {});
	}

	if (!gsim.init(t, gconf.tun)) {
		SDL_Log("race: sim init failed, stopping here");
		return;
	}

	gphase = phase::ready;
	race::vboot(mvkobjs, t);
}

void client::event(rvkbucket& mvkobjs, const SDL_Event& e) {
	if (e.type != SDL_EVENT_KEY_DOWN && e.type != SDL_EVENT_KEY_UP)
		return;

	const SDL_Keycode k = e.key.key;
	const uint32_t bit = keybit(k);

	if (!e.key.down) {
		gkeys &= ~bit;
		return;
	}

	if (e.key.repeat || ImGui::GetIO().WantTextInput)
		return;

	gkeys |= bit;
	grestart |= k == SDLK_R;
	gcopen ^= k == SDLK_F1;

	if (k == SDLK_ESCAPE)
		mvkobjs.mshutdown = true;
}

void client::frame(rvkbucket& mvkobjs) {
	if (mvkobjs.mshutdown) {
		stopsim();
		return;
	}

	if (gphase == phase::ready) {
		simcfg c{};
		c.record = "race.rvj";
		c.journalcap = 1u << 21;
		c.hz = racesim::hz;

		pushcmd(race::ckind::boot, {.ref = gsim.boot});

		if (gsimrt.start(gsim, c)) {
			gphase = phase::run;
		} else {
			gphase = phase::done;
			SDL_Log("race: simrt start failed");
		}
	}

	if (gphase != phase::run)
		return;

	gsnap = &gsimrt.acquire();

	if (gsnap->tick == UINT64_MAX) {
		gsnap = nullptr;
		return;
	}

	const race::snap& s = gsnap->s;
	const auto [vx, vy, vz] = s.vel;

	if (gbest.runs != s.runs)
		gbest = {.runs = s.runs};

	gbest.air = std::max(gbest.air, s.air);
	gbest.vsq = std::max(gbest.vsq, vx * vx + vy * vy + vz * vz);

	const uint64_t now = SDL_GetTicksNS();
	const float dt = static_cast<float>(now - std::exchange(gframens, now)) * 1e-9f;

	race::vframe(mvkobjs, gsnap->s, static_cast<float>(gsimrt.alpha(gsnap->tick)), gvcfg, dt);

	const auto axis = [](uint32_t p, uint32_t m) static noexcept {
		return static_cast<int8_t>(127 * (((gkeys & p) != 0) - ((gkeys & m) != 0)));
	};

	const lastin in{
		.held = (gkeys & khand) != 0 ? race::HHAND : uint8_t{0},
		.steer = axis(kleft, kright),
		.gas = axis(kgas, kbrake),
		.pitch = axis(kdive, kclimb),
		.roll = axis(krright, krleft),
	};

	if (in != glast &&
		pushcmd(race::ckind::input, {.arg = in.held, .steer = in.steer, .gas = in.gas, .pitch = in.pitch, .roll = in.roll}))
		glast = in;

	for (; gtdirty != 0; gtdirty &= gtdirty - 1) {
		const auto i = static_cast<uint8_t>(std::countr_zero(gtdirty));

		if (!pushcmd(race::ckind::tune, {.arg = i, .ref = std::bit_cast<uint32_t>(gconf.tun.*race::TF[i].m)}))
			break;
	}

	if (grestart)
		grestart = !pushcmd(race::ckind::restart);
}

void client::ui(rvkbucket&, VkCommandBuffer) {
	if (!gsnap)
		return;

	constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs |
		ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;

	const race::snap& s = gsnap->s;
	const auto [vx, vy, vz] = s.vel;
	const uint64_t ms = uint64_t{s.rtick} * 1000u / race::HZ;

	ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f));

	if (ImGui::Begin("race", nullptr, flags)) {
		ImGui::Text("%.0f km/h", static_cast<double>(3.6f * std::sqrt(vx * vx + vy * vy + vz * vz)));
		ImGui::Text("%u:%02u.%03u",
					static_cast<unsigned>(ms / 60000u),
					static_cast<unsigned>(ms / 1000u % 60u),
					static_cast<unsigned>(ms % 1000u));
		ImGui::Text("under %u  ahead %u", s.under, s.ahead);
		ImGui::Text("air %.2f s", static_cast<double>(s.air) / race::HZ);
	}

	ImGui::End();

	if (gcopen)
		cwindow(s);
}

void client::quit(rvkbucket&) {
	if (gphase == phase::none)
		return;

	stopsim();
	race::vquit();
	gsim.quit();
}
