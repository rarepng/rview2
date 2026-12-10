#include <client/hooks.hpp>
#include <sim/simrt.hpp>
#include <client/arpg/sim.hpp>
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
#include <client/argptest/analyze.hpp>

// arpg sim:
//   arpgtest --record a.rvj --ticks 7200 --bot 1
//   arpgtest --replay a.rvj --fast
//   arpgtest --stress --fast --ticks 2400
//   arpgtest --analyze a.rvj --events a.csv

namespace {

	arpgsim gsim;
	simrt<arpgsim> gsimrt;

	bool parseu64(const char* s, uint64_t& out) noexcept {
		if (!s || !s[0])
			return false;

		uint64_t v = 0;

		for (; *s; ++s) {
			if (*s < '0' || *s > '9')
				return false;

			const uint64_t d = static_cast<uint64_t>(*s - '0');

			if (v > (UINT64_MAX - d) / 10)
				return false;

			v = v * 10 + d;
		}

		out = v;
		return true;
	}

	float unitf(uint64_t& r) noexcept {
		return static_cast<float>(arpg::xorshift64(r) >> 40) * 0x1.0p-24f;
	}

	void pushcmd(arpg::cmd c, uint16_t& seq) noexcept {
		c.seq = seq++;
		(void)gsimrt.push(c);
	}

	enum struct sckind : uint8_t { none = 0, stress, swarm, rewind, pay, churn, dog, dogrw, tree, shop, refresh, loot, die, smoke };

	void runbot(const arpg::tuning& t, uint64_t seed, uint16_t& seq) noexcept {
		uint64_t r = arpg::splitmix64(seed) | 1u;
		uint64_t lasttk = UINT64_MAX;
		uint64_t nextjunk = 1200;
		uint64_t nextarea = 2400;
		uint64_t nextbuild = 600;
		uint64_t nextin = 0;
		uint64_t nextmove = 0;
		uint64_t nextcone = 240;
		uint64_t nextrew = 900;
		uint64_t rewend = 0;
		int16_t targx = 0;
		int16_t targz = 0;
		bool accepted = false;
		bool thold = false;
		bool dhold = false;
		bool dstop = false;
		bool forcein = false;
		uint8_t prevheld = 0;

		while (!gsimrt.done()) {
			SDL_Delay(1);
			const simsnap<arpgsim>& s = gsimrt.acquire();

			if (s.tick == UINT64_MAX || s.tick == lasttk)
				continue;

			lasttk = s.tick;
			const uint64_t tk = s.tick;
			const arpg::snap& v = s.s;

			if (v.dstate == arpg::DALIVE) {
				accepted = false;
				dhold = false;
				dstop = false;
			} else if (v.dstate == arpg::DHELD) {
				if (!dhold && !dstop && !accepted) {
					dhold = true;
					thold = false;
					forcein = true;
				} else if (dhold && (prevheld & arpg::HREWIND) != 0 && v.scrub == arpg::SCHELD) {
					dhold = false;
					dstop = true;
				}
			}

			if (thold && tk >= rewend) {
				thold = false;
				forcein = true;
			} else if (!thold && !dhold && tk >= nextrew && v.dstate == arpg::DALIVE) {
				nextrew = tk + 900;
				rewend = tk + 30 + arpg::xorshift64(r) % 211;
				thold = true;
				forcein = true;
			}

			const bool holdz = dhold || thold;

			if (v.dstate == arpg::DHELD && dstop && !accepted && (prevheld & arpg::HREWIND) == 0 && v.scrub == arpg::SCOFF) {
				arpg::cmd c{};
				c.kind = static_cast<uint8_t>(arpg::ckind::accept);
				pushcmd(c, seq);
				accepted = true;
			} else if (!forcein && tk >= nextjunk) {
				nextjunk = tk + 1200;
				arpg::cmd c{};
				c.kind = static_cast<uint8_t>(5 + arpg::xorshift64(r) % 251);
				c.arg = static_cast<uint8_t>(arpg::xorshift64(r));
				c.mx = static_cast<int16_t>(arpg::xorshift64(r));
				c.mz = static_cast<int16_t>(arpg::xorshift64(r));
				c.ax = static_cast<int16_t>(arpg::xorshift64(r));
				c.az = static_cast<int16_t>(arpg::xorshift64(r));
				c.ref = static_cast<uint32_t>(arpg::xorshift64(r));
				pushcmd(c, seq);
			} else if (!forcein && !holdz && (prevheld & arpg::HREWIND) == 0 && v.scrub == arpg::SCOFF && tk >= nextarea &&
					   v.dstate == arpg::DALIVE) {
				nextarea = tk + 2400;
				arpg::cmd c{};

				if (v.scene == arpg::SHUB && v.enc != arpg::NOENC && arpg::xorshift64(r) % 4 == 0) {
					c.kind = static_cast<uint8_t>(arpg::ckind::close);
				} else {
					c.kind = static_cast<uint8_t>(arpg::ckind::portal);
					const uint64_t x = arpg::xorshift64(r) % 3;
					c.arg = static_cast<uint8_t>(x == 0 ? 0 : (x == 1 ? 2 : 3));
				}

				pushcmd(c, seq);
			} else if (!forcein && tk >= nextbuild) {
				nextbuild = tk + 600;
				const uint64_t k = arpg::xorshift64(r) % 6;
				arpg::cmd c{};

				if (k == 0) {
					c.kind = static_cast<uint8_t>(arpg::ckind::alloc);
					c.arg = static_cast<uint8_t>(arpg::xorshift64(r) % 32);
				} else if (k == 1) {
					c.kind = static_cast<uint8_t>(arpg::ckind::wish);
					c.arg = static_cast<uint8_t>(arpg::xorshift64(r) % 3);
				} else if (k == 2) {
					c.kind = static_cast<uint8_t>(arpg::ckind::buy);
					bool found = false;

					if (v.scene == arpg::SHUB) {
						for (uint32_t s = 0; s < arpg::NSTOCK; ++s) {
							if (v.bag.stock[s] != 0) {
								c.arg = static_cast<uint8_t>(s);
								c.ref = v.bag.stock[s];
								found = true;
								break;
							}
						}
					}

					if (!found) {
						c.arg = static_cast<uint8_t>(arpg::xorshift64(r) % 32);
						c.ref = 0;
					}
				} else if (k == 3) {
					c.kind = static_cast<uint8_t>(arpg::ckind::equip);
					const uint32_t h = v.bag.inv[arpg::xorshift64(r) % 64];

					if (h != 0) {
						const uint8_t b = v.items.base[arpg::hslot(h)];
						c.arg = static_cast<uint8_t>(b == arpg::BWEAPON ? 0 : (b == arpg::BCHEST ? 1 : 2 + arpg::xorshift64(r) % 2));
						c.ref = h;
					} else {
						c.arg = 0;
						c.ref = 0;
					}
				} else if (k == 4) {
					c.kind = static_cast<uint8_t>(arpg::ckind::unequip);
					c.arg = static_cast<uint8_t>(arpg::xorshift64(r) % 4);
				} else {
					c.kind = static_cast<uint8_t>(arpg::ckind::destroy);
					c.ref = v.bag.inv[arpg::xorshift64(r) % 64];
				}

				pushcmd(c, seq);
			} else if (forcein || tk >= nextin) {
				forcein = false;
				nextin = tk + 30;
				uint8_t held = 0;

				if (v.scene == arpg::SINST) {
					held = arpg::HPRIMARY;
				} else if (arpg::xorshift64(r) % 2 == 0) {
					held = arpg::HPRIMARY;
				}

				if (tk >= nextmove) {
					nextmove = tk + 120;
					held |= arpg::HMOVE;
					bool found = false;

					if (v.scene == arpg::SINST && (v.glive > 0 || v.nnote > 0)) {
						float bestx = 0.0f;
						float bestz = 0.0f;
						float bestd2 = 0.0f;

						if (v.glive > 0) {
							for (uint32_t g = 0; g < arpg::NGROUND; ++g) {
								if (v.ground.gkind[g] == arpg::GEMPTY)
									continue;

								const float dx = v.ground.gx[g] - v.p1x;
								const float dz = v.ground.gz[g] - v.p1z;
								const float d2 = dx * dx + dz * dz;

								if (!found || d2 < bestd2) {
									found = true;
									bestx = v.ground.gx[g];
									bestz = v.ground.gz[g];
									bestd2 = d2;
								}
							}
						}

						const uint32_t nn = v.nnote < arpg::NNOTE ? v.nnote : arpg::NNOTE;

						for (uint32_t i = 0; i < nn; ++i) {
							const float dx = v.bag.nx[i] - v.p1x;
							const float dz = v.bag.nz[i] - v.p1z;
							const float d2 = dx * dx + dz * dz;

							if (!found || d2 < bestd2) {
								found = true;
								bestx = v.bag.nx[i];
								bestz = v.bag.nz[i];
								bestd2 = d2;
							}
						}

						if (found) {
							targx = arpg::tocm(bestx);
							targz = arpg::tocm(bestz);
						}
					}

					if (!found) {
						const arpg::ext a = arpg::areaof(t, v.scene);
						const float x = (2.0f * unitf(r) - 1.0f) * (a.w - 1.0f);
						const float z = (2.0f * unitf(r) - 1.0f) * (a.d - 1.0f);
						targx = arpg::tocm(x);
						targz = arpg::tocm(z);
					}
				}

				if (tk >= nextcone) {
					nextcone = tk + 240;
					held |= arpg::HCONE;
				}

				if (v.scene == arpg::SINST && v.dstate == arpg::DALIVE && (prevheld & arpg::HPICKUP) == 0) {
					const float r2 = t.freach * t.freach;
					const uint32_t nn = v.nnote < arpg::NNOTE ? v.nnote : arpg::NNOTE;

					for (uint32_t i = 0; i < nn; ++i) {
						const float dx = v.bag.nx[i] - v.p1x;
						const float dz = v.bag.nz[i] - v.p1z;

						if (dx * dx + dz * dz <= r2) {
							held |= arpg::HPICKUP;
							break;
						}
					}

					if ((held & arpg::HPICKUP) == 0) {
						for (uint32_t g = 0; g < arpg::NGROUND; ++g) {
							if (v.ground.gkind[g] != arpg::GGEAR)
								continue;

							const float dx = v.ground.gx[g] - v.p1x;
							const float dz = v.ground.gz[g] - v.p1z;

							if (dx * dx + dz * dz <= r2) {
								held |= arpg::HPICKUP;
								break;
							}
						}
					}
				}

				int16_t ax = targx;
				int16_t az = targz;

				if (v.nen > 0) {
					const uint32_t n = v.nen < arpg::NENEMY ? v.nen : arpg::NENEMY;
					uint32_t best = 0;
					float bestd2 = 0.0f;

					for (uint32_t e = 0; e < n; ++e) {
						const float dx = v.ex1[e] - v.p1x;
						const float dz = v.ez1[e] - v.p1z;
						const float d2 = dx * dx + dz * dz;

						if (e == 0 || d2 < bestd2) {
							best = e;
							bestd2 = d2;
						}
					}

					ax = arpg::tocm(v.ex1[best]);
					az = arpg::tocm(v.ez1[best]);
				}

				if (holdz)
					held |= arpg::HREWIND;

				arpg::cmd c{};
				c.kind = static_cast<uint8_t>(arpg::ckind::input);
				c.arg = held;
				c.mx = targx;
				c.mz = targz;
				c.ax = ax;
				c.az = az;
				pushcmd(c, seq);
				prevheld = held;
			}
		}
	}

	bool chkground() noexcept {
		uint32_t n = 0;

		for (uint32_t s = 0; s < arpg::NGROUND; ++s) {
			if (gsim.evt.gkind[s] != arpg::GEMPTY)
				++n;
		}

		return n == gsim.live.cnt.glive;
	}

	bool chkfree() noexcept {
		const uint32_t nfree = gsim.live.cnt.nfree;

		if (nfree > arpg::NITEM)
			return false;

		std::array<uint8_t, arpg::NITEM> seen{};

		for (uint32_t i = 0; i < nfree; ++i) {
			const uint8_t s = gsim.live.it.free[i];

			if (s >= arpg::NITEM || seen[s] != 0 || gsim.live.it.gen[s] != 0)
				return false;

			seen[s] = 1;
		}

		uint32_t z = 0;

		for (uint32_t s = 0; s < arpg::NITEM; ++s) {
			if (gsim.live.it.gen[s] == 0)
				++z;
		}

		return z == nfree;
	}

	bool chkbag() noexcept {
		std::array<uint8_t, arpg::NITEM> seen{};
		auto checkh = [&](uint32_t h) noexcept -> bool {
			if (h == 0)
				return true;

			const uint32_t g = arpg::hgen(h);
			const uint32_t s = arpg::hslot(h);

			if (g == 0 || gsim.live.it.gen[s] != g || seen[s] != 0)
				return false;

			seen[s] = 1;
			return true;
		};

		for (uint32_t h : gsim.live.bag.inv) {
			if (!checkh(h))
				return false;
		}

		for (uint32_t h : gsim.live.bag.eq) {
			if (!checkh(h))
				return false;
		}

		for (uint32_t h : gsim.live.bag.stock) {
			if (!checkh(h))
				return false;
		}

		const uint32_t nn = gsim.live.cnt.nnote < arpg::NNOTE ? gsim.live.cnt.nnote : arpg::NNOTE;

		for (uint32_t i = 0; i < nn; ++i) {
			if (!checkh(gsim.live.bag.nitem[i]))
				return false;
		}

		return true;
	}

	bool chkitems() noexcept {
		uint32_t liveit = 0;

		for (uint32_t s = 0; s < arpg::NITEM; ++s) {
			if (gsim.live.it.gen[s] != 0)
				++liveit;
		}

		uint64_t refs = gsim.live.cnt.nnote;

		for (uint32_t h : gsim.live.bag.inv) {
			if (h != 0)
				++refs;
		}

		for (uint32_t h : gsim.live.bag.eq) {
			if (h != 0)
				++refs;
		}

		for (uint32_t h : gsim.live.bag.stock) {
			if (h != 0)
				++refs;
		}

		return liveit == refs;
	}

	bool chknotes() noexcept {
		const uint32_t nn = gsim.live.cnt.nnote;

		if (nn > arpg::NNOTE)
			return false;

		if (gsim.live.world.enc == arpg::NOENC && nn != 0)
			return false;

		for (uint32_t i = 0; i < nn; ++i) {
			const uint32_t h = gsim.live.bag.nitem[i];
			const uint32_t g = arpg::hgen(h);
			const uint32_t s = arpg::hslot(h);

			if (g == 0 || gsim.live.it.gen[s] != g || (gsim.live.it.flags[s] & arpg::INOTE) == 0)
				return false;
		}

		return true;
	}

	bool chkhaz() noexcept {
		const uint32_t nh = gsim.live.cnt.nhz;

		if (nh > arpg::NHAZ)
			return false;

		if (nh > 0 && gsim.live.world.scene != arpg::SINST)
			return false;

		for (uint32_t h = 0; h < nh; ++h) {
			if (gsim.live.haz.shape[h] > arpg::HZCONE)
				return false;

			if (gsim.live.haz.elem[h] > arpg::ELIGHT)
				return false;

			if (gsim.live.haz.kind[h] >= arpg::NHKIND)
				return false;

			if (!(gsim.live.haz.timer[h] > 0.0f))
				return false;
		}

		return true;
	}

	bool chkaffix() noexcept {
		const arpg::titem& it = gsim.live.it;

		for (uint32_t s = 0; s < arpg::NITEM; ++s) {
			if (it.gen[s] == 0)
				continue;

			const uint8_t base = it.base[s];
			const uint8_t rar = it.rar[s];
			const uint8_t naff = it.naff[s];

			if (base > 2 || rar > 2 || naff > 3)
				return false;

			if (rar == arpg::RNORMAL && naff != 0)
				return false;

			if (rar == arpg::RMAGIC && (naff < 1 || naff > 2))
				return false;

			if (rar == arpg::RRARE && (naff < 1 || naff > 3))
				return false;

			uint32_t used = 0;

			for (uint32_t j = 0; j < naff; ++j) {
				const uint8_t k = it.akind[s * 4 + j];
				const int16_t v = it.aval[s * 4 + j];

				if (k < 1 || k >= arpg::NAFF)
					return false;

				const uint32_t bit = 1u << k;

				if ((gsim.tun.bmask[base] & bit) == 0 || (used & bit) != 0)
					return false;

				used |= bit;

				if (v < gsim.tun.aff[k].lo || v > gsim.tun.aff[k].hi)
					return false;
			}

			for (uint32_t j = naff; j < 4; ++j) {
				if (it.akind[s * 4 + j] != 0 || it.aval[s * 4 + j] != 0)
					return false;
			}
		}

		return true;
	}

	bool chklevel() noexcept {
		uint32_t want = 1;

		for (uint32_t l = 1; l < arpg::NLEVEL; ++l) {
			if (gsim.live.pl.xp >= gsim.tun.lvlxp[l])
				++want;
		}

		return gsim.live.pl.level == want && static_cast<uint32_t>(gsim.live.pl.points) + gsim.live.bld.norder == want - 1;
	}

	bool chktree() noexcept {
		const uint32_t n = gsim.live.bld.norder;
		const uint32_t tree = gsim.live.bld.tree;

		if (n > arpg::NNODE)
			return false;

		uint32_t bits = 0;

		for (uint32_t i = 0; i < arpg::NNODE; ++i) {
			if ((tree & (1u << i)) != 0)
				++bits;
		}

		if (bits != n)
			return false;

		uint32_t seen = 0;

		for (uint32_t i = 0; i < n; ++i) {
			const uint8_t nd = gsim.live.bld.order[i];

			if (nd >= arpg::NNODE)
				return false;

			const uint32_t bit = 1u << nd;

			if ((tree & bit) == 0 || (seen & bit) != 0)
				return false;

			if (i >= 1 && (gsim.tun.node[nd].nbr & seen) == 0)
				return false;

			seen |= bit;
		}

		return true;
	}

	bool chkwish() noexcept {
		const uint8_t ws = gsim.live.bld.wishes;

		if (ws >= (1u << arpg::NWISH))
			return false;

		for (uint32_t w = 0; w < arpg::NWISH; ++w) {
			if ((ws & (1u << w)) == 0)
				continue;

			const uint8_t p = gsim.live.bld.wpen[w];
			const uint8_t d = gsim.live.bld.wdown[w];

			if (p < 1 || p > 3 || d < 1 || d > 3 || gsim.led.wtake[w] < 1)
				return false;
		}

		if ((ws & 1u) != 0 && (gsim.live.world.quests & arpg::QKILLS) == 0)
			return false;

		return true;
	}

	bool chkeq() noexcept {
		for (uint32_t g = 0; g < 4; ++g) {
			const uint32_t h = gsim.live.bag.eq[g];

			if (h == 0)
				continue;

			if (gsim.live.it.base[arpg::hslot(h)] != arpg::eqbase(g))
				return false;
		}

		return true;
	}

	bool chkstock() noexcept {
		for (uint32_t k = 0; k < arpg::NSTOCK; ++k) {
			const uint32_t h = gsim.live.bag.stock[k];

			if (k >= gsim.tun.nstock && h != 0)
				return false;

			if (h != 0 && gsim.live.bag.price[k] < 0)
				return false;
		}

		return true;
	}

	bool chkquest() noexcept {
		if ((gsim.live.world.quests & ~(arpg::QKILLS | arpg::QDOG)) != 0)
			return false;

		const bool has = (gsim.live.world.quests & arpg::QKILLS) != 0;
		const bool want = gsim.live.world.kills >= arpg::QKILLN;
		return has == want;
	}

	bool chkdeaths() noexcept {
		if (gsim.live.world.inst > arpg::NINST)
			return true;

		uint64_t dsum = 0;
		uint64_t ssum = 0;

		for (uint32_t i = 0; i < arpg::NINST; ++i) {
			for (uint32_t sid = 0; sid < arpg::NSPAWN; ++sid) {
				dsum += gsim.led.inst[i].deaths[sid];
				ssum += gsim.led.inst[i].stacks[sid];
			}
		}

		return dsum >= gsim.live.world.kills && dsum - gsim.live.world.kills == ssum;
	}

	bool chklife() noexcept {
		const uint8_t ds = gsim.live.pl.dstate;
		const int32_t hp = gsim.live.pl.life;

		if (ds > arpg::DGONE)
			return false;

		if (ds == arpg::DALIVE)
			return hp > 0 && hp <= gsim.ps.maxlife;

		return hp == 0 && gsim.live.world.scene == arpg::SINST;
	}

	bool chksand() noexcept {
		return gsim.live.world.bought >= 0 && gsim.live.world.gained - gsim.live.world.bought - gsim.led.spent >= 0;
	}

	bool chkinv() noexcept {
		for (uint32_t v : gsim.st.inv) {
			if (v != 0)
				return false;
		}

		return true;
	}

	bool chkcost(sckind sc) noexcept {
		if (sc != sckind::pay || gsim.led.rewinds != 1 || gsim.led.scrub == arpg::SCOFF)
			return true;

		int64_t want = gsim.tun.racost;

		for (uint32_t i = 0; i < gsim.led.depth; ++i) {
			const int64_t c = arpg::dcost(gsim.tun, i);

			if (want > INT64_MAX - c)
				return false;

			want += c;
		}

		return gsim.led.spent == want;
	}

	bool chkshop(sckind sc, int64_t shopsum) noexcept {
		if (sc != sckind::shop)
			return true;

		return gsim.live.world.bought == shopsum;
	}

	const char* runchecks(sckind sc, int64_t shopsum) noexcept {
		if (!chkground())
			return "ground";

		if (!chkfree())
			return "free";

		if (!chkbag())
			return "bag";

		if (!chkitems())
			return "items";

		if (!chknotes())
			return "notes";

		if (!chkhaz())
			return "haz";

		if (!chkaffix())
			return "affix";

		if (!chklevel())
			return "level";

		if (!chktree())
			return "tree";

		if (!chkwish())
			return "wish";

		if (!chkeq())
			return "eq";

		if (!chkstock())
			return "stock";

		if (!chkquest())
			return "quest";

		if (!chkdeaths())
			return "deaths";

		if (!chklife())
			return "life";

		if (!chksand())
			return "sand";

		if (!chkinv())
			return "inv";

		if (!chkcost(sc))
			return "cost";

		if (!chkshop(sc, shopsum))
			return "shop";

		return nullptr;
	}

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

	simcfg cfg = simargs(argc, argv);
	cfg.journalcap = 1u << 21;

	uint32_t seed = 1;
	uint64_t bot = 0;
	const char* tunef = nullptr;
	const char* dumpf = nullptr;
	const char* analyzef = nullptr;
	const char* eventsf = nullptr;
	bool check = false;
	bool stress = false;
	bool swarm = false;
	bool rewind = false;
	bool pay = false;
	bool churn = false;
	bool dog = false;
	bool dogrw = false;
	bool tree = false;
	bool shop = false;
	bool refresh = false;
	bool loot = false;
	bool die = false;
	bool smoke = false;

	for (int i = 1; i < argc; ++i) {
		if (!argv[i])
			continue;

		if (std::strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
			uint64_t v = 0;

			if (parseu64(argv[++i], v) && v <= UINT32_MAX)
				seed = static_cast<uint32_t>(v);
		} else if (std::strcmp(argv[i], "--bot") == 0 && i + 1 < argc) {
			uint64_t v = 0;

			if (parseu64(argv[++i], v))
				bot = v;
		} else if (std::strcmp(argv[i], "--tune") == 0 && i + 1 < argc) {
			tunef = argv[++i];
		} else if (std::strcmp(argv[i], "--tunedump") == 0 && i + 1 < argc) {
			dumpf = argv[++i];
		} else if (std::strcmp(argv[i], "--analyze") == 0 && i + 1 < argc) {
			analyzef = argv[++i];
		} else if (std::strcmp(argv[i], "--events") == 0 && i + 1 < argc) {
			eventsf = argv[++i];
		} else if (std::strcmp(argv[i], "--check") == 0) {
			check = true;
		} else if (std::strcmp(argv[i], "--stress") == 0) {
			stress = true;
		} else if (std::strcmp(argv[i], "--swarm") == 0) {
			swarm = true;
		} else if (std::strcmp(argv[i], "--rewind") == 0) {
			rewind = true;
		} else if (std::strcmp(argv[i], "--pay") == 0) {
			pay = true;
		} else if (std::strcmp(argv[i], "--churn") == 0) {
			churn = true;
		} else if (std::strcmp(argv[i], "--dog") == 0) {
			dog = true;
		} else if (std::strcmp(argv[i], "--dogrw") == 0) {
			dogrw = true;
		} else if (std::strcmp(argv[i], "--tree") == 0) {
			tree = true;
		} else if (std::strcmp(argv[i], "--shop") == 0) {
			shop = true;
		} else if (std::strcmp(argv[i], "--refresh") == 0) {
			refresh = true;
		} else if (std::strcmp(argv[i], "--loot") == 0) {
			loot = true;
		} else if (std::strcmp(argv[i], "--die") == 0) {
			die = true;
		} else if (std::strcmp(argv[i], "--smoke") == 0) {
			smoke = true;
		}
	}

	sckind sc = sckind::none;

	if (stress)
		sc = sckind::stress;
	else if (swarm)
		sc = sckind::swarm;
	else if (rewind)
		sc = sckind::rewind;
	else if (pay)
		sc = sckind::pay;
	else if (churn)
		sc = sckind::churn;
	else if (dog)
		sc = sckind::dog;
	else if (dogrw)
		sc = sckind::dogrw;
	else if (tree)
		sc = sckind::tree;
	else if (shop)
		sc = sckind::shop;
	else if (refresh)
		sc = sckind::refresh;
	else if (loot)
		sc = sckind::loot;
	else if (die)
		sc = sckind::die;
	else if (smoke)
		sc = sckind::smoke;

	arpg::tuning t;
	arpg::tdefault(t);

	if (sc == sckind::stress || sc == sckind::swarm) {
		t.kind[0].life = 2000000000;
		t.shotn = 15;
		t.shotcd = 0.05f;
		t.shotttl = 4.0f;

		if (sc == sckind::swarm) {
			t.plife = 2000000000;
			t.kind[1].life = 2000000000;
			t.kind[2].life = 2000000000;
			t.atk[1].aggro = 100.0f;
			t.atk[2].aggro = 100.0f;

			for (uint32_t i = 0; i < 64; ++i)
				t.enc[1].pt[i].kind = 1 + i % 2;
		}
	} else if (sc == sckind::loot || sc == sckind::rewind || sc == sckind::pay || sc == sckind::tree || sc == sckind::shop) {
		t.kind[0].life = 1;
		t.kind[0].gearp = 1.0f;

		if (sc == sckind::rewind) {
			t.racost = 0;
			t.rdcost = 0;
		} else if (sc == sckind::pay || sc == sckind::shop) {
			t.insx = 1.5f;
			t.insz = -0.5f;

			if (sc == sckind::shop)
				t.vprice = {1, 2, 3};
		} else if (sc == sckind::tree) {
			t.lvlxp = {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u};
		}
	} else if (sc == sckind::refresh) {
		t.vper = 600;
		t.racost = 0;
		t.rdcost = 0;
	} else if (sc == sckind::churn) {
		t.racost = 0;
		t.rdcost = 0;
	} else if (sc == sckind::dog || sc == sckind::dogrw) {
		t.plife = 2000000000;
		t.shotn = 5;
		t.shotcd = 0.05f;

		if (sc == sckind::dogrw) {
			t.racost = 0;
			t.rdcost = 0;
			t.kind[4].x = 0;
		}
	}

	int code = 0;

	if (tunef && !arpg::tload(tunef, t)) {
		std::printf("arpgtest: tuning file failed\n");
		code = 2;
	} else if (dumpf && !arpg::tsave(dumpf, t)) {
		std::printf("arpgtest: tuning file failed\n");
		code = 2;
	} else if (!gsim.init(t, check ? arpg::FCHECK : 0)) {
		std::printf("arpgtest: init failed\n");
		code = 2;
	} else if (analyzef) {
		code = analyze(gsim, analyzef, eventsf);
	} else {
		const uint64_t tune = gsim.tunh;
		const uint64_t inith = gsim.hash();
		uint16_t seq = 0;

		if (!cfg.replay) {
			arpg::cmd b{};
			b.kind = static_cast<uint8_t>(arpg::ckind::boot);
			b.ref = seed;
			arpg::bootput(b, tune);
			pushcmd(b, seq);

			if (sc == sckind::stress || sc == sckind::swarm) {
				arpg::cmd p{};
				p.kind = static_cast<uint8_t>(arpg::ckind::portal);
				p.arg = 1;
				pushcmd(p, seq);

				arpg::cmd in{};
				in.kind = static_cast<uint8_t>(arpg::ckind::input);
				in.arg = arpg::HPRIMARY;
				in.ax = 0;
				in.az = 500;
				pushcmd(in, seq);
			} else if (sc == sckind::dog || sc == sckind::dogrw) {
				arpg::cmd p{};
				p.kind = static_cast<uint8_t>(arpg::ckind::portal);
				p.arg = 3;
				pushcmd(p, seq);

				arpg::cmd in{};
				in.kind = static_cast<uint8_t>(arpg::ckind::input);
				in.arg = arpg::HPRIMARY;
				in.ax = 0;
				in.az = 500;
				pushcmd(in, seq);
			} else if (sc == sckind::loot || sc == sckind::rewind || sc == sckind::pay || sc == sckind::tree || sc == sckind::shop) {
				arpg::cmd p{};
				p.kind = static_cast<uint8_t>(arpg::ckind::portal);
				p.arg = 0;
				pushcmd(p, seq);

				arpg::cmd in{};
				in.kind = static_cast<uint8_t>(arpg::ckind::input);
				in.arg = arpg::HPRIMARY;
				in.ax = 150;
				in.az = 50;
				pushcmd(in, seq);
			} else if (sc == sckind::die) {
				arpg::cmd p{};
				p.kind = static_cast<uint8_t>(arpg::ckind::portal);
				p.arg = 2;
				pushcmd(p, seq);
			} else if (sc == sckind::smoke) {
				arpg::cmd p{};
				p.kind = static_cast<uint8_t>(arpg::ckind::portal);
				p.arg = 0;
				pushcmd(p, seq);
				pushcmd(p, seq);

				arpg::cmd cl{};
				cl.kind = static_cast<uint8_t>(arpg::ckind::close);
				pushcmd(cl, seq);
			}
		}
		cfg.hz = t.hz;
		if (!gsimrt.start(gsim, cfg)) {
			std::printf("arpgtest: start failed\n"); // simrt logged why {probably}
			code = 2;
		} else {
			int64_t shopsum = 0;

			if (bot != 0 && !cfg.replay) {
				runbot(t, bot, seq);
			} else {
				uint64_t lasttk = UINT64_MAX;
				uint64_t rewtk = 0;
				uint64_t nextchurn = 30;
				uint8_t rewst = 0;
				uint8_t churnst = 0;
				uint8_t shopst = 0;
				uint8_t refst = 0;
				bool accepted = false;
				bool treedone = false;

				while (!gsimrt.done()) {
					SDL_Delay(1);

					if (cfg.replay)
						continue;

					if (sc != sckind::die && sc != sckind::rewind && sc != sckind::pay && sc != sckind::churn && sc != sckind::dogrw &&
						sc != sckind::tree && sc != sckind::shop && sc != sckind::refresh)
						continue;

					const simsnap<arpgsim>& s = gsimrt.acquire();

					if (s.tick == UINT64_MAX || s.tick == lasttk)
						continue;

					lasttk = s.tick;

					if (sc == sckind::die && !accepted) {
						if (s.s.dstate == arpg::DHELD) {
							arpg::cmd a{};
							a.kind = static_cast<uint8_t>(arpg::ckind::accept);
							pushcmd(a, seq);
							accepted = true;
						}
					} else if (sc == sckind::rewind) {
						if (rewst == 0 && s.tick >= 1200) {
							arpg::cmd in{};
							in.kind = static_cast<uint8_t>(arpg::ckind::input);
							in.arg = arpg::HPRIMARY | arpg::HREWIND;
							in.ax = 150;
							in.az = 50;
							pushcmd(in, seq);
							rewtk = s.tick;
							rewst = 1;
						} else if (rewst == 1 && (s.s.scrub == arpg::SCHELD || s.tick >= rewtk + 2400)) {
							arpg::cmd in{};
							in.kind = static_cast<uint8_t>(arpg::ckind::input);
							in.arg = arpg::HPRIMARY;
							in.ax = 150;
							in.az = 50;
							pushcmd(in, seq);
							rewst = 2;
						}
					} else if (sc == sckind::pay) {
						if (rewst == 0 && s.tick >= 1200) {
							arpg::cmd in{};
							in.kind = static_cast<uint8_t>(arpg::ckind::input);
							in.arg = arpg::HPRIMARY | arpg::HREWIND;
							in.ax = 150;
							in.az = 50;
							pushcmd(in, seq);
							rewst = 1;
						}
					} else if (sc == sckind::dogrw) {
						if (rewst == 0 && (s.s.quests & arpg::QDOG) != 0) {
							arpg::cmd in{};
							in.kind = static_cast<uint8_t>(arpg::ckind::input);
							in.arg = arpg::HPRIMARY | arpg::HREWIND;
							in.ax = 0;
							in.az = 500;
							pushcmd(in, seq);
							rewtk = s.tick;
							rewst = 1;
						} else if (rewst == 1 && ((s.s.quests & arpg::QDOG) == 0 || s.tick >= rewtk + 600)) {
							arpg::cmd in{};
							in.kind = static_cast<uint8_t>(arpg::ckind::input);
							in.arg = arpg::HPRIMARY;
							in.ax = 0;
							in.az = 500;
							pushcmd(in, seq);
							rewst = 2;
						}
					} else if (sc == sckind::churn) {
						if (churnst == 0) {
							if (s.s.inst < 20 || s.s.enc != arpg::NOENC) {
								if (s.tick >= nextchurn) {
									nextchurn = s.tick + 30;
									arpg::cmd c{};

									if (s.s.scene == arpg::SINST) {
										c.kind = static_cast<uint8_t>(arpg::ckind::portal);
										c.arg = 0;
									} else if (s.s.enc != arpg::NOENC) {
										c.kind = static_cast<uint8_t>(arpg::ckind::close);
									} else {
										c.kind = static_cast<uint8_t>(arpg::ckind::portal);
										c.arg = 0;
									}

									pushcmd(c, seq);
								}
							} else if (s.s.inst == 20) {
								arpg::cmd in{};
								in.kind = static_cast<uint8_t>(arpg::ckind::input);
								in.arg = arpg::HREWIND;
								pushcmd(in, seq);
								churnst = 1;
							}
						} else if (churnst == 1 && s.s.scrub == arpg::SCHELD) {
							arpg::cmd in{};
							in.kind = static_cast<uint8_t>(arpg::ckind::input);
							in.arg = 0;
							pushcmd(in, seq);
							churnst = 2;
						}
					} else if (sc == sckind::tree && !treedone) {
						if (s.s.points == 7) {
							for (uint8_t nd : std::array<uint8_t, 4>{0, 1, 2, 31}) {
								arpg::cmd a{};
								a.kind = static_cast<uint8_t>(arpg::ckind::alloc);
								a.arg = nd;
								pushcmd(a, seq);
							}

							for (uint8_t w : std::array<uint8_t, 2>{1, 0}) {
								arpg::cmd c{};
								c.kind = static_cast<uint8_t>(arpg::ckind::wish);
								c.arg = w;
								pushcmd(c, seq);
							}

							treedone = true;
						}
					} else if (sc == sckind::shop) {
						if (shopst == 0 && s.tick >= 2400) {
							arpg::cmd p{};
							p.kind = static_cast<uint8_t>(arpg::ckind::portal);
							p.arg = 0;
							pushcmd(p, seq);
							shopst = 1;
						} else if (shopst == 1 && s.s.scene == arpg::SHUB) {
							uint32_t weap = 0;
							uint32_t dest = 0;

							for (uint32_t k = 0; k < arpg::NSTOCK; ++k) {
								const uint32_t h = s.s.bag.stock[k];

								if (h == 0)
									continue;

								arpg::cmd b{};
								b.kind = static_cast<uint8_t>(arpg::ckind::buy);
								b.arg = static_cast<uint8_t>(k);
								b.ref = h;
								pushcmd(b, seq);
								shopsum += s.s.bag.price[k];

								if (weap == 0 && s.s.items.base[arpg::hslot(h)] == arpg::BWEAPON)
									weap = h;
								else
									dest = h;
							}

							if (weap != 0) {
								arpg::cmd e{};
								e.kind = static_cast<uint8_t>(arpg::ckind::equip);
								e.arg = 0;
								e.ref = weap;
								pushcmd(e, seq);
							}

							if (dest != 0) {
								arpg::cmd d{};
								d.kind = static_cast<uint8_t>(arpg::ckind::destroy);
								d.ref = dest;
								pushcmd(d, seq);
							}

							shopst = 2;
						}
					} else if (sc == sckind::refresh) {
						if (refst == 0 && s.tick >= 1300) {
							arpg::cmd in{};
							in.kind = static_cast<uint8_t>(arpg::ckind::input);
							in.arg = arpg::HREWIND;
							pushcmd(in, seq);
							refst = 1;
						} else if (refst == 1 && s.s.wtick < 1100) {
							arpg::cmd in{};
							in.kind = static_cast<uint8_t>(arpg::ckind::input);
							in.arg = 0;
							pushcmd(in, seq);
							refst = 2;
						}
					}
				}
			}

			gsimrt.stop();

			const unsigned long long ticks = static_cast<unsigned long long>(gsimrt.acquire().tick + 1);
			const uint64_t h = gsim.hash();

			unsigned long long rej = 0;

			for (uint32_t v : gsim.st.rejects)
				rej += v;

			char rep[64] = "";

			if (cfg.replay) {
				const uint64_t m = gsimrt.mismatch();

				if (m == UINT64_MAX) {
					std::strcpy(rep, " replay ok");
				} else {
					std::snprintf(rep, sizeof(rep), " replay mismatch at tick %llu", static_cast<unsigned long long>(m));
					code = 1;
				}
			}

			unsigned gear = 0;
			uint32_t slo = 0;
			uint32_t shi = 0;
			bool hasgsand = false;

			for (uint32_t s = 0; s < arpg::NGROUND; ++s) {
				if (gsim.evt.gkind[s] == arpg::GGEAR) {
					++gear;
				} else if (gsim.evt.gkind[s] == arpg::GSAND) {
					const uint32_t k = gsim.evt.gkey[s];

					if (!hasgsand) {
						hasgsand = true;
						slo = k;
						shi = k;
					} else {
						if (k < slo)
							slo = k;

						if (k > shi)
							shi = k;
					}
				}
			}

			unsigned bag = 0;

			for (uint32_t item : gsim.live.bag.inv) {
				if (item != 0)
					++bag;
			}

			unsigned stock = 0;

			for (uint32_t item : gsim.live.bag.stock) {
				if (item != 0)
					++stock;
			}

			unsigned eq = 0;

			for (uint32_t item : gsim.live.bag.eq) {
				if (item != 0)
					++eq;
			}

			unsigned long long stacks = 0;

			for (uint32_t i = 0; i < arpg::NINST; ++i) {
				for (uint32_t sid = 0; sid < arpg::NSPAWN; ++sid)
					stacks += gsim.led.inst[i].stacks[sid];
			}

			unsigned long long invsum = 0;

			for (uint32_t v : gsim.st.inv)
				invsum += v;

			const char* fail = runchecks(sc, shopsum);

			if (fail && code == 0)
				code = 3;

			const long long sand = static_cast<long long>(gsim.live.world.gained - gsim.live.world.bought - gsim.led.spent);

			std::printf("arpgtest: tune %016llx init %016llx ticks %llu hash %016llx%s scene %u inst %u en %u pr %u rejects %llu full p%u e%u g%u "
						"mxcsr %u tunebad %u"
						" kills %u xp %u level %u quests %u sand %lld ground %u gear %u gsand %u-%u items %u bag %u life %d dstate %u pdeaths %u"
						" rewinds %u depth %u spent %lld stop %u scrub %u stacks %llu crossings %u inv %llu notes %u haz %u"
						" tree %08x points %u wishes %u bought %lld stock %u vrolls %u vref %u eq %u check %s\n",
						static_cast<unsigned long long>(tune),
						static_cast<unsigned long long>(inith),
						ticks,
						static_cast<unsigned long long>(h),
						rep,
						static_cast<unsigned>(gsim.live.world.scene),
						static_cast<unsigned>(gsim.live.world.inst),
						static_cast<unsigned>(gsim.live.cnt.nen),
						static_cast<unsigned>(gsim.live.cnt.npr),
						rej,
						static_cast<unsigned>(gsim.st.full[arpg::FPROJ]),
						static_cast<unsigned>(gsim.st.full[arpg::FENEMY]),
						static_cast<unsigned>(gsim.st.full[arpg::FGROUND]),
						static_cast<unsigned>(gsim.st.mxcsr),
						static_cast<unsigned>(gsim.led.tunebad),
						static_cast<unsigned>(gsim.live.world.kills),
						static_cast<unsigned>(gsim.live.pl.xp),
						static_cast<unsigned>(gsim.live.pl.level),
						static_cast<unsigned>(gsim.live.world.quests),
						sand,
						static_cast<unsigned>(gsim.live.cnt.glive),
						gear,
						static_cast<unsigned>(slo),
						static_cast<unsigned>(shi),
						static_cast<unsigned>(arpg::NITEM - gsim.live.cnt.nfree),
						bag,
						static_cast<int>(gsim.live.pl.life),
						static_cast<unsigned>(gsim.live.pl.dstate),
						static_cast<unsigned>(gsim.led.pdeaths),
						static_cast<unsigned>(gsim.led.rewinds),
						static_cast<unsigned>(gsim.led.depth),
						static_cast<long long>(gsim.led.spent),
						static_cast<unsigned>(gsim.led.stop),
						static_cast<unsigned>(gsim.led.scrub),
						stacks,
						static_cast<unsigned>(gsim.led.crossings),
						invsum,
						static_cast<unsigned>(gsim.live.cnt.nnote),
						static_cast<unsigned>(gsim.live.cnt.nhz),
						static_cast<unsigned>(gsim.live.bld.tree),
						static_cast<unsigned>(gsim.live.pl.points),
						static_cast<unsigned>(gsim.live.bld.wishes),
						static_cast<long long>(gsim.live.world.bought),
						stock,
						static_cast<unsigned>(gsim.led.vrolls),
						static_cast<unsigned>(gsim.live.world.vref),
						eq,
						fail ? fail : "ok");
		}
	}

	gm.mark(mmark::quit);
	gjobs.sjoin();
	gm.mark(mmark::joined);
	gm.report();

	std::fflush(stdout); // critical for logging
	std::_Exit(code);
}
