#include <client/arpg/sim.hpp>
#include <sim/rewind.hpp>
#include <tracy/Tracy.hpp>

using namespace arpg;

static_assert(SCOFF == RWOFF && SCBACK == RWBACK && SCHELD == RWHELD);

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
	if (flags & FCHECK)
		hhash[led.head] = hwords(hwords(HBASIS, &live, sizeof live), &evt, sizeof evt);

	rwpush(hist, {led.head, led.count, led.hold, led.rfrac, led.scrub}, live);
}

void arpgsim::scrub() noexcept {
	ZoneScopedN("arpgscrub");
	vw.ssteps = 0;
	vw.stopedge = 0;
	vw.undied = 0;
	const uint8_t scene = live.world.scene;
	const auto begin = [&] noexcept {
		led.stop = RSNONE;
		vw.ax = live.pl.x;
		vw.az = live.pl.z;
		++led.rewinds;
		led.hchain = hwords(hwords(led.hchain, &live, sizeof live), &evt, sizeof evt);
		if (live.world.gained - live.world.bought - led.spent < tun.racost) {
			led.stop = RSSAND;
			return false;
		}
		led.spent += tun.racost;
		return true;
	};
	const auto step = [&](const trec& r, uint32_t h) noexcept { return back(r, h); };
	const auto [steps, _, stopped] = rwback(hist,
		{led.head, led.count, led.hold, led.rfrac, led.scrub},
		{tun.rcatch, tun.rmin, tun.raccel, tun.rstep},
		begin, step);
	if (stopped) {
		if (led.stop == RSNONE)
			led.stop = RSEND;
		vw.stopedge = 1;
	}
	vw.ssteps = static_cast<uint8_t>(steps);
	vw.nolerp = live.world.scene != scene || steps == 0;
}

bool arpgsim::back(const trec& r, uint32_t h) noexcept {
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
	++led.depth;

	if ((flags & FCHECK) && hwords(hwords(HBASIS, &live, sizeof live), &evt, sizeof evt) != hhash[h]) [[unlikely]]
		slow(st.inv[IVRESTORE], 24 + IVRESTORE, "a restored record does not hash as it did when it was pushed");
	if (live.world.gained - live.world.bought - led.spent < 0) [[unlikely]]
		slow(st.inv[IVSAND], 24 + IVSAND, "a rewind left the sand below zero");

	return true;
}
