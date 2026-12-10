#include <client/arpg/audio.hpp>
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_log.h>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace {
	constexpr float kSampleRate = 48000.0f;
	constexpr float kTwoPi = 6.28318530718f;

	struct AudioState {
		// Written on main thread, read on audio thread
		std::atomic<bool> rewinding{false};
		std::atomic<float> scrubRate{0.0f};
		std::atomic<float> depthNorm{0.0f};
		std::atomic<uint32_t> wallHitCounter{0};
		std::atomic<uint32_t> paradoxPingCounter{0};

		// Audio-thread-only DSP state
		uint32_t seenWall = 0;
		uint32_t seenParadox = 0;
		uint32_t rng = 0x12345678u;
		float lp = 0.0f;
		float whooshEnv = 0.0f;
		float sweepPhase = 0.0f;
		float wallTimer = 0.0f;
		float wallPhase = 0.0f;
		float pingTimer = 0.0f;
		float pingPhase1 = 0.0f;
		float pingPhase2 = 0.0f;
	};

	AudioState g_audio{};
	SDL_AudioStream* g_stream = nullptr;

	float next_noise(uint32_t& s) noexcept {
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		return static_cast<float>(static_cast<int32_t>(s)) * (1.0f / 2147483648.0f);
	}

	void SDLCALL audio_callback(void* userdata, SDL_AudioStream* stream, int additional_amount, int) noexcept {
		if (!userdata || !stream || additional_amount <= 0)
			return;
		auto& st = *static_cast<AudioState*>(userdata);

		const bool rew = st.rewinding.load(std::memory_order_relaxed);
		const float rate = st.scrubRate.load(std::memory_order_relaxed);
		const float depth = st.depthNorm.load(std::memory_order_relaxed);
		const uint32_t wCnt = st.wallHitCounter.load(std::memory_order_relaxed);
		const uint32_t pCnt = st.paradoxPingCounter.load(std::memory_order_relaxed);

		if (wCnt != st.seenWall) {
			st.seenWall = wCnt;
			st.wallTimer = 0.060f;
			st.wallPhase = 0.0f;
		}
		if (pCnt != st.seenParadox) {
			st.seenParadox = pCnt;
			st.pingTimer = 0.140f;
			st.pingPhase1 = 0.0f;
			st.pingPhase2 = 0.0f;
		}

		const float invSr = 1.0f / kSampleRate;
		const float targetWhoosh = rew ? (0.14f + 0.14f * rate) : 0.0f;
		const float cutoff = 0.025f + 0.12f * (rate + 0.5f * depth);
		const float lpAlpha = cutoff < 0.45f ? cutoff : 0.45f;
		const float sweepHz = 160.0f + 260.0f * rate + 180.0f * depth;

		int remaining = additional_amount / static_cast<int>(sizeof(float));
		float buf[256];

		while (remaining > 0) {
			const int n = remaining < 256 ? remaining : 256;
			for (int i = 0; i < n; ++i) {
				float out = 0.0f;

				// 1. Reverse whoosh bed (1-pole LP noise + rising sine sweep)
				st.whooshEnv += (targetWhoosh - st.whooshEnv) * 0.0025f;
				if (st.whooshEnv > 1e-4f) {
					const float white = next_noise(st.rng);
					st.lp += (white - st.lp) * lpAlpha;
					st.sweepPhase += kTwoPi * sweepHz * invSr;
					if (st.sweepPhase >= kTwoPi)
						st.sweepPhase -= kTwoPi;
					out += st.whooshEnv * (st.lp * 0.85f + std::sin(st.sweepPhase) * 0.25f);
				}

				// 2. Wall-hit clunk (60 ms decaying 90 Hz sine + noise burst)
				if (st.wallTimer > 0.0f) {
					const float env = st.wallTimer / 0.060f;
					st.wallPhase += kTwoPi * 90.0f * invSr;
					const float burst = next_noise(st.rng) * env * env;
					out += 0.35f * env * (std::sin(st.wallPhase) * 0.8f + burst * 0.4f);
					st.wallTimer -= invSr;
				}

				// 3. Paradox chime (140 ms dual-detuned 880 Hz + 1320 Hz ping)
				if (st.pingTimer > 0.0f) {
					const float env = st.pingTimer / 0.140f;
					st.pingPhase1 += kTwoPi * 880.0f * invSr;
					st.pingPhase2 += kTwoPi * 1320.0f * invSr;
					out += 0.20f * env * env * (std::sin(st.pingPhase1) + 0.7f * std::sin(st.pingPhase2));
					st.pingTimer -= invSr;
				}

				if (out > 0.85f)
					out = 0.85f;
				else if (out < -0.85f)
					out = -0.85f;
				buf[i] = out;
			}
			SDL_PutAudioStreamData(stream, buf, n * static_cast<int>(sizeof(float)));
			remaining -= n;
		}
	}
}

namespace arpgaudio {
	void boot() noexcept {
		if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
			SDL_Log("arpgaudio: SDL_InitSubSystem(SDL_INIT_AUDIO) failed: %s", SDL_GetError());
			return;
		}
		const SDL_AudioSpec spec{SDL_AUDIO_F32, 1, static_cast<int>(kSampleRate)};
		g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, audio_callback, &g_audio);
		if (!g_stream) {
			SDL_Log("arpgaudio: SDL_OpenAudioDeviceStream failed: %s", SDL_GetError());
			return;
		}
		SDL_ResumeAudioStreamDevice(g_stream);
	}

	void update(const arpg::snap& s, const arpg::tuning& tun, bool newTick) noexcept {
		if (!g_stream)
			return;
		const bool rew = (s.scrub == arpg::SCBACK);
		const float maxStep = static_cast<float>(tun.rstep ? tun.rstep : 1u);
		const float rate = rew ? (static_cast<float>(s.scrub_steps) / maxStep) : 0.0f;
		const float depth = static_cast<float>(s.depth) / static_cast<float>(arpg::NHIST);
		g_audio.rewinding.store(rew, std::memory_order_relaxed);
		g_audio.scrubRate.store(rate > 1.0f ? 1.0f : rate, std::memory_order_relaxed);
		g_audio.depthNorm.store(depth > 1.0f ? 1.0f : depth, std::memory_order_relaxed);
		if (newTick && s.stop_edge != 0)
			g_audio.wallHitCounter.fetch_add(1u, std::memory_order_relaxed);
		if (newTick && s.undied != 0)
			g_audio.paradoxPingCounter.fetch_add(1u, std::memory_order_relaxed);
	}

	void quit() noexcept {
		if (g_stream) {
			SDL_DestroyAudioStream(g_stream);
			g_stream = nullptr;
		}
	}
}