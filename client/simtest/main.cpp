#include <client/hooks.hpp>
#include <sim/simrt.hpp>
#include <core/jobs.hpp>
#include <dbg/metrics.hpp>
#include <dbg/trace.hpp>
#include <tracy/Tracy.hpp>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// record and replay:
//   simtest --record a.rvj --ticks 600 -> HASH
//   simtest --replay a.rvj --fast
//           --burn

namespace {

	// xorshift64 for fixed seeds
	struct xorshift {
		uint64_t s;

		uint64_t next() noexcept {
			s ^= s << 13;
			s ^= s >> 7;
			s ^= s << 17;
			return s;
		}

		float unit() noexcept {
			return static_cast<float>(next() >> 40) * 0x1.0p-24f;
		}
	};

	inline constexpr uint64_t SIMSEED = 0x9E3779B97F4A7C15ull;
	inline constexpr uint64_t CMDSEED = 0xD1B54A32D192ED03ull;

	struct toysim {
		static constexpr uint32_t hz = 60;
		static constexpr uint32_t N = 4096;
		static constexpr uint32_t PBATCH = 512;
		static constexpr float BOX = 100.0f;
		static constexpr float REACH = 5.0f;
		static constexpr float KICK = 4.0f;
		static constexpr float VMAX = 3.0f;
		static constexpr float DT = 1.0f / static_cast<float>(hz);

		struct cmd {
			uint32_t kind;
			float x;
			float y;
		};

		struct snap {
			std::array<float, N> px;
			std::array<float, N> py;
		};

		std::array<float, N> px{};
		std::array<float, N> py{};
		std::array<float, N> vx{};
		std::array<float, N> vy{};

		void seed(uint64_t s) noexcept {
			xorshift r{s};

			for (uint32_t i = 0; i < N; ++i) {
				px[i] = r.unit() * BOX;
				py[i] = r.unit() * BOX;
				vx[i] = (r.unit() * 2.0f - 1.0f) * VMAX;
				vy[i] = (r.unit() * 2.0f - 1.0f) * VMAX;
			}
		}

		void tick(const cmd* c, uint32_t n, uint64_t) noexcept {
			gjobs.pfor(N, PBATCH, [this, c, n](uint32_t b, uint32_t e) noexcept {
				ZoneScopedN("toymove");
				constexpr float R2 = REACH * REACH;

				for (uint32_t i = b; i < e; ++i) {
					float x = px[i];
					float y = py[i];
					float u = vx[i];
					float v = vy[i];

					for (uint32_t k = 0; k < n; ++k) {
						if (c[k].kind != 1)
							continue;

						const float dx = x - c[k].x;
						const float dy = y - c[k].y;
						const float d2 = dx * dx + dy * dy;

						if (d2 < R2 && d2 > 0.0f) {
							const float s = KICK / std::sqrt(d2);
							u += dx * s;
							v += dy * s;
						}
					}

					x += u * DT;
					y += v * DT;

					if (x < 0.0f) {
						x = -x;
						u = -u;
					}

					if (x > BOX) {
						x = 2.0f * BOX - x;
						u = -u;
					}

					if (y < 0.0f) {
						y = -y;
						v = -v;
					}

					if (y > BOX) {
						y = 2.0f * BOX - y;
						v = -v;
					}

					px[i] = std::clamp(x, 0.0f, BOX);
					py[i] = std::clamp(y, 0.0f, BOX);
					vx[i] = u;
					vy[i] = v;
				}
			});
		}

		void publish(snap& out) const noexcept {
			out.px = px;
			out.py = py;
		}

		uint64_t hash() const noexcept {
			uint64_t h = 14695981039346656037ull;

			auto mix = [&h](const std::array<float, N>& col) noexcept {
				const auto* b = reinterpret_cast<const unsigned char*>(col.data());

				for (size_t i = 0; i < sizeof(float) * N; ++i) {
					h ^= b[i];
					h *= 1099511628211ull;
				}
			};

			mix(px);
			mix(py);
			mix(vx);
			mix(vy);
			return h;
		}
	};

	static_assert(sizeof(toysim::cmd) == 12 && offsetof(toysim::cmd, x) == 4, "a journal's byte 55 is the top byte of its first command's x");

	toysim gsim;
	simrt<toysim> gsimrt;

	// electricity bill goes-
	struct burnjob {
		void operator()() const noexcept {
			ZoneScopedN("burn");
			const uint64_t t = mnow();
			const uint64_t span = SDL_GetPerformanceFrequency() / 20;

			while (mnow() - t < span) {}

			if (!gsimrt.done())
				gjobs.enqueue(burnjob{}, jprio::low);
		}
	};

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
	bool burn = false;

	for (int i = 1; i < argc; ++i) {
		if (argv[i] && std::strcmp(argv[i], "--burn") == 0)
			burn = true;
	}

	gsim.seed(SIMSEED);

	if (burn) {
		const int n = SDL_GetNumLogicalCPUCores();

		for (int i = 0; i < n; ++i)
			gjobs.enqueue(burnjob{}, jprio::low);
	}

	int code = 0;

	if (!gsimrt.start(gsim, cfg)) {
		std::printf("simtest: start failed\n"); // reason already logged probably
		code = 2;
	} else {
		if (cfg.replay) {
			while (!gsimrt.done())
				SDL_Delay(1);
		} else {
			xorshift r{CMDSEED};

			while (!gsimrt.done()) {
				(void)gsimrt.push(toysim::cmd{1, r.unit() * toysim::BOX, r.unit() * toysim::BOX});
				SDL_Delay(16);
			}
		}

		gsimrt.stop();

		const unsigned long long ticks = gsimrt.acquire().tick + 1;
		const unsigned long long h = gsim.hash();
		const uint64_t m = gsimrt.mismatch();

		if (!cfg.replay) {
			std::printf("ticks %llu hash %016llx\n", ticks, h);
		} else if (m == UINT64_MAX) {
			std::printf("ticks %llu hash %016llx replay ok\n", ticks, h);
		} else {
			std::printf("ticks %llu hash %016llx replay mismatch at tick %llu\n", ticks, h, static_cast<unsigned long long>(m));
			code = 1;
		}
	}

	gm.mark(mmark::quit);
	gjobs.sjoin();
	gm.mark(mmark::joined);
	gm.report();

	std::fflush(stdout); // important for logging! cannot skip
	std::_Exit(code);
}
