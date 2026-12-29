#include <client/race/sim.hpp>
#include <box3d/collision.h>
#include <tracy/Tracy.hpp>
#include <SDL3/SDL_log.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <xmmintrin.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <ranges>
#include <vector>

namespace {

	race::tpose pose(const race::trec& r) noexcept {
		return {r.px, r.py, r.pz, r.qx, r.qy, r.qz, r.qw};
	}

	constexpr rwref lref(race::ledger& l) noexcept {
		return {l.head, l.count, l.hold, l.frac, l.scrub};
	}

	void rerun(racesim& s) noexcept {
		s.led.rtick = 0;
		++s.led.runs;
		s.led.head = 0;
		s.led.count = 0;
		s.led.rewinds = 0;
		s.led.pen = 0;
		s.led.ftick = 0;
		s.led.state = race::GREADY;
		rwoff(lref(s.led));
		s.place();
	}

	bool apoint(const race::trec& r, std::span<const race::tpoint> pts) noexcept {
		return std::ranges::any_of(pts, [&r](const race::tpoint& f) noexcept {
			const float x = r.px - f.x;
			const float y = r.py - f.y;
			const float z = r.pz - f.z;
			return x * x + y * y + z * z < race::FRAD * race::FRAD;
		});
	}

	bool afinish(const racesim& s) noexcept {
		return apoint(s.live, s.finish);
	}

	bool presolve(b3ShapeId a, b3ShapeId b, b3Pos point, b3Vec3 normal, void* ctx) noexcept {
		const racesim& s = *static_cast<const racesim*>(ctx);
		const uint32_t i = std::min(s.sbox[static_cast<uint32_t>(a.index1)], s.sbox[static_cast<uint32_t>(b.index1)]);
		const glm::vec3 p(static_cast<float>(point.x), static_cast<float>(point.y), static_cast<float>(point.z));
		const glm::vec3 n(normal.x, normal.y, normal.z);
		return s.keep(i, p, glm::dot(n, glm::vec3(s.live.px, s.live.py, s.live.pz) - p) < 0.0f ? -n : n);
	}

	void nsweep(racesim& s) noexcept {
		constexpr float GROW = 0.2f;

		struct aabb {
			glm::vec3 lo, hi;
			uint32_t i;
		};

		std::vector<aabb> bb;
		bb.reserve(s.box.size());

		for (const auto [i, b] : std::views::enumerate(s.box)) {
			const glm::mat3 m = glm::mat3_cast(glm::quat(b.qw, b.qx, b.qy, b.qz));
			const glm::vec3 c(b.x, b.y, b.z);
			const glm::vec3 e = glm::abs(m[0]) * b.hx + glm::abs(m[1]) * b.hy + glm::abs(m[2]) * b.hz + GROW;
			bb.push_back({c - e, c + e, static_cast<uint32_t>(i)});
		}

		std::ranges::sort(bb, {}, [](const aabb& a) static noexcept { return a.lo.x; });

		auto sweep = [&bb](auto f) noexcept {
			for (auto a = bb.begin(); a != bb.end(); ++a) {
				for (auto b = a + 1; b != bb.end() && b->lo.x <= a->hi.x; ++b) {
					if (a->lo.y <= b->hi.y && b->lo.y <= a->hi.y && a->lo.z <= b->hi.z && b->lo.z <= a->hi.z)
						f(a->i, b->i);
				}
			}
		};

		s.nfirst.assign(s.box.size() + 2, 0);

		sweep([&s](uint32_t a, uint32_t b) noexcept {
			++s.nfirst[a + 2];
			++s.nfirst[b + 2];
		});

		std::inclusive_scan(s.nfirst.begin(), s.nfirst.end(), s.nfirst.begin());
		s.nbox.resize(s.nfirst.back());

		sweep([&s](uint32_t a, uint32_t b) noexcept {
			s.nbox[s.nfirst[a + 1]++] = b;
			s.nbox[s.nfirst[b + 1]++] = a;
		});

		s.nfirst.pop_back();
	}

	bool hhit(const racesim& s) noexcept {
		const glm::vec3 v(s.live.vx, s.live.vy, s.live.vz);
		const float l = glm::length(v);

		if (!(l > race::HARD))
			return false;

		b3QueryFilter road = b3DefaultQueryFilter();
		road.maskBits = 1;

		const glm::vec3 d = v * ((l * race::DT + 3.0f) / l);
		const b3RayResult r = b3World_CastRayClosest(s.world, b3Pos{s.live.px, s.live.py, s.live.pz}, b3Vec3{d.x, d.y, d.z}, road);
		return r.hit && -glm::dot(v, glm::vec3(r.normal.x, r.normal.y, r.normal.z)) > race::HARD;
	}

}

bool racesim::init(const race::track& t, const race::tuning& tun) noexcept {
	auto bad = [this](const char* why) noexcept {
		SDL_Log("race: %s", why);
		quit();
		return false;
	};

	b3WorldDef wd = b3DefaultWorldDef();
	wd.gravity = b3Vec3{0.0f, 0.0f, 0.0f};
	wd.enableSleep = false;
	wd.workerCount = 1;
	world = b3CreateWorld(&wd);

	if (!b3World_IsValid(world))
		return bad("the world is invalid");

	b3World_SetPreSolveCallback(world, presolve, this);
	box = t.box;
	nsweep(*this);
	sbox.clear();

	auto own = [this](b3ShapeId id, uint32_t i) noexcept {
		const auto k = static_cast<uint32_t>(id.index1);

		if (k >= sbox.size())
			sbox.resize(k + 1uz, ~0u);

		sbox[k] = i;
	};

	b3BodyDef bd = b3DefaultBodyDef();
	b3ShapeDef sd = b3DefaultShapeDef();
	sd.filter.categoryBits = 1;
	sd.baseMaterial.friction = plain ? 0.6f : race::WFRIC;

	for (const auto [i, b] : std::views::enumerate(box)) {
		bd.position = b3Pos{b.x, b.y, b.z};
		bd.rotation = b3Quat{{b.qx, b.qy, b.qz}, b.qw};
		sd.baseMaterial.userMaterialId = b.model;

		const b3BodyId id = b3CreateBody(world, &bd);
		const b3BoxHull hull = b3MakeBoxHull(b.hx, b.hy, b.hz);
		const b3ShapeId shape = b3Body_IsValid(id) ? b3CreateHullShape(id, &sd, &hull.base) : b3_nullShapeId;

		if (!b3Shape_IsValid(shape))
			return bad("a box of the track is invalid");

		own(shape, static_cast<uint32_t>(i));
	}

	bd = b3DefaultBodyDef();
	bd.type = b3_dynamicBody;
	bd.enableSleep = false;
	bd.enableContactRecycling &= plain;
	body = b3CreateBody(world, &bd);

	if (!b3Body_IsValid(body))
		return bad("the car's body is invalid");

	static constexpr std::array<b3Vec3, 12> PTS{{
		{0.80f, -0.10f, 1.60f},
		{-0.80f, -0.10f, 1.60f},
		{0.80f, -0.10f, -1.60f},
		{-0.80f, -0.10f, -1.60f},
		{0.95f, 0.12f, 2.15f},
		{-0.95f, 0.12f, 2.15f},
		{0.95f, 0.12f, -2.15f},
		{-0.95f, 0.12f, -2.15f},
		{0.70f, 0.46f, 0.80f},
		{-0.70f, 0.46f, 0.80f},
		{0.70f, 0.46f, -1.30f},
		{-0.70f, 0.46f, -1.30f},
	}};

	b3HullData* hull = b3CreateHull(PTS.data(), 12, 12);

	if (!hull)
		return bad("the car's hull is invalid");

	sd = b3DefaultShapeDef();
	sd.filter.categoryBits = 2;
	sd.baseMaterial.friction = plain ? 0.05f : race::WFRIC;
	sd.enablePreSolveEvents = !plain;

	const b3ShapeId shape = b3CreateHullShape(body, &sd, hull);
	b3DestroyHull(hull);

	if (!b3Shape_IsValid(shape))
		return bad("the car's shape is invalid");

	own(shape, ~0u);

	b3Body_SetMassData(body,
					   b3MassData{
						   .mass = race::MASS,
						   .center = {0.0f, 0.0f, 0.0f},
						   .inertia = {{race::IPITCH, 0.0f, 0.0f}, {0.0f, race::IYAW, 0.0f}, {0.0f, 0.0f, race::IROLL}},
					   });

	live = {};
	led = {};
	vw = {};
	led.tun = tun;
	spawn = t.spawn;
	fall = t.fall;

	const auto points = [](const char* what, const std::vector<race::tpoint>& from, auto& to) static noexcept {
		if (from.size() > to.max_size())
			SDL_Log("race: the track has %u %s points, taking the first %u",
					static_cast<unsigned>(from.size()),
					what,
					static_cast<unsigned>(to.max_size()));

		to.assign_range(from | std::views::take(to.max_size()));
	};

	points("finish", t.finish, finish);
	points("nitro", t.nitro, nitro);
	boot = race::hwords(race::hwords(race::HBASIS, &t.hash, 8), &tun, sizeof tun);
	place();
	return true;
}

void racesim::quit() noexcept {
	if (b3World_IsValid(world))
		b3DestroyWorld(world);

	world = {};
	body = {};
}

void racesim::tick(const cmd* c, uint32_t n, uint64_t) noexcept {
	const uint32_t csr = _mm_getcsr();
	_mm_setcsr(0x1F80u);
	vw.p0 = pose(live);
	vw.nolerp = 0;
	vw.boost = 0;
	vw.ssteps = 0;

	for (uint32_t i = 0; i < n; ++i)
		apply(c[i]);

	if (led.booted) {
		const bool back = (led.held & race::HREWIND) != 0;
		const bool done = led.state == race::GDONE;

		if (led.state == race::GREADY && led.gas != 0 && !back)
			led.state = race::GRUN;

		if (back && !done) {
			scrub();
		} else if (!done) {
			if (led.scrub != RWOFF) {
				rwoff(lref(led));
				write();

				const race::trec was = live;
				read();
				badrest += std::memcmp(&live, &was, 52) != 0;
				live = was;
			}

			rwpush(hist, lref(led), live);
			car();

			{
				ZoneScopedN("racestep");
				b3World_EnableContinuous(world, plain || hhit(*this));
				b3World_Step(world, race::DT, race::SUBSTEPS);
			}

			read();
			++live.ttick;

			if (live.py < live.theight - fall)
				rerun(*this);
		}

		if (led.state == race::GRUN) {
			++led.rtick;

			if (!back && apoint(live, nitro))
				live.nos = 2.0f;

			if (!back && afinish(*this)) {
				led.state = race::GDONE;
				led.ftick = led.rtick + led.pen;
			}
		}

		look();
	}

	_mm_setcsr(csr);
}

void racesim::publish(snap& out) const noexcept {
	out.p0 = vw.p0;
	out.p1 = pose(live);
	out.vel = {live.vx, live.vy, live.vz};
	out.gpos = vw.gpos;
	out.gnor = vw.gnor;
	out.gdist = vw.gdist;
	out.delta = vw.delta;
	out.comp = live.comp;
	out.spin = live.spin;
	out.under = vw.under;
	out.ahead = vw.ahead;
	out.ttick = live.ttick;
	out.rtick = led.rtick;
	out.air = live.air;
	out.ground = live.ground;
	out.runs = led.runs;
	out.ssteps = vw.ssteps;
	out.pen = led.pen;
	out.rewinds = led.rewinds;
	out.count = led.count;
	out.ftick = led.ftick;
	out.scrub = led.scrub;
	out.state = led.state;
	out.nolerp = vw.nolerp;
	out.boost = vw.boost;
	out.nos = live.nos;
	out.tun = led.tun;
}

uint64_t racesim::hash() const noexcept {
	return race::hwords(race::hwords(race::HBASIS, &live, sizeof live), &led, sizeof led);
}

void racesim::apply(const cmd& c) noexcept {
	using race::ckind;
	const auto kind = static_cast<ckind>(c.kind);

	if (!led.booted && kind != ckind::boot)
		return;

	switch (kind) {
		case ckind::boot:
			if (led.booted)
				break;

			led.boot = c.ref;
			led.booted = 1;

			if (c.ref != boot)
				SDL_Log("race: this journal was made with another track or tuning");

			break;

		case ckind::input:
			if ((c.arg & ~race::HALL) != 0)
				return;

			led.held = c.arg;
			led.steer = c.steer;
			led.gas = c.gas;
			led.pitch = c.pitch;
			led.roll = c.roll;
			led.yaw = static_cast<int8_t>(c.ref);
			break;

		case ckind::restart:
			rerun(*this);
			break;

		case ckind::tune:
			if (c.arg < race::TF.size()) {
				const race::tfield& f = race::TF[c.arg];
				const float v = std::bit_cast<float>(static_cast<uint32_t>(c.ref));

				if (v >= f.lo && v <= f.hi)
					led.tun.*f.m = v;
			}

			break;

		default:
			break;
	}

	led.lastseq = c.seq;
}

void racesim::place() noexcept {
	live = {};
	live.px = spawn.x;
	live.py = spawn.y + 0.3f;
	live.pz = spawn.z;
	live.qx = spawn.qx;
	live.qy = spawn.qy;
	live.qz = spawn.qz;
	live.qw = spawn.qw;
	live.theight = live.py;
	write();
	vw.nolerp = 1;
	vw.boost = 0;
}

void racesim::read() noexcept {
	const b3WorldTransform x = b3Body_GetTransform(body);
	const b3Vec3 v = b3Body_GetLinearVelocity(body);
	const b3Vec3 w = b3Body_GetAngularVelocity(body);
	live.px = static_cast<float>(x.p.x);
	live.py = static_cast<float>(x.p.y);
	live.pz = static_cast<float>(x.p.z);
	live.qx = x.q.v.x;
	live.qy = x.q.v.y;
	live.qz = x.q.v.z;
	live.qw = x.q.s;
	live.vx = v.x;
	live.vy = v.y;
	live.vz = v.z;
	live.wx = w.x;
	live.wy = w.y;
	live.wz = w.z;
}

void racesim::write() noexcept {
	b3Body_Disable(body);
	b3Body_Enable(body);
	b3Body_SetTransform(body, b3Pos{live.px, live.py, live.pz}, b3Quat{{live.qx, live.qy, live.qz}, live.qw});
	b3Body_SetLinearVelocity(body, b3Vec3{live.vx, live.vy, live.vz});
	b3Body_SetAngularVelocity(body, b3Vec3{live.wx, live.wy, live.wz});
}

void racesim::scrub() noexcept {
	const auto [steps, _, _] = rwback(
		hist,
		lref(led),
		race::RAMP,
		[this]() noexcept {
			if (led.count == 0)
				return false;

			if (led.state == race::GRUN) {
				++led.rewinds;
				led.pen += race::RPEN;
			}

			return true;
		},
		[](const race::trec&, uint32_t) static noexcept { return true; });

	if (steps > 0)
		live = hist[led.head];

	vw.ssteps = steps;
	vw.nolerp = steps == 0;
}

void racesim::look() noexcept {
	ZoneScopedN("racelook");
	constexpr float DOWN = 400.0f;
	constexpr float AHEAD = 80.0f;

	b3QueryFilter road = b3DefaultQueryFilter();
	road.maskBits = 1;

	const glm::quat q(live.qw, live.qx, live.qy, live.qz);
	const glm::vec3 o = glm::vec3(live.px, live.py, live.pz) + q * glm::vec3(0.0f, 0.3f, 0.0f);
	const glm::vec3 d = q * glm::vec3(0.0f, 0.0f, AHEAD);
	const b3RayResult g = b3World_CastRayClosest(world, b3Pos{live.px, live.py, live.pz}, b3Vec3{0.0f, -DOWN, 0.0f}, road);
	const b3RayResult a = b3World_CastRayClosest(world, b3Pos{o.x, o.y, o.z}, b3Vec3{d.x, d.y, d.z}, road);

	if (g.hit) {
		vw.gpos = {static_cast<float>(g.point.x), static_cast<float>(g.point.y), static_cast<float>(g.point.z)};
		vw.gnor = {g.normal.x, g.normal.y, g.normal.z};
		vw.gdist = g.fraction * DOWN;
		vw.under = static_cast<uint32_t>(g.userMaterialId);
	} else {
		vw.gpos = {};
		vw.gnor = {};
		vw.gdist = -1.0f;
		vw.under = 0;
	}

	vw.ahead = a.hit ? static_cast<uint32_t>(a.userMaterialId) : 0;
}

bool racesim::keep(uint32_t i, const glm::vec3& p, const glm::vec3& n) const noexcept {
	const race::tbox& b = box[i];
	const glm::quat q(b.qw, b.qx, b.qy, b.qz);
	const glm::quat r = glm::conjugate(q);
	const glm::vec3 c(b.x, b.y, b.z);
	const glm::vec3 h(b.hx, b.hy, b.hz);
	const glm::vec3 m = glm::max(h - race::GDEEP, 0.0f);
	const glm::vec3 pl = glm::clamp(r * (p - c), -m, m);
	const glm::vec3 nl = r * n;

	for (int a = 0; a < 3; ++a) {
		if (std::abs(nl[a]) < 0.1f)
			continue;

		glm::vec3 t = pl;
		t[a] = std::copysign(h[a] + race::GOUT, nl[a]);
		t = c + q * t;

		const bool covered = std::ranges::any_of(nbox.begin() + nfirst[i], nbox.begin() + nfirst[i + 1], [&](uint32_t j) noexcept {
			const race::tbox& o = box[j];
			const glm::vec3 d = glm::abs(glm::conjugate(glm::quat(o.qw, o.qx, o.qy, o.qz)) * (t - glm::vec3(o.x, o.y, o.z)));
			return d.x <= o.hx - race::GTOL && d.y <= o.hy - race::GTOL && d.z <= o.hz - race::GTOL;
		});

		if (covered)
			return false;
	}

	return true;
}
