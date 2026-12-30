#include <client/hooks.hpp>
#include <client/race/sim.hpp>
#include <client/race/track.hpp>
#include <client/race/tune.hpp>
#include <sim/simrt.hpp>
#include <core/jobs.hpp>
#include <dbg/metrics.hpp>
#include <dbg/trace.hpp>
#include <tracy/Tracy.hpp>
#include <SDL3/SDL.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace {

	racesim gsim;
	simrt<racesim> gsimrt;

}

void client::boot(rvkbucket&) {}
void client::event(rvkbucket&, const SDL_Event&) {}
void client::frame(rvkbucket&) {}
void client::ui(rvkbucket&, VkCommandBuffer) {}
void client::quit(rvkbucket&) {}

[[gnu::force_align_arg_pointer]]
int main(int argc, char** argv) {
	gm.mark(mmark::mainentry);
	gm.bargs(argc, argv);
	gm.wkind(3);
	rdebug::set_thread_name("main");
	greaper.init();
	gjobs.init();
	gm.mark(mmark::initdone);

	const simcfg cfg = simargs(argc, argv);
	const char* path = nullptr;
	const char* tune = nullptr;
	bool gas = false;
	bool rew = false;
	bool wall = false;
	bool nitro = false;

	for (int i = 1; i < argc; ++i) {
		if (!argv[i])
			continue;

		if (std::strcmp(argv[i], "--gas") == 0)
			gas = true;
		else if (std::strcmp(argv[i], "--wall") == 0)
			gas = wall = true;
		else if (std::strcmp(argv[i], "--nitro") == 0)
			nitro = true;
		else if (std::strcmp(argv[i], "--plain") == 0)
			gsim.plain = true;
		else if (std::strcmp(argv[i], "--rewind") == 0)
			rew = true;
		else if (std::strcmp(argv[i], "--track") == 0 && i + 1 < argc)
			path = argv[++i];
		else if (std::strcmp(argv[i], "--tune") == 0 && i + 1 < argc)
			tune = argv[++i];
	}

	const int8_t steer = wall ? int8_t{3} : int8_t{0};
	const uint8_t nkey = gas && nitro ? race::HNITRO : uint8_t{0};
	race::track t;
	bool ok = true;

	if (wall)
		race::trwall(t);
	else if (path)
		ok = race::trload(path, t);
	else
		race::trflat(t);

	race::conf rc;
	ok = ok && (!tune || race::cfload(tune, rc));

	if (ok)
		race::trdrop(t, rc.rmodels, rc.rpieces);

	ok = ok && gsim.init(t, rc.tun);

	if (ok && !cfg.replay) {
		(void)gsimrt.push(race::cmd{.kind = std::to_underlying(race::ckind::boot), .ref = gsim.boot});

		if (gas)
			(void)gsimrt.push(race::cmd{.kind = std::to_underlying(race::ckind::input), .arg = nkey, .steer = steer, .gas = 127});
	}

	int code = 0;

	if (!ok || !gsimrt.start(gsim, cfg)) {
		std::printf("racetest: start failed\n");
		code = 2;
	} else {
		uint64_t at = rew && !cfg.replay ? 600u : UINT64_MAX;
		uint8_t held = race::HREWIND;

		while (!gsimrt.done()) {
			if (at != UINT64_MAX) {
				const uint64_t tick = gsimrt.acquire().tick;

				if (tick != UINT64_MAX && tick >= at &&
					gsimrt.push(race::cmd{.kind = std::to_underlying(race::ckind::input),
										  .arg = static_cast<uint8_t>(held | nkey),
										  .steer = steer,
										  .gas = gas ? int8_t{127} : int8_t{0}})) {
					at = held != 0 ? tick + 60 : UINT64_MAX;
					held = 0;
				}
			}

			SDL_Delay(1);
		}

		gsimrt.stop();

		const unsigned long long ticks = gsimrt.acquire().tick + 1;
		const unsigned long long h = gsim.hash();
		const uint64_t m = gsimrt.mismatch();
		const race::trec& r = gsim.live;
		char tail[48] = "";

		if (cfg.replay && m == UINT64_MAX) {
			std::snprintf(tail, sizeof tail, " replay ok");
		} else if (cfg.replay) {
			std::snprintf(tail, sizeof tail, " replay mismatch at tick %llu", static_cast<unsigned long long>(m));
			code = 1;
		}

		char rest[12] = "ok";

		if (gsim.badrest != 0)
			std::snprintf(rest, sizeof rest, "%u", gsim.badrest);

		std::printf("racetest: track %s %016llx boxes %u ticks %llu hash %016llx%s pos %.3f %.3f %.3f speed %.2f height %.3f ground %x up %.3f air "
					"%u runs %u "
					"ttick %u rewinds %u pen %u count %u restore %s state %u result %u nos %.2f\n",
					t.name.c_str(),
					static_cast<unsigned long long>(t.hash),
					static_cast<unsigned>(t.box.size()),
					ticks,
					h,
					tail,
					r.px,
					r.py,
					r.pz,
					std::hypot(r.vx, r.vy, r.vz),
					gsim.vw.gdist,
					r.ground,
					1.0f - 2.0f * (r.qx * r.qx + r.qz * r.qz),
					r.air,
					gsim.led.runs,
					r.ttick,
					gsim.led.rewinds,
					gsim.led.pen,
					gsim.led.count,
					rest,
					unsigned{gsim.led.state},
					gsim.led.ftick,
					r.nos);
	}

	gsim.quit();
	gm.mark(mmark::quit);
	gjobs.sjoin();
	gm.mark(mmark::joined);
	gm.report();

	std::fflush(stdout);
	std::_Exit(code);
}
