#pragma once
#include <core/jobs.hpp>
#include <dbg/metrics.hpp>
#include <tracy/Tracy.hpp>
#include <rpmalloc.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
static_assert(RVIEW_METRICS, "simrt schedules ticks on mnow(), which returns 0 when RVIEW_METRICS is 0");
struct simcfg {
	const char* record = nullptr; // --record <path>
	const char* replay = nullptr; // --replay <path>
	bool fast = false;			  // --fast
	uint64_t ticks = 0;			  // --ticks <n>
	uint32_t journalcap = 1u << 20;
	uint32_t hz = 0; // 0 = G::hz
};
inline simcfg simargs(int argc, char** argv) noexcept {
	simcfg c{};
	if (!argv)
		return c;
	for (int i = 1; i < argc; ++i) {
		const char* a = argv[i];
		const char* v = i + 1 < argc ? argv[i + 1] : nullptr;
		if (!a)
			continue;
		if (std::strcmp(a, "--record") == 0 && v) {
			c.record = v;
			++i;
		} else if (std::strcmp(a, "--replay") == 0 && v) {
			c.replay = v;
			++i;
		} else if (std::strcmp(a, "--fast") == 0) {
			c.fast = true;
		} else if (std::strcmp(a, "--ticks") == 0 && v && *v >= '0' && *v <= '9') {
			char* end = nullptr;
			const unsigned long long n = std::strtoull(v, &end, 10);
			if (*end == '\0') {
				c.ticks = n;
				++i;
			}
		}
	}
	return c;
}
template <typename G> struct simsnap {
	uint64_t tick;
	typename G::snap s;
};
template <typename G> struct simrt {
	using cmd = typename G::cmd;
	using snap = typename G::snap;
	static_assert(std::is_same_v<std::remove_cv_t<decltype(G::hz)>, uint32_t>, "G::hz: static constexpr uint32_t, ticks per second");
	static_assert(G::hz > 0, "G::hz: at least one tick per second");
	static_assert(std::is_trivially_copyable_v<cmd>, "G::cmd is journaled as raw bytes: trivially copyable");
	static_assert(sizeof(cmd) <= 64, "G::cmd: 64 bytes at most");
	static_assert(std::is_default_constructible_v<cmd>, "G::cmd: default-constructible, the feed's cells and the batch hold one");
	static_assert(std::is_default_constructible_v<snap>, "G::snap: default-constructible");
	static_assert(std::is_same_v<decltype(std::declval<G&>().tick(std::declval<const cmd*>(), uint32_t{}, uint64_t{})), void>,
				  "G::tick(const cmd*, uint32_t, uint64_t) returns void");
	static_assert(noexcept(std::declval<G&>().tick(std::declval<const cmd*>(), uint32_t{}, uint64_t{})), "G::tick: noexcept");
	static_assert(std::is_same_v<decltype(std::declval<const G&>().publish(std::declval<snap&>())), void>, "G::publish(snap&) const returns void");
	static_assert(noexcept(std::declval<const G&>().publish(std::declval<snap&>())), "G::publish: noexcept");
	static_assert(std::is_same_v<decltype(std::declval<const G&>().hash()), uint64_t>, "G::hash() const returns uint64_t");
	static_assert(noexcept(std::declval<const G&>().hash()), "G::hash: noexcept");
	inline static constexpr uint32_t FEEDCAP = 4096;
	inline static constexpr uint32_t BATCH = 1024;
	inline static constexpr uint64_t NCHK = 65536;
	inline static constexpr uint64_t CHKEVERY = 64;
	inline static constexpr uint64_t BEHIND = 4;
	inline static constexpr uint64_t SLACKNS = 100000;
	inline static constexpr uint32_t FRESH = 4;
	inline static constexpr uint32_t SLOT = 3;
	inline static constexpr uint32_t JVERSION = 1;
	inline static constexpr uint64_t JHEAD = 40;
	inline static constexpr uint64_t JCMD = 8 + sizeof(cmd);
	inline static constexpr uint64_t JCHK = 16;
	struct jrec {
		uint64_t tick;
		cmd c;
	};
	struct jchk {
		uint64_t tick;
		uint64_t hash;
	};
	static_assert(sizeof(jchk) == JCHK, "a checkpoint is a tick and a hash");
	static float clamp_timescale(float ts) noexcept {
		if (!(ts > 0.0f))
			return 0.0f;
		return ts > 10.0f ? 10.0f : ts;
	}
	bool start(G& sim, const simcfg& c) noexcept {
		if (used) [[unlikely]] {
			SDL_Log("simrt: start() refused: one run per simrt");
			return false;
		}
		fin.store(true, std::memory_order_relaxed);
		g = &sim;
		cfg = c;
		hz = cfg.hz ? cfg.hz : G::hz;
		f = SDL_GetPerformanceFrequency();
		upto = cfg.ticks ? cfg.ticks : UINT64_MAX;
		rep = false;
		rec = false;
		if (f == 0) [[unlikely]] {
			SDL_Log("simrt: no performance counter");
			return false;
		}
		if (cfg.replay) {
			if (!jload(cfg.replay))
				return false;
			rep = true;
			upto = std::min(upto, rticks);
		}
		if (cfg.record) {
			jcap = cfg.journalcap;
			jc.reset(new (std::nothrow) jrec[jcap]());
			jk.reset(new (std::nothrow) jchk[NCHK]());
			if (!jc || !jk) {
				SDL_Log("simrt: no memory for a journal of %u commands", cfg.journalcap);
				return false;
			}
			njc = 0;
			njk = 0;
			jticks = 0;
			rec = true;
		}
		snaps.reset(new (std::nothrow) simsnap<G>[3]());
		if (!snaps) {
			SDL_Log("simrt: no memory for snapshots");
			return false;
		}
		for (uint32_t i = 0; i < 3; ++i)
			snaps[i].tick = UINT64_MAX;
		back = 0;
		front = 2;
		shared.store(1, std::memory_order_relaxed);
		batch.fill(cmd{});
		next = 0;
		dropped.store(0, std::memory_order_relaxed);
		mism.store(UINT64_MAX, std::memory_order_relaxed);
		used = true;
		t0 = mnow();
		last_now = t0;
		accum = 1.0;
		clk_now.store(t0, std::memory_order_relaxed);
		clk_accum.store(1.0, std::memory_order_relaxed);
		clk_next.store(0, std::memory_order_relaxed);
		clk_seq.store(0, std::memory_order_relaxed);
		fin.store(false, std::memory_order_relaxed);
		inflight.store(true, std::memory_order_relaxed);
		kick();
		if (!cfg.fast) {
			timer = SDL_AddTimerNS((1000000000ull + hz - 1) / hz + SLACKNS, &ontimer, this);
			if (!timer) [[unlikely]] {
				SDL_Log("simrt: SDL_AddTimerNS failed: %s", SDL_GetError());
				halt();
				return false;
			}
		}
		live = true;
		return true;
	}
	void stop() noexcept {
		if (!live)
			return;
		live = false;
		halt();
		if (rec && jticks > 0 && (njk == 0 || jk[njk - 1].tick != jticks - 1))
			jk[njk++] = jchk{jticks - 1, g->hash()};
		if (cfg.record)
			jsave(cfg.record);
		if (const uint64_t n = nfull.load(std::memory_order_relaxed); n > 0)
			SDL_Log("simrt: the full feed refused %llu commands", static_cast<unsigned long long>(n));
	}
	void reset() noexcept {
		if (live)
			stop();
		cmd tmp{};
		while (feed.pop(tmp)) {}
		rc.reset();
		rk.reset();
		jc.reset();
		jk.reset();
		nrc = 0;
		nrk = 0;
		rticks = 0;
		rpos = 0;
		rkpos = 0;
		njc = 0;
		njk = 0;
		jticks = 0;
		jcap = 0;
		nfull.store(0, std::memory_order_relaxed);
		step_ticks.store(0, std::memory_order_relaxed);
		used = false;
	}
	void wake() noexcept {
		if (live && !fin.load(std::memory_order_relaxed) && !inflight.exchange(true, std::memory_order_acq_rel))
			kick();
	}
	bool push(const cmd& c) noexcept {
		if (feed.push(c)) [[likely]]
			return true;
		if (nfull.fetch_add(1, std::memory_order_relaxed) == 0) [[unlikely]]
			SDL_Log("simrt: feed full at %u commands: pushes fail until a tick drains it", FEEDCAP);
		return false;
	}
	const simsnap<G>& acquire() noexcept {
		if (shared.load(std::memory_order_relaxed) & FRESH) {
			front = shared.exchange(front, std::memory_order_acq_rel) & SLOT;
		}
		return snaps[front];
	}
	double alpha(uint64_t tick) const noexcept {
		if (cfg.fast || rep || tick == UINT64_MAX || paused.load(std::memory_order_relaxed))
			return 1.0;
		const float ts = clamp_timescale(timescale.load(std::memory_order_relaxed));
		uint64_t base_now = 0;
		double base_acc = 0.0;
		uint64_t base_next = 0;
		for (;;) {
			const uint32_t s0 = clk_seq.load(std::memory_order_acquire);
			if (s0 & 1u)
				continue;
			base_now = clk_now.load(std::memory_order_relaxed);
			base_acc = clk_accum.load(std::memory_order_relaxed);
			base_next = clk_next.load(std::memory_order_relaxed);
			std::atomic_thread_fence(std::memory_order_acquire);
			if (clk_seq.load(std::memory_order_relaxed) == s0)
				break;
		}
		const uint64_t now = mnow();
		const double dt_ticks = (ts > 0.0f && now > base_now) ? (static_cast<double>(now - base_now) / static_cast<double>(f)) *
																	static_cast<double>(hz) * static_cast<double>(ts)
															  : 0.0;
		const double ahead = static_cast<double>(static_cast<int64_t>(base_next) - 1 - static_cast<int64_t>(tick));
		const double x = ahead + base_acc + dt_ticks;
		return x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
	}
	bool done() const noexcept {
		return fin.load(std::memory_order_relaxed);
	}
	uint64_t mismatch() const noexcept {
		return mism.load(std::memory_order_relaxed);
	}
	uint64_t waitns(uint64_t now) const noexcept {
		const uint64_t base = (1000000000ull + hz - 1) / hz;
		if (paused.load(std::memory_order_relaxed))
			return base < 16000000ull ? base : 16000000ull;
		const float ts = clamp_timescale(timescale.load(std::memory_order_relaxed));
		const double eff_hz = static_cast<double>(hz) * static_cast<double>(ts > 1.0f ? ts : 1.0f);
		const uint64_t period_ns = static_cast<uint64_t>(1000000000.0 / eff_hz);
		const uint64_t max_wait = period_ns < 16000000ull ? period_ns : 16000000ull;
		if (ts > 0.0f) {
			uint64_t base_now = 0;
			double base_acc = 0.0;
			for (;;) {
				const uint32_t s0 = clk_seq.load(std::memory_order_acquire);
				if (s0 & 1u)
					continue;
				base_now = clk_now.load(std::memory_order_relaxed);
				base_acc = clk_accum.load(std::memory_order_relaxed);
				std::atomic_thread_fence(std::memory_order_acquire);
				if (clk_seq.load(std::memory_order_relaxed) == s0)
					break;
			}
			const double dt_ticks =
				now > base_now ? (static_cast<double>(now - base_now) / static_cast<double>(f)) * static_cast<double>(hz) * static_cast<double>(ts)
							   : 0.0;
			const double rem_ticks = 1.0 - (base_acc + dt_ticks);
			if (rem_ticks <= 0.0)
				return 100000ull;
			const double rem_ns = (rem_ticks / (static_cast<double>(hz) * static_cast<double>(ts))) * 1000000000.0;
			if (rem_ns < static_cast<double>(max_wait)) {
				const uint64_t w = static_cast<uint64_t>(rem_ns);
				return w > 100000ull ? w : 100000ull;
			}
		}
		return max_wait;
	}
	void kick() noexcept {
		gjobs.enqueue([this]() noexcept { loop(); }, jprio::high);
	}
	static Uint64 SDLCALL ontimer(void* self, SDL_TimerID, Uint64) noexcept {
		return static_cast<simrt*>(self)->tock();
	}
	uint64_t tock() noexcept {
		const uint64_t now = mnow();
		if (!tinit) [[unlikely]] {
			tinit = true;
			gm.wkind(4);
			rpmalloc_thread_initialize();
		}
		ZoneScopedN("simclock");
		if (!fin.load(std::memory_order_relaxed) && !inflight.exchange(true, std::memory_order_acq_rel))
			kick();
		return waitns(now) + SLACKNS;
	}
	void publish_clock() noexcept {
		const uint32_t s = clk_seq.load(std::memory_order_relaxed);
		clk_seq.store(s + 1u, std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_release);
		clk_now.store(last_now, std::memory_order_relaxed);
		clk_accum.store(accum, std::memory_order_relaxed);
		clk_next.store(next, std::memory_order_relaxed);
		clk_seq.store(s + 2u, std::memory_order_release);
	}
	void advance_clock(uint64_t now) noexcept {
		const uint64_t elapsed = now > last_now ? now - last_now : 0;
		last_now = now;
		if (paused.load(std::memory_order_relaxed)) {
			accum = 0.0;
			return;
		}
		const float ts = clamp_timescale(timescale.load(std::memory_order_relaxed));
		if (ts > 0.0f && elapsed > 0) {
			accum += (static_cast<double>(elapsed) / static_cast<double>(f)) * static_cast<double>(hz) * static_cast<double>(ts);
			if (accum > static_cast<double>(BEHIND)) [[unlikely]] {
				const uint64_t give = static_cast<uint64_t>(accum) - 1;
				gm.sdrop(give);
				dropped.fetch_add(give, std::memory_order_relaxed);
				accum -= static_cast<double>(give);
			}
		}
	}
	void loop() noexcept {
		ZoneScopedN("simjob");
		for (;;) {
			for (;;) {
				if (next >= upto || fin.load(std::memory_order_relaxed)) [[unlikely]] {
					finish();
					return;
				}
				uint64_t due = 0;
				if (!cfg.fast) {
					const uint64_t now = mnow();
					advance_clock(now);
					if (paused.load(std::memory_order_relaxed)) {
						uint32_t st = step_ticks.load(std::memory_order_relaxed);
						bool stepped = false;
						while (st > 0) {
							if (step_ticks.compare_exchange_weak(st, st - 1u, std::memory_order_acq_rel, std::memory_order_relaxed)) {
								stepped = true;
								break;
							}
						}
						if (!stepped)
							break;
						due = now;
					} else {
						if (accum < 1.0)
							break;
						accum -= 1.0;
						const float ts = clamp_timescale(timescale.load(std::memory_order_relaxed));
						const uint64_t late =
							(ts > 0.0f && accum > 0.0)
								? static_cast<uint64_t>(accum * static_cast<double>(f) / (static_cast<double>(hz) * static_cast<double>(ts)))
								: 0;
						due = late < now ? now - late : 0;
					}
				}
				step(next, due);
				++next;
			}
			const uint64_t ln = last_now;
			const double ac = accum;
			publish_clock();
			inflight.store(false, std::memory_order_release);
			if (fin.load(std::memory_order_relaxed))
				return;
			bool need = false;
			if (paused.load(std::memory_order_acquire)) {
				need = step_ticks.load(std::memory_order_acquire) > 0;
			} else {
				const float ts = clamp_timescale(timescale.load(std::memory_order_relaxed));
				const uint64_t now = mnow();
				const double dt_ticks = (ts > 0.0f && now > ln) ? (static_cast<double>(now - ln) / static_cast<double>(f)) * static_cast<double>(hz) *
																	  static_cast<double>(ts)
																: 0.0;
				need = (ac + dt_ticks) >= 1.0;
			}
			if (!need)
				return;
			if (inflight.exchange(true, std::memory_order_acq_rel))
				return;
		}
	}
	void finish() noexcept {
		fin.store(true, std::memory_order_relaxed);
		inflight.store(false, std::memory_order_release);
	}
	void halt() noexcept {
		fin.store(true, std::memory_order_relaxed);
		while (inflight.exchange(true, std::memory_order_acq_rel)) {
			if (!gjobs.hexec(false))
				rview::core::cpu_relax();
		}
		if (timer) {
			SDL_RemoveTimer(timer);
			timer = 0;
		}
	}
	void step(uint64_t t, uint64_t due) noexcept {
		uint64_t ts = 0;
		uint64_t te = 0;
		{
			ZoneScopedN("simtick");
			ts = mnow();
			const uint32_t n = intake(t);
			g->tick(batch.data(), n, t);
			check(t);
			share(t);
			te = mnow();
		}
		FrameMarkNamed("sim");
		gm.stick(te - ts, (cfg.fast || ts < due) ? 0 : ts - due);
	}
	uint32_t intake(uint64_t t) noexcept {
		ZoneScopedN("simfeed");
		uint32_t n = 0;
		if (rep) {
			while (n < BATCH && rpos < nrc && rc[rpos].tick == t)
				batch[n++] = rc[rpos++].c;
		} else {
			while (n < BATCH && feed.pop(batch[n]))
				++n;
		}
		if (rec)
			record(t, n);
		return n;
	}
	void record(uint64_t t, uint32_t n) noexcept {
		if (jcap - njc < n) [[unlikely]] {
			SDL_Log("simrt: journal full at %llu commands: it covers the first %llu ticks",
					static_cast<unsigned long long>(njc),
					static_cast<unsigned long long>(t));
			rec = false;
			if (t > 0 && (njk == 0 || jk[njk - 1].tick != t - 1))
				jk[njk++] = jchk{t - 1, g->hash()};
			return;
		}
		for (uint32_t i = 0; i < n; ++i)
			jc[njc + i] = jrec{t, batch[i]};
		njc += n;
		jticks = t + 1;
	}
	void check(uint64_t t) noexcept {
		const bool put = rec && t % CHKEVERY == CHKEVERY - 1;
		const bool cmp = rep && rkpos < nrk && rk[rkpos].tick == t;
		if (!put && !cmp)
			return;
		ZoneScopedN("simhash");
		const uint64_t h = g->hash();
		if (put) {
			jk[njk++] = jchk{t, h};
			if (njk == NCHK) [[unlikely]] {
				SDL_Log("simrt: journal full at %llu checkpoints: it covers the first %llu ticks",
						static_cast<unsigned long long>(NCHK),
						static_cast<unsigned long long>(t + 1));
				rec = false;
			}
		}
		if (cmp) {
			if (h != rk[rkpos].hash && mism.load(std::memory_order_relaxed) == UINT64_MAX) [[unlikely]] {
				mism.store(t, std::memory_order_relaxed);
				SDL_Log("simrt: replay diverged: the hash after tick %llu differs from the journal's", static_cast<unsigned long long>(t));
			}
			++rkpos;
		}
	}
	void share(uint64_t t) noexcept {
		ZoneScopedN("simpublish");
		simsnap<G>& b = snaps[back];
		b.tick = t;
		g->publish(b.s);
		back = shared.exchange(back | FRESH, std::memory_order_acq_rel) & SLOT;
	}
	bool jload(const char* path) noexcept {
		size_t size = 0;
		void* data = SDL_LoadFile(path, &size);
		if (!data) {
			SDL_Log("simrt: cannot read journal %s: %s", path, SDL_GetError());
			return false;
		}
		const bool ok = jparse(static_cast<const uint8_t*>(data), size, path);
		SDL_free(data);
		return ok;
	}
	bool jparse(const uint8_t* p, uint64_t size, const char* path) noexcept {
		if (size < JHEAD || std::memcmp(p, "RVJ1", 4) != 0 || get32(p + 4) != JVERSION) {
			SDL_Log("simrt: %s is not a version %u journal", path, JVERSION);
			return false;
		}
		const uint32_t jhz = get32(p + 8);
		const uint32_t csize = get32(p + 12);
		if (jhz != hz || csize != sizeof(cmd)) {
			SDL_Log("simrt: %s holds %u Hz ticks and %u-byte commands; this build runs %u Hz and %u-byte commands",
					path,
					jhz,
					csize,
					hz,
					static_cast<uint32_t>(sizeof(cmd)));
			return false;
		}
		const uint64_t ticks = get64(p + 16);
		const uint64_t ncmd = get64(p + 24);
		const uint64_t nchk = get64(p + 32);
		const uint64_t body = size - JHEAD;
		if (ncmd > body / JCMD || nchk > NCHK || ncmd * JCMD + nchk * JCHK != body) {
			SDL_Log("simrt: %s: its counts do not match its size", path);
			return false;
		}
		rc.reset(new (std::nothrow) jrec[ncmd]());
		rk.reset(new (std::nothrow) jchk[nchk]());
		if (!rc || !rk) {
			SDL_Log("simrt: no memory to replay %s", path);
			return false;
		}
		const uint8_t* q = p + JHEAD;
		uint32_t same = 0;
		for (uint64_t i = 0; i < ncmd; ++i, q += JCMD) {
			const uint64_t t = get64(q);
			same = (i > 0 && t == rc[i - 1].tick) ? same + 1 : 1;
			if (t >= ticks || (i > 0 && t < rc[i - 1].tick) || same > BATCH) {
				SDL_Log("simrt: %s: command %llu breaks tick order", path, static_cast<unsigned long long>(i));
				return false;
			}
			rc[i].tick = t;
			std::memcpy(&rc[i].c, q + 8, sizeof(cmd));
		}
		for (uint64_t i = 0; i < nchk; ++i, q += JCHK) {
			const uint64_t t = get64(q);
			if (t >= ticks || (i > 0 && t <= rk[i - 1].tick)) {
				SDL_Log("simrt: %s: checkpoint %llu breaks tick order", path, static_cast<unsigned long long>(i));
				return false;
			}
			rk[i] = jchk{t, get64(q + 8)};
		}
		nrc = ncmd;
		nrk = nchk;
		rticks = ticks;
		rpos = 0;
		rkpos = 0;
		return true;
	}
	void jsave(const char* path) noexcept {
		const uint64_t bytes = JHEAD + njc * JCMD + njk * JCHK;
		const size_t n = static_cast<size_t>(bytes);
		std::unique_ptr<uint8_t[]> buf(n == bytes ? new (std::nothrow) uint8_t[n] : nullptr);
		if (!buf) {
			SDL_Log("simrt: no memory to write journal %s", path);
			return;
		}
		uint8_t* q = buf.get();
		std::memcpy(q, "RVJ1", 4);
		put32(q + 4, JVERSION);
		put32(q + 8, hz);
		put32(q + 12, static_cast<uint32_t>(sizeof(cmd)));
		put64(q + 16, jticks);
		put64(q + 24, njc);
		put64(q + 32, njk);
		q += JHEAD;
		for (uint64_t i = 0; i < njc; ++i, q += JCMD) {
			put64(q, jc[i].tick);
			std::memcpy(q + 8, &jc[i].c, sizeof(cmd));
		}
		for (uint64_t i = 0; i < njk; ++i, q += JCHK) {
			put64(q, jk[i].tick);
			put64(q + 8, jk[i].hash);
		}
		if (!SDL_SaveFile(path, buf.get(), n))
			SDL_Log("simrt: cannot write journal %s: %s", path, SDL_GetError());
	}
	static void put32(uint8_t* p, uint32_t v) noexcept {
		for (uint32_t i = 0; i < 4; ++i)
			p[i] = static_cast<uint8_t>(v >> (8 * i));
	}
	static void put64(uint8_t* p, uint64_t v) noexcept {
		for (uint32_t i = 0; i < 8; ++i)
			p[i] = static_cast<uint8_t>(v >> (8 * i));
	}
	static uint32_t get32(const uint8_t* p) noexcept {
		uint32_t v = 0;
		for (uint32_t i = 0; i < 4; ++i)
			v |= static_cast<uint32_t>(p[i]) << (8 * i);
		return v;
	}
	static uint64_t get64(const uint8_t* p) noexcept {
		uint64_t v = 0;
		for (uint32_t i = 0; i < 8; ++i)
			v |= static_cast<uint64_t>(p[i]) << (8 * i);
		return v;
	}
	alignas(std::hardware_destructive_interference_size) std::atomic<float> timescale{1.0f};
	alignas(std::hardware_destructive_interference_size) std::atomic<bool> paused{false};
	alignas(std::hardware_destructive_interference_size) std::atomic<uint32_t> step_ticks{0};
	G* g = nullptr;
	simcfg cfg{};
	uint32_t hz = G::hz;
	uint64_t f = 0;
	uint64_t t0 = 0;
	uint64_t upto = 0;
	bool rep = false;
	std::unique_ptr<simsnap<G>[]> snaps;
	std::unique_ptr<jrec[]> jc;
	std::unique_ptr<jchk[]> jk;
	uint64_t jcap = 0;
	std::unique_ptr<jrec[]> rc;
	std::unique_ptr<jchk[]> rk;
	uint64_t nrc = 0;
	uint64_t nrk = 0;
	uint64_t rticks = 0;
	alignas(std::hardware_destructive_interference_size) SDL_TimerID timer = 0;
	uint32_t front = 2;
	bool live = false;
	bool used = false;
	alignas(std::hardware_destructive_interference_size) uint64_t next = 0;
	uint64_t last_now = 0;
	double accum = 0.0;
	uint64_t njc = 0;
	uint64_t njk = 0;
	uint64_t jticks = 0;
	uint64_t rpos = 0;
	uint64_t rkpos = 0;
	uint32_t back = 0;
	bool rec = false;
	std::array<cmd, BATCH> batch{};
	lfmpmc<cmd, FEEDCAP> feed;
	inline static thread_local bool tinit = false;
	alignas(std::hardware_destructive_interference_size) std::atomic<uint32_t> clk_seq{0};
	std::atomic<uint64_t> clk_now{0};
	std::atomic<double> clk_accum{0.0};
	std::atomic<uint64_t> clk_next{0};
	alignas(std::hardware_destructive_interference_size) std::atomic<bool> inflight{false};
	alignas(std::hardware_destructive_interference_size) std::atomic<uint64_t> dropped{0};
	alignas(std::hardware_destructive_interference_size) std::atomic<uint32_t> shared{1};
	alignas(std::hardware_destructive_interference_size) std::atomic<bool> fin{false};
	alignas(std::hardware_destructive_interference_size) std::atomic<uint64_t> mism{UINT64_MAX};
	alignas(std::hardware_destructive_interference_size) std::atomic<uint64_t> nfull{0};
};