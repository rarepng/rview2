#include <client/arpg/sim.hpp>
#include <tracy/Tracy.hpp>

using namespace arpg;

void arpgsim::pick() noexcept {
	ZoneScopedN("arpgpick");
	if (live.pl.dstate != DALIVE)
		return;

	const float r2 = tun.preach * tun.preach;
	for (uint32_t s = 0; s < NGROUND; ++s) {
		if (evt.gkind[s] != GSAND)
			continue;
		const float dx = evt.gx[s] - live.pl.x;
		const float dz = evt.gz[s] - live.pl.z;
		if (dx * dx + dz * dz <= r2) {
			live.world.gained += evt.gkey[s];
			gtake(s);
		}
	}

	if (!(led.in.pressed & HPICKUP))
		return;

	if (npick())
		return;

	const float f2 = tun.freach * tun.freach;
	uint32_t best = NGROUND;
	float bd = 0.0f;
	for (uint32_t s = 0; s < NGROUND; ++s) {
		if (evt.gkind[s] != GGEAR)
			continue;
		const float dx = evt.gx[s] - live.pl.x;
		const float dz = evt.gz[s] - live.pl.z;
		const float d2 = dx * dx + dz * dz;
		if (d2 <= f2 && (best == NGROUND || d2 < bd)) {
			best = s;
			bd = d2;
		}
	}
	if (best == NGROUND)
		return;

	uint32_t i = 0;
	for (; i < NINV; ++i)
		if (live.bag.inv[i] == 0)
			break;
	if (i == NINV) [[unlikely]] {
		slow(st.full[FINV], 16 + FINV, "the inventory is full: the gear stays on the ground");
		return;
	}

	const uint32_t h = mkitem(evt.gkey[best], evt.grar[best], evt.gbase[best]);
	if (h == 0)
		return;
	live.bag.inv[i] = h;
	gtake(best);
}

void arpgsim::loot(uint32_t e) noexcept {
	const uint8_t k = live.en.kind[e];
	const uint8_t sid = live.en.sid[e];
	const tkind& kd = tun.kind[k];

	++live.world.kills;
	live.world.xsum += kd.x;
	if (live.world.kills >= QKILLN)
		live.world.quests = static_cast<uint8_t>(live.world.quests | QKILLS);

	live.pl.xp += static_cast<uint32_t>(kd.xp);
	while (live.pl.level < NLEVEL && live.pl.xp >= tun.lvlxp[live.pl.level]) {
		++live.pl.level;
		++live.pl.points;
	}

	linst& s = led.inst[live.world.inst % NINST];
	++s.deaths[sid];
	uint64_t r = lseed(led.seed, live.world.inst, sid, s.deaths[sid]);

	if (kd.sand > 0) {
		const int32_t dev = static_cast<int32_t>(static_cast<int64_t>(kd.sand) * tun.sanddev / 100);
		const int32_t amount = kd.sand - dev + static_cast<int32_t>(xorshift64(r) % static_cast<uint64_t>(2 * dev + 1));
		if (amount > 0)
			gput(live.en.x[e], live.en.z[e], GSAND, 0, 0, static_cast<uint32_t>(amount));
	}

	if (u01(r) < kd.gearp) {
		const uint32_t tot = tun.rarw[0] + tun.rarw[1] + tun.rarw[2];
		const uint32_t x = static_cast<uint32_t>(xorshift64(r) % tot);
		const uint8_t rar = x < tun.rarw[0] ? RNORMAL : (x < tun.rarw[0] + tun.rarw[1] ? RMAGIC : RRARE);
		const uint8_t base = static_cast<uint8_t>(xorshift64(r) % 3);
		const uint32_t key = static_cast<uint32_t>(xorshift64(r));
		gput(live.en.x[e] + 0.25f, live.en.z[e], GGEAR, rar, base, key);
	}

	if (kd.flags & KBOSS)
		bossloot(e);
}

uint32_t arpgsim::mkitem(uint32_t key, uint8_t rar, uint8_t base, uint32_t mask) noexcept {
	if (live.cnt.nfree == 0) [[unlikely]] {
		slow(st.full[FITEM], 16 + FITEM, "the item pool is full: the gear stays on the ground");
		return 0;
	}
	const uint32_t slot = live.it.free[--live.cnt.nfree];
	uint32_t gen = ++led.gencount & 0x1FFFFFFu;
	if (gen == 0)
		gen = ++led.gencount & 0x1FFFFFFu;

	live.it.gen[slot] = gen;
	live.it.base[slot] = base;
	live.it.rar[slot] = rar;
	live.it.flags[slot] = 0;
	for (uint32_t j = 0; j < 4; ++j) {
		live.it.akind[slot * 4 + j] = ANONE;
		live.it.aval[slot * 4 + j] = 0;
	}

	uint64_t r = iseed(key);
	const uint32_t want = rar == RRARE ? 3u : (rar == RMAGIC ? 1u + static_cast<uint32_t>(xorshift64(r) % 2) : 0u);
	uint32_t used = 0;
	uint32_t n = 0;
	while (n < want) {
		uint32_t tot = 0;
		for (uint32_t a = 1; a < NAFF; ++a)
			if (((tun.bmask[base] & mask) >> a & 1u) && !(used >> a & 1u))
				tot += tun.aff[a].weight;
		if (tot == 0)
			break;
		uint32_t x = static_cast<uint32_t>(xorshift64(r) % tot);
		uint32_t a = 1;
		for (; a < NAFF; ++a) {
			if (!((tun.bmask[base] & mask) >> a & 1u) || (used >> a & 1u))
				continue;
			if (x < tun.aff[a].weight)
				break;
			x -= tun.aff[a].weight;
		}
		used |= 1u << a;
		live.it.akind[slot * 4 + n] = static_cast<uint8_t>(a);
		live.it.aval[slot * 4 + n] =
			static_cast<int16_t>(tun.aff[a].lo + static_cast<int32_t>(xorshift64(r) % static_cast<uint64_t>(tun.aff[a].hi - tun.aff[a].lo + 1)));
		++n;
	}
	live.it.naff[slot] = static_cast<uint8_t>(n);
	if (base == BWEAPON)
		live.it.flags[slot] = static_cast<uint8_t>(xorshift64(r) % 4);
	return hpack(gen, slot);
}
