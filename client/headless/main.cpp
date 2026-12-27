#include <client/hooks.hpp>
#include <client/jboot.hpp>
#include <vkwind.hpp>
#include <dbg/trace.hpp>
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

struct hcfg {
	VkExtent2D ext{1920, 1080};
	uint32_t fps{60};
	const char* scene{"boot.json"};
};

static hcfg ghcfg;

void client::boot(rvkbucket& mvkobjs) {
	client::jboot(mvkobjs, ghcfg.scene);
}
void client::event(rvkbucket&, const SDL_Event&) {}
void client::frame(rvkbucket&) {
	vkrenderer::persviewproj.at(0) = vkcam::getview();
}
void client::ui(rvkbucket&, VkCommandBuffer) {}
void client::quit(rvkbucket&) {}

static uint32_t pnum(const char*& p) {
	uint32_t n = 0;
	p = std::from_chars(p, p + std::strlen(p), n).ptr;
	return n;
}

static hcfg hargs(int argc, char** argv) {
	hcfg c;

	for (int i = 1; i + 1 < argc; ++i) {
		const std::string_view a = argv[i];
		const char* v = argv[i + 1];
		bool ok = true;

		if (a == "--scene") {
			c.scene = v;
		} else if (a == "--fps") {
			const uint32_t n = pnum(v);
			ok = n && !*v;
			if (ok)
				c.fps = n;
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
	gm.wkind(3);
	rdebug::set_thread_name("main");

	ghcfg = hargs(argc, argv);
	rvkbucket mvk{};
	mvk.fbelt = 16ull << 20;
	mvk.wkeep = false;

	if (!vkwind::hinit(mvk, ghcfg.ext)) {
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Critical Failure", "Could not find an appropriate device.", nullptr);
		return -1;
	}

	greaper.init();
	gjobs.init();
	gm.mark(mmark::initdone);

	SDL_Tray* tray = mtray();

	vkwind::hloop(mvk, ghcfg.fps);

	if (tray)
		SDL_DestroyTray(tray);

	vkwind::cleanup(mvk);

	std::fflush(stdout); // important in headless apparently :P
	std::_Exit(0);
}
