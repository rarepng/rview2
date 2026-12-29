#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>
#include <atomic>

namespace arpg {

	inline constexpr uint32_t HZ_STATIC = 120;
	inline constexpr float DT = 1.0f / 120.0f;
	inline constexpr uint32_t NENEMY = 64;
	inline constexpr uint32_t NPROJ = 256;
	inline constexpr uint32_t NHAZ = 32;
	inline constexpr uint32_t NSPAWN = 64;
	inline constexpr uint32_t NGROUND = 4096;
	inline constexpr uint32_t NNOTE = 64;
	inline constexpr uint32_t NITEM = 128;
	inline constexpr uint32_t NINV = 64;
	inline constexpr uint32_t NSTOCK = 32;
	inline constexpr uint32_t NNODE = 32;
	inline constexpr uint32_t NWISH = 3;
	inline constexpr uint32_t NINST = 16;
	inline constexpr uint32_t NKIND = 8;
	inline constexpr uint32_t NENC = 4;
	inline constexpr uint32_t NAFF = 8;
	inline constexpr uint32_t NLEVEL = 8;
	inline constexpr uint32_t QKILLN = 100;
	inline constexpr uint32_t NHIST = 2048;
	inline constexpr uint32_t NUNDO = 65536;
	inline constexpr uint32_t NHKIND = 4;
	inline constexpr uint32_t NELEM = 4;
	inline constexpr uint8_t NOENC = 0xFF;

	static_assert((NGROUND & (NGROUND - 1)) == 0, "the ground is a ring: a power of two");
	static_assert(NITEM == 128, "an item handle packs its slot in 7 bits");
	static_assert(NSPAWN <= 256 && NENEMY <= 256, "spawn ids and enemy slots are stored as u8");
	static_assert(NAFF <= 32, "the affix kinds a base allows are bits of a u32");
	static_assert((NHIST & (NHIST - 1)) == 0 && (NUNDO & (NUNDO - 1)) == 0, "the history and the undo log are rings: powers of two");
	static_assert(NGROUND <= 65536, "an undo entry keeps its ground slot in 16 bits");
	static_assert(NHKIND <= 32, "the hazard kinds a kind draws from are bits of a u32");


	enum struct ckind : uint8_t { none = 0, boot, input, portal, close, accept, alloc, unalloc, wish, buy, destroy, equip, unequip, cheat, count };


	inline constexpr uint8_t HMOVE = 1;
	inline constexpr uint8_t HPRIMARY = 2;
	inline constexpr uint8_t HCONE = 4;
	inline constexpr uint8_t HREWIND = 8;
	inline constexpr uint8_t HPICKUP = 16;
	inline constexpr uint8_t HALL = 31;

	inline constexpr uint8_t SHUB = 0, SINST = 1;
	inline constexpr uint8_t ESIDLE = 0, ESCHASE = 1, ESWIND = 2, ESSTRIKE = 3, ESRECOVER = 4, ESDYING = 255;
	inline constexpr uint8_t DALIVE = 0, DHELD = 1, DGONE = 2;
	inline constexpr uint8_t SPPEND = 0, SPALIVE = 1, SPDEAD = 2;
	inline constexpr uint8_t GEMPTY = 0, GSAND = 1, GGEAR = 2;
	inline constexpr uint8_t QKILLS = 1, QDOG = 2;
	inline constexpr uint8_t RNORMAL = 0, RMAGIC = 1, RRARE = 2;
	inline constexpr uint8_t BWEAPON = 0, BCHEST = 1, BRING = 2;
	inline constexpr uint8_t ANONE = 0, ALIFE = 1, ADMG = 2, ASPEED = 3, AFIRE = 4, ACOLD = 5, ALIGHT = 6;
	inline constexpr uint8_t EPHYS = 0, EFIRE = 1, ECOLD = 2, ELIGHT = 3;
	inline constexpr uint8_t HZCIRCLE = 0, HZLINE = 1, HZCONE = 2;
	inline constexpr uint32_t HPBOSS = 0, HPTARGET = 1;
	inline constexpr uint8_t INOTE = 0x80;
	inline constexpr uint8_t IELEM = 0x03;
	inline constexpr uint32_t NDMINOR = 0, NDNOTABLE = 1;
	inline constexpr uint32_t ARES = 1u << AFIRE | 1u << ACOLD | 1u << ALIGHT;
	inline constexpr uint8_t SCOFF = 0, SCBACK = 1, SCHELD = 2;
	inline constexpr uint8_t RSNONE = 0, RSEND = 1, RSSAND = 2, RSSLOT = 3, RSGROUND = 4;
	inline constexpr uint32_t KINERT = 1, KELITE = 2, KBOSS = 4;
	inline constexpr uint32_t FENEMY = 0, FPROJ = 1, FHAZ = 2, FGROUND = 3, FITEM = 4, FINV = 5, FNOTE = 6, FINST = 7;
	inline constexpr uint32_t IVRESTORE = 0, IVSAND = 1;
	inline constexpr uint32_t FCHECK = 1;


	struct cmd {
		uint8_t kind = 0;
		uint8_t arg = 0;
		uint16_t seq = 0;
		int16_t mx = 0;
		int16_t mz = 0;
		int16_t ax = 0;
		int16_t az = 0;
		uint32_t ref = 0;
	};

	static_assert(sizeof(cmd) == 16 && offsetof(cmd, mx) == 4 && offsetof(cmd, ref) == 12,
				  "command 0 of a journal is boot at byte 48: byte 52 is the tuning hash's low byte, byte 63 the seed's top byte");

	enum struct cheatop : uint8_t { sand, xp, points, life, mode, item, clearinv, killall, quests, restock, respec, count };

	inline constexpr uint8_t CHALLOW = 1, CHGOD = 2, CHONEHIT = 4;
	inline constexpr uint8_t CHEQ = 64, CHNEW = 127;
	inline constexpr int64_t CHSANDMAX = 1'000'000'000'000;

	struct chitem {
		uint8_t to = CHNEW;
		uint8_t base = BWEAPON;
		uint8_t rar = RRARE;
		uint8_t elem = EPHYS;
		uint8_t note = 0;
		uint8_t naff = 0;
		std::array<uint8_t, 4> akind{};
		std::array<int16_t, 4> aval{};

		friend constexpr bool operator==(const chitem&, const chitem&) = default;
	};

	inline constexpr cmd chcmd(cheatop op, uint32_t ref = 0) noexcept {
		cmd c{};
		c.kind = std::to_underlying(ckind::cheat);
		c.arg = std::to_underlying(op);
		c.ref = ref;
		return c;
	}

	inline constexpr cmd chput(const chitem& i) noexcept {
		uint32_t r = (i.to & 127u) | (i.base & 3u) << 7 | (i.rar & 3u) << 9 | (i.elem & 3u) << 11 | (i.note & 1u) << 13 | (i.naff & 7u) << 14;
		for (uint32_t j = 0; j < 4; ++j)
			r |= (i.akind[j] & 7u) << (17 + 3 * j);
		cmd c = chcmd(cheatop::item, r);
		c.mx = i.aval[0];
		c.mz = i.aval[1];
		c.ax = i.aval[2];
		c.az = i.aval[3];
		return c;
	}

	inline constexpr chitem chget(const cmd& c) noexcept {
		const uint32_t r = c.ref;
		chitem i{};
		i.to = static_cast<uint8_t>(r & 127u);
		i.base = static_cast<uint8_t>(r >> 7 & 3u);
		i.rar = static_cast<uint8_t>(r >> 9 & 3u);
		i.elem = static_cast<uint8_t>(r >> 11 & 3u);
		i.note = static_cast<uint8_t>(r >> 13 & 1u);
		i.naff = static_cast<uint8_t>(r >> 14 & 7u);
		for (uint32_t j = 0; j < 4; ++j)
			i.akind[j] = static_cast<uint8_t>(r >> (17 + 3 * j) & 7u);
		i.aval = {c.mx, c.mz, c.ax, c.az};
		return i;
	}

	static_assert(NINV <= CHEQ && CHEQ + 4 <= CHNEW && NAFF <= 8, "chitem: a 7-bit target and 3-bit affix kinds");
	static_assert(
		[] {
			chitem i{};
			i.to = static_cast<uint8_t>(CHEQ + 3);
			i.base = BRING;
			i.rar = RMAGIC;
			i.elem = ELIGHT;
			i.note = 1;
			i.naff = 4;
			i.akind = {ALIFE, 7, ASPEED, ALIGHT};
			i.aval = {-32768, 32767, -1, 12};
			return chget(chput(i)) == i;
		}(),
		"a chitem comes back from its command unchanged");

	struct tkind {
		int32_t life;
		float radius;
		float speed;
		int32_t xp;
		int32_t sand;
		float gearp;
		uint32_t flags;
		int32_t x;
	};

	struct tpoint {
		uint32_t kind;
		float x, z;
		float delay;
		float respawn;
	};

	struct tenc {
		uint32_t n;
		std::array<tpoint, NSPAWN> pt;
	};

	struct tattack {
		float aggro;
		float range;
		float windup;
		float strike;
		float recover;
		float arc;
		float pspeed;
		float pttl;
		float pradius;
		int32_t dmg;
		uint32_t elem;
		uint32_t pad;
	};

	struct taffix {
		uint32_t weight;
		int32_t lo, hi;
	};

	struct thkind {
		uint32_t shape;
		uint32_t place;
		uint32_t elem;
		int32_t dmg;
		float tele;
		float a;
		float b;
		uint32_t pad;
	};

	struct tnode {
		uint32_t kind;
		uint32_t stat;
		int32_t value;
		uint32_t stat2;
		int32_t value2;
		uint32_t nbr;
		float ux, uy;
	};

	struct tuning {
		float hubw, hubd, hubx, hubz;
		float insw, insd, insx, insz;
		int32_t plife;
		float pspeed, pradius, parrive;
		float shotcd, shotspeed, shotttl, shotradius;
		int32_t shotdmg;
		uint32_t shotn;
		float spreadc, spreads;
		float conecd, conerange, conecos;
		int32_t conedmg;
		std::array<tkind, NKIND> kind;
		std::array<tenc, NENC> enc;
		std::array<tattack, NKIND> atk;
		std::array<taffix, NAFF> aff;
		std::array<uint32_t, 3> rarw;
		std::array<uint32_t, 3> bmask;
		std::array<uint32_t, NLEVEL> lvlxp;
		float preach;
		float freach;
		float deadt;
		uint32_t sanddev;
		int32_t racost;
		int32_t rdcost;
		uint32_t rdouble;
		uint32_t raccel;
		uint32_t rstep;
		uint32_t rdrain;
		int32_t stlife;
		int32_t stdmg;
		std::array<thkind, NHKIND> hk;
		std::array<std::array<int32_t, NELEM>, NKIND> eres;
		std::array<uint32_t, NKIND> khaz;
		std::array<tnode, NNODE> node;
		int32_t wpenv;
		int32_t wdownv;
		int32_t wishx;
		uint32_t vper;
		uint32_t nstock;
		uint32_t vdev;
		std::array<int32_t, 3> vprice;
		std::array<uint32_t, 3> vrarw;
		uint32_t vresw;
		int32_t rescap;
		uint32_t hz;
		int32_t pasp;
		int32_t easp;
		int32_t projmul;
		uint32_t rcatch;
		uint32_t rmin;
	};
	static_assert(sizeof(tkind) == 32 && sizeof(tpoint) == 20 && sizeof(tenc) == 1284, "tuning rows: 4-byte fields only");
	static_assert(sizeof(tattack) == 48 && sizeof(taffix) == 12 && sizeof(thkind) == 32 && sizeof(tnode) == 32, "tuning rows: 4-byte fields only");
	static_assert(sizeof(tuning) == 7464 && sizeof(tuning) % 8 == 0, "tuning: 4-byte fields only, hashed in 8-byte words");
	// clang-format off
#define ARPG_TSCALAR(F, I, U) F(hubw) F(hubd) F(hubx) F(hubz) F(insw) F(insd) F(insx) F(insz) I(plife) F(pspeed) F(pradius) F(parrive) F(shotcd)	\
	F(shotspeed) F(shotttl) F(shotradius) I(shotdmg) U(shotn) F(spreadc) F(spreads) F(conecd) F(conerange) F(conecos) I(conedmg) F(preach)			\
	F(freach) F(deadt) U(sanddev) I(racost) I(rdcost) U(rdouble) U(raccel) U(rstep) U(rdrain) I(stlife) I(stdmg) I(wpenv) I(wdownv) I(wishx)		\
	U(vper) U(nstock) U(vdev) U(vresw) I(rescap) U(hz) I(pasp) I(easp) I(projmul) U(rcatch) U(rmin)
#define ARPG_TKIND(F, I, U) I(life) F(radius) F(speed) I(xp) I(sand) F(gearp) U(flags) I(x)
#define ARPG_TPOINT(F, I, U) U(kind) F(x) F(z) F(delay) F(respawn)
#define ARPG_TATTACK(F, I, U) F(aggro) F(range) F(windup) F(strike) F(recover) F(arc) F(pspeed) F(pttl) F(pradius) I(dmg) U(elem)
#define ARPG_TAFFIX(F, I, U) U(weight) I(lo) I(hi)
#define ARPG_THKIND(F, I, U) U(shape) U(place) U(elem) I(dmg) F(tele) F(a) F(b)
#define ARPG_TNODE(F, I, U) U(kind) U(stat) I(value) U(stat2) I(value2) U(nbr) F(ux) F(uy)
	// clang-format on


#define ARPG_TCF(n) static_assert(std::is_same_v<decltype(ARPG_TCS::n), float>, #n ": a float field");
#define ARPG_TCI(n) static_assert(std::is_same_v<decltype(ARPG_TCS::n), int32_t>, #n ": an int32_t field");
#define ARPG_TCU(n) static_assert(std::is_same_v<decltype(ARPG_TCS::n), uint32_t>, #n ": a uint32_t field");
#define ARPG_TCN(n) +4u
#define ARPG_TCS tuning
	ARPG_TSCALAR(ARPG_TCF, ARPG_TCI, ARPG_TCU)
#undef ARPG_TCS
#define ARPG_TCS tkind
	ARPG_TKIND(ARPG_TCF, ARPG_TCI, ARPG_TCU)
#undef ARPG_TCS
#define ARPG_TCS tpoint
	ARPG_TPOINT(ARPG_TCF, ARPG_TCI, ARPG_TCU)
#undef ARPG_TCS
#define ARPG_TCS tattack
	ARPG_TATTACK(ARPG_TCF, ARPG_TCI, ARPG_TCU)
#undef ARPG_TCS
#define ARPG_TCS taffix
	ARPG_TAFFIX(ARPG_TCF, ARPG_TCI, ARPG_TCU)
#undef ARPG_TCS
#define ARPG_TCS thkind
	ARPG_THKIND(ARPG_TCF, ARPG_TCI, ARPG_TCU)
#undef ARPG_TCS
#define ARPG_TCS tnode
	ARPG_TNODE(ARPG_TCF, ARPG_TCI, ARPG_TCU)
#undef ARPG_TCS
	static_assert(0u ARPG_TKIND(ARPG_TCN, ARPG_TCN, ARPG_TCN) == sizeof(tkind) && 0u ARPG_TPOINT(ARPG_TCN, ARPG_TCN, ARPG_TCN) == sizeof(tpoint) &&
					  0u ARPG_TNODE(ARPG_TCN, ARPG_TCN, ARPG_TCN) == sizeof(tnode),
				  "ARPG_TKIND, ARPG_TPOINT and ARPG_TNODE name every field");
	static_assert(0u ARPG_TATTACK(ARPG_TCN, ARPG_TCN, ARPG_TCN) == sizeof(tattack) - 4 &&
					  0u ARPG_TAFFIX(ARPG_TCN, ARPG_TCN, ARPG_TCN) == sizeof(taffix) &&
					  0u ARPG_THKIND(ARPG_TCN, ARPG_TCN, ARPG_TCN) == sizeof(thkind) - 4,
				  "ARPG_TATTACK, ARPG_TAFFIX and ARPG_THKIND name every field but a pad");
	static_assert(0u ARPG_TSCALAR(ARPG_TCN, ARPG_TCN, ARPG_TCN) + sizeof(tuning::kind) + sizeof(tuning::enc) + sizeof(tuning::atk) +
						  sizeof(tuning::aff) + sizeof(tuning::rarw) + sizeof(tuning::bmask) + sizeof(tuning::lvlxp) + sizeof(tuning::hk) +
						  sizeof(tuning::eres) + sizeof(tuning::khaz) + sizeof(tuning::node) + sizeof(tuning::vprice) + sizeof(tuning::vrarw) ==
					  sizeof(tuning),
				  "ARPG_TSCALAR names every field outside the tables");
#undef ARPG_TCF
#undef ARPG_TCI
#undef ARPG_TCU
#undef ARPG_TCN


	struct tworld {
		uint64_t wtick;
		int64_t gained;
		int64_t bought;
		int64_t xsum;
		int64_t spentat;
		uint32_t inst;
		uint32_t kills;
		uint32_t vref;
		uint32_t ghead;
		uint8_t scene;
		uint8_t enc;
		uint8_t quests;
		uint8_t pad;
		uint32_t uhead;
	};

	struct tenemy {
		std::array<uint64_t, NENEMY> rng;
		std::array<float, NENEMY> x, z;
		std::array<float, NENEMY> fx, fz;
		std::array<float, NENEMY> tx, tz;
		std::array<float, NENEMY> timer;
		std::array<int32_t, NENEMY> life, shield;
		std::array<uint8_t, NENEMY> sid;
		std::array<uint8_t, NENEMY> kind;
		std::array<uint8_t, NENEMY> state;
		std::array<uint8_t, NENEMY> atk;
	};

	struct tplayer {
		float x, z;
		float fx, fz;
		float tx, tz;
		float cdp, cdc;
		float deadt;
		int32_t life;
		uint32_t xp;
		uint8_t level;
		uint8_t points;
		uint8_t moving;
		uint8_t dstate;
	};

	struct tcount {
		uint32_t nen;
		uint32_t npr;
		uint32_t nhz;
		uint32_t nsp;
		uint32_t nnote;
		uint32_t nfree;
		uint32_t glive;
		uint32_t pad;
	};

	struct tbuild {
		uint32_t tree;
		std::array<uint8_t, NNODE> order;
		uint8_t norder;
		uint8_t wishes;
		std::array<uint8_t, NWISH> wdown;
		std::array<uint8_t, NWISH> wpen;
		uint8_t pad[4];
	};

	struct tproj {
		std::array<float, NPROJ> x, z;
		std::array<float, NPROJ> vx, vz;
		std::array<float, NPROJ> ttl;
		std::array<int32_t, NPROJ> dmg;
		std::array<uint8_t, NPROJ> elem;
		std::array<uint8_t, NPROJ> side;
		std::array<uint8_t, NPROJ> kind;
		std::array<uint8_t, NPROJ> pad;
	};

	struct thaz {
		std::array<float, NHAZ> x, z;
		std::array<float, NHAZ> dx, dz;
		std::array<float, NHAZ> a, b;
		std::array<float, NHAZ> timer;
		std::array<int32_t, NHAZ> dmg;
		std::array<uint8_t, NHAZ> shape, elem, kind, pad;
	};

	struct tspawn {
		std::array<float, NSPAWN> timer;
		std::array<uint8_t, NSPAWN> state;
		std::array<uint8_t, NSPAWN> slot;
	};

	struct titem {
		std::array<uint32_t, NITEM> gen;
		std::array<int16_t, NITEM * 4> aval;
		std::array<uint8_t, NITEM * 4> akind;
		std::array<uint8_t, NITEM> base, naff, rar, flags;
		std::array<uint8_t, NITEM> free;
	};

	struct tbag {
		std::array<uint32_t, NINV> inv;
		std::array<uint32_t, 4> eq;
		std::array<uint32_t, NSTOCK> stock;
		std::array<int32_t, NSTOCK> price;
		std::array<float, NNOTE> nx, nz;
		std::array<uint32_t, NNOTE> nitem;
	};

	struct trec {
		tworld world;
		tenemy en;
		tplayer pl;
		tcount cnt;
		tbuild bld;
		tproj pr;
		thaz haz;
		tspawn sp;
		titem it;
		tbag bag;
	};

	static_assert(sizeof(tworld) == 64 && sizeof(tenemy) == 3072 && sizeof(tplayer) == 48 && sizeof(tcount) == 32, "trec parts");
	static_assert(sizeof(tbuild) == 48 && sizeof(tproj) == 7168 && sizeof(thaz) == 1152 && sizeof(tspawn) == 384, "trec parts");
	static_assert(sizeof(titem) == 2688 && sizeof(tbag) == 1296, "trec parts");
	static_assert(sizeof(trec) == 15952, "a history record: padding-free, hashed and copied as raw bytes");


	struct tevt {
		std::array<float, NGROUND> gx, gz;
		std::array<uint32_t, NGROUND> gkey;
		std::array<uint8_t, NGROUND> gkind;
		std::array<uint8_t, NGROUND> grar;
		std::array<uint8_t, NGROUND> gbase;
		std::array<uint8_t, NGROUND> gpad;
	};

	static_assert(sizeof(tevt) == 65536, "the ground: padding-free, hashed as raw bytes");


	struct tundo {
		uint32_t t;
		float gx, gz;
		uint32_t gkey;
		uint16_t slot;
		uint8_t gkind, grar, gbase, gpad;
		uint16_t pad;
	};

	static_assert(sizeof(tundo) == 24, "an undo entry");


	struct linput {
		int16_t mx, mz;
		int16_t ax, az;
		uint16_t lastseq;
		uint8_t held;
		uint8_t pressed;
		uint8_t pad[4];
	};

	struct linst {
		uint32_t tag;
		uint32_t pad;
		std::array<uint16_t, NSPAWN> stacks;
		std::array<uint16_t, NSPAWN> deaths;
	};

	struct ledger {
		uint64_t tunehash;
		int64_t spent;
		uint64_t hchain;
		uint32_t seed;
		uint32_t gencount;
		uint32_t vrolls;
		std::array<uint32_t, NWISH> wtake;
		uint32_t head;
		uint32_t count;
		uint32_t depth;
		uint32_t hold;
		uint32_t drain;
		uint32_t ulow;
		uint32_t rfrac;
		uint32_t rewinds, crossings, pdeaths;
		uint8_t booted;
		uint8_t tunebad;
		uint8_t scrub;
		uint8_t stop;
		uint8_t cheat;
		uint8_t pad[3];
		linput in;
		std::array<linst, NINST> inst;
	};

	static_assert(sizeof(linput) == 16 && sizeof(linst) == 264, "ledger parts");
	static_assert(sizeof(ledger) == 4336, "the ledger: padding-free, hashed as raw bytes");


	struct view {
		float px, pz;
		std::array<float, NENEMY> ex, ez;
		std::array<float, NPROJ> qx, qz;
		uint32_t gver;
		uint8_t nolerp;
		uint8_t pad[3];
		std::array<float, NSPAWN> sx, sz;
		uint64_t salive;
		uint64_t undied;
		float ax, az;
		uint8_t ssteps;
		uint8_t stopedge;
		uint8_t vpad[6];
	};
	static_assert(sizeof(view) == 3120, "view");


	struct stats {
		std::array<uint32_t, 16> rejects;
		std::array<uint32_t, 8> full;
		std::array<uint32_t, 16> inv;
		uint32_t mxcsr;
		uint32_t pad;
		uint64_t logged;
	};

	static_assert(sizeof(stats) == 176, "stats");



	struct tstat {
		int32_t maxlife;
		int32_t dmg;
		int32_t asp;
		uint32_t welem;
		std::array<int32_t, NELEM> res;
		std::array<int32_t, NELEM> pen;
	};

	static_assert(sizeof(tstat) == 48, "tstat");


	struct snap {
		int64_t sand;
		uint32_t xp, kills, inst;
		uint32_t gver;
		uint32_t nen, npr, nhz, nnote, glive;
		uint16_t lastseq;
		uint8_t scene, enc, quests, level, points, nolerp, dstate, scrub, stop;
		uint8_t cheat;
		uint32_t depth;
		uint32_t wtick;

		float p0x, p0z, p1x, p1z;
		float fx, fz, tx, tz;
		float cdp, cdc;
		int32_t life, maxlife;

		std::array<float, NENEMY> ex0, ez0, ex1, ez1, efx, efz;
		std::array<int32_t, NENEMY> elife, emax, eshield;
		std::array<uint16_t, NENEMY> estacks;
		std::array<uint8_t, NENEMY> ekind, estate;

		std::array<float, NPROJ> qx0, qz0, qx1, qz1;
		std::array<uint8_t, NPROJ> qside, qelem;

		std::array<float, NHAZ> hx, hz, hdx, hdz, ha, hb, hprog;
		std::array<uint8_t, NHAZ> hshape, helem;

		tevt ground;
		tbag bag;
		titem items;
		tbuild build;
		stats st;
		tstat ps;
		std::array<uint8_t, NENEMY> esid;
		uint64_t undied;
		float anchor_x, anchor_z;
		uint8_t scrub_steps;
		uint8_t stop_edge;
		uint8_t pad2[6];
	};
	static_assert(sizeof(snap) == 78120, "snap");

	inline constexpr uint64_t HBASIS = 14695981039346656037ull;
	inline constexpr uint64_t HMUL = 0x9E3779B97F4A7C15ull;




	inline uint64_t hwords(uint64_t h, const void* p, size_t n) noexcept {
		const auto* b = static_cast<const unsigned char*>(p);

		for (size_t i = 0; i < n; i += 8) {
			uint64_t w;
			std::memcpy(&w, b + i, 8);
			h ^= w;
			h *= HMUL;
			h ^= h >> 32;
		}

		return h;
	}

	inline constexpr uint64_t splitmix64(uint64_t x) noexcept {
		x += 0x9E3779B97F4A7C15ull;
		x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
		x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
		return x ^ (x >> 31);
	}


	inline constexpr uint64_t eseed(uint32_t seed, uint32_t inst, uint32_t sid) noexcept {
		return splitmix64(uint64_t{seed} ^ uint64_t{inst} * 0x9E3779B97F4A7C15ull ^ uint64_t{sid} * 0xD1B54A32D192ED03ull) | 1u;
	}

	inline uint64_t xorshift64(uint64_t& s) noexcept {
		s ^= s << 13;
		s ^= s >> 7;
		s ^= s << 17;
		return s;
	}


	inline float u01(uint64_t& s) noexcept {
		return static_cast<float>(xorshift64(s) >> 40) * 0x1.0p-24f;
	}



	inline constexpr uint64_t lseed(uint32_t seed, uint32_t inst, uint32_t sid, uint32_t n) noexcept {
		return splitmix64(eseed(seed, inst, sid) ^ uint64_t{n} * 0xA24BAED4963EE407ull) | 1u;
	}


	inline constexpr uint64_t iseed(uint32_t key) noexcept {
		return splitmix64(uint64_t{key} ^ 0x5851F42D4C957F2Dull) | 1u;
	}



	inline constexpr uint64_t wseed(uint32_t seed, uint32_t w, uint32_t n) noexcept {
		return splitmix64(uint64_t{seed} ^ uint64_t{w + 1} * 0x9E3779B97F4A7C15ull ^ uint64_t{n} * 0xD1B54A32D192ED03ull ^ 0x3C6EF372FE94F82Aull) |
			   1u;
	}


	inline constexpr uint64_t vseed(uint32_t seed, uint32_t n) noexcept {
		return splitmix64(uint64_t{seed} ^ uint64_t{n} * 0xC2B2AE3D27D4EB4Full ^ 0xA54FF53A5F1D36F1ull) | 1u;
	}



	inline int64_t dcost(const tuning& t, uint32_t depth) noexcept {
		const uint32_t q = depth / t.rdouble;
		const uint32_t r = depth % t.rdouble;

		if (q > 30)
			return int64_t{1} << 60;

		const int64_t b = static_cast<int64_t>(t.rdcost) << q;
		return b + b * r / t.rdouble;
	}



	inline int32_t smore(int32_t v, uint32_t stacks, int32_t pct) noexcept {
		const int64_t r = static_cast<int64_t>(v) * (100 + static_cast<int64_t>(stacks) * pct) / 100;
		return r > INT32_MAX ? INT32_MAX : static_cast<int32_t>(r);
	}


	inline int32_t sless(int32_t v, uint32_t stacks, int32_t pct) noexcept {
		return static_cast<int32_t>(static_cast<int64_t>(v) * 100 / (100 + static_cast<int64_t>(stacks) * pct));
	}



	inline int32_t resist(int32_t v, int32_t res) noexcept {
		const int64_t r = static_cast<int64_t>(v) * (100 - static_cast<int64_t>(res)) / 100;
		return r < 0 ? 0 : (r > INT32_MAX ? INT32_MAX : static_cast<int32_t>(r));
	}



	inline int32_t rpen(int32_t res, int32_t pen) noexcept {
		return res > 0 ? (res > pen ? res - pen : 0) : res;
	}


	inline constexpr uint8_t eqbase(uint32_t g) noexcept {
		return g == 3 ? BRING : static_cast<uint8_t>(g);
	}


	inline constexpr uint32_t hpack(uint32_t gen, uint32_t slot) noexcept {
		return gen << 7 | slot;
	}

	inline constexpr uint32_t hslot(uint32_t h) noexcept {
		return h & 127u;
	}

	inline constexpr uint32_t hgen(uint32_t h) noexcept {
		return h >> 7;
	}


	inline float cm(int16_t q) noexcept {
		return static_cast<float>(q) * 0.01f;
	}

	inline float clampf(float v, float lo, float hi) noexcept {
		return v < lo ? lo : (v > hi ? hi : v);
	}

	struct ext {
		float w, d;
	};


	inline ext areaof(const tuning& t, uint8_t scene) noexcept {
		return scene == SINST ? ext{t.insw, t.insd} : ext{t.hubw, t.hubd};
	}


	inline int16_t tocm(float m) noexcept {
		const float c = m * 100.0f;

		if (c != c)
			return 0;

		const float k = c > 32767.0f ? 32767.0f : (c < -32767.0f ? -32767.0f : c);
		return static_cast<int16_t>(k >= 0.0f ? k + 0.5f : k - 0.5f);
	}


	inline void bootput(cmd& c, uint64_t h) noexcept {
		c.mx = static_cast<int16_t>(static_cast<uint16_t>(h));
		c.mz = static_cast<int16_t>(static_cast<uint16_t>(h >> 16));
		c.ax = static_cast<int16_t>(static_cast<uint16_t>(h >> 32));
		c.az = static_cast<int16_t>(static_cast<uint16_t>(h >> 48));
	}

	inline uint64_t bootget(const cmd& c) noexcept {
		return uint64_t{static_cast<uint16_t>(c.mx)} | uint64_t{static_cast<uint16_t>(c.mz)} << 16 | uint64_t{static_cast<uint16_t>(c.ax)} << 32 |
			   uint64_t{static_cast<uint16_t>(c.az)} << 48;
	}

	void tdefault(tuning& t) noexcept;
	uint64_t thash(const tuning& t) noexcept;


	bool tload(const char* path, tuning& t) noexcept;
	bool tsave(const char* path, const tuning& t) noexcept;

}


struct arpgsim {
	static constexpr uint32_t hz = arpg::HZ_STATIC;
	using cmd = arpg::cmd;
	using snap = arpg::snap;
	struct LiveTuneBox {
		std::atomic<uint32_t> pending{0}; // 0 = idle, 1 = main writing, 2 = ready for sim
		arpg::tuning next{};
	};
	static bool validate(const arpg::tuning& t) noexcept;
	bool push_tuning(const arpg::tuning& t) noexcept;
	bool init(const arpg::tuning& t, uint32_t f) noexcept;

	void tick(const cmd* c, uint32_t n, uint64_t) noexcept;

	void publish(snap& out) const noexcept;

	uint64_t hash() const noexcept;


	void cmds(const cmd* c, uint32_t n) noexcept;
	void scrub() noexcept;
	void player() noexcept;
	void proj() noexcept;
	void ai() noexcept;
	void hazards() noexcept;
	void hits() noexcept;
	void deaths() noexcept;
	void spawns() noexcept;
	void pick() noexcept;


	void apply(const cmd& c) noexcept;
	bool portal(uint8_t e) noexcept;
	bool close() noexcept;
	void transfer(uint8_t scene) noexcept;
	void gput(float x, float z, uint8_t kind, uint8_t rar, uint8_t base, uint32_t key) noexcept;
	void gtake(uint32_t slot) noexcept;
	void slow(uint32_t& counter, uint32_t bit, const char* what) noexcept;


	void fire() noexcept;
	void cone() noexcept;
	void hurt(uint32_t e, int32_t dmg, uint8_t elem) noexcept;
	void pdel(uint32_t p) noexcept;
	void edel(uint32_t e) noexcept;
	void spawn(uint32_t i) noexcept;


	void strike(uint32_t e) noexcept;
	void phurt(int32_t dmg, uint8_t elem) noexcept;
	bool accept() noexcept;


	void loot(uint32_t e) noexcept;

	uint32_t mkitem(uint32_t key, uint8_t rar, uint8_t base, uint32_t mask = 0xFFFFFFFFu) noexcept;


	void push() noexcept;
	bool back(const arpg::trec& r, uint32_t h) noexcept;
	void ulog(uint32_t s) noexcept;


	void bwind(uint32_t e) noexcept;
	void hput(uint32_t e, uint32_t k) noexcept;
	void hdel(uint32_t h) noexcept;
	void bossloot(uint32_t e) noexcept;
	void nput(float x, float z, uint32_t h) noexcept;
	bool npick() noexcept;
	void nfreeall() noexcept;
	void ifree(uint32_t h) noexcept;


	void restat() noexcept;
	bool alloc(uint8_t n) noexcept;
	bool wish(uint8_t w) noexcept;
	bool buy(uint8_t k, uint32_t h) noexcept;
	bool destroy(uint32_t h) noexcept;
	bool equip(uint8_t g, uint32_t h) noexcept;
	bool unequip(uint8_t g) noexcept;
	void vroll() noexcept;
	[[gnu::cold]] bool cheat(const cmd& c) noexcept;

	arpg::tuning tun{};
	uint64_t tunh = 0;
	uint32_t flags = 0;
	float dt = arpg::DT;
	arpg::trec live{};
	arpg::tevt evt{};
	arpg::ledger led{};
	arpg::view vw{};
	arpg::stats st{};
	arpg::tstat ps{};
	std::array<arpg::trec, arpg::NHIST> hist{};
	std::array<arpg::tundo, arpg::NUNDO> undo{};
	std::array<uint64_t, arpg::NHIST> hhash{};
	LiveTuneBox live_tune{};
};
