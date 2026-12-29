#include <client/hooks.hpp>
#include <client/race/sim.hpp>
#include <client/race/tune.hpp>
#include <client/race/view.hpp>
#include <sim/simrt.hpp>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <imgui.h>
#include <simdjson.h>
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <flat_map>
#include <inplace_vector>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

	constexpr const char* cfpath = "race.json";
	constexpr const char* bfpath = "race_best.json";
	constexpr const char* btpath = "race_best.json.tmp";
	constexpr race::vcfg gvcfg{};
	constexpr ImGuiWindowFlags wflags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;

	enum key : uint32_t {
		kgas = 1u << 0,
		kbrake = 1u << 1,
		kleft = 1u << 2,
		kright = 1u << 3,
		khand = 1u << 4,
		kdive = 1u << 5,
		kclimb = 1u << 6,
		krleft = 1u << 7,
		krright = 1u << 8,
		krewind = 1u << 9,
		kyleft = 1u << 10,
		kyright = 1u << 11,
		knitro = 1u << 12,
	};

	enum struct phase : uint8_t { none, ready, run, done };

	struct lastin {
		uint8_t held = 0;
		int8_t steer = 0, gas = 0, pitch = 0, roll = 0, yaw = 0;

		bool operator==(const lastin&) const = default;
	};

	struct best {
		uint32_t runs = 0, air = 0;
		float vsq = 0.0f;
		uint32_t prev = 0;
		bool done = false;
	};

	racesim gsim;
	simrt<racesim> gsimrt;
	const simsnap<racesim>* gsnap = nullptr;

	phase gphase = phase::none;
	uint32_t gkeys = 0;
	bool grestart = false;
	lastin glast{};
	uint16_t gseq = 0;
	uint64_t gframens = 0;

	race::track gtr;
	race::conf gconf{.track = {}, .rmodels = {}, .rpieces = {}};
	race::conf gdisk{.track = {}, .rmodels = {}, .rpieces = {}};
	uint32_t gtdirty = 0;
	bool gcopen = false;
	best gbest{};

	std::flat_map<uint64_t, uint32_t> gtimes;
	uint32_t gtbest = 0;
	bool gtok = false;

	bool gmopen = false;
	bool gmdirty = false;
	int32_t gsel = -1;
	std::vector<uint32_t> gsame;

	constexpr uint32_t keybit(SDL_Keycode k) noexcept {
		switch (k) {
			case SDLK_W:
				return kgas;
			case SDLK_S:
				return kbrake;
			case SDLK_A:
				return kleft;
			case SDLK_D:
				return kright;
			case SDLK_SPACE:
				return khand;
			case SDLK_UP:
				return kdive;
			case SDLK_DOWN:
				return kclimb;
			case SDLK_LEFT:
				return krleft;
			case SDLK_RIGHT:
				return krright;
			case SDLK_Q:
				return kyleft;
			case SDLK_E:
				return kyright;
			case SDLK_LSHIFT:
				return krewind;
			case SDLK_LCTRL:
				return knitro;
			default:
				return 0;
		}
	}

	bool pushcmd(race::ckind k, race::cmd c = {}) noexcept {
		c.kind = std::to_underlying(k);
		c.seq = gseq++;
		return gsimrt.push(c);
	}

	void stopsim() noexcept {
		if (gphase != phase::run)
			return;

		gsimrt.stop();
		gphase = phase::done;
		gsnap = nullptr;
	}

	void fsave(const char* path, const race::conf& c) noexcept {
		if (!race::cfsave(path, c))
			SDL_Log("race: %s did not save: %s", path, SDL_GetError());
	}

	bool bload() noexcept {
		const auto bad = [](const char* why) static noexcept {
			SDL_Log("race: %s: %s, leaving it alone", bfpath, why);
			return false;
		};

		simdjson::padded_string text;
		simdjson::ondemand::parser parser;
		simdjson::ondemand::document doc;
		simdjson::ondemand::object o;

		if (const auto e = simdjson::padded_string::load(bfpath).get(text))
			return !SDL_GetPathInfo(bfpath, nullptr) || bad(simdjson::error_message(e));

		if (const auto e = parser.iterate(text).get(doc))
			return bad(simdjson::error_message(e));

		if (const auto e = doc["best"].get_object().get(o))
			return bad(simdjson::error_message(e));

		for (auto r : o) {
			std::string_view name;
			uint64_t hash = 0;
			uint64_t ticks = 0;

			if (const auto e = r.unescaped_key().get(name))
				return bad(simdjson::error_message(e));

			if (const auto e = r.value().get_uint64().get(ticks))
				return bad(simdjson::error_message(e));

			const char* end = name.data() + name.size();
			const auto n = std::from_chars(name.data(), end, hash, 16);

			if (!n || n.ptr != end || !std::in_range<uint32_t>(ticks))
				return bad("an entry is not \"track hash\":ticks");

			gtimes.insert_or_assign(hash, static_cast<uint32_t>(ticks));
		}

		return true;
	}

	void bsave() noexcept {
		std::string s = "{\"best\":{";

		for (const char* sep = "\n"; const auto& [hash, t] : gtimes) {
			char line[32];
			std::snprintf(line, sizeof line, "%s\"%016llx\":%u", std::exchange(sep, ",\n"), static_cast<unsigned long long>(hash), t);
			s += line;
		}

		s += "\n}}";

		if (!SDL_SaveFile(btpath, s.data(), s.size()) || !SDL_RenamePath(btpath, bfpath))
			SDL_Log("race: %s did not save: %s", bfpath, SDL_GetError());
	}

	constexpr uint64_t tmillis(uint64_t ticks) noexcept {
		return ticks * 1000u / race::HZ;
	}

	void tline(const char* pre, uint64_t ms) noexcept {
		ImGui::Text("%s%u:%02u.%03u",
					pre,
					static_cast<unsigned>(ms / 60000u),
					static_cast<unsigned>(ms / 1000u % 60u),
					static_cast<unsigned>(ms % 1000u));
	}

	void cwindow(const race::snap& s) noexcept {
		ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - 20.0f, 20.0f), ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));

		if (ImGui::Begin("car", nullptr, wflags)) {
			for (const auto [i, f] : race::TF | std::views::enumerate) {
				if (ImGui::SliderFloat(f.name, &(gconf.tun.*f.m), f.lo, f.hi, "%.4g", ImGuiSliderFlags_AlwaysClamp))
					gtdirty |= 1u << i;
			}

			if (ImGui::Button("save")) {
				gdisk.tun = gconf.tun;
				fsave(cfpath, gdisk);
			}

			ImGui::SameLine();

			if (ImGui::Button("defaults")) {
				gconf.tun = {};
				gtdirty = (1u << race::TF.size()) - 1;
			}

			ImGui::SameLine();
			grestart |= ImGui::Button("restart");

			ImGui::Text("top %.0f km/h", static_cast<double>(3.6f * std::sqrt(gbest.vsq)));
			ImGui::Text("longest air %.2f s", static_cast<double>(gbest.air) / race::HZ);

			for (const float x : s.comp)
				ImGui::ProgressBar(x / race::REST);
		}

		ImGui::End();
	}

	bool inpieces(const race::tbox& b) noexcept {
		return std::ranges::any_of(gdisk.rpieces, [&b](const race::rpiece& r) noexcept { return race::ispiece(gtr, b, r); });
	}

	bool inlists(const race::tbox& b) noexcept {
		return std::ranges::contains(gdisk.rmodels, b.model) || inpieces(b);
	}

	void pick(float mx, float my) noexcept {
		gsel = race::vpick(gtr, mx, my);
		gsame.clear();
		gmdirty = true;

		if (gsel < 0)
			return;

		const race::tbox& s = gtr.box[static_cast<uint32_t>(gsel)];

		for (uint32_t i = 0; i < gtr.box.size(); ++i) {
			if (gtr.box[i].model == s.model)
				gsame.push_back(i);
		}

		std::ranges::sort(gsame, {}, [&s](uint32_t i) noexcept {
			const race::tbox& b = gtr.box[i];
			const float x = b.x - s.x;
			const float y = b.y - s.y;
			const float z = b.z - s.z;
			return x * x + y * y + z * z;
		});
	}

	void remark() noexcept {
		std::inplace_vector<race::mark, race::MARKS> m;

		if (gmopen) {
			const auto sel = static_cast<uint32_t>(gsel);

			if (gsel >= 0)
				m.push_back({sel, inlists(gtr.box[sel]) ? 2u : 0u});

			for (uint32_t i = 0; i < gtr.box.size(); ++i) {
				if (i != sel && inlists(gtr.box[i]))
					(void)m.try_push_back({i, 2u});
			}

			for (const uint32_t i : gsame) {
				if (i != sel && !inlists(gtr.box[i]))
					(void)m.try_push_back({i, 1u});
			}
		}

		race::vmark(gtr, m);
	}

	bool backline(const void* id, const char* what, uint32_t model) noexcept {
		ImGui::PushID(id);
		const bool hit = ImGui::SmallButton("back");
		ImGui::PopID();
		ImGui::SameLine();
		ImGui::Text("%s %u", what, model);
		return hit;
	}

	void mwindow() noexcept {
		ImGui::SetNextWindowPos(ImVec2(20.0f, 160.0f), ImGuiCond_FirstUseEver);

		if (ImGui::Begin("map", nullptr, wflags)) {
			bool edit = false;

			if (gsel < 0) {
				ImGui::TextUnformatted("click a piece");
			} else {
				const race::tbox& b = gtr.box[static_cast<uint32_t>(gsel)];
				const auto n = static_cast<unsigned>(gsame.size());
				char all[32];
				std::snprintf(all, sizeof all, "remove all %u", n);

				ImGui::Text("model %u", b.model);
				ImGui::Text("%.1f x %.1f x %.1f m",
							static_cast<double>(2.0f * b.hx),
							static_cast<double>(2.0f * b.hy),
							static_cast<double>(2.0f * b.hz));
				ImGui::Text("%u pieces", n);

				if (ImGui::Button("next")) {
					const auto it = std::ranges::find(gsame, static_cast<uint32_t>(gsel)) + 1;
					const uint32_t i = it == gsame.end() ? gsame.front() : *it;
					gsel = static_cast<int32_t>(i);
					gmdirty = true;
					race::vlook(&gtr.box[i]);
				}

				ImGui::SameLine();

				if (ImGui::Button("remove this one")) {
					if (!inpieces(b))
						gdisk.rpieces.push_back({b.model, b.x - gtr.spawn.x, b.y - gtr.spawn.y, b.z - gtr.spawn.z});

					edit = true;
				}

				ImGui::SameLine();

				if (ImGui::Button(all)) {
					if (!std::ranges::contains(gdisk.rmodels, b.model))
						gdisk.rmodels.push_back(b.model);

					std::erase_if(gdisk.rpieces, [&b](const race::rpiece& r) noexcept { return r.model == b.model; });
					edit = true;
				}
			}

			edit |= std::erase_if(gdisk.rmodels, [](const uint32_t& m) static noexcept { return backline(&m, "all of", m); }) != 0;
			edit |= std::erase_if(gdisk.rpieces, [](const race::rpiece& r) static noexcept { return backline(&r, "one", r.model); }) != 0;

			if (edit) {
				gmdirty = true;
				fsave(cfpath, gdisk);
			}

			if (gdisk.rmodels != gconf.rmodels || gdisk.rpieces != gconf.rpieces)
				ImGui::TextUnformatted("counts from the next start on");
		}

		ImGui::End();
	}

}

void client::boot(rvkbucket& mvkobjs) {
	SDL_SetWindowTitle(mvkobjs.wind, "race");
	(void)race::cfload(cfpath, gconf);
	gdisk = gconf;

	if (!race::trload(gconf.track.c_str(), gtr)) {
		SDL_Log("race: %s did not load, taking the flat track", gconf.track.c_str());
		race::trflat(gtr = {});
	}

	race::trdrop(gtr, gconf.rmodels, gconf.rpieces);
	gtok = bload();

	if (const auto it = gtimes.find(gtr.hash); it != gtimes.end())
		gtbest = it->second;

	if (!gsim.init(gtr, gconf.tun)) {
		SDL_Log("race: sim init failed, stopping here");
		return;
	}

	gphase = phase::ready;
	race::vboot(mvkobjs, gtr);
}

void client::event(rvkbucket& mvkobjs, const SDL_Event& e) {
	if (e.type != SDL_EVENT_KEY_DOWN && e.type != SDL_EVENT_KEY_UP)
		return;

	const SDL_Keycode k = e.key.key;
	const uint32_t bit = keybit(k);

	if (!e.key.down) {
		gkeys &= ~bit;
		return;
	}

	if (e.key.repeat || ImGui::GetIO().WantTextInput)
		return;

	gkeys |= bit;
	grestart |= k == SDLK_R;
	gcopen ^= k == SDLK_F1;

	if (k == SDLK_F2) {
		gmopen = !gmopen;
		gmdirty = true;

		if (!gmopen)
			race::vlook(nullptr);
	}

	if (k == SDLK_ESCAPE)
		mvkobjs.mshutdown = true;
}

void client::frame(rvkbucket& mvkobjs) {
	if (mvkobjs.mshutdown) {
		stopsim();
		return;
	}

	if (gphase == phase::ready) {
		simcfg c{};
		c.record = "race.rvj";
		c.journalcap = 1u << 21;
		c.hz = racesim::hz;

		fsave("race.rvj.json", gconf);
		pushcmd(race::ckind::boot, {.ref = gsim.boot});

		if (gsimrt.start(gsim, c)) {
			gphase = phase::run;
		} else {
			gphase = phase::done;
			SDL_Log("race: simrt start failed");
		}
	}

	if (gphase != phase::run)
		return;

	gsnap = &gsimrt.acquire();

	if (gsnap->tick == UINT64_MAX) {
		gsnap = nullptr;
		return;
	}

	const race::snap& s = gsnap->s;
	const auto [vx, vy, vz] = s.vel;

	if (gbest.runs != s.runs)
		gbest = {.runs = s.runs};

	gbest.air = std::max(gbest.air, s.air);
	gbest.vsq = std::max(gbest.vsq, vx * vx + vy * vy + vz * vz);

	if (s.state == race::GDONE && !std::exchange(gbest.done, true)) {
		gbest.prev = gtbest;

		if (gtbest == 0 || s.ftick < gtbest) {
			gtbest = s.ftick;
			gtimes.insert_or_assign(gtr.hash, gtbest);

			if (gtok)
				bsave();
		}
	}

	const uint64_t now = SDL_GetTicksNS();
	const float dt = static_cast<float>(now - std::exchange(gframens, now)) * 1e-9f;

	race::vframe(mvkobjs, gsnap->s, static_cast<float>(gsimrt.alpha(gsnap->tick)), gvcfg, dt);

	if (std::exchange(gmdirty, false))
		remark();

	const auto axis = [](uint32_t p, uint32_t m) static noexcept {
		return static_cast<int8_t>(127 * (((gkeys & p) != 0) - ((gkeys & m) != 0)));
	};

	const lastin in{
		.held = static_cast<uint8_t>(((gkeys & khand) != 0 ? race::HHAND : 0) | ((gkeys & krewind) != 0 ? race::HREWIND : 0) |
									 ((gkeys & knitro) != 0 ? race::HNITRO : 0)),
		.steer = axis(kleft, kright),
		.gas = axis(kgas, kbrake),
		.pitch = axis(kdive, kclimb),
		.roll = axis(krright, krleft),
		.yaw = axis(kyleft, kyright),
	};

	if (in != glast &&
		pushcmd(race::ckind::input,
				{.arg = in.held,
				 .steer = in.steer,
				 .gas = in.gas,
				 .pitch = in.pitch,
				 .roll = in.roll,
				 .ref = static_cast<uint8_t>(in.yaw)})) {
		glast = in;
		race::vlook(nullptr);
	}

	for (; gtdirty != 0; gtdirty &= gtdirty - 1) {
		const auto i = static_cast<uint8_t>(std::countr_zero(gtdirty));

		if (!pushcmd(race::ckind::tune, {.arg = i, .ref = std::bit_cast<uint32_t>(gconf.tun.*race::TF[i].m)}))
			break;
	}

	if (grestart)
		grestart = !pushcmd(race::ckind::restart);
}

void client::ui(rvkbucket&, VkCommandBuffer) {
	if (!gsnap)
		return;

	constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs |
		ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;

	const race::snap& s = gsnap->s;
	const auto [vx, vy, vz] = s.vel;
	const uint64_t ms = tmillis(uint64_t{s.rtick} + s.pen);

	ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f));

	if (ImGui::Begin("race", nullptr, flags)) {
		ImGui::Text("%.0f km/h", static_cast<double>(3.6f * std::sqrt(vx * vx + vy * vy + vz * vz)));
		tline("", ms);

		if (s.nos >= 1.0f)
			ImGui::ProgressBar(s.nos - 1.0f, ImVec2(0.0f, 0.0f), "nitro");

		if (gtbest != 0)
			tline("best ", tmillis(gtbest));

		if (s.state == race::GDONE && gbest.prev != 0) {
			const uint64_t was = tmillis(gbest.prev);
			tline(ms < was ? "-" : "+", ms < was ? was - ms : ms - was);
		}

		if (s.rewinds > 0)
			ImGui::Text("rewinds %u  +%u s", s.rewinds, s.pen / race::HZ);

		if (s.scrub == RWHELD)
			ImGui::TextUnformatted("<< end");
		else if (s.scrub != RWOFF)
			ImGui::Text("<< %u", s.ssteps);

		ImGui::Text("under %u  ahead %u", s.under, s.ahead);
		ImGui::Text("air %.2f s", static_cast<double>(s.air) / race::HZ);
	}

	ImGui::End();

	if (gcopen)
		cwindow(s);

	if (gmopen) {
		const ImGuiIO& io = ImGui::GetIO();

		if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse)
			pick(io.MousePos.x / io.DisplaySize.x, io.MousePos.y / io.DisplaySize.y);

		mwindow();
	}
}

void client::quit(rvkbucket&) {
	if (gphase == phase::none)
		return;

	stopsim();
	race::vquit();
	gsim.quit();
}
