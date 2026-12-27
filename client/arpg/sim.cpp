#include <client/arpg/sim.hpp>
#include <core/rvk.hpp>
#include <tracy/Tracy.hpp>
#include <SDL3/SDL.h>
#include <xmmintrin.h>

static_assert(rview::core::platform::is_x86_64, "arpgsim pins MXCSR, so it builds for x86-64 only; games need not build for Android");

using namespace arpg;

namespace {


	constexpr std::array<const char*, 16> rejmsg = {
		"a command of kind 0 was rejected",
		"a boot command was rejected",
		"an input command was rejected",
		"a portal command was rejected",
		"a close command was rejected",
		"an accept command was rejected",
		"an alloc command was rejected",
		"an unalloc command was rejected",
		"a wish command was rejected",
		"a buy command was rejected",
		"a destroy command was rejected",
		"an equip command was rejected",
		"an unequip command was rejected",
		"a cheat command was rejected",
		"a command of kind 14 was rejected",
		"a command of kind 15 or above was rejected",
	};

}


void arpg::tdefault(tuning& t) noexcept {
	t = tuning{};

	t.hubw = 15.0f;
	t.hubd = 15.0f;
	t.hubx = 0.0f;
	t.hubz = 0.0f;
	t.insw = 25.0f;
	t.insd = 25.0f;
	t.insx = 0.0f;
	t.insz = -20.0f;

	t.plife = 100;
	t.pspeed = 6.0f;
	t.pradius = 0.4f;
	t.parrive = 0.1f;

	t.shotcd = 0.25f;
	t.shotspeed = 30.0f;
	t.shotttl = 1.0f;
	t.shotradius = 0.15f;
	t.shotdmg = 10;
	t.shotn = 1;
	t.spreadc = 0.9961947f;
	t.spreads = 0.0871557f;

	t.conecd = 2.0f;
	t.conerange = 6.0f;
	t.conecos = 0.8660254f;
	t.conedmg = 25;

	t.kind[0] = tkind{200, 0.5f, 0.0f, 0, 0, 0.0f, KINERT, 0};

	t.enc[0].n = 16;
	for (uint32_t j = 0; j < 4; ++j)
		for (uint32_t i = 0; i < 4; ++i)
			t.enc[0].pt[j * 4 + i] = tpoint{0, static_cast<float>(i) * 3.0f - 4.5f, static_cast<float>(j) * 3.0f + 0.5f, 0.0f, 2.0f};

	t.enc[1].n = 64;
	for (uint32_t j = 0; j < 8; ++j)
		for (uint32_t i = 0; i < 8; ++i)
			t.enc[1].pt[j * 8 + i] = tpoint{0, static_cast<float>(i) * 2.0f - 7.0f, static_cast<float>(j) * 2.0f - 2.0f, 0.0f, 0.0f};


	t.kind[0].xp = 5;
	t.kind[0].sand = 10;
	t.kind[0].gearp = 0.25f;
	t.kind[1] = tkind{60, 0.45f, 3.5f, 10, 20, 0.15f, 0, 0};
	t.kind[2] = tkind{40, 0.4f, 2.5f, 12, 25, 0.2f, 0, 0};
	t.kind[3] = tkind{300, 0.7f, 2.5f, 50, 100, 0.6f, KELITE, 0};
	t.atk[1] = tattack{20.0f, 1.4f, 0.5f, 0.15f, 0.8f, 0.5f, 0.0f, 0.0f, 0.0f, 10, EPHYS, 0};
	t.atk[2] = tattack{20.0f, 9.0f, 0.8f, 0.1f, 1.2f, 0.0f, 12.0f, 1.5f, 0.2f, 8, EFIRE, 0};
	t.atk[3] = tattack{20.0f, 2.0f, 1.0f, 0.2f, 1.2f, 0.3f, 0.0f, 0.0f, 0.0f, 30, EPHYS, 0};


	t.enc[2].n = 24;

	for (uint32_t w = 0; w < 3; ++w)
		for (uint32_t i = 0; i < 8; ++i)
			t.enc[2].pt[w * 8 + i] = tpoint{(i == 3 || i == 4) ? 2u : ((w == 2 && (i == 0 || i == 7)) ? 3u : 1u),
											static_cast<float>(i) * 3.0f - 10.5f,
											static_cast<float>(w) * 2.0f - 8.0f,
											static_cast<float>(w) * 11.0f + 1.0f,
											0.0f};

	t.aff[ALIFE] = taffix{100, 5, 30};
	t.aff[ADMG] = taffix{100, 5, 25};
	t.aff[ASPEED] = taffix{60, 3, 12};
	t.aff[AFIRE] = taffix{10, 5, 20};
	t.aff[ACOLD] = taffix{10, 5, 20};
	t.aff[ALIGHT] = taffix{10, 5, 20};
	t.rarw = {70u, 25u, 5u};
	t.bmask = {1u << ADMG | 1u << ASPEED,
			   1u << ALIFE | 1u << AFIRE | 1u << ACOLD | 1u << ALIGHT,
			   1u << ALIFE | 1u << ADMG | 1u << ASPEED | 1u << AFIRE | 1u << ACOLD | 1u << ALIGHT};
	t.lvlxp = {0u, 100u, 250u, 450u, 700u, 1000u, 1400u, 1900u};
	t.preach = 1.5f;
	t.freach = 2.5f;
	t.deadt = 3.0f;
	t.sanddev = 10;


	t.kind[3].x = 50;
	t.racost = 10;
	t.rdcost = 1;
	t.rdouble = 120;
	t.raccel = 30;
	t.rstep = 8;
	t.rdrain = 1;
	t.stlife = 25;
	t.stdmg = 15;


	t.kind[4] = tkind{3000, 1.2f, 4.0f, 500, 1000, 1.0f, KBOSS, 500};
	t.atk[4] = tattack{30.0f, 4.5f, 1.0f, 0.2f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, EPHYS, 0};
	t.hk[0] = thkind{HZCONE, HPBOSS, EFIRE, 35, 0.8f, 5.0f, 0.7f, 0};
	t.hk[1] = thkind{HZCIRCLE, HPTARGET, ECOLD, 45, 1.2f, 3.0f, 0.0f, 0};
	t.hk[2] = thkind{HZLINE, HPBOSS, ELIGHT, 30, 1.0f, 14.0f, 1.2f, 0};
	t.khaz[4] = 0x7u;
	t.eres[4] = {30, 50, 50, 50};


	t.enc[3].n = 1;
	t.enc[3].pt[0] = tpoint{4, 0.0f, 5.0f, 2.0f, 0.0f};


	static constexpr uint32_t mstat[3] = {ALIFE, ADMG, ASPEED};
	static constexpr int32_t mvalue[3] = {5, 3, 2};

	for (uint32_t row = 0; row < 4; ++row)
		for (uint32_t col = 0; col < 8; ++col) {
			const uint32_t n = row * 8 + col;
			const uint32_t m = (row + col) % 3;
			tnode& d = t.node[n];
			d.kind = NDMINOR;
			d.stat = mstat[m];
			d.value = mvalue[m];
			d.stat2 = ANONE;
			d.value2 = 0;
			d.nbr = (col > 0 ? 1u << (n - 1) : 0u) | (col < 7 ? 1u << (n + 1) : 0u) | (row > 0 ? 1u << (n - 8) : 0u) | (row < 3 ? 1u << (n + 8) : 0u);
			d.ux = (static_cast<float>(col) + 0.5f) / 8.0f;
			d.uy = (static_cast<float>(row) + 0.5f) / 4.0f;
		}


	t.node[0].kind = NDNOTABLE;
	t.node[0].stat = ALIFE;
	t.node[0].value = 25;
	t.node[0].stat2 = AFIRE;
	t.node[0].value2 = 15;
	t.node[7].kind = NDNOTABLE;
	t.node[7].stat = ADMG;
	t.node[7].value = 15;
	t.node[7].stat2 = ACOLD;
	t.node[7].value2 = 15;
	t.node[24].kind = NDNOTABLE;
	t.node[24].stat = ASPEED;
	t.node[24].value = 10;
	t.node[24].stat2 = ALIGHT;
	t.node[24].value2 = 15;
	t.node[31].kind = NDNOTABLE;
	t.node[31].stat = ADMG;
	t.node[31].value = 10;
	t.node[31].stat2 = ASPEED;
	t.node[31].value2 = 5;


	t.wpenv = 30;
	t.wdownv = 20;
	t.wishx = 200;


	t.vper = 7200;
	t.nstock = 8;
	t.vdev = 15;
	t.vprice = {30, 90, 270};
	t.vrarw = {50u, 40u, 10u};
	t.vresw = 10;
	t.rescap = 75;
	t.hz = arpg::HZ_STATIC;
	t.pasp = 0;
	t.easp = 0;
	t.projmul = 100;
	t.rcatch = 5;
	t.rmin = 128;
}


uint64_t arpg::thash(const tuning& t) noexcept {
	return hwords(HBASIS, &t, sizeof t);
}


bool arpgsim::validate(const tuning& t) noexcept {
	auto chk = [](bool ok, const char* rule) noexcept -> bool {
		if (!ok) {
			SDL_Log("arpgsim: tuning: %s", rule);
			return false;
		}
		return true;
	};

	if (!chk(t.plife > 0, "plife > 0"))
		return false;
	if (!chk(t.pspeed >= 0.0f, "pspeed >= 0"))
		return false;
	if (!chk(t.pradius > 0.0f, "pradius > 0"))
		return false;
	if (!chk(t.parrive > 0.0f, "parrive > 0"))
		return false;

	if (!chk(t.shotcd > 0.0f, "shotcd > 0"))
		return false;
	if (!chk(t.shotspeed > 0.0f, "shotspeed > 0"))
		return false;
	if (!chk(t.shotttl > 0.0f, "shotttl > 0"))
		return false;
	if (!chk(t.shotradius > 0.0f, "shotradius > 0"))
		return false;
	if (!chk(t.shotdmg >= 0, "shotdmg >= 0"))
		return false;
	if (!chk((t.shotn & 1u) != 0 && t.shotn >= 1 && t.shotn <= 15, "shotn odd and in 1..15"))
		return false;

	const float r = t.spreadc * t.spreadc + t.spreads * t.spreads - 1.0f;
	if (!chk(r >= -1e-3f && r <= 1e-3f, "spreadc * spreadc + spreads * spreads - 1 in [-1e-3, 1e-3]"))
		return false;

	if (!chk(t.conecd > 0.0f, "conecd > 0"))
		return false;
	if (!chk(t.conerange > 0.0f, "conerange > 0"))
		return false;
	if (!chk(t.conecos >= -1.0f && t.conecos <= 1.0f, "conecos in [-1, 1]"))
		return false;
	if (!chk(t.conedmg >= 0, "conedmg >= 0"))
		return false;

	if (!chk(t.hubw > t.pradius, "hubw > pradius"))
		return false;
	if (!chk(t.hubd > t.pradius, "hubd > pradius"))
		return false;
	if (!chk(t.insw > t.pradius, "insw > pradius"))
		return false;
	if (!chk(t.insd > t.pradius, "insd > pradius"))
		return false;

	if (!chk(t.hubx >= -t.hubw && t.hubx <= t.hubw, "hubx in [-hubw, hubw]"))
		return false;
	if (!chk(t.hubz >= -t.hubd && t.hubz <= t.hubd, "hubz in [-hubd, hubd]"))
		return false;
	if (!chk(t.insx >= -t.insw && t.insx <= t.insw, "insx in [-insw, insw]"))
		return false;
	if (!chk(t.insz >= -t.insd && t.insz <= t.insd, "insz in [-insd, insd]"))
		return false;

	for (uint32_t e = 0; e < NENC; ++e) {
		if (!chk(t.enc[e].n <= NSPAWN, "enc[e].n <= NSPAWN"))
			return false;
		for (uint32_t i = 0; i < t.enc[e].n; ++i) {
			const tpoint& p = t.enc[e].pt[i];
			if (!chk(p.kind < NKIND, "enc[e].pt[i].kind < NKIND"))
				return false;
			if (!chk(p.x >= -t.insw && p.x <= t.insw, "enc[e].pt[i].x in [-insw, insw]"))
				return false;
			if (!chk(p.z >= -t.insd && p.z <= t.insd, "enc[e].pt[i].z in [-insd, insd]"))
				return false;
			if (!chk(p.delay >= 0.0f, "enc[e].pt[i].delay >= 0"))
				return false;
			if (!chk(p.respawn >= 0.0f, "enc[e].pt[i].respawn >= 0"))
				return false;
			if (!chk(t.kind[p.kind].life > 0, "kind[p.kind].life > 0"))
				return false;
			if (!chk(t.kind[p.kind].radius > 0.0f, "kind[p.kind].radius > 0"))
				return false;
		}
	}

	for (uint32_t k = 0; k < NKIND; ++k) {
		if (!chk(t.kind[k].xp >= 0 && t.kind[k].xp <= 1000000, "kind[k].xp in [0, 1000000]"))
			return false;
		if (!chk(t.kind[k].sand >= 0 && t.kind[k].sand <= 1000000, "kind[k].sand in [0, 1000000]"))
			return false;
		if (!chk(t.kind[k].gearp >= 0.0f && t.kind[k].gearp <= 1.0f, "kind[k].gearp in [0, 1]"))
			return false;
	}

	for (uint32_t e = 0; e < NENC; ++e) {
		for (uint32_t i = 0; i < t.enc[e].n; ++i) {
			const uint32_t k = t.enc[e].pt[i].kind;
			if (t.kind[k].flags & KINERT)
				continue;
			const tattack& a = t.atk[k];
			if (!chk(a.range > 0.0f, "atk[k].range > 0"))
				return false;
			if (!chk(a.aggro >= a.range, "atk[k].aggro >= atk[k].range"))
				return false;
			if (!chk(a.windup > 0.0f, "atk[k].windup > 0"))
				return false;
			if (!chk(a.strike > 0.0f, "atk[k].strike > 0"))
				return false;
			if (!chk(a.recover > 0.0f, "atk[k].recover > 0"))
				return false;
			if (!chk(a.arc >= -1.0f && a.arc <= 1.0f, "atk[k].arc in [-1, 1]"))
				return false;
			if (!chk(a.dmg >= 0, "atk[k].dmg >= 0"))
				return false;
			if (!chk(a.elem <= ELIGHT, "atk[k].elem <= ELIGHT"))
				return false;
			if (!chk(a.pspeed >= 0.0f, "atk[k].pspeed >= 0"))
				return false;
			if (a.pspeed > 0.0f) {
				if (!chk(a.pttl > 0.0f, "atk[k].pttl > 0"))
					return false;
				if (!chk(a.pradius > 0.0f, "atk[k].pradius > 0"))
					return false;
			}
			if (!chk(t.kind[k].speed >= 0.0f, "kind[k].speed >= 0"))
				return false;
		}
	}

	for (uint32_t a = 1; a < NAFF; ++a) {
		if (!chk(t.aff[a].lo <= t.aff[a].hi, "aff[a].lo <= aff[a].hi"))
			return false;
		if (!chk(t.aff[a].lo >= -32767, "aff[a].lo >= -32767"))
			return false;
		if (!chk(t.aff[a].hi <= 32767, "aff[a].hi <= 32767"))
			return false;
		if (!chk(t.aff[a].weight <= 1000000u, "aff[a].weight <= 1000000"))
			return false;
	}

	for (uint32_t i = 0; i < 3; ++i)
		if (!chk(t.rarw[i] <= 1000000u, "rarw[i] <= 1000000"))
			return false;
	if (!chk(t.rarw[0] + t.rarw[1] + t.rarw[2] > 0u, "rarw[0] + rarw[1] + rarw[2] > 0"))
		return false;

	for (uint32_t b = 0; b < 3; ++b)
		if (!chk((t.bmask[b] & ~0xFEu) == 0u, "(bmask[b] & ~0xFEu) == 0"))
			return false;

	if (!chk(t.lvlxp[1] > 0u, "lvlxp[1] > 0"))
		return false;
	for (uint32_t i = 2; i < NLEVEL; ++i)
		if (!chk(t.lvlxp[i] > t.lvlxp[i - 1], "lvlxp[i] > lvlxp[i - 1]"))
			return false;

	if (!chk(t.preach > 0.0f, "preach > 0"))
		return false;
	if (!chk(t.freach > 0.0f, "freach > 0"))
		return false;
	if (!chk(t.deadt >= 0.0f, "deadt >= 0"))
		return false;
	if (!chk(t.sanddev <= 100u, "sanddev <= 100"))
		return false;

	for (uint32_t k = 0; k < NKIND; ++k)
		if (!chk(t.kind[k].x >= 0 && t.kind[k].x <= 1000000, "kind[k].x in [0, 1000000]"))
			return false;
	if (!chk(t.racost >= 0 && t.racost <= 1000000, "racost in [0, 1000000]"))
		return false;
	if (!chk(t.rdcost >= 0 && t.rdcost <= 1000, "rdcost in [0, 1000]"))
		return false;
	if (!chk(t.rdouble >= 1u && t.rdouble <= 100000u, "rdouble in [1, 100000]"))
		return false;
	if (!chk(t.raccel >= 1u, "raccel >= 1"))
		return false;
	if (!chk(t.rstep >= 1u && t.rstep <= 8u, "rstep in [1, 8]"))
		return false;
	if (!chk(t.rdrain >= 1u, "rdrain >= 1"))
		return false;
	if (!chk(t.stlife >= 0 && t.stlife <= 1000, "stlife in [0, 1000]"))
		return false;
	if (!chk(t.stdmg >= 0 && t.stdmg <= 1000, "stdmg in [0, 1000]"))
		return false;

	uint32_t used = 0;
	for (uint32_t k = 0; k < NKIND; ++k) {
		if (!chk((t.khaz[k] >> NHKIND) == 0u, "(khaz[k] >> NHKIND) == 0"))
			return false;
		used |= t.khaz[k];
		for (uint32_t j = 0; j < NELEM; ++j)
			if (!chk(t.eres[k][j] >= -100 && t.eres[k][j] <= 100, "eres[k][j] in [-100, 100]"))
				return false;
	}

	for (uint32_t h = 0; h < NHKIND; ++h) {
		if ((used & (1u << h)) == 0u)
			continue;
		const thkind& x = t.hk[h];
		if (!chk(x.shape <= HZCONE, "hk[h].shape <= HZCONE"))
			return false;
		if (!chk(x.place <= HPTARGET, "hk[h].place <= HPTARGET"))
			return false;
		if (!chk(x.elem <= ELIGHT, "hk[h].elem <= ELIGHT"))
			return false;
		if (!chk(x.dmg >= 0 && x.dmg <= 1000000, "hk[h].dmg in [0, 1000000]"))
			return false;
		if (!chk(x.tele > 0.0f, "hk[h].tele > 0"))
			return false;
		if (!chk(x.a > 0.0f, "hk[h].a > 0"))
			return false;
		if (x.shape == HZCIRCLE) {
			if (!chk(x.b >= 0.0f, "hk[h].b >= 0"))
				return false;
		} else if (x.shape == HZLINE) {
			if (!chk(x.b > 0.0f, "hk[h].b > 0"))
				return false;
		} else {
			if (!chk(x.b >= -1.0f && x.b <= 1.0f, "hk[h].b in [-1, 1]"))
				return false;
		}
	}

	for (uint32_t n = 0; n < NNODE; ++n) {
		const tnode& d = t.node[n];
		if (!chk(d.kind <= NDNOTABLE, "node[n].kind <= NDNOTABLE"))
			return false;
		if (!chk(d.stat < NAFF, "node[n].stat < NAFF"))
			return false;
		if (!chk(d.stat2 < NAFF, "node[n].stat2 < NAFF"))
			return false;
		if (!chk(d.value >= -1000 && d.value <= 1000, "node[n].value in [-1000, 1000]"))
			return false;
		if (!chk(d.value2 >= -1000 && d.value2 <= 1000, "node[n].value2 in [-1000, 1000]"))
			return false;
		if (!chk((d.nbr >> n & 1u) == 0u, "(node[n].nbr >> n & 1u) == 0"))
			return false;
		for (uint32_t m = 0; m < NNODE; ++m)
			if (d.nbr >> m & 1u)
				if (!chk((t.node[m].nbr >> n & 1u) != 0u, "(node[m].nbr >> n & 1u) != 0"))
					return false;
		if (!chk(d.ux >= 0.0f && d.ux <= 1.0f, "node[n].ux in [0, 1]"))
			return false;
		if (!chk(d.uy >= 0.0f && d.uy <= 1.0f, "node[n].uy in [0, 1]"))
			return false;
	}

	if (!chk(t.wpenv >= 0 && t.wpenv <= 100, "wpenv in [0, 100]"))
		return false;
	if (!chk(t.wdownv >= 0 && t.wdownv <= 100, "wdownv in [0, 100]"))
		return false;
	if (!chk(t.wishx >= 0 && t.wishx <= 1000000, "wishx in [0, 1000000]"))
		return false;

	if (!chk(t.vper >= 1u, "vper >= 1"))
		return false;
	if (!chk(t.nstock <= NSTOCK, "nstock <= NSTOCK"))
		return false;
	if (!chk(t.vdev <= 100u, "vdev <= 100"))
		return false;
	for (uint32_t r = 0; r < 3; ++r) {
		if (!chk(t.vprice[r] >= 0 && t.vprice[r] <= 1000000, "vprice[r] in [0, 1000000]"))
			return false;
		if (!chk(t.vrarw[r] <= 1000000u, "vrarw[r] <= 1000000"))
			return false;
	}
	if (!chk(t.vrarw[0] + t.vrarw[1] + t.vrarw[2] > 0u, "vrarw[0] + vrarw[1] + vrarw[2] > 0"))
		return false;
	if (!chk(t.vresw <= 100u, "vresw <= 100"))
		return false;
	if (!chk(t.rescap >= 0 && t.rescap <= 100, "rescap in [0, 100]"))
		return false;
	if (!chk(t.hz >= 15u && t.hz <= 480u, "hz in [15, 480]"))
		return false;
	if (!chk(t.pasp >= -90 && t.pasp <= 500, "pasp in [-90, 500]"))
		return false;
	if (!chk(t.easp >= -90 && t.easp <= 500, "easp in [-90, 500]"))
		return false;
	if (!chk(t.projmul >= 10 && t.projmul <= 500, "projmul in [10, 500]"))
		return false;
	if (!chk(t.rcatch <= 60u, "rcatch <= 60"))
		return false;
	if (!chk(t.rmin >= 16u && t.rmin <= t.rstep * 256u, "rmin in [16, rstep * 256]"))
		return false;
	return true;
}

bool arpgsim::push_tuning(const tuning& t) noexcept {
	if (!validate(t))
		return false;
	uint32_t expected = 0u;
	if (!live_tune.pending.compare_exchange_strong(expected, 1u, std::memory_order_acq_rel, std::memory_order_acquire))
		return false;
	live_tune.next = t;
	live_tune.pending.store(2u, std::memory_order_release);
	return true;
}

bool arpgsim::init(const tuning& t, uint32_t f) noexcept {
	if (!validate(t))
		return false;
	tun = t;
	tunh = thash(t);
	flags = f;
	dt = 1.0f / static_cast<float>(tun.hz);
	live_tune.pending.store(0u, std::memory_order_relaxed);

	tun = t;
	tunh = thash(t);
	flags = f;


	live = trec{};
	evt = tevt{};
	led = ledger{};
	vw = view{};
	st = stats{};


	std::memset(hist.data(), 0, sizeof hist);
	std::memset(undo.data(), 0, sizeof undo);
	std::memset(hhash.data(), 0, sizeof hhash);

	live.world.scene = SHUB;
	live.world.enc = NOENC;

	live.pl.x = t.hubx;
	live.pl.z = t.hubz;
	live.pl.tx = t.hubx;
	live.pl.tz = t.hubz;
	live.pl.fx = 0.0f;
	live.pl.fz = 1.0f;
	live.pl.life = t.plife;
	live.pl.level = 1;

	for (uint32_t i = 0; i < NITEM; ++i)
		live.it.free[i] = static_cast<uint8_t>(i);
	live.cnt.nfree = NITEM;

	vw.gver = 1;
	vw.px = live.pl.x;
	vw.pz = live.pl.z;
	return true;
}


void arpgsim::tick(const cmd* c, uint32_t n, uint64_t) noexcept {
	unsigned m = 0;
	if constexpr (rview::core::platform::is_x86_64) {
		m = _mm_getcsr();
		if ((m & ~0x3Fu) != 0x1F80u) [[unlikely]]
			slow(st.mxcsr, 40, "a tick started with MXCSR other than 0x1F80: it is set for the tick and restored after");
		_mm_setcsr(0x1F80u);
	}

	if (live_tune.pending.load(std::memory_order_acquire) == 2u) {
		const uint32_t cur_hz = tun.hz;
		tun = live_tune.next;
		tun.hz = cur_hz;
		dt = 1.0f / static_cast<float>(tun.hz);
		tunh = thash(tun);
		live_tune.pending.store(0u, std::memory_order_release);
	}

	vw.nolerp = 0;
	vw.salive = 0;
	vw.undied = 0;
	vw.ssteps = 0;
	vw.stopedge = 0;
	vw.px = live.pl.x;
	vw.pz = live.pl.z;
	for (uint32_t e = 0; e < live.cnt.nen; ++e) {
		const uint8_t sid = live.en.sid[e];
		vw.ex[e] = live.en.x[e];
		vw.ez[e] = live.en.z[e];
		vw.sx[sid] = live.en.x[e];
		vw.sz[sid] = live.en.z[e];
		vw.salive |= (uint64_t{1} << sid);
	}
	for (uint32_t q = 0; q < live.cnt.npr; ++q) {
		vw.qx[q] = live.pr.x[q];
		vw.qz[q] = live.pr.z[q];
	}

	cmds(c, n);
	restat();

	if (led.in.held & HREWIND) {

		scrub();
		restat();
	} else {

		if (led.scrub != SCOFF) {
			led.scrub = SCOFF;
			led.hold = 0;
			led.rfrac = 0;
		}


		if (led.depth > 0 && ++led.drain >= tun.rdrain) {
			led.drain = 0;
			--led.depth;
		}

		push();

		if (live.world.wtick >= static_cast<uint64_t>(live.world.vref) * tun.vper) {
			vroll();
			++live.world.vref;
		}
		player();
		proj();

		if (live.world.scene == SINST) {
			ai();
			hazards();
			hits();
			deaths();
			spawns();
			pick();
		}

		++live.world.wtick;
	}

	led.in.pressed = 0;

	if constexpr (rview::core::platform::is_x86_64)
		_mm_setcsr(m);
}


void arpgsim::cmds(const cmd* c, uint32_t n) noexcept {
	ZoneScopedN("arpgcmd");
	for (uint32_t k = 0; k < n; ++k)
		apply(c[k]);
}


void arpgsim::apply(const cmd& c) noexcept {
	const uint32_t k = c.kind < 15u ? uint32_t{c.kind} : 15u;
	bool ok = false;

	if (led.booted == 0) {
		if (static_cast<ckind>(c.kind) == ckind::boot) {
			led.seed = c.ref;
			led.tunehash = bootget(c);
			led.cheat = static_cast<uint8_t>(c.arg & CHALLOW);
			led.booted = 1;
			if (led.tunehash != tunh) [[unlikely]] {
				led.tunebad = 1;
				SDL_Log("arpgsim: the journal's tuning differs from the loaded tuning");
			}
			ok = true;
		}
	} else {
		switch (static_cast<ckind>(c.kind)) {
			case ckind::input:
				if ((c.arg & ~HALL) == 0) {
					led.in.pressed = static_cast<uint8_t>(led.in.pressed | (c.arg & ~led.in.held));
					led.in.held = c.arg;
					led.in.mx = c.mx;
					led.in.mz = c.mz;
					led.in.ax = c.ax;
					led.in.az = c.az;
					if (c.arg & HMOVE) {
						const ext a = areaof(tun, live.world.scene);
						const float w = a.w - tun.pradius;
						const float d = a.d - tun.pradius;
						live.pl.tx = clampf(cm(c.mx), -w, w);
						live.pl.tz = clampf(cm(c.mz), -d, d);
						live.pl.moving = 1;
					}
					ok = true;
				}
				break;
			case ckind::portal:
				ok = portal(c.arg);
				break;
			case ckind::close:
				ok = close();
				break;
			case ckind::accept:
				ok = accept();
				break;
			case ckind::alloc:
				ok = alloc(c.arg);
				break;
			case ckind::wish:
				ok = wish(c.arg);
				break;
			case ckind::buy:
				ok = buy(c.arg, c.ref);
				break;
			case ckind::destroy:
				ok = destroy(c.ref);
				break;
			case ckind::equip:
				ok = equip(c.arg, c.ref);
				break;
			case ckind::unequip:
				ok = unequip(c.arg);
				break;
			case ckind::cheat:
				ok = cheat(c);
				break;
			default:
				break;
		}
	}

	if (ok)
		led.in.lastseq = c.seq;
	else [[unlikely]]
		slow(st.rejects[k], k, rejmsg[k]);
}


bool arpgsim::portal(uint8_t e) noexcept {
	if (live.pl.dstate != DALIVE)
		return false;
	if (live.world.scene == SINST) {
		transfer(SHUB);
		return true;
	}
	if (live.world.enc != NOENC) {
		transfer(SINST);
		return true;
	}
	if (e >= NENC)
		return false;

	++live.world.inst;
	linst& s = led.inst[live.world.inst % NINST];
	if (s.tag != live.world.inst) {
		s = linst{};
		s.tag = live.world.inst;
	}
	live.world.enc = e;
	live.cnt.nsp = tun.enc[e].n;
	live.cnt.nen = 0;
	for (uint32_t i = 0; i < live.cnt.nsp; ++i) {
		live.sp.state[i] = SPPEND;
		live.sp.timer[i] = tun.enc[e].pt[i].delay;
		live.sp.slot[i] = 0;
	}
	transfer(SINST);
	return true;
}


bool arpgsim::close() noexcept {
	if (live.world.scene != SHUB || live.world.enc == NOENC)
		return false;

	live.cnt.nen = 0;
	live.cnt.nsp = 0;
	nfreeall();
	live.cnt.nnote = 0;
	for (uint32_t s = 0; s < NGROUND; ++s)
		if (evt.gkind[s] != GEMPTY)
			gtake(s);
	live.world.enc = NOENC;
	return true;
}


void arpgsim::transfer(uint8_t scene) noexcept {
	live.world.scene = scene;
	live.pl.x = scene == SINST ? tun.insx : tun.hubx;
	live.pl.z = scene == SINST ? tun.insz : tun.hubz;
	live.pl.tx = live.pl.x;
	live.pl.tz = live.pl.z;
	live.pl.moving = 0;
	live.cnt.npr = 0;
	live.cnt.nhz = 0;
	vw.nolerp = 1;
	vw.px = live.pl.x;
	vw.pz = live.pl.z;
}


void arpgsim::gput(float x, float z, uint8_t kind, uint8_t rar, uint8_t base, uint32_t key) noexcept {
	const uint32_t s = live.world.ghead & (NGROUND - 1);
	ulog(s);
	if (evt.gkind[s] != GEMPTY) [[unlikely]] {
		--live.cnt.glive;
		slow(st.full[FGROUND], 16 + FGROUND, "the ground holds the newest 4096 drops: an older one was overwritten");
	}
	evt.gx[s] = x;
	evt.gz[s] = z;
	evt.gkey[s] = key;
	evt.gkind[s] = kind;
	evt.grar[s] = rar;
	evt.gbase[s] = base;
	evt.gpad[s] = 0;
	++live.world.ghead;
	++live.cnt.glive;
	++vw.gver;
}


void arpgsim::gtake(uint32_t slot) noexcept {
	if (slot >= NGROUND || evt.gkind[slot] == GEMPTY)
		return;
	ulog(slot);
	evt.gkind[slot] = GEMPTY;
	--live.cnt.glive;
	++vw.gver;
}


void arpgsim::slow(uint32_t& counter, uint32_t bit, const char* what) noexcept {
	if (counter != UINT32_MAX)
		++counter;
	const uint64_t b = 1ull << bit;
	if (!(st.logged & b)) {
		st.logged |= b;
		SDL_Log("arpgsim: %s", what);
	}
}


void arpgsim::publish(snap& out) const noexcept {
	const bool inst = live.world.scene == SINST;
	out.sand = live.world.gained - live.world.bought - led.spent;
	out.xp = live.pl.xp;
	out.kills = live.world.kills;
	out.inst = live.world.inst;
	out.nen = inst ? live.cnt.nen : 0;
	out.npr = live.cnt.npr;
	out.nhz = live.cnt.nhz;
	out.nnote = inst ? live.cnt.nnote : 0;
	out.glive = inst ? live.cnt.glive : 0;

	out.lastseq = led.in.lastseq;
	out.scene = live.world.scene;
	out.enc = live.world.enc;
	out.quests = live.world.quests;
	out.level = live.pl.level;
	out.points = live.pl.points;
	out.dstate = live.pl.dstate;
	out.nolerp = vw.nolerp;
	out.scrub = led.scrub;
	out.stop = led.stop;
	out.cheat = led.cheat;
	out.depth = led.depth;
	out.wtick = static_cast<uint32_t>(live.world.wtick);

	out.p0x = vw.px;
	out.p0z = vw.pz;
	out.p1x = live.pl.x;
	out.p1z = live.pl.z;
	out.fx = live.pl.fx;
	out.fz = live.pl.fz;
	out.tx = live.pl.tx;
	out.tz = live.pl.tz;
	out.cdp = clampf(live.pl.cdp / tun.shotcd, 0.0f, 1.0f);
	out.cdc = clampf(live.pl.cdc / tun.conecd, 0.0f, 1.0f);
	out.life = live.pl.life;
	out.maxlife = ps.maxlife;

	const linst& s = led.inst[live.world.inst % NINST];
	const bool tagged = live.world.enc != NOENC && s.tag == live.world.inst;
	for (uint32_t e = 0; e < out.nen; ++e) {
		const uint8_t sid = live.en.sid[e];
		out.esid[e] = sid;
		if (led.scrub == SCBACK) {
			if ((vw.salive >> sid) & 1ull) {
				out.ex0[e] = vw.sx[sid];
				out.ez0[e] = vw.sz[sid];
			} else {
				out.ex0[e] = live.en.x[e];
				out.ez0[e] = live.en.z[e];
			}
		} else {
			out.ex0[e] = vw.ex[e];
			out.ez0[e] = vw.ez[e];
		}
		out.ex1[e] = live.en.x[e];
		out.ez1[e] = live.en.z[e];
		out.efx[e] = live.en.fx[e];
		out.efz[e] = live.en.fz[e];
		out.elife[e] = live.en.life[e];
		out.emax[e] = tun.kind[live.en.kind[e]].life;
		out.eshield[e] = live.en.shield[e];
		out.estacks[e] = tagged ? s.stacks[sid] : uint16_t{0};
		out.ekind[e] = live.en.kind[e];
		out.estate[e] = live.en.state[e];
	}
	for (uint32_t q = 0; q < out.npr; ++q) {
		if (led.scrub == SCBACK && vw.ssteps > 0) {
			const float backDt = dt * static_cast<float>(vw.ssteps);
			out.qx0[q] = live.pr.x[q] + live.pr.vx[q] * backDt;
			out.qz0[q] = live.pr.z[q] + live.pr.vz[q] * backDt;
		} else {
			out.qx0[q] = vw.qx[q];
			out.qz0[q] = vw.qz[q];
		}
		out.qx1[q] = live.pr.x[q];
		out.qz1[q] = live.pr.z[q];
		out.qside[q] = live.pr.side[q];
		out.qelem[q] = live.pr.elem[q];
	}

	for (uint32_t h = 0; h < out.nhz; ++h) {
		out.hx[h] = live.haz.x[h];
		out.hz[h] = live.haz.z[h];
		out.hdx[h] = live.haz.dx[h];
		out.hdz[h] = live.haz.dz[h];
		out.ha[h] = live.haz.a[h];
		out.hb[h] = live.haz.b[h];
		out.hprog[h] = 1.0f - clampf(live.haz.timer[h] / tun.hk[live.haz.kind[h]].tele, 0.0f, 1.0f);
		out.hshape[h] = live.haz.shape[h];
		out.helem[h] = live.haz.elem[h];
	}

	if (out.gver != vw.gver) {
		out.ground = evt;
		out.gver = vw.gver;
	}

	out.bag = live.bag;
	out.items = live.it;
	out.build = live.bld;
	out.st = st;
	out.ps = ps;
	out.undied = vw.undied;
	out.anchor_x = vw.ax;
	out.anchor_z = vw.az;
	out.scrub_steps = vw.ssteps;
	out.stop_edge = vw.stopedge;
	std::memset(out.pad2, 0, sizeof(out.pad2));
}


uint64_t arpgsim::hash() const noexcept {
	uint64_t h = hwords(HBASIS, &live, sizeof live);
	h = hwords(h, &evt, sizeof evt);
	return hwords(h, &led, sizeof led);
}
