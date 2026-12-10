#include <client/arpg/sim.hpp>
#include <tracy/Tracy.hpp>

using namespace arpg;

void arpgsim::ulog(uint32_t s) noexcept {
	const uint32_t i = live.world.uhead;
	if (i >= NUNDO && led.ulow < i - NUNDO + 1)
		led.ulow = i - NUNDO + 1;

	tundo& u = undo[i & (NUNDO - 1)];
	u.t = static_cast<uint32_t>(live.world.wtick);
	u.gx = evt.gx[s];
	u.gz = evt.gz[s];
	u.gkey = evt.gkey[s];
	u.slot = static_cast<uint16_t>(s);
	u.gkind = evt.gkind[s];
	u.grar = evt.grar[s];
	u.gbase = evt.gbase[s];
	u.gpad = evt.gpad[s];
	u.pad = 0;
	live.world.uhead = i + 1;
}

void arpgsim::push() noexcept {
	live.world.spentat = led.spent;
	const uint32_t h = led.head;
	hist[h] = live;
	if (flags & FCHECK)
		hhash[h] = hwords(hwords(HBASIS, &live, sizeof live), &evt, sizeof evt);

	led.head = (h + 1) & (NHIST - 1);
	if (led.count < NHIST)
		++led.count;
}

void arpgsim::scrub() noexcept {
	ZoneScopedN("arpgscrub");
	vw.ssteps = 0;
	vw.stopedge = 0;
	vw.undied = 0;
	if (led.scrub == SCOFF) {
		led.scrub = SCBACK;
		led.hold = 0;
		led.rfrac = 0;
		led.stop = RSNONE;
		vw.ax = live.pl.x;
		vw.az = live.pl.z;
		++led.rewinds;
		led.hchain = hwords(hwords(led.hchain, &live, sizeof live), &evt, sizeof evt);
		if (live.world.gained - live.world.bought - led.spent < tun.racost) {
			led.stop = RSSAND;
			led.scrub = SCHELD;
			vw.stopedge = 1;
			vw.nolerp = 1;
			return;
		}
		led.spent += tun.racost;
	}
	if (led.scrub == SCHELD) {
		vw.nolerp = 1;
		return;
	}
	++led.hold;
	if (led.hold <= tun.rcatch) {
		vw.nolerp = 1;
		return;
	}
	const uint64_t t = led.hold - tun.rcatch;
	const uint64_t maxRate = static_cast<uint64_t>(tun.rstep) * 256ull;
	uint64_t rate64 = static_cast<uint64_t>(tun.rmin) + (t * 256ull) / static_cast<uint64_t>(tun.raccel);
	if (rate64 > maxRate)
		rate64 = maxRate;
	led.rfrac += static_cast<uint32_t>(rate64);
	const uint32_t n = led.rfrac >> 8;
	led.rfrac &= 255u;
	const uint8_t startScene = live.world.scene;
	for (uint32_t k = 0; k < n; ++k) {
		if (!back()) {
			led.scrub = SCHELD;
			vw.stopedge = 1;
			break;
		}
		++vw.ssteps;
	}
	const bool crossedScene = (live.world.scene != startScene);
	vw.nolerp = (crossedScene || vw.ssteps == 0) ? 1 : 0;
}

bool arpgsim::back() noexcept {
	if (led.count == 0) {
		led.stop = RSEND;
		return false;
	}

	const uint32_t h = (led.head + NHIST - 1) & (NHIST - 1);
	const trec& r = hist[h];

	if (r.world.uhead < led.ulow) {
		led.stop = RSGROUND;
		return false;
	}
	if (r.world.enc != NOENC && led.inst[r.world.inst % NINST].tag != r.world.inst) {
		led.stop = RSSLOT;
		return false;
	}

	const int64_t c = dcost(tun, led.depth) + (live.world.xsum - r.world.xsum);
	if (r.world.gained - r.world.bought - led.spent - c < 0) {
		led.stop = RSSAND;
		return false;
	}
	led.spent += c;

	if (live.world.enc != NOENC && live.world.enc == r.world.enc && live.world.inst == r.world.inst) {
		linst& s = led.inst[live.world.inst % NINST];
		const uint32_t m = live.cnt.nsp < r.cnt.nsp ? live.cnt.nsp : r.cnt.nsp;
		for (uint32_t i = 0; i < m; ++i) {
			if (live.sp.state[i] == SPDEAD && r.sp.state[i] == SPALIVE) {
				if (s.stacks[i] < 65535)
					++s.stacks[i];
				vw.undied |= (uint64_t{1} << i);
			}
		}
	}

	if (live.world.scene != r.world.scene)
		++led.crossings;

	if (live.world.uhead > r.world.uhead) {
		while (live.world.uhead > r.world.uhead) {
			const tundo& u = undo[--live.world.uhead & (NUNDO - 1)];
			evt.gx[u.slot] = u.gx;
			evt.gz[u.slot] = u.gz;
			evt.gkey[u.slot] = u.gkey;
			evt.gkind[u.slot] = u.gkind;
			evt.grar[u.slot] = u.grar;
			evt.gbase[u.slot] = u.gbase;
			evt.gpad[u.slot] = u.gpad;
		}
		++vw.gver;
	}

	live = r;
	led.head = h;
	--led.count;
	++led.depth;

	if ((flags & FCHECK) && hwords(hwords(HBASIS, &live, sizeof live), &evt, sizeof evt) != hhash[h]) [[unlikely]]
		slow(st.inv[IVRESTORE], 24 + IVRESTORE, "a restored record does not hash as it did when it was pushed");
	if (live.world.gained - live.world.bought - led.spent < 0) [[unlikely]]
		slow(st.inv[IVSAND], 24 + IVSAND, "a rewind left the sand below zero");



	return true;
}
