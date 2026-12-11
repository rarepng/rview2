#include <client/argptest/analyze.hpp>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

	arpg::trec o;
	arpg::ledger ol;
	std::array<arpg::cmd, 4096> batch;

	struct tally {
		uint64_t fwd = 0;
		uint64_t scrub = 0;
		uint64_t kills = 0;
		std::array<uint64_t, arpg::NKIND> bykind{};
		uint64_t rerolls = 0;
		uint64_t sdevn = 0;
		double sdevmin = 0.0;
		double sdevmax = 0.0;
		double sdevsum = 0.0;
		int64_t sandpicked = 0;
		uint64_t rewinds = 0;
		uint64_t rewound = 0;
		uint64_t rec = 0;
		uint64_t recmax = 0;
		int64_t rsandsum = 0;
		int64_t rsandmax = 0;
		std::array<uint64_t, 5> rstop{};
		uint64_t deaths = 0;
		uint64_t rewoundout = 0;
		uint64_t accepts = 0;
		bool hasq1 = false;
		bool hasq2 = false;
		uint64_t q1tick = 0;
		uint64_t q2tick = 0;
		uint64_t dogkills = 0;
		bool hasdog = false;
		uint64_t dogtick = 0;
		uint64_t buys = 0;
		int64_t buysand = 0;
		uint64_t resitems = 0;
		uint64_t resrolls = 0;
		uint64_t allocs = 0;
		uint64_t equips = 0;
		uint64_t destroys = 0;
		uint64_t picks = 0;
		uint64_t rwt = 0;
		int64_t rspent = 0;
		uint8_t rdstate = arpg::DALIVE;
	};

	uint32_t r32(const unsigned char* p) noexcept {
		uint32_t v;
		std::memcpy(&v, p, 4);
		return v;
	}

	uint64_t r64(const unsigned char* p) noexcept {
		uint64_t v;
		std::memcpy(&v, p, 8);
		return v;
	}

	int done(unsigned char* buf, std::FILE* csv, int rc) noexcept {
		if (csv)
			std::fclose(csv);

		std::free(buf);
		return rc;
	}

	template <size_t N> bool has(const std::array<uint32_t, N>& arr, uint32_t h) noexcept {
		for (uint32_t x : arr)
			if (x == h)
				return true;

		return false;
	}

	void emit(std::FILE* csv, uint64_t t, uint64_t wt, const char* ev, uint64_t a, uint64_t b, int64_t v, uint64_t c) noexcept {
		if (!csv)
			return;

		std::fprintf(csv,
					 "%llu,%llu,%s,%llu,%llu,%lld,%llu\n",
					 static_cast<unsigned long long>(t),
					 static_cast<unsigned long long>(wt),
					 ev,
					 static_cast<unsigned long long>(a),
					 static_cast<unsigned long long>(b),
					 static_cast<long long>(v),
					 static_cast<unsigned long long>(c));
	}

	void fmtmin(char (&buf)[32], bool ok, uint64_t tick, uint32_t hz) noexcept {
		if (!ok) {
			buf[0] = '-';
			buf[1] = '\0';
			return;
		}
		std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(tick) / (static_cast<double>(hz ? hz : 1u) * 60.0));
	}

	void scrubtick(const arpgsim& sim, std::FILE* csv, tally& s, uint64_t t, uint64_t wt, uint32_t si, bool same) noexcept {
		++s.scrub;

		if (sim.led.rewinds > ol.rewinds) {
			++s.rewinds;
			s.rwt = o.world.wtick;
			s.rspent = ol.spent;
			s.rdstate = o.pl.dstate;
			emit(csv, t, wt, "rewind", ol.depth, 0, static_cast<int64_t>(o.world.wtick), 0);
		}

		if (same) {
			for (uint32_t i = 0; i < arpg::NSPAWN; ++i) {
				if (sim.led.inst[si].stacks[i] > ol.inst[si].stacks[i])
					emit(csv, t, wt, "stack", i, sim.led.inst[si].stacks[i], 0, 0);
			}
		}

		if (sim.led.crossings > ol.crossings)
			emit(csv, t, wt, "crossing", 0, 0, static_cast<int64_t>(sim.led.crossings - ol.crossings), 0);
	}

	void fwdtick(const arpgsim& sim, std::FILE* csv, tally& s, uint64_t t, uint64_t wt, uint32_t si, bool same) noexcept {
		++s.fwd;

		if (ol.scrub != arpg::SCOFF) {
			const uint64_t ra = s.rwt >= o.world.wtick ? s.rwt - o.world.wtick : 0;
			const uint64_t rb = ol.stop;
			const int64_t rv = ol.spent - s.rspent;
			const uint64_t rc = (s.rdstate != arpg::DALIVE && o.pl.dstate == arpg::DALIVE) ? 1u : 0u;

			s.rec += ra;
			if (s.rewound == 0 || ra > s.recmax)
				s.recmax = ra;
			s.rsandsum += rv;
			if (s.rewound == 0 || rv > s.rsandmax)
				s.rsandmax = rv;
			if (rb < s.rstop.size())
				++s.rstop[rb];
			if (rc == 1)
				++s.rewoundout;
			++s.rewound;

			emit(csv, t, wt, "rewound", ra, rb, rv, rc);
		}

		if (sim.live.world.enc != arpg::NOENC && same) {
			const uint8_t enc = sim.live.world.enc;

			for (uint32_t i = 0; i < arpg::NSPAWN; ++i) {
				if (sim.led.inst[si].deaths[i] <= ol.inst[si].deaths[i])
					continue;

				const uint32_t k = sim.tun.enc[enc].pt[i].kind;
				const uint32_t c = sim.led.inst[si].deaths[i];
				const arpg::tkind& kd = sim.tun.kind[k];
				int64_t v = 0;

				if (kd.sand > 0) {
					uint64_t r = arpg::lseed(sim.led.seed, sim.live.world.inst, i, c);
					const int32_t dev = static_cast<int32_t>(static_cast<int64_t>(kd.sand) * sim.tun.sanddev / 100);
					const int32_t amount = kd.sand - dev + static_cast<int32_t>(arpg::xorshift64(r) % static_cast<uint64_t>(2 * dev + 1));
					v = amount > 0 ? amount : 0;
				}

				++s.kills;
				if (k < arpg::NKIND)
					++s.bykind[k];
				if (c > 1)
					++s.rerolls;
				if (v > 0) {
					const double sd = static_cast<double>(v - kd.sand) * 100.0 / static_cast<double>(kd.sand);
					if (s.sdevn == 0 || sd < s.sdevmin)
						s.sdevmin = sd;
					if (s.sdevn == 0 || sd > s.sdevmax)
						s.sdevmax = sd;
					s.sdevsum += sd;
					++s.sdevn;
				}
				if (kd.flags & arpg::KBOSS) {
					if (!s.hasdog) {
						s.hasdog = true;
						s.dogtick = t;
					}
					++s.dogkills;
				}

				emit(csv, t, wt, "kill", k, i, v, c);
			}
		}

		if (sim.live.world.gained > o.world.gained) {
			const int64_t d = sim.live.world.gained - o.world.gained;
			s.sandpicked += d;
			emit(csv, t, wt, "sand", 0, 0, d, 0);
		}

		for (uint32_t h : sim.live.bag.inv) {
			if (h == 0 || has(o.bag.inv, h) || has(o.bag.eq, h) || has(o.bag.stock, h))
				continue;

			const uint32_t slot = arpg::hslot(h);
			++s.picks;
			emit(csv, t, wt, "pick", sim.live.it.base[slot], sim.live.it.rar[slot], static_cast<int64_t>(h), 0);
		}

		if (sim.live.world.bought > o.world.bought) {
			const int64_t d = sim.live.world.bought - o.world.bought;
			uint64_t sold = 0;

			for (uint32_t i = 0; i < arpg::NSTOCK; ++i)
				if (o.bag.stock[i] != 0 && sim.live.bag.stock[i] == 0)
					++sold;

			++s.buys;
			s.buysand += d;
			emit(csv, t, wt, "buy", sold, 0, d, 0);
		}

		for (uint32_t g = 0; g < 4; ++g) {
			if (sim.live.bag.eq[g] == o.bag.eq[g])
				continue;

			if (sim.live.bag.eq[g] != 0) {
				++s.equips;
				emit(csv, t, wt, "equip", g, 0, static_cast<int64_t>(sim.live.bag.eq[g]), 0);
			} else {
				emit(csv, t, wt, "unequip", g, 0, 0, 0);
			}
		}

		for (uint32_t h : o.bag.inv) {
			if (h == 0 || has(sim.live.bag.inv, h) || has(sim.live.bag.eq, h))
				continue;

			++s.destroys;
			emit(csv, t, wt, "destroy", 0, 0, static_cast<int64_t>(h), 0);
		}

		if (o.pl.dstate == arpg::DALIVE && sim.live.pl.dstate == arpg::DHELD) {
			++s.deaths;
			emit(csv, t, wt, "death", 0, 0, 0, 0);
		}

		if (o.pl.dstate == arpg::DHELD && sim.live.pl.dstate == arpg::DGONE) {
			++s.accepts;
			emit(csv, t, wt, "accept", 0, 0, 0, 0);
		}

		if (o.pl.dstate == arpg::DGONE && sim.live.pl.dstate == arpg::DALIVE)
			emit(csv, t, wt, "respawn", 0, 0, 0, 0);

		if (sim.live.world.inst > o.world.inst)
			emit(csv, t, wt, "open", sim.live.world.enc, 0, static_cast<int64_t>(sim.live.world.inst), 0);

		if (o.world.enc != arpg::NOENC && sim.live.world.enc == arpg::NOENC)
			emit(csv, t, wt, "close", 0, 0, static_cast<int64_t>(o.world.inst), 0);

		if (sim.live.world.scene != o.world.scene)
			emit(csv, t, wt, "enter", sim.live.world.scene, 0, 0, 0);

		const uint8_t qnew = static_cast<uint8_t>(sim.live.world.quests & ~o.world.quests);
		if (qnew != 0) {
			for (uint32_t bit = 1; bit < 256; bit <<= 1) {
				if ((qnew & bit) == 0)
					continue;

				if (bit == arpg::QKILLS && !s.hasq1) {
					s.hasq1 = true;
					s.q1tick = t;
				}
				if (bit == arpg::QDOG && !s.hasq2) {
					s.hasq2 = true;
					s.q2tick = t;
				}

				emit(csv, t, wt, "quest", bit, 0, 0, 0);
			}
		}

		if (sim.live.pl.level > o.pl.level)
			emit(csv, t, wt, "level", sim.live.pl.level, 0, 0, 0);

		const uint32_t anew = sim.live.bld.tree & ~o.bld.tree;
		if (anew != 0) {
			for (uint32_t n = 0; n < arpg::NNODE; ++n) {
				if (((anew >> n) & 1u) == 0)
					continue;

				++s.allocs;
				emit(csv, t, wt, "alloc", n, 0, 0, 0);
			}
		}

		const uint8_t wnew = static_cast<uint8_t>(sim.live.bld.wishes & ~o.bld.wishes);
		if (wnew != 0) {
			for (uint32_t w = 0; w < arpg::NWISH; ++w) {
				if (((wnew >> w) & 1u) == 0)
					continue;

				emit(csv, t, wt, "wish", w, sim.live.bld.wpen[w], static_cast<int64_t>(sim.led.wtake[w]), sim.live.bld.wdown[w]);
			}
		}

		if (sim.led.vrolls > ol.vrolls) {
			uint64_t na = 0;
			uint64_t nb = 0;

			for (uint32_t h : sim.live.bag.stock) {
				if (h == 0)
					continue;

				++nb;
				const uint32_t slot = arpg::hslot(h);
				const uint32_t naff = sim.live.it.naff[slot];

				for (uint32_t j = 0; j < naff && j < 4; ++j) {
					const uint8_t ak = sim.live.it.akind[slot * 4 + j];
					if (ak < 32 && ((arpg::ARES >> ak) & 1u)) {
						++na;
						break;
					}
				}
			}

			s.resitems += na;
			if (na > 0)
				++s.resrolls;

			emit(csv, t, wt, "vroll", na, nb, static_cast<int64_t>(sim.led.vrolls), 0);
		}
	}

	void summary(const arpgsim& sim, const tally& s, uint64_t ticksrun) noexcept {
		const uint32_t hz = sim.tun.hz ? sim.tun.hz : 1u;
		const double mins = static_cast<double>(ticksrun) / (static_cast<double>(hz) * 60.0);
		const double kpm = mins > 0.0 ? static_cast<double>(s.kills) / mins : 0.0;

		std::printf("analyze: time ticks %llu forward %llu scrub %llu minutes %.2f\n",
					static_cast<unsigned long long>(ticksrun),
					static_cast<unsigned long long>(s.fwd),
					static_cast<unsigned long long>(s.scrub),
					mins);

		std::printf("analyze: kills %llu per_minute %.1f by_kind %llu %llu %llu %llu %llu %llu %llu %llu\n",
					static_cast<unsigned long long>(s.kills),
					kpm,
					static_cast<unsigned long long>(s.bykind[0]),
					static_cast<unsigned long long>(s.bykind[1]),
					static_cast<unsigned long long>(s.bykind[2]),
					static_cast<unsigned long long>(s.bykind[3]),
					static_cast<unsigned long long>(s.bykind[4]),
					static_cast<unsigned long long>(s.bykind[5]),
					static_cast<unsigned long long>(s.bykind[6]),
					static_cast<unsigned long long>(s.bykind[7]));

		if (s.sdevn > 0) {
			std::printf("analyze: rerolls %llu sanddev min %.1f max %.1f mean %.2f\n",
						static_cast<unsigned long long>(s.rerolls),
						s.sdevmin,
						s.sdevmax,
						s.sdevsum / static_cast<double>(s.sdevn));
		} else {
			std::printf("analyze: rerolls %llu sanddev min - max - mean -\n", static_cast<unsigned long long>(s.rerolls));
		}

		const int64_t kept = sim.live.world.gained;
		const int64_t paid = sim.led.spent;
		const int64_t bought = sim.live.world.bought;
		const int64_t left = kept - bought - paid;
		std::printf("analyze: sand picked %lld kept %lld paid %lld bought %lld left %lld\n",
					static_cast<long long>(s.sandpicked),
					static_cast<long long>(kept),
					static_cast<long long>(paid),
					static_cast<long long>(bought),
					static_cast<long long>(left));

		const double recmean = s.rewound > 0 ? static_cast<double>(s.rec) / static_cast<double>(s.rewound) : 0.0;
		const double sandmean = s.rewound > 0 ? static_cast<double>(s.rsandsum) / static_cast<double>(s.rewound) : 0.0;
		std::printf("analyze: rewinds %llu records %llu mean %.1f max %llu sand_mean %.1f sand_max %lld end %llu sand %llu slot %llu ground %llu "
					"released %llu\n",
					static_cast<unsigned long long>(s.rewinds),
					static_cast<unsigned long long>(s.rec),
					recmean,
					static_cast<unsigned long long>(s.recmax),
					sandmean,
					static_cast<long long>(s.rsandmax),
					static_cast<unsigned long long>(s.rstop[arpg::RSEND]),
					static_cast<unsigned long long>(s.rstop[arpg::RSSAND]),
					static_cast<unsigned long long>(s.rstop[arpg::RSSLOT]),
					static_cast<unsigned long long>(s.rstop[arpg::RSGROUND]),
					static_cast<unsigned long long>(s.rstop[arpg::RSNONE]));

		std::printf("analyze: deaths %llu rewound_out %llu accepted %llu\n",
					static_cast<unsigned long long>(s.deaths),
					static_cast<unsigned long long>(s.rewoundout),
					static_cast<unsigned long long>(s.accepts));

		uint64_t sttot = 0;
		uint64_t stmax = 0;
		for (uint32_t i = 0; i < arpg::NINST; ++i) {
			for (uint32_t j = 0; j < arpg::NSPAWN; ++j) {
				const uint64_t v = sim.led.inst[i].stacks[j];
				sttot += v;
				if (v > stmax)
					stmax = v;
			}
		}
		std::printf("analyze: stacks total %llu max %llu\n", static_cast<unsigned long long>(sttot), static_cast<unsigned long long>(stmax));

		char q1[32], q2[32];
		fmtmin(q1, s.hasq1, s.q1tick, hz);
		fmtmin(q2, s.hasq2, s.q2tick, hz);
		std::printf("analyze: quests q1 %s q2 %s\n", q1, q2);

		char df[32];
		fmtmin(df, s.hasdog, s.dogtick, hz);
		std::printf("analyze: dog kills %llu first %s\n", static_cast<unsigned long long>(s.dogkills), df);

		const uint64_t wtaken = sim.live.bld.wishes;
		uint64_t wtakes = 0;
		uint64_t wbits = 0;
		for (uint32_t w = 0; w < arpg::NWISH; ++w)
			wtakes += sim.led.wtake[w];
		for (uint32_t b = 0; b < 8; ++b)
			if ((wtaken >> b) & 1u)
				++wbits;
		std::printf("analyze: wishes taken %llu takes %llu rerolls %llu\n",
					static_cast<unsigned long long>(wtaken),
					static_cast<unsigned long long>(wtakes),
					static_cast<unsigned long long>(wtakes - wbits));

		std::printf("analyze: vendor rolls %llu buys %llu sand %lld resist_items %llu resist_rolls %llu\n",
					static_cast<unsigned long long>(sim.led.vrolls),
					static_cast<unsigned long long>(s.buys),
					static_cast<long long>(s.buysand),
					static_cast<unsigned long long>(s.resitems),
					static_cast<unsigned long long>(s.resrolls));

		std::printf("analyze: build allocs %llu equips %llu destroys %llu picks %llu\n",
					static_cast<unsigned long long>(s.allocs),
					static_cast<unsigned long long>(s.equips),
					static_cast<unsigned long long>(s.destroys),
					static_cast<unsigned long long>(s.picks));

		std::printf("analyze: crossings %llu\n", static_cast<unsigned long long>(sim.led.crossings));
	}

} // namespace

int analyze(arpgsim& sim, const char* journal, const char* events) noexcept {
	std::FILE* jf = journal ? std::fopen(journal, "rb") : nullptr;
	if (!jf) {
		std::printf("arpgtest: analyze: %s: cannot be opened\n", journal ? journal : "(null)");
		return 2;
	}

	if (std::fseek(jf, 0, SEEK_END) != 0) {
		std::fclose(jf);
		std::printf("arpgtest: analyze: %s: cannot seek\n", journal);
		return 2;
	}

	const long fsz = std::ftell(jf);
	if (fsz < 0 || std::fseek(jf, 0, SEEK_SET) != 0) {
		std::fclose(jf);
		std::printf("arpgtest: analyze: %s: cannot read size\n", journal);
		return 2;
	}

	const size_t sz = static_cast<size_t>(fsz);
	if (sz < 40) {
		std::fclose(jf);
		std::printf("arpgtest: analyze: %s: size %llu is below 40\n", journal, static_cast<unsigned long long>(sz));
		return 2;
	}

	auto* buf = static_cast<unsigned char*>(std::malloc(sz));
	if (!buf) {
		std::fclose(jf);
		std::printf("arpgtest: analyze: %s: out of memory (%llu bytes)\n", journal, static_cast<unsigned long long>(sz));
		return 2;
	}

	const size_t got = std::fread(buf, 1, sz, jf);
	std::fclose(jf);
	if (got != sz) {
		std::printf("arpgtest: analyze: %s: short read (%llu of %llu bytes)\n",
					journal,
					static_cast<unsigned long long>(got),
					static_cast<unsigned long long>(sz));
		return done(buf, nullptr, 2);
	}

	if (std::memcmp(buf, "RVJ1", 4) != 0) {
		std::printf("arpgtest: analyze: %s: bad magic\n", journal);
		return done(buf, nullptr, 2);
	}

	const uint32_t hz = r32(buf + 8);
	const uint32_t cmdsize = r32(buf + 12);
	const uint64_t ticks = r64(buf + 16);
	const uint64_t ncmd = r64(buf + 24);
	const uint64_t nchk = r64(buf + 32);

	if (hz != sim.tun.hz) {
		std::printf("arpgtest: analyze: %s: hz is %u, expected %u\n", journal, static_cast<unsigned>(hz), static_cast<unsigned>(sim.tun.hz));
		return done(buf, nullptr, 2);
	}

	if (cmdsize != 16) {
		std::printf("arpgtest: analyze: %s: cmdsize is %u, expected 16\n", journal, static_cast<unsigned>(cmdsize));
		return done(buf, nullptr, 2);
	}

	const bool ovf = ncmd > (UINT64_MAX - 40) / 24 || nchk > (UINT64_MAX - 40 - 24 * ncmd) / 16;
	const uint64_t want = ovf ? 0 : 40 + 24 * ncmd + 16 * nchk;
	if (ovf || static_cast<uint64_t>(sz) != want) {
		std::printf("arpgtest: analyze: %s: size %llu does not match 40 + 24 * %llu + 16 * %llu\n",
					journal,
					static_cast<unsigned long long>(sz),
					static_cast<unsigned long long>(ncmd),
					static_cast<unsigned long long>(nchk));
		return done(buf, nullptr, 2);
	}

	std::FILE* csv = nullptr;
	if (events) {
		csv = std::fopen(events, "wb");
		if (!csv || std::fprintf(csv, "tick,wtick,event,a,b,v,c\n") < 0) {
			std::printf("arpgtest: analyze: %s: cannot be written\n", events);
			return done(buf, csv, 2);
		}
	}

	const size_t chkoff = static_cast<size_t>(40 + 24 * ncmd);
	uint64_t ci = 0;
	uint64_t ki = 0;
	tally s{};

	for (uint64_t t = 0; t < ticks; ++t) {
		uint32_t n = 0;

		while (ci < ncmd) {
			const unsigned char* p = buf + 40 + static_cast<size_t>(ci) * 24;
			const uint64_t ct = r64(p);
			if (ct < t) {
				std::printf("arpgtest: analyze: %s: command %llu has tick %llu before %llu\n",
							journal,
							static_cast<unsigned long long>(ci),
							static_cast<unsigned long long>(ct),
							static_cast<unsigned long long>(t));
				return done(buf, csv, 2);
			}
			if (ct > t)
				break;
			if (n >= batch.size()) {
				std::printf("arpgtest: analyze: %s: tick %llu has more than 4096 commands\n", journal, static_cast<unsigned long long>(t));
				return done(buf, csv, 2);
			}

			std::memcpy(&batch[n], p + 8, sizeof(arpg::cmd));
			++n;
			++ci;
		}

		o = sim.live;
		ol = sim.led;

		sim.tick(batch.data(), n, t);

		const uint64_t wt = sim.live.world.wtick;
		const uint32_t si = sim.live.world.inst % arpg::NINST;
		const bool same = sim.led.inst[si].tag == ol.inst[si].tag;

		if (sim.led.scrub != arpg::SCOFF)
			scrubtick(sim, csv, s, t, wt, si, same);
		else
			fwdtick(sim, csv, s, t, wt, si, same);

		while (ki < nchk) {
			const unsigned char* p = buf + chkoff + static_cast<size_t>(ki) * 16;
			const uint64_t kt = r64(p);
			if (kt > t)
				break;
			if (kt == t) {
				const uint64_t h = r64(p + 8);
				if (sim.hash() != h) {
					summary(sim, s, t + 1);
					std::printf("analyze: mismatch at tick %llu\n", static_cast<unsigned long long>(t));
					return done(buf, csv, 1);
				}
			}
			++ki;
		}
	}

	summary(sim, s, ticks);
	std::printf("analyze: ok\n");
	return done(buf, csv, 0);
}
