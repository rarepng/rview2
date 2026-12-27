#include <client/arpg/sim.hpp>
#include <tracy/Tracy.hpp>
#include <cmath>

using namespace arpg;

void arpgsim::player() noexcept {
	ZoneScopedN("arpgplayer");


	if (live.pl.dstate != DALIVE) {
		if (live.pl.dstate == DGONE) {
			live.pl.deadt -= dt;

			if (live.pl.deadt <= 0.0f) {
				live.pl.deadt = 0.0f;
				live.pl.dstate = DALIVE;
				live.pl.life = ps.maxlife;
				transfer(SHUB);
			}
		}

		return;
	}


	const float asp = static_cast<float>(100 + ps.asp) / 100.0f;

	tplayer& p = live.pl;

	if (p.moving) {
		const float dx = p.tx - p.x;
		const float dz = p.tz - p.z;
		const float d2 = dx * dx + dz * dz;
		const float step = tun.pspeed * dt * asp;
		const float lim = step > tun.parrive ? step : tun.parrive;
		if (d2 <= lim * lim) {
			p.x = p.tx;
			p.z = p.tz;
			p.moving = 0;
		} else {
			const float s = step / std::sqrt(d2);
			p.x += dx * s;
			p.z += dz * s;
		}
	}

	const ext a = areaof(tun, live.world.scene);
	const float w = a.w - tun.pradius;
	const float d = a.d - tun.pradius;
	p.x = clampf(p.x, -w, w);
	p.z = clampf(p.z, -d, d);

	const float ax = cm(led.in.ax) - p.x;
	const float az = cm(led.in.az) - p.z;
	const float a2 = ax * ax + az * az;
	if (a2 > 1e-6f) {
		const float inv = 1.0f / std::sqrt(a2);
		p.fx = ax * inv;
		p.fz = az * inv;
	}

	p.cdp -= dt * asp;
	if ((led.in.held & HPRIMARY) && p.cdp <= 0.0f) {
		fire();
		p.cdp += tun.shotcd;
	}
	if (p.cdp < 0.0f)
		p.cdp = 0.0f;

	p.cdc -= dt * asp;
	if (p.cdc < 0.0f)
		p.cdc = 0.0f;
	if ((led.in.pressed & HCONE) && p.cdc <= 0.0f) {
		cone();
		p.cdc = tun.conecd;
	}
}

void arpgsim::fire() noexcept {
	const tplayer& p = live.pl;
	tproj& pr = live.pr;

	const float c = tun.spreadc;
	const float s = tun.spreads;
	float dx = p.fx;
	float dz = p.fz;

	const uint32_t half = (tun.shotn - 1) / 2;
	for (uint32_t i = 0; i < half; ++i) {
		const float rx = c * dx + s * dz;
		dz = -s * dx + c * dz;
		dx = rx;
	}

	const float off = tun.pradius + tun.shotradius;
	const float pm = static_cast<float>(tun.projmul) * 0.01f;
	for (uint32_t i = 0; i < tun.shotn; ++i) {
		if (live.cnt.npr == NPROJ) [[unlikely]] {
			slow(st.full[FPROJ], 16 + FPROJ, "the projectile table is full: a shot was dropped");
			return;
		}
		const uint32_t q = live.cnt.npr++;
		pr.x[q] = p.x + dx * off;
		pr.z[q] = p.z + dz * off;
		pr.vx[q] = dx * tun.shotspeed * pm;
		pr.vz[q] = dz * tun.shotspeed * pm;
		pr.ttl[q] = tun.shotttl;
		pr.dmg[q] = smore(tun.shotdmg, 1, ps.dmg);
		pr.elem[q] = static_cast<uint8_t>(ps.welem);
		pr.side[q] = 0;
		pr.kind[q] = 0;
		pr.pad[q] = 0;
		vw.qx[q] = pr.x[q];
		vw.qz[q] = pr.z[q];

		const float rx = c * dx - s * dz;
		dz = s * dx + c * dz;
		dx = rx;
	}
}

void arpgsim::cone() noexcept {
	if (live.world.scene != SINST)
		return;

	const tplayer& p = live.pl;
	const tenemy& en = live.en;
	const float r2 = tun.conerange * tun.conerange;
	for (uint32_t e = 0; e < live.cnt.nen; ++e) {
		if (en.state[e] == ESDYING)
			continue;
		const float vx = en.x[e] - p.x;
		const float vz = en.z[e] - p.z;
		const float d2 = vx * vx + vz * vz;
		if (d2 > r2)
			continue;
		if (d2 > 0.0f && vx * p.fx + vz * p.fz < tun.conecos * std::sqrt(d2))
			continue;
		hurt(e, smore(tun.conedmg, 1, ps.dmg), static_cast<uint8_t>(ps.welem));
	}
}

void arpgsim::hurt(uint32_t e, int32_t dmg, uint8_t elem) noexcept {
	if (led.cheat & CHONEHIT) [[unlikely]] {
		live.en.state[e] = ESDYING;
		return;
	}
	dmg = sless(dmg, led.inst[live.world.inst % NINST].stacks[live.en.sid[e]], tun.stlife);
	dmg = resist(dmg, rpen(tun.eres[live.en.kind[e]][elem], ps.pen[elem]));
	tenemy& en = live.en;
	const int32_t a = dmg < en.shield[e] ? dmg : en.shield[e];
	en.shield[e] -= a;
	en.life[e] -= dmg - a;
	if (en.life[e] <= 0)
		en.state[e] = ESDYING;
}

void arpgsim::proj() noexcept {
	ZoneScopedN("arpgproj");
	tproj& pr = live.pr;

	const ext a = areaof(tun, live.world.scene);
	for (uint32_t q = live.cnt.npr; q-- > 0;) {
		pr.x[q] += pr.vx[q] * dt;
		pr.z[q] += pr.vz[q] * dt;
		pr.ttl[q] -= dt;
		if (pr.ttl[q] <= 0.0f || pr.x[q] < -a.w || pr.x[q] > a.w || pr.z[q] < -a.d || pr.z[q] > a.d)
			pdel(q);
	}
}

void arpgsim::pdel(uint32_t q) noexcept {
	tproj& pr = live.pr;
	const uint32_t last = --live.cnt.npr;
	if (q == last)
		return;

	pr.x[q] = pr.x[last];
	pr.z[q] = pr.z[last];
	pr.vx[q] = pr.vx[last];
	pr.vz[q] = pr.vz[last];
	pr.ttl[q] = pr.ttl[last];
	pr.dmg[q] = pr.dmg[last];
	pr.elem[q] = pr.elem[last];
	pr.side[q] = pr.side[last];
	pr.kind[q] = pr.kind[last];
	pr.pad[q] = pr.pad[last];
	vw.qx[q] = vw.qx[last];
	vw.qz[q] = vw.qz[last];
}

void arpgsim::hits() noexcept {
	ZoneScopedN("arpghit");
	const tproj& pr = live.pr;
	const tenemy& en = live.en;

	uint8_t mark[NPROJ] = {};
	for (uint32_t q = 0; q < live.cnt.npr; ++q) {
		if (pr.side[q] != 0) {

			if (live.pl.dstate == DALIVE) {
				const float rr = tun.atk[pr.kind[q]].pradius + tun.pradius;
				const float dx = live.pl.x - pr.x[q];
				const float dz = live.pl.z - pr.z[q];

				if (dx * dx + dz * dz <= rr * rr) {
					phurt(pr.dmg[q], pr.elem[q]);
					mark[q] = 1;
				}
			}

			continue;
		}
		for (uint32_t e = 0; e < live.cnt.nen; ++e) {
			if (en.state[e] == ESDYING)
				continue;
			const float rr = tun.shotradius + tun.kind[en.kind[e]].radius;
			const float dx = en.x[e] - pr.x[q];
			const float dz = en.z[e] - pr.z[q];
			if (dx * dx + dz * dz <= rr * rr) {
				hurt(e, pr.dmg[q], pr.elem[q]);
				mark[q] = 1;
				break;
			}
		}
	}

	for (uint32_t q = live.cnt.npr; q-- > 0;)
		if (mark[q])
			pdel(q);
}

void arpgsim::deaths() noexcept {
	ZoneScopedN("arpgdeath");
	const tenemy& en = live.en;
	const tenc& ec = tun.enc[live.world.enc];

	for (uint32_t e = live.cnt.nen; e-- > 0;) {
		if (en.state[e] != ESDYING)
			continue;
		const uint32_t i = en.sid[e];
		live.sp.state[i] = SPDEAD;
		live.sp.timer[i] = ec.pt[i].respawn;
		loot(e);
		edel(e);
	}
}

void arpgsim::edel(uint32_t e) noexcept {
	tenemy& en = live.en;
	const uint32_t last = --live.cnt.nen;
	if (e == last)
		return;

	en.rng[e] = en.rng[last];
	en.x[e] = en.x[last];
	en.z[e] = en.z[last];
	en.fx[e] = en.fx[last];
	en.fz[e] = en.fz[last];
	en.tx[e] = en.tx[last];
	en.tz[e] = en.tz[last];
	en.timer[e] = en.timer[last];
	en.life[e] = en.life[last];
	en.shield[e] = en.shield[last];
	en.sid[e] = en.sid[last];
	en.kind[e] = en.kind[last];
	en.state[e] = en.state[last];
	en.atk[e] = en.atk[last];
	live.sp.slot[en.sid[e]] = static_cast<uint8_t>(e);
	vw.ex[e] = vw.ex[last];
	vw.ez[e] = vw.ez[last];
}

void arpgsim::spawns() noexcept {
	ZoneScopedN("arpgspawn");
	const tenc& ec = tun.enc[live.world.enc];

	for (uint32_t i = 0; i < live.cnt.nsp; ++i) {
		if (live.sp.state[i] == SPPEND) {
			live.sp.timer[i] -= dt;
			if (live.sp.timer[i] <= 0.0f) {
				if (live.cnt.nen == NENEMY) [[unlikely]]
					slow(st.full[FENEMY], 16 + FENEMY, "the enemy table is full: a spawn waits");
				else
					spawn(i);
			}
		} else if (live.sp.state[i] == SPDEAD && ec.pt[i].respawn > 0.0f) {
			live.sp.timer[i] -= dt;
			if (live.sp.timer[i] <= 0.0f) {
				live.sp.state[i] = SPPEND;
				live.sp.timer[i] = 0.0f;
			}
		}
	}
}

void arpgsim::spawn(uint32_t i) noexcept {
	tenemy& en = live.en;
	const tpoint& pt = tun.enc[live.world.enc].pt[i];
	const tkind& k = tun.kind[pt.kind];
	const uint32_t e = live.cnt.nen++;

	en.rng[e] = eseed(led.seed, live.world.inst, i);
	en.x[e] = pt.x;
	en.z[e] = pt.z;
	en.fx[e] = 0.0f;
	en.fz[e] = 1.0f;
	en.tx[e] = 0.0f;
	en.tz[e] = 0.0f;
	en.timer[e] = 0.0f;
	en.life[e] = k.life;
	en.shield[e] = 0;
	en.sid[e] = static_cast<uint8_t>(i);
	en.kind[e] = static_cast<uint8_t>(pt.kind);
	en.state[e] = ESIDLE;
	en.atk[e] = 0;
	live.sp.state[i] = SPALIVE;
	live.sp.slot[i] = static_cast<uint8_t>(e);
	vw.ex[e] = pt.x;
	vw.ez[e] = pt.z;
}
