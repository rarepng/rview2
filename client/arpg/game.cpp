#include <client/arpg/game.hpp>
#include <client/arpg/view3d.hpp>
#include <client/arpg/debug_ui.hpp>
#include <client/arpg/audio.hpp>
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
#include <rend/switches.hpp>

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
	constexpr SDL_Keycode kdebug = SDLK_F1;
	constexpr SDL_Keycode kcheat = SDLK_F2;

	constexpr uint8_t encdummy = 0;
	constexpr uint8_t encwave = 2;
	constexpr uint8_t encdog = 3;
	constexpr uint8_t encdef = encwave;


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
	arpgui::shown gshown{};
	arpgui::DebugUiState gdebug{};
	arpgui::cheatui gcheat{};
	arpg3d::ViewConfig gviewcfg{};
	uint64_t glastTick = UINT64_MAX;
	uint64_t glastFrameNs = 0;
	uint8_t gprevScrub = arpg::SCOFF;
	float greleaseRamp = 0.0f;

	bool pushcmd(arpg::cmd& c) noexcept {
		c.seq = gseq++;
		return gsimrt.push(c);
	}

	void stopsim() noexcept {
		gsimrt.stop();
		gstopped = true;
		gsnap = nullptr;
	}

	bool restartsim(const arpg::tuning& next_tun) noexcept {
		if (!arpgsim::validate(next_tun))
			return false;
		if (gstarted && !gstopped)
			stopsim();
		gsimrt.reset();
		if (gsimrt.paused.load(std::memory_order_relaxed))
			gsimrt.step_ticks.store(1u, std::memory_order_relaxed);
		gtun = next_tun;
		gok = gsim.init(gtun, 0);
		ghasin = false;
		glast = {};
		gseq = 0;
		gportal = false;
		gclose = false;
		gaccept = false;
		gstarted = false;
		gstopped = false;
		gsnap = nullptr;
		glastTick = UINT64_MAX;
		gprevScrub = arpg::SCOFF;
		greleaseRamp = 0.0f;
		gsimrt.timescale.store(gdebug.user_timescale, std::memory_order_relaxed);
		if (gok)
			gdebug.sync_boot(gtun);
		return gok;
	}

}

void client::boot(rvkbucket& mvkobjs) {
	SDL_SetWindowTitle(reinterpret_cast<SDL_Window*>(mvkobjs.wind), "arpg");
	arpg::tdefault(gtun);

	bool tuned = true;
	if (SDL_GetPathInfo("arpg.json", nullptr))
		tuned = arpg::tload("arpg.json", gtun);
	gok = tuned && gsim.init(gtun, 0);
	gdebug.init(gtun);

	if (gok) {
		arpg3d::boot(mvkobjs);
		arpgaudio::boot();
	} else {
		SDL_Log("arpg: sim init failed, stopping here");
	}
}

void client::event(rvkbucket& mvkobjs, const SDL_Event& e) {
	switch (e.type) {
		case SDL_EVENT_KEY_DOWN:
			if (e.key.repeat || ImGui::GetIO().WantTextInput)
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

				case kdebug:
					gdebug.open = !gdebug.open;
					break;

				case kcheat:
					gcheat.open = !gcheat.open;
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
		c.hz = gtun.hz;

		arpg::cmd cmd{};
		cmd.kind = static_cast<uint8_t>(arpg::ckind::boot);
		cmd.arg = arpg::CHALLOW;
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

	const uint64_t nowNs = SDL_GetTicksNS();
	const float frameDt = (glastFrameNs != 0 && nowNs > glastFrameNs) ? static_cast<float>(nowNs - glastFrameNs) * 1e-9f : (1.0f / 60.0f);
	glastFrameNs = nowNs;

	const auto& s = gsnap->s;
	const bool newTick = (gsnap->tick != glastTick);
	glastTick = gsnap->tick;

	if (gprevScrub != arpg::SCOFF && s.scrub == arpg::SCOFF) {
		greleaseRamp = gviewcfg.releaseRampSec;
	}
	gprevScrub = s.scrub;

	if (greleaseRamp > 0.0f) {
		if (s.scrub != arpg::SCOFF || gsimrt.paused.load(std::memory_order_relaxed)) {
			greleaseRamp = 0.0f;
			gsimrt.timescale.store(gdebug.user_timescale, std::memory_order_relaxed);
		} else {
			greleaseRamp -= frameDt;
			if (greleaseRamp <= 0.0f || gviewcfg.releaseRampSec <= 1e-4f) {
				greleaseRamp = 0.0f;
				gsimrt.timescale.store(gdebug.user_timescale, std::memory_order_relaxed);
			} else {
				const float u = 1.0f - (greleaseRamp / gviewcfg.releaseRampSec);
				const float ts = arpgui::lerp(gviewcfg.releaseSlowMoScale, gdebug.user_timescale, u);
				gsimrt.timescale.store(ts, std::memory_order_relaxed);
			}
		}
	}

	galpha = s.nolerp ? 1.0f : static_cast<float>(gsimrt.alpha(gsnap->tick));
	arpg3d::sync(mvkobjs, s, galpha, gtun, gviewcfg, newTick, frameDt);
	arpgaudio::update(s, gtun, newTick);

	float mx = 0.0f, my = 0.0f;
	SDL_GetMouseState(&mx, &my);
	const glm::vec2 groundPt = arpg3d::screen_to_ground(mx, my);
	const int16_t cmx = arpg::tocm(groundPt.x);
	const int16_t cmz = arpg::tocm(groundPt.y);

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
		arpgui::draw(gsnap->s, galpha, gtun, gviewcfg);

		
		swui();
		arpgui::asks a{};
		arpgui::panels(gsnap->s, gtun, gshown, a);
		arpgui::cheats(gsnap->s, gtun, gcheat, a);
		// different from normal debug ui this is for cheating :)
		if (arpgui::debug_ui(gdebug, gsim, gsimrt, gtun, gviewcfg)) {
			if (restartsim(gdebug.edit))
				std::snprintf(gdebug.status, sizeof(gdebug.status), "Restarted at %u Hz", static_cast<unsigned>(gtun.hz));
			else
				std::snprintf(gdebug.status, sizeof(gdebug.status), "Restart failed");
		}
		for (uint32_t i = 0; i < a.n; ++i)
			pushcmd(a.c[i]);
	}
	// only stats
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
	if (gstarted && !gstopped) {
		stopsim();
		arpgaudio::quit();
		arpg3d::quit();
	}
}
