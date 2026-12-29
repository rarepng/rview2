#include <client/race/sim.hpp>
#include <tracy/Tracy.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>

void racesim::car() noexcept {
	using namespace race;
	ZoneScopedN("racecar");

	constexpr float TAU = 2.0f * std::numbers::pi_v<float>;
	constexpr float QM = MASS / 4.0f;
	constexpr float RAY = REST + RW;
	constexpr float SLIP = QM / DT;
	constexpr float ROT = DT / RW;

	const tuning& t = led.tun;
	const glm::vec3 p(live.px, live.py, live.pz);
	const glm::quat q(live.qw, live.qx, live.qy, live.qz);
	const glm::vec3 v(live.vx, live.vy, live.vz);
	const glm::vec3 w(live.wx, live.wy, live.wz);
	const glm::vec3 left = q * glm::vec3(1.0f, 0.0f, 0.0f);
	const glm::vec3 up = q * glm::vec3(0.0f, 1.0f, 0.0f);
	const glm::vec3 fwd = q * glm::vec3(0.0f, 0.0f, 1.0f);
	const float sp = glm::length(v);
	const float vf = glm::dot(v, fwd);
	const float in = static_cast<float>(led.steer) / 127.0f;
	const float gas = static_cast<float>(led.gas) / 127.0f;
	const float pitch = static_cast<float>(led.pitch) / 127.0f;
	const float roll = static_cast<float>(led.roll) / 127.0f;
	const float yaw = static_cast<float>(led.yaw) / 127.0f;
	const bool hand = (led.held & HHAND) != 0;
	const bool nheld = (led.held & HNITRO) != 0;
	const bool boost = nheld && gas > 0.0f && live.nos > 1.0f;
	vw.boost = boost;

	if (boost)
		live.nos = std::max(1.0f, live.nos - 1.0f / NFULL);
	else if (live.nos >= 1.0f && !nheld)
		live.nos = std::min(2.0f, live.nos + std::max(0.25f, 1.0f - std::max(gas, 0.0f)) / NFILL);

	const float rate = in * live.steer < 0.0f || std::abs(in) < std::abs(live.steer) ? t.sback : t.srate;
	live.steer += std::clamp(in - live.steer, -rate * DT, rate * DT);

	const float delta = std::atan(std::min(std::tan(t.smax), WB * t.steerg / std::max(sp * sp, 1.0f)) * live.steer);
	const glm::vec3 aim = fwd * std::cos(delta) + left * std::sin(delta);
	vw.delta = delta;

	const float om = TAU * t.shz;
	const float k = QM * om * om;
	const float d = 2.0f * t.sdamp * QM * om;

	const float acc = boost ? t.accel * t.nacc : t.accel;
	const float top = boost ? t.vtop * t.ntop : t.vtop;
	const float pw = CDRAG * top * top * top;
	float a = -std::clamp(vf * 4.0f, -t.coast, t.coast);

	if (gas > 0.0f)
		a = gas * (vf > -0.5f ? std::min(acc, pw / std::max(vf, 1.0f)) : t.brake);
	else if (gas < 0.0f)
		a = vf > 0.5f ? gas * t.brake : (vf > -t.vrev ? gas * t.accel * 0.6f : 0.0f);

	b3QueryFilter road = b3DefaultQueryFilter();
	road.maskBits = 1;

	const b3Vec3 drop{up.x * -RAY, up.y * -RAY, up.z * -RAY};
	glm::vec3 sum(0.0f);
	uint32_t ground = 0;

	template for (constexpr uint32_t i : {0u, 1u, 2u, 3u}) {
		const glm::vec3 o = p + q * glm::vec3(i % 2 == 0 ? AX : -AX, AY, i < 2 ? AZF : AZR);
		const b3RayResult r = b3World_CastRayClosest(world, b3Pos{o.x, o.y, o.z}, drop, road);
		const glm::vec3 n(r.normal.x, r.normal.y, r.normal.z);

		if (!r.hit || glm::dot(n, up) < 0.3f) {
			live.comp[i] = 0.0f;
			live.spin[i] = std::remainder(live.spin[i] + vf * ROT, TAU);
			continue;
		}

		const glm::vec3 c(r.point.x, r.point.y, r.point.z);
		const glm::vec3 vc = v + glm::cross(w, c - p);
		const float comp = std::clamp((1.0f - r.fraction) * RAY, 0.0f, REST);
		const float fn = std::clamp(k * comp + t.bump * k * std::max(comp - 0.20f, 0.0f) - d * glm::dot(vc, n), 0.0f, MASS * 40.0f);

		glm::vec3 f = i < 2 ? aim : fwd;
		f = glm::normalize(f - n * glm::dot(f, n));

		const glm::vec3 s = glm::cross(n, f);
		const float vl = glm::dot(vc, f);
		const float vs = glm::dot(vc, s);
		float fs = -vs * SLIP * t.latk;
		float fl = a * QM;
		float lim = t.grip * fn;

		if constexpr (i >= 2) {
			lim *= RGRIP;

			if (hand) {
				fl = -vl * SLIP * t.latk;
				lim *= t.ghand;
			}
		}

		if (const float h = std::sqrt(fs * fs + fl * fl); h > lim) {
			fs *= lim / h;
			fl *= lim / h;
		}

		const glm::vec3 pt = c + n * (glm::dot(p - c, n) * t.roll);
		const glm::vec3 pf = n * fn + s * fs + f * fl;
		b3Body_ApplyForce(body, b3Vec3{pf.x, pf.y, pf.z}, b3Pos{pt.x, pt.y, pt.z}, true);

		ground |= 1u << i;
		sum += n;
		live.comp[i] = comp;
		live.theight = c.y;
		live.spin[i] = std::remainder(live.spin[i] + vl * ROT, TAU);
	}

	live.ground = ground;

	const float cd = ground ? CDRAG : t.grav / (t.vfall * t.vfall);
	glm::vec3 force = glm::vec3(0.0f, -MASS * t.grav, 0.0f) - v * (MASS * cd * sp);

	if (std::popcount(ground) >= 3)
		force -= glm::normalize(sum) * (MASS * t.down * sp * sp);

	b3Body_ApplyForceToCenter(body, b3Vec3{force.x, force.y, force.z}, true);

	glm::vec3 wl = glm::conjugate(q) * w;

	if (!ground) {
		wl += glm::vec3(pitch * t.apitch, yaw * t.ayaw, roll * t.aroll) * DT;
		wl *= 1.0f - t.adamp * DT;
		++live.air;
	} else {
		wl *= 1.0f - t.gdamp * DT;
		live.air = 0;
	}

	const glm::vec3 wn = q * wl;
	b3Body_SetAngularVelocity(body, b3Vec3{wn.x, wn.y, wn.z});
}
