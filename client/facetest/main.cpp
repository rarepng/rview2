#include <client/face/track.hpp>
#include <client/hooks.hpp>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string_view>
#include <thread>

void client::boot(rvkbucket&) {}
void client::event(rvkbucket&, const SDL_Event&) {}
void client::frame(rvkbucket&) {}
void client::ui(rvkbucket&, VkCommandBuffer) {}
void client::quit(rvkbucket&) {}

namespace {
	constexpr std::array STATES{"off", "loading", "nocam", "looking", "tracking"};
	constexpr std::array STAGES{"find", "crop", "mesh", "shapes", "pose"};
	constexpr size_t PREFIX = std::string_view("SDL_PIXELFORMAT_").size();
	constexpr int ROWS = (face::NSHAPES + 2) / 3;
	constexpr int TALL = ROWS + 5;

	struct tally {
		double sum{};
		float worst{};
		uint64_t n{};

		void add(float ms) {
			sum += ms;
			worst = std::max(worst, ms);
			++n;
		}

		double avg() const {
			return n ? sum / static_cast<double>(n) : 0.0;
		}
	};

	void list() {
		int n = 0;
		SDL_CameraID* const ids = SDL_GetCameras(&n);

		if (!n)
			std::printf("no camera\n");

		for (int i = 0; ids && i < n; ++i) {
			const char* const name = SDL_GetCameraName(ids[i]);
			int m = 0;
			SDL_CameraSpec** const all = SDL_GetCameraSupportedFormats(ids[i], &m);

			std::printf("camera %d: %s\n", i, name ? name : "?");
			for (int k = 0; all && k < m; ++k) {
				const SDL_CameraSpec& s = *all[k];
				const double hz = s.framerate_denominator ? static_cast<double>(s.framerate_numerator) / s.framerate_denominator : 0.0;
				std::printf(
					"  %-8s%5dx%-5d%6.2f%s", SDL_GetPixelFormatName(s.format) + PREFIX, s.width, s.height, hz, k % 4 == 3 || k + 1 == m ? "\n" : "");
			}
			SDL_free(all);
		}
		SDL_free(ids);
	}

	void draw(const face::fpose& p, const std::array<tally, 5>& ms, double hz, double age) {
		static char buf[1 << 14];
		const glm::vec3 f = p.rot * glm::vec3(0.0f, 0.0f, 1.0f);
		const glm::vec3 u = p.rot * glm::vec3(0.0f, 1.0f, 0.0f);
		char* at = buf;

		const auto put = [&]<typename... A>(std::format_string<const A&...> s, const A&... a) {
			at = std::format_to_n(at, buf + sizeof(buf) - at, s, a...).out;
		};

		put("\x1b[?7l\x1b[K\n{:<9}{:6.1f} pictures/s   age {:6.2f} ms\x1b[K\naverage ms", STATES[static_cast<size_t>(face::state())], hz, age);
		for (size_t i = 0; i < ms.size(); ++i)
			put("   {} {:6.2f}", STAGES[i], ms[i].avg());
		put("\x1b[K\nworst ms  ");
		for (size_t i = 0; i < ms.size(); ++i)
			put("   {} {:6.2f}", STAGES[i], ms[i].worst);
		put("\x1b[K\nyaw {:6.1f}   pitch {:6.1f}   roll {:6.1f}   pos {:6.2f} {:6.2f} {:6.2f}\x1b[K\n",
			glm::degrees(std::atan2(f.x, f.z)),
			glm::degrees(-std::asin(std::clamp(f.y, -1.0f, 1.0f))),
			glm::degrees(std::atan2(-u.x, u.y)),
			p.pos.x,
			p.pos.y,
			p.pos.z);

		for (int r = 0; r < ROWS; ++r) {
			for (int i = r; i < face::NSHAPES; i += ROWS) {
				const int bar = static_cast<int>(std::clamp(p.shape[i], 0.0f, 1.0f) * 10.0f + 0.5f);
				put("{:<19} {:<10.{}} {:5.2f}  ", face::names[i], "##########", bar, p.shape[i]);
			}
			put("\x1b[K\n");
		}
		put("\x1b[?7h\x1b[{}A", TALL);

		std::fwrite(buf, 1, static_cast<size_t>(at - buf), stdout);
		std::fflush(stdout);
	}
}

[[gnu::force_align_arg_pointer]]
int main(int argc, char** argv) {
	face::fcfg cfg;
	double secs = 0.0;

	for (int i = 1; i + 1 < argc; ++i) {
		const std::string_view a = argv[i];

		if (a == "--cam")
			cfg.cam = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
		else if (a == "--size")
			(void)std::sscanf(argv[++i], "%dx%d", &cfg.w, &cfg.h);
		else if (a == "--seconds")
			secs = std::strtod(argv[++i], nullptr);
	}

	if (!SDL_Init(SDL_INIT_EVENTS)) {
		std::printf("facetest: %s\n", SDL_GetError());
		std::fflush(stdout);
		std::_Exit(2);
	}

	if (std::string_view(SDL_GetPlatform()) == "Windows") {
		const int _ = std::system("");
	}

	if (SDL_InitSubSystem(SDL_INIT_CAMERA))
		list();
	face::start(cfg);

	std::thread([] {
		for (int c; (c = std::getchar()) != EOF;) {
			if (c == '\n')
				face::center();
		}
	}).detach();

	face::fpose p{};
	std::array<tally, 5> ms{};
	uint64_t n = 0;
	uint64_t base = 0;
	uint64_t first = 0;
	uint64_t last = 0;
	double total = 0.0;
	double hz = 0.0;
	double age = 0.0;
	const uint64_t t0 = SDL_GetTicksNS();
	const uint64_t end = secs > 0.0 ? t0 + static_cast<uint64_t>(secs * 1e9) : UINT64_MAX;
	uint64_t next = t0;
	uint64_t mark = t0;

	for (bool run = true; run;) {
		for (SDL_Event e; SDL_PollEvent(&e);)
			run = run && e.type != SDL_EVENT_QUIT;

		const bool fresh = face::latest(p);
		const uint64_t now = SDL_GetTicksNS();

		if (fresh && p.ms[1] > 0.0f) {
			age = static_cast<double>(static_cast<int64_t>(now - p.t)) * 1e-6;
			first = n++ ? first : p.t;
			last = p.t;
			for (size_t i = 0; i < ms.size(); ++i) {
				total += p.ms[i];
				if (p.ms[i] > 0.0f)
					ms[i].add(p.ms[i]);
			}
		}

		if (now - mark >= 1'000'000'000) {
			hz = static_cast<double>(n - base) * 1e9 / static_cast<double>(now - mark);
			mark = now;
			base = n;
		}

		if (now >= next) {
			draw(p, ms, hz, age);
			next = now + 100'000'000;
		}

		run = run && now < end;
		SDL_Delay(1);
	}

	face::stop();

	const double mean = n ? total / static_cast<double>(n) : 0.0;
	const double per = n > 1 && last > first ? static_cast<double>(n - 1) * 1e9 / static_cast<double>(last - first) : 0.0;

	std::printf("\x1b[%dB%llu pictures, ms average/worst:", TALL, static_cast<unsigned long long>(n));
	for (size_t i = 0; i < ms.size(); ++i)
		std::printf(" %s %.2f/%.2f", STAGES[i], ms[i].avg(), ms[i].worst);
	std::printf(", %.2f ms per picture, %.1f%% of one core\n", mean, mean * per * 0.1);

	std::fflush(stdout);
	std::_Exit(0);
}
