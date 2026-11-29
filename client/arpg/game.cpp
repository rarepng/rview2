#include <client/arpg/game.hpp>
#include <client/hooks.hpp>
#include <sim/simrt.hpp>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <imgui.h>
#include <cinttypes>
#include <cstdint>

namespace {


	constexpr uint8_t bmove = SDL_BUTTON_LEFT;
	constexpr uint8_t bprimary = SDL_BUTTON_RIGHT;
	constexpr SDL_Keycode kcone = SDLK_Q;
	constexpr SDL_Keycode krewind = SDLK_Z;
	constexpr SDL_Keycode kpickup = SDLK_F;
	constexpr SDL_Keycode kportal = SDLK_T;
	constexpr SDL_Keycode kenc0 = SDLK_1;
	constexpr SDL_Keycode kenc2 = SDLK_2;
	constexpr SDL_Keycode kenc3 = SDLK_3;
	constexpr SDL_Keycode kclose = SDLK_C;
	constexpr SDL_Keycode kaccept = SDLK_RETURN;
	constexpr SDL_Keycode kbuild = SDLK_P;
	constexpr SDL_Keycode kbag = SDLK_I;
	constexpr SDL_Keycode kshop = SDLK_V;
	constexpr SDL_Keycode kquit = SDLK_ESCAPE;

	constexpr uint8_t encdummy = 0;
	constexpr uint8_t encwave = 2;
	constexpr uint8_t encdog = 3;
	constexpr uint8_t encdef = encwave;
	constexpr float camppm = 24.0f;


	arpgsim gsim;
	simrt<arpgsim> gsimrt;
	arpg::tuning gtun{};

	bool glmb = false;
	bool grmb = false;
	bool gcone = false;
	bool grew = false;
	bool gpick = false;

	bool gportal = false;
	bool gclose = false;
	bool gaccept = false;
	uint8_t genc = encdef;

	uint16_t gseq = 0;

	struct lastin {
		uint8_t held = 0;
		int16_t mx = 0, mz = 0, ax = 0, az = 0;
	};

	lastin glast{};
	bool ghasin = false;

	bool gok = false;
	bool gstarted = false;
	bool gstopped = false;

	const simsnap<arpgsim>* gsnap = nullptr;
	float galpha = 1.0f;
	arpgui::cam gcam{};
	arpgui::shown gshown{};

	bool pushcmd(arpg::cmd& c) noexcept {
		c.seq = gseq++;
		return gsimrt.push(c);
	}

	void stopsim() noexcept {
		gsimrt.stop();
		gstopped = true;
		gsnap = nullptr;
	}

}

void client::boot(rvkbucket& mvkobjs) {
	SDL_SetWindowTitle(reinterpret_cast<SDL_Window*>(mvkobjs.wind), "arpg");
	arpg::tdefault(gtun);

	bool tuned = true;
	if (SDL_GetPathInfo("arpg.json", nullptr))
		tuned = arpg::tload("arpg.json", gtun);
	gok = tuned && gsim.init(gtun, 0);

	if (!gok)
		SDL_Log("arpg: sim init failed, stopping here");
}

void client::event(rvkbucket& mvkobjs, const SDL_Event& e) {
	switch (e.type) {
		case SDL_EVENT_KEY_DOWN:
			if (e.key.repeat)
				break;

			switch (e.key.key) {
				case kcone:
					gcone = true;
					break;

				case krewind:
					grew = true;
					break;

				case kpickup:
					gpick = true;
					break;

				case kportal:
					gportal = true;
					break;

				case kenc0:
					genc = encdummy;
					break;

				case kenc2:
					genc = encwave;
					break;

				case kenc3:
					genc = encdog;
					break;

				case kclose:
					gclose = true;
					break;

				case kaccept:
					gaccept = true;
					break;

				case kbuild:
					gshown.build = !gshown.build;
					break;

				case kbag:
					gshown.bag = !gshown.bag;
					break;

				case kshop:
					gshown.shop = !gshown.shop;
					break;

				case kquit:
					mvkobjs.mshutdown = true;
					break;

				default:
					break;
			}

			break;

		case SDL_EVENT_KEY_UP:
			switch (e.key.key) {
				case kcone:
					gcone = false;
					break;

				case krewind:
					grew = false;
					break;

				case kpickup:
					gpick = false;
					break;

				default:
					break;
			}

			break;

		case SDL_EVENT_MOUSE_BUTTON_DOWN:
			if (ImGui::GetIO().WantCaptureMouse)
				break;

			if (e.button.button == bmove)
				glmb = true;
			else if (e.button.button == bprimary)
				grmb = true;

			break;

		case SDL_EVENT_MOUSE_BUTTON_UP:
			if (e.button.button == bmove)
				glmb = false;
			else if (e.button.button == bprimary)
				grmb = false;

			break;

		default:
			break;
	}
}

void client::frame(rvkbucket& mvkobjs) {
	if (mvkobjs.mshutdown) {
		if (gstarted && !gstopped)
			stopsim();

		return;
	}

	if (gok && !gstarted) {
		simcfg c{};
		c.record = "arpg.rvj";
		c.journalcap = 1u << 21;

		arpg::cmd cmd{};
		cmd.kind = static_cast<uint8_t>(arpg::ckind::boot);
		cmd.ref = static_cast<uint32_t>(SDL_GetPerformanceCounter());
		arpg::bootput(cmd, gsim.tunh);
		pushcmd(cmd);

		gstarted = gsimrt.start(gsim, c);

		if (!gstarted) {
			gok = false;
			SDL_Log("arpg: simrt start failed");
		}
	}

	if (!gstarted || gstopped)
		return;

	gsnap = &gsimrt.acquire();

	if (gsnap->tick == UINT64_MAX) {
		gsnap = nullptr;
		return;
	}

	const auto& s = gsnap->s;
	galpha = s.nolerp ? 1.0f : static_cast<float>(gsimrt.alpha(gsnap->tick));

	const ImVec2 dsz = ImGui::GetIO().DisplaySize;
	gcam.ppm = camppm;
	gcam.cx = dsz.x * 0.5f;
	gcam.cy = dsz.y * 0.5f;
	gcam.px = arpgui::lerp(s.p0x, s.p1x, galpha);
	gcam.pz = arpgui::lerp(s.p0z, s.p1z, galpha);

	float mx = 0.0f;
	float my = 0.0f;
	SDL_GetMouseState(&mx, &my);
	const int16_t cmx = arpg::tocm(arpgui::towx(gcam, mx));
	const int16_t cmz = arpg::tocm(arpgui::towz(gcam, my));

	uint8_t held = 0;

	if (glmb)
		held |= arpg::HMOVE;

	if (grmb)
		held |= arpg::HPRIMARY;

	if (gcone)
		held |= arpg::HCONE;

	if (grew)
		held |= arpg::HREWIND;

	if (gpick)
		held |= arpg::HPICKUP;

	if (!ghasin || held != glast.held || cmx != glast.mx || cmz != glast.mz || cmx != glast.ax || cmz != glast.az) {
		arpg::cmd cmd{};
		cmd.kind = static_cast<uint8_t>(arpg::ckind::input);
		cmd.arg = held;
		cmd.mx = cmx;
		cmd.mz = cmz;
		cmd.ax = cmx;
		cmd.az = cmz;

		if (pushcmd(cmd)) {
			glast = {held, cmx, cmz, cmx, cmz};
			ghasin = true;
		}
	}

	if (gportal) {
		arpg::cmd cmd{};
		cmd.kind = static_cast<uint8_t>(arpg::ckind::portal);
		cmd.arg = genc;
		pushcmd(cmd);
		gportal = false;
	}

	if (gclose) {
		arpg::cmd cmd{};
		cmd.kind = static_cast<uint8_t>(arpg::ckind::close);
		pushcmd(cmd);
		gclose = false;
	}

	if (gaccept) {
		arpg::cmd cmd{};
		cmd.kind = static_cast<uint8_t>(arpg::ckind::accept);
		pushcmd(cmd);
		gaccept = false;
	}
}

void client::ui(rvkbucket&, VkCommandBuffer) {
	if (gsnap) {
		arpgui::draw(gsnap->s, galpha, gtun, gcam);


		arpgui::asks a{};
		arpgui::panels(gsnap->s, gtun, gshown, a);
		for (uint32_t i = 0; i < a.n; ++i)
			pushcmd(a.c[i]);
	}

	if (ImGui::Begin("arpg debug")) {
		ImGui::Text("started %d  ok %d", gstarted ? 1 : 0, gok ? 1 : 0);

		if (gsnap) {
			const auto& s = gsnap->s;
			ImGui::Text("tick %" PRIu64, gsnap->tick);
			ImGui::Text("wtick %" PRIu32, s.wtick);
			ImGui::Text("scene %u", static_cast<unsigned>(s.scene));
			ImGui::Text("inst %" PRIu32, s.inst);
			ImGui::Text("enc %u", static_cast<unsigned>(s.enc));
			ImGui::Text("life %" PRId32 " / %" PRId32, s.life, s.maxlife);
			ImGui::Text("sand %" PRId64, s.sand);
			ImGui::Text("kills %" PRIu32, s.kills);
			ImGui::Text("quests 0x%02x", static_cast<unsigned>(s.quests));
			ImGui::Text("nen %" PRIu32, s.nen);
			ImGui::Text("npr %" PRIu32, s.npr);
			ImGui::Text("glive %" PRIu32, s.glive);
			ImGui::Text("dstate %u", static_cast<unsigned>(s.dstate));
			ImGui::Text("scrub %u", static_cast<unsigned>(s.scrub));
			ImGui::Text("stop %u", static_cast<unsigned>(s.stop));
			ImGui::Text("depth %" PRIu32, s.depth);
			ImGui::Text("p1x %.2f", static_cast<double>(s.p1x));
			ImGui::Text("p1z %.2f", static_cast<double>(s.p1z));
			ImGui::Text("held 0x%02x", static_cast<unsigned>(glast.held));

			uint32_t stock = 0;
			for (uint32_t h : s.bag.stock) {
				if (h != 0)
					++stock;
			}
			ImGui::Text("build %08" PRIx32 "  points %u  wishes %u  stock %" PRIu32,
						s.build.tree,
						static_cast<unsigned>(s.points),
						static_cast<unsigned>(s.build.wishes),
						stock);
		}
	}

	ImGui::End();
}

void client::quit(rvkbucket&) {
	if (gstarted && !gstopped)
		stopsim();
}
