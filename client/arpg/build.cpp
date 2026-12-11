#include <client/arpg/sim.hpp>

using namespace arpg;

namespace {

	void sadd(tstat& s, uint32_t stat, int32_t v) noexcept {
		switch (stat) {
			case ALIFE:
				s.maxlife += v;
				break;
			case ADMG:
				s.dmg += v;
				break;
			case ASPEED:
				s.asp += v;
				break;
			case AFIRE:
				s.res[EFIRE] += v;
				break;
			case ACOLD:
				s.res[ECOLD] += v;
				break;
			case ALIGHT:
				s.res[ELIGHT] += v;
				break;
			default:
				break;
		}
	}

}

void arpgsim::restat() noexcept {
	tstat s{};
	s.maxlife = tun.plife;
	s.asp = tun.pasp;
	s.welem = EPHYS;

	for (uint32_t n = 0; n < NNODE; ++n) {
		if (live.bld.tree >> n & 1u) {
			sadd(s, tun.node[n].stat, tun.node[n].value);
			sadd(s, tun.node[n].stat2, tun.node[n].value2);
		}
	}

	for (uint32_t g = 0; g < 4; ++g) {
		const uint32_t h = live.bag.eq[g];
		if (h == 0 || live.it.gen[hslot(h)] != hgen(h))
			continue;
		const uint32_t i = hslot(h);
		for (uint32_t j = 0; j < live.it.naff[i]; ++j)
			sadd(s, live.it.akind[i * 4 + j], live.it.aval[i * 4 + j]);
		if (g == 0)
			s.welem = live.it.flags[i] & uint32_t{IELEM};
	}

	for (uint32_t w = 0; w < NWISH; ++w) {
		if (live.bld.wishes >> w & 1u) {
			s.pen[live.bld.wpen[w] & 3u] += tun.wpenv;
			s.res[live.bld.wdown[w] & 3u] -= tun.wdownv;
		}
	}

	if (s.maxlife < 1)
		s.maxlife = 1;
	if (s.asp < -90)
		s.asp = -90;

	ps = s;
	if (live.pl.dstate == DALIVE && live.pl.life > ps.maxlife)
		live.pl.life = ps.maxlife;
}

bool arpgsim::alloc(uint8_t n) noexcept {
	if (live.pl.dstate != DALIVE || n >= NNODE || live.pl.points == 0)
		return false;
	const uint32_t bit = 1u << n;
	if (live.bld.tree & bit)
		return false;
	if (live.bld.tree != 0 && (tun.node[n].nbr & live.bld.tree) == 0)
		return false;
	live.bld.tree |= bit;
	live.bld.order[live.bld.norder] = n;
	++live.bld.norder;
	--live.pl.points;
	return true;
}

bool arpgsim::wish(uint8_t w) noexcept {
	if (live.pl.dstate != DALIVE || w >= NWISH || (live.bld.wishes >> w & 1u))
		return false;
	if (w == 0 && !(live.world.quests & QKILLS))
		return false;
	const uint32_t n = ++led.wtake[w];
	uint64_t r = wseed(led.seed, w, n);
	live.bld.wpen[w] = static_cast<uint8_t>(1 + xorshift64(r) % 3);
	live.bld.wdown[w] = static_cast<uint8_t>(1 + xorshift64(r) % 3);
	live.bld.wishes = static_cast<uint8_t>(live.bld.wishes | 1u << w);
	live.world.xsum += tun.wishx;
	return true;
}

bool arpgsim::buy(uint8_t k, uint32_t h) noexcept {
	if (live.pl.dstate != DALIVE || live.world.scene != SHUB || k >= tun.nstock || h == 0 || live.bag.stock[k] != h)
		return false;
	if (live.world.gained - live.world.bought - led.spent < live.bag.price[k])
		return false;
	for (uint32_t i = 0; i < NINV; ++i) {
		if (live.bag.inv[i] == 0) {
			live.bag.inv[i] = h;
			live.bag.stock[k] = 0;
			live.world.bought += live.bag.price[k];
			return true;
		}
	}
	return false;
}

bool arpgsim::destroy(uint32_t h) noexcept {
	if (live.pl.dstate != DALIVE || h == 0)
		return false;
	for (uint32_t i = 0; i < NINV; ++i) {
		if (live.bag.inv[i] == h) {
			live.bag.inv[i] = 0;
			ifree(h);
			return true;
		}
	}
	return false;
}

bool arpgsim::equip(uint8_t g, uint32_t h) noexcept {
	if (live.pl.dstate != DALIVE || g >= 4 || h == 0)
		return false;
	for (uint32_t i = 0; i < NINV; ++i) {
		if (live.bag.inv[i] == h) {
			if (live.it.base[hslot(h)] != eqbase(g))
				return false;
			live.bag.inv[i] = live.bag.eq[g];
			live.bag.eq[g] = h;
			return true;
		}
	}
	return false;
}

bool arpgsim::unequip(uint8_t g) noexcept {
	if (live.pl.dstate != DALIVE || g >= 4 || live.bag.eq[g] == 0)
		return false;
	for (uint32_t i = 0; i < NINV; ++i) {
		if (live.bag.inv[i] == 0) {
			live.bag.inv[i] = live.bag.eq[g];
			live.bag.eq[g] = 0;
			return true;
		}
	}
	return false;
}

void arpgsim::vroll() noexcept {
	for (uint32_t k = 0; k < NSTOCK; ++k) {
		ifree(live.bag.stock[k]);
		live.bag.stock[k] = 0;
		live.bag.price[k] = 0;
	}
	const uint32_t n = ++led.vrolls;
	uint64_t r = vseed(led.seed, n);
	const uint32_t tot = tun.vrarw[0] + tun.vrarw[1] + tun.vrarw[2];
	for (uint32_t k = 0; k < tun.nstock; ++k) {
		const uint32_t x = static_cast<uint32_t>(xorshift64(r) % tot);
		const uint8_t rar = x < tun.vrarw[0] ? RNORMAL : (x < tun.vrarw[0] + tun.vrarw[1] ? RMAGIC : RRARE);
		const uint8_t base = static_cast<uint8_t>(xorshift64(r) % 3);
		const uint32_t key = static_cast<uint32_t>(xorshift64(r));
		const bool res = xorshift64(r) % 100 < tun.vresw;
		const uint32_t dev = static_cast<uint32_t>(xorshift64(r) % (2 * tun.vdev + 1));
		const uint32_t h = mkitem(key, rar, base, res ? 0xFFFFFFFFu : ~ARES);
		if (h == 0)
			return;
		live.bag.stock[k] = h;
		live.bag.price[k] = static_cast<int32_t>(static_cast<int64_t>(tun.vprice[rar]) * (100 + dev - tun.vdev) / 100);
	}
}
