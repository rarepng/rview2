#pragma once
#include <client/race/track.hpp>
#include <sim/rewind.hpp>
#include <box3d/box3d.h>
#include <glm/vec3.hpp>
#include <array>
#include <cstdint>
#include <inplace_vector>
#include <vector>

namespace race {

	inline constexpr uint32_t HZ = 120;
	inline constexpr float DT = 1.0f / 120.0f;
	inline constexpr int SUBSTEPS = 4;

	inline constexpr float MASS = 1400.0f;
	inline constexpr float IPITCH = 2400.0f;
	inline constexpr float IYAW = 2600.0f;
	inline constexpr float IROLL = 1200.0f;
	inline constexpr float RW = 0.34f;
	inline constexpr float REST = 0.40f;
	inline constexpr float AY = 0.355f;
	inline constexpr float AX = 0.80f;
	inline constexpr float AZF = 1.35f;
	inline constexpr float AZR = -1.30f;
	inline constexpr float WB = AZF - AZR;
	inline constexpr float RGRIP = 1.1f;
	inline constexpr float CDRAG = 0.002f;

	inline constexpr float WFRIC = 0.1f; // cant get this to feel quite right idk
	inline constexpr float HARD = 40.0f;
	inline constexpr float GOUT = 0.15f;
	inline constexpr float GDEEP = 0.2f;
	inline constexpr float GTOL = 0.02f;

	inline constexpr uint32_t NHIST = 1u << 17;
	inline constexpr uint32_t RPEN = 240u;
	inline constexpr rwramp RAMP{4, 256, 40, 8};

	enum struct ckind : uint8_t { none = 0, boot, input, restart, tune, count };

	inline constexpr uint8_t HHAND = 1;
	inline constexpr uint8_t HREWIND = 2;
	inline constexpr uint8_t HNITRO = 4;
	inline constexpr uint8_t HALL = 7;

	inline constexpr uint8_t GREADY = 0;
	inline constexpr uint8_t GRUN = 1;
	inline constexpr uint8_t GDONE = 2;
	inline constexpr float FRAD = 6.0f;
	inline constexpr float NFULL = 2400.0f;
	inline constexpr float NFILL = 240.0f;

	struct cmd {
		uint8_t kind = 0;
		uint8_t arg = 0;
		uint16_t seq = 0;
		int8_t steer = 0;
		int8_t gas = 0;
		int8_t pitch = 0;
		int8_t roll = 0;
		uint64_t ref = 0;
	};

	struct tuning {
		float grav = 20.0f;
		float vtop = 67.0f;
		float vfall = 163.0f;
		float accel = 14.0f;
		float brake = 26.0f;
		float coast = 2.0f;
		float vrev = 15.0f;
		float grip = 1.6f;
		float ghand = 0.35f;
		float latk = 0.35f;
		float steerg = 45.0f;
		float smax = 0.6f;
		float srate = 5.0f;
		float sback = 8.0f;
		float shz = 2.2f;
		float sdamp = 0.6f;
		float bump = 5.0f;
		float roll = 0.8f;
		float down = 0.0015f;
		float gdamp = 0.5f;
		float adamp = 1.2f;
		float apitch = 6.0f;
		float ayaw = 6.0f;
		float aroll = 6.0f;
		float nacc = 2.0f;
		float ntop = 1.2f;
	};

	struct tfield {
		const char* name;
		float tuning::*m;
		float lo, hi;
	};

	inline constexpr std::array<tfield, 26> TF{{
		{"grav", &tuning::grav, 5.0f, 40.0f},
		{"vtop", &tuning::vtop, 30.0f, 120.0f},
		{"vfall", &tuning::vfall, 50.0f, 200.0f},
		{"accel", &tuning::accel, 4.0f, 40.0f},
		{"brake", &tuning::brake, 5.0f, 60.0f},
		{"coast", &tuning::coast, 0.0f, 10.0f},
		{"vrev", &tuning::vrev, 5.0f, 30.0f},
		{"grip", &tuning::grip, 0.5f, 4.0f},
		{"ghand", &tuning::ghand, 0.05f, 1.0f},
		{"latk", &tuning::latk, 0.05f, 0.6f},
		{"steerg", &tuning::steerg, 10.0f, 120.0f},
		{"smax", &tuning::smax, 0.2f, 1.0f},
		{"srate", &tuning::srate, 1.0f, 20.0f},
		{"sback", &tuning::sback, 1.0f, 30.0f},
		{"shz", &tuning::shz, 1.0f, 4.0f},
		{"sdamp", &tuning::sdamp, 0.1f, 1.5f},
		{"bump", &tuning::bump, 0.0f, 10.0f},
		{"roll", &tuning::roll, 0.0f, 1.0f},
		{"down", &tuning::down, 0.0f, 0.02f},
		{"gdamp", &tuning::gdamp, 0.0f, 5.0f},
		{"adamp", &tuning::adamp, 0.0f, 5.0f},
		{"apitch", &tuning::apitch, 0.0f, 20.0f},
		{"ayaw", &tuning::ayaw, 0.0f, 20.0f},
		{"aroll", &tuning::aroll, 0.0f, 20.0f},
		{"nacc", &tuning::nacc, 1.0f, 4.0f},
		{"ntop", &tuning::ntop, 1.0f, 2.0f},
	}};

	struct trec {
		float px, py, pz, qx, qy, qz, qw, vx, vy, vz, wx, wy, wz;
		std::array<float, 4> comp;
		std::array<float, 4> spin;
		float steer;
		uint32_t ttick;
		uint32_t air;
		uint32_t ground;
		float theight;
		float nos;
	};

	struct ledger {
		uint64_t boot;
		tuning tun;
		uint32_t rtick;
		uint32_t runs;
		uint16_t lastseq;
		uint8_t held;
		uint8_t booted;
		int8_t steer, gas, pitch, roll;
		uint32_t head, count, hold, frac, rewinds, pen, ftick;
		uint8_t scrub;
		uint8_t state;
		int8_t yaw;
		uint8_t pad;
	};

	struct view {
		tpose p0;
		tpoint gpos, gnor;
		float gdist;
		float delta;
		uint32_t under, ahead;
		uint32_t ssteps;
		uint8_t nolerp;
		uint8_t boost;
	};

	struct snap {
		tpose p0, p1;
		tpoint vel, gpos, gnor;
		float gdist, delta;
		std::array<float, 4> comp, spin;
		uint32_t under, ahead, ttick, rtick, air, ground, runs;
		uint32_t ssteps, pen, rewinds, count, ftick;
		float nos;
		uint8_t scrub;
		uint8_t state;
		uint8_t nolerp;
		uint8_t boost;
		tuning tun;
	};

	static_assert(sizeof(cmd) == 16);
	static_assert(sizeof(tuning) == 104);
	static_assert(sizeof(trec) == 108);
	static_assert(sizeof(ledger) == 160);

}

struct racesim {
	static constexpr uint32_t hz = race::HZ;
	using cmd = race::cmd;
	using snap = race::snap;

	bool init(const race::track& t, const race::tuning& tun) noexcept;
	void quit() noexcept;
	void tick(const cmd* c, uint32_t n, uint64_t) noexcept;
	void publish(snap& out) const noexcept;
	uint64_t hash() const noexcept;
	void apply(const cmd& c) noexcept;
	void place() noexcept;
	void read() noexcept;
	void write() noexcept;
	void car() noexcept;
	void look() noexcept;
	void scrub() noexcept;
	bool keep(uint32_t i, const glm::vec3& p, const glm::vec3& n) const noexcept;

	b3WorldId world{};
	b3BodyId body{};
	race::tpose spawn{};
	float fall = 0.0f;
	std::inplace_vector<race::tpoint, 64> finish{};
	std::inplace_vector<race::tpoint, 64> nitro{};
	uint64_t boot = 0;
	race::trec live{};
	race::ledger led{};
	race::view vw{};
	std::vector<race::tbox> box;
	std::vector<uint32_t> nfirst, nbox;
	std::vector<uint32_t> sbox;
	bool plain = false;
	std::array<race::trec, race::NHIST> hist{};
	uint32_t badrest = 0;
};
