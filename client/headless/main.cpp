#include <client/face/drive.hpp>
#include <client/face/track.hpp>
#include <client/hooks.hpp>
#include <client/jboot.hpp>
#include <model_manager.hpp>
#include <vkwind.hpp>
#include <dbg/trace.hpp>
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vector>
#include <rend/switches.hpp>

struct hcfg {
	VkExtent2D ext{1920, 1080};
	uint32_t fps{60};
	const char* scene{"boot.json"};
	bool rtest{false};
	bool face{false};
	bool mirror{false};
	uint32_t cam{0};
};

static hcfg ghcfg;

void client::boot(rvkbucket& mvkobjs) {
	client::jboot(mvkobjs, ghcfg.scene);
}
void client::event(rvkbucket&, const SDL_Event&) {}

static void rtest() {
	if (model_manager::g_rigs.empty())
		return;

	using enum model_manager::hbone;

	static const uint64_t t0 = SDL_GetTicksNS();
	static uint64_t shown = UINT64_MAX;
	static std::vector<float> w;

	const model_manager::rinst& r = model_manager::g_rigs.front();
	const double t = static_cast<double>(SDL_GetTicksNS() - t0) * 1e-9;
	const auto turn = [](double deg, const glm::vec3& axis) { return glm::angleAxis(glm::radians(static_cast<float>(deg)), axis); };
	const glm::vec3 x(1.0f, 0.0f, 0.0f);
	const glm::vec3 y(0.0f, 1.0f, 0.0f);
	const glm::vec3 z(0.0f, 0.0f, 1.0f);

	model_manager::rturn(r, leftUpperArm, turn(-70.0, z));
	model_manager::rturn(r, rightUpperArm, turn(70.0, z));
	model_manager::rturn(r, head, turn(30.0 * std::sin(t), y) * turn(15.0 * std::sin(0.7 * t), x));

	const auto& ctl = r.rig->ctl;

	if (ctl.empty())
		return;

	const auto sec = static_cast<uint64_t>(t);
	const size_t i = sec % ctl.size();

	w.assign(ctl.size(), 0.0f);
	w[i] = 1.0f - std::abs(2.0f * static_cast<float>(t - static_cast<double>(sec)) - 1.0f);
	model_manager::rmorph(r, w);

	if (shown != sec) {
		shown = sec;
		std::fprintf(stderr, "rigtest: %s\n", ctl[i].name.c_str());
	}
}

void client::frame(rvkbucket&) {
	vkrenderer::persviewproj.at(0) = vkcam::getview();

	if (ghcfg.rtest)
		rtest();
	else if (ghcfg.face && !model_manager::g_rigs.empty())
		face::drive(model_manager::g_rigs.front(), static_cast<float>(rview::core::tickdiff), ghcfg.mirror);
}
void client::ui(rvkbucket&, VkCommandBuffer) {}
void client::quit(rvkbucket&) {
	if (ghcfg.face)
		face::stop();
}

static uint32_t pnum(const char*& p) {
	uint32_t n = 0;
	p = std::from_chars(p, p + std::strlen(p), n).ptr;
	return n;
}

static hcfg hargs(int argc, char** argv) {
	hcfg c;

	for (int i = 1; i < argc; ++i) {
		const std::string_view a = argv[i];

		if (a == "--rigtest") {
			c.rtest = true;
			continue;
		}

		if (a == "--face") {
			c.face = true;
			continue;
		}

		if (a == "--mirror") {
			c.mirror = true;
			continue;
		}

		if (i + 1 == argc)
			break;

		const char* v = argv[i + 1];
		bool ok = true;

		if (a == "--scene") {
			c.scene = v;
		} else if (a == "--fps") {
			const uint32_t n = pnum(v);
			ok = n && !*v;
			if (ok)
				c.fps = n;
		} else if (a == "--cam") {
			const uint32_t n = pnum(v);
			ok = !*v && (n || *argv[i + 1] == '0');
			if (ok)
				c.cam = n;
		} else if (a == "--size") {
			const uint32_t w = pnum(v);
			const uint32_t h = *v == 'x' ? pnum(++v) : 0;
			ok = w && h && !*v;
			if (ok)
				c.ext = {w, h};
		}

		if (!ok)
			std::fprintf(stderr, "headless: bad %s %s, keeping the default\n", argv[i], argv[i + 1]);
	}

	return c;
}

static SDL_Tray* mtray() {
	SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");

	SDL_Surface* icon = SDL_InitSubSystem(SDL_INIT_VIDEO) ? IMG_Load("resources/icon0.png") : nullptr;
	SDL_Tray* tray = icon ? SDL_CreateTray(icon, "rview2") : nullptr;
	SDL_TrayMenu* menu = tray ? SDL_CreateTrayMenu(tray) : nullptr;
	SDL_TrayEntry* quit = menu ? SDL_InsertTrayEntryAt(menu, -1, "Quit", SDL_TRAYENTRY_BUTTON) : nullptr;

	if (quit) {
		SDL_TrayEntry* center = ghcfg.face ? SDL_InsertTrayEntryAt(menu, 0, "Center", SDL_TRAYENTRY_BUTTON) : nullptr;

		if (center)
			SDL_SetTrayEntryCallback(center, [](void*, SDL_TrayEntry*) { face::center(); }, nullptr);

		SDL_SetTrayEntryCallback(
			quit,
			[](void*, SDL_TrayEntry*) {
				SDL_Event e{.quit = {.type = SDL_EVENT_QUIT}};
				SDL_PushEvent(&e);
			},
			nullptr);
	} else {
		std::fprintf(stderr, "headless: no tray: %s\n", SDL_GetError());

		if (tray) {
			SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
			SDL_DestroyTray(tray);
			tray = nullptr;
		}
	}

	SDL_DestroySurface(icon);
	return tray;
}

[[gnu::force_align_arg_pointer]]
int main(int argc, char** argv) {
	gm.mark(mmark::mainentry);
	gm.bargs(argc, argv);
	swargs(argc, argv);
	gm.wkind(3);
	rdebug::set_thread_name("main");

	ghcfg = hargs(argc, argv);
	rvkbucket mvk{};

	if (!vkwind::hinit(mvk, ghcfg.ext)) {
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Critical Failure", "Could not find an appropriate device.", nullptr);
		return -1;
	}

	greaper.init();
	gjobs.init();

	if (ghcfg.face)
		face::start({.cam = ghcfg.cam});

	gm.mark(mmark::initdone);

	SDL_Tray* tray = mtray();

	vkwind::loop<false>(mvk, ghcfg.fps);

	if (tray)
		SDL_DestroyTray(tray);

	vkwind::cleanup(mvk);

	std::fflush(stdout); // important in headless apparently :P
	std::_Exit(0);
}
