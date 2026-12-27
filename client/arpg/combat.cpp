#include <client/arpg/sim.hpp>
#include <tracy/Tracy.hpp>
#include <cmath>

using namespace arpg;

void arpgsim::ai() noexcept {
	ZoneScopedN("arpgai");
	const tplayer& p = live.pl;
	tenemy& en = live.en;

	const bool alive = p.dstate == DALIVE;
	const ext a = areaof(tun, live.world.scene);
	const float easp = static_cast<float>(100 + tun.easp) * 0.01f;
	for (uint32_t e = 0; e < live.cnt.nen; ++e) {
		const uint8_t k = en.kind[e];
		if ((tun.kind[k].flags & KINERT) != 0 || en.state[e] == ESDYING)
			continue;

		const tattack& at = tun.atk[k];
		const float dx = p.x - en.x[e];
		const float dz = p.z - en.z[e];
		const float d2 = dx * dx + dz * dz;

		switch (en.state[e]) {
			case ESIDLE:
				if (alive && d2 <= at.aggro * at.aggro)
					en.state[e] = ESCHASE;
				break;
			case ESCHASE:
				if (!alive) {
					en.state[e] = ESIDLE;
					break;
				}
				if (d2 > 1e-6f) {
					const float inv = 1.0f / std::sqrt(d2);
					en.fx[e] = dx * inv;
					en.fz[e] = dz * inv;
				}
				if (d2 <= at.range * at.range) {
					if (tun.khaz[k] != 0) {
						bwind(e);
					} else {
						en.state[e] = ESWIND;
						en.timer[e] = at.windup * (0.75f + 0.5f * u01(en.rng[e]));
						en.tx[e] = p.x;
						en.tz[e] = p.z;
					}
				} else {
					const float step = tun.kind[k].speed * dt * easp;
					en.x[e] += en.fx[e] * step;
					en.z[e] += en.fz[e] * step;
					const float w = a.w - tun.kind[k].radius;
					const float d = a.d - tun.kind[k].radius;
					en.x[e] = clampf(en.x[e], -w, w);
					en.z[e] = clampf(en.z[e], -d, d);
				}
				break;
			case ESWIND:
				en.timer[e] -= dt * easp;
				if (en.timer[e] <= 0.0f) {
					strike(e);
					en.state[e] = ESSTRIKE;
					en.timer[e] = at.strike;
				}
				break;
			case ESSTRIKE:
				en.timer[e] -= dt * easp;
				if (en.timer[e] <= 0.0f) {
					en.state[e] = ESRECOVER;
					en.timer[e] = at.recover;
				}
				break;
			case ESRECOVER:
				en.timer[e] -= dt * easp;
				if (en.timer[e] <= 0.0f)
					en.state[e] = alive ? ESCHASE : ESIDLE;
				break;
			default:
				break;
		}
	}
}

void arpgsim::strike(uint32_t e) noexcept {
	const tplayer& p = live.pl;
	tproj& pr = live.pr;
	const tenemy& en = live.en;
	if (tun.khaz[live.en.kind[e]] != 0)
		return;
	const tattack& at = tun.atk[en.kind[e]];
	const uint32_t stk = led.inst[live.world.inst % NINST].stacks[live.en.sid[e]];

	if (at.pspeed > 0.0f) {
		float dx = en.tx[e] - en.x[e];
		float dz = en.tz[e] - en.z[e];
		const float d2 = dx * dx + dz * dz;
		if (d2 > 1e-6f) {
			const float inv = 1.0f / std::sqrt(d2);
			dx = dx * inv;
			dz = dz * inv;
		} else {
			dx = en.fx[e];
			dz = en.fz[e];
		}
		if (live.cnt.npr == NPROJ) [[unlikely]] {
			slow(st.full[FPROJ], 16 + FPROJ, "the projectile table is full: a shot was dropped");
			return;
		}
		const float off = tun.kind[en.kind[e]].radius + at.pradius;
		const uint32_t q = live.cnt.npr++;
		pr.x[q] = en.x[e] + dx * off;
		pr.z[q] = en.z[e] + dz * off;
		const float pm = static_cast<float>(tun.projmul) * 0.01f; // not sure.. why shouldnt proj freeze?
		pr.vx[q] = dx * at.pspeed * pm;
		pr.vz[q] = dz * at.pspeed * pm;
		pr.ttl[q] = at.pttl;
		pr.dmg[q] = smore(at.dmg, stk, tun.stdmg);
		pr.elem[q] = static_cast<uint8_t>(at.elem);
		pr.side[q] = 1;
		pr.kind[q] = en.kind[e];
		pr.pad[q] = 0;
		vw.qx[q] = pr.x[q];
		vw.qz[q] = pr.z[q];
		return;
	}

	const float vx = p.x - en.x[e];
	const float vz = p.z - en.z[e];
	const float d2 = vx * vx + vz * vz;
	const float r = at.range + tun.pradius;
	if (d2 > r * r)
		return;
	if (d2 > 0.0f && vx * en.fx[e] + vz * en.fz[e] < at.arc * std::sqrt(d2))
		return;
	phurt(smore(at.dmg, stk, tun.stdmg), static_cast<uint8_t>(at.elem));
}

void arpgsim::phurt(int32_t dmg, uint8_t elem) noexcept {
	tplayer& p = live.pl;
	if (p.dstate != DALIVE || (led.cheat & CHGOD) != 0)
		return;

	if (elem != EPHYS)
		dmg = resist(dmg, ps.res[elem] < tun.rescap ? ps.res[elem] : tun.rescap);
	p.life -= dmg;
	if (p.life <= 0) {
		p.life = 0;
		p.dstate = DHELD;
		p.moving = 0;
		++led.pdeaths;
	}
}

bool arpgsim::accept() noexcept {
	tplayer& p = live.pl;
	if (p.dstate != DHELD)
		return false;
	p.dstate = DGONE;
	p.deadt = tun.deadt;
	return true;
}
