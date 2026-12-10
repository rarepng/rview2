#include <client/arpg/sim.hpp>
#include <tracy/Tracy.hpp>
#include <cmath>

using namespace arpg;

void arpgsim::hazards() noexcept {
	ZoneScopedN("arpghaz");
	const tplayer& p = live.pl;
	thaz& hz = live.haz;
	const float easp = static_cast<float>(100 + tun.easp) * 0.01f;
	for (uint32_t h = live.cnt.nhz; h-- > 0;) {
		hz.timer[h] -= dt * easp;
		if (hz.timer[h] > 0.0f)
			continue;

		if (p.dstate == DALIVE) {
			const float vx = p.x - hz.x[h];
			const float vz = p.z - hz.z[h];
			bool hit = false;
			switch (hz.shape[h]) {
				case HZCIRCLE: {
					const float rr = hz.a[h] + tun.pradius;
					hit = vx * vx + vz * vz <= rr * rr;
					break;
				}
				case HZLINE: {
					const float t = vx * hz.dx[h] + vz * hz.dz[h];
					const float c = vx * hz.dz[h] - vz * hz.dx[h];
					const float w = hz.b[h] + tun.pradius;
					hit = t >= 0.0f && t <= hz.a[h] && c <= w && c >= -w;
					break;
				}
				case HZCONE: {
					const float d2 = vx * vx + vz * vz;
					const float rr = hz.a[h] + tun.pradius;
					hit = d2 <= rr * rr && (d2 <= 0.0f || vx * hz.dx[h] + vz * hz.dz[h] >= hz.b[h] * std::sqrt(d2));
					break;
				}
				default:
					break;
			}
			if (hit)
				phurt(hz.dmg[h], hz.elem[h]);
		}

		hdel(h);
	}
}

void arpgsim::bwind(uint32_t e) noexcept {
	const tplayer& p = live.pl;
	tenemy& en = live.en;

	const uint32_t m = tun.khaz[en.kind[e]];
	uint32_t n = 0;
	for (uint32_t k = 0; k < NHKIND; ++k)
		n += m >> k & 1u;
	if (n == 0)
		return;

	uint32_t pick = static_cast<uint32_t>(xorshift64(en.rng[e]) % n);
	uint32_t k = 0;
	for (; k < NHKIND; ++k) {
		if (!(m >> k & 1u))
			continue;
		if (pick == 0)
			break;
		--pick;
	}

	en.state[e] = ESWIND;
	en.atk[e] = static_cast<uint8_t>(k);
	en.timer[e] = tun.hk[k].tele;
	en.tx[e] = p.x;
	en.tz[e] = p.z;
	hput(e, k);
}

void arpgsim::hput(uint32_t e, uint32_t k) noexcept {
	const tplayer& p = live.pl;
	const tenemy& en = live.en;
	thaz& hz = live.haz;

	if (live.cnt.nhz == NHAZ) [[unlikely]] {
		slow(st.full[FHAZ], 16 + FHAZ, "the hazard table is full: a telegraph was dropped");
		return;
	}

	const thkind& x = tun.hk[k];
	const uint32_t h = live.cnt.nhz++;
	if (x.place == HPTARGET) {
		hz.x[h] = p.x;
		hz.z[h] = p.z;
	} else {
		hz.x[h] = en.x[e];
		hz.z[h] = en.z[e];
	}
	hz.dx[h] = en.fx[e];
	hz.dz[h] = en.fz[e];
	hz.a[h] = x.a;
	hz.b[h] = x.b;
	hz.timer[h] = x.tele;
	hz.dmg[h] = smore(x.dmg, led.inst[live.world.inst % NINST].stacks[en.sid[e]], tun.stdmg);
	hz.shape[h] = static_cast<uint8_t>(x.shape);
	hz.elem[h] = static_cast<uint8_t>(x.elem);
	hz.kind[h] = static_cast<uint8_t>(k);
	hz.pad[h] = 0;
}

void arpgsim::hdel(uint32_t h) noexcept {
	thaz& hz = live.haz;
	const uint32_t last = --live.cnt.nhz;
	if (h == last)
		return;
	hz.x[h] = hz.x[last];
	hz.z[h] = hz.z[last];
	hz.dx[h] = hz.dx[last];
	hz.dz[h] = hz.dz[last];
	hz.a[h] = hz.a[last];
	hz.b[h] = hz.b[last];
	hz.timer[h] = hz.timer[last];
	hz.dmg[h] = hz.dmg[last];
	hz.shape[h] = hz.shape[last];
	hz.elem[h] = hz.elem[last];
	hz.kind[h] = hz.kind[last];
	hz.pad[h] = hz.pad[last];
}

void arpgsim::bossloot(uint32_t e) noexcept {
	const tenemy& en = live.en;

	live.world.quests = static_cast<uint8_t>(live.world.quests | QDOG);

	const uint8_t sid = en.sid[e];
	uint64_t r = splitmix64(lseed(led.seed, live.world.inst, sid, led.inst[live.world.inst % NINST].deaths[sid]) ^ 0xB055B055B055B055ull) | 1u;
	const uint32_t key = static_cast<uint32_t>(xorshift64(r));
	const uint32_t h = mkitem(key, RRARE, BRING);
	if (h == 0)
		return;
	live.it.flags[hslot(h)] = static_cast<uint8_t>(live.it.flags[hslot(h)] | INOTE);
	nput(en.x[e], en.z[e] - 0.25f, h);
}

void arpgsim::nput(float x, float z, uint32_t h) noexcept {
	if (live.cnt.nnote == NNOTE) [[unlikely]] {
		slow(st.full[FNOTE], 16 + FNOTE, "the notables table is full: a notable was lost");
		ifree(h);
		return;
	}
	const uint32_t i = live.cnt.nnote++;
	live.bag.nx[i] = x;
	live.bag.nz[i] = z;
	live.bag.nitem[i] = h;
}

bool arpgsim::npick() noexcept {
	const tplayer& p = live.pl;

	const float f2 = tun.freach * tun.freach;
	uint32_t best = NNOTE;
	float bd = 0.0f;
	for (uint32_t i = 0; i < live.cnt.nnote; ++i) {
		const float dx = live.bag.nx[i] - p.x;
		const float dz = live.bag.nz[i] - p.z;
		const float d2 = dx * dx + dz * dz;
		if (d2 <= f2 && (best == NNOTE || d2 < bd)) {
			best = i;
			bd = d2;
		}
	}
	if (best == NNOTE)
		return false;

	uint32_t s = 0;
	for (; s < NINV; ++s)
		if (live.bag.inv[s] == 0)
			break;
	if (s == NINV) [[unlikely]] {
		slow(st.full[FINV], 16 + FINV, "the inventory is full: the gear stays on the ground");
		return true;
	}
	live.bag.inv[s] = live.bag.nitem[best];
	const uint32_t last = --live.cnt.nnote;
	live.bag.nx[best] = live.bag.nx[last];
	live.bag.nz[best] = live.bag.nz[last];
	live.bag.nitem[best] = live.bag.nitem[last];
	return true;
}

void arpgsim::nfreeall() noexcept {
	for (uint32_t i = 0; i < live.cnt.nnote; ++i)
		ifree(live.bag.nitem[i]);
}

void arpgsim::ifree(uint32_t h) noexcept {
	const uint32_t s = hslot(h);
	if (h == 0 || live.it.gen[s] != hgen(h))
		return;
	live.it.gen[s] = 0;
	live.it.free[live.cnt.nfree++] = static_cast<uint8_t>(s);
}
