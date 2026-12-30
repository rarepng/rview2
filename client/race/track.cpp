#include <client/race/track.hpp>
#include <SDL3/SDL_log.h>
#include <simdjson.h>
#include <algorithm>
#include <cmath>
#include <ranges>
#include <string_view>
#include <type_traits>
#include <utility>

namespace {

	bool row(auto v, auto& out) noexcept {
		simdjson::ondemand::array a;

		if (v.get_array().get(a))
			return false;

		auto it = a.begin();
		const auto end = a.end();

		template for (auto& o : out) {
			if (it == end)
				return false;

			if constexpr (std::is_same_v<std::remove_cvref_t<decltype(o)>, uint32_t>) {
				uint64_t n = 0;

				if ((*it).get_uint64().get(n) || !std::in_range<uint32_t>(n))
					return false;

				o = static_cast<uint32_t>(n);
			} else {
				double n = 0.0;

				if ((*it).get_double().get(n))
					return false;

				o = static_cast<float>(n);
			}

			++it;
		}

		return it == end;
	}

	bool unit(auto& o) noexcept {
		const double x = o.qx;
		const double y = o.qy;
		const double z = o.qz;
		const double w = o.qw;
		const double l = std::sqrt(x * x + y * y + z * z + w * w);

		if (!(l > 0.0))
			return false;

		o.qx = static_cast<float>(x / l);
		o.qy = static_cast<float>(y / l);
		o.qz = static_cast<float>(z / l);
		o.qw = static_cast<float>(w / l);
		return true;
	}

}

void race::trhash(track& t) noexcept {
	uint64_t h = hwords(HBASIS, t.box.data(), t.box.size() * sizeof(tbox));
	h = hwords(h, &t.spawn, sizeof t.spawn);
	h = hwords(h, &t.fall, sizeof t.fall);
	h = hwords(h, t.finish.data(), t.finish.size() * sizeof(tpoint));
	t.hash = hwords(h, t.nitro.data(), t.nitro.size() * sizeof(tpoint));
}

void race::trdrop(track& t, std::span<const uint32_t> models, std::span<const rpiece> pieces) noexcept {
	if (models.empty() && pieces.empty())
		return;

	for (const uint32_t m : models) {
		if (!std::ranges::contains(t.box, m, &tbox::model))
			SDL_Log("race: no box to remove for model %u", m);
	}

	for (const rpiece& r : pieces) {
		if (std::ranges::none_of(t.box, [&](const tbox& b) noexcept { return ispiece(t, b, r); }))
			SDL_Log("race: no box to remove for piece %u %.2f %.2f %.2f",
					r.model,
					static_cast<double>(r.x),
					static_cast<double>(r.y),
					static_cast<double>(r.z));
	}

	std::erase_if(t.box, [&](const tbox& b) noexcept {
		return std::ranges::contains(models, b.model) || std::ranges::any_of(pieces, [&](const rpiece& r) noexcept { return ispiece(t, b, r); });
	});

	trhash(t);
}

bool race::trload(const char* path, track& t) noexcept {
	auto bad = [path](const char* why) noexcept {
		SDL_Log("race: %s: %s", path, why);
		return false;
	};

	simdjson::padded_string text;
	simdjson::ondemand::parser parser;
	simdjson::ondemand::document doc;

	if (const auto e = simdjson::padded_string::load(path).get(text))
		return bad(simdjson::error_message(e));

	if (const auto e = parser.iterate(text).get(doc))
		return bad(simdjson::error_message(e));

	uint64_t version = 0;

	if (doc["version"].get_uint64().get(version) || version != 1)
		return bad("not a version 1 track");

	track n;
	std::string_view name;

	if (doc["name"].get_string().get(name))
		return bad("no name");

	n.name = name;

	if (!row(doc["spawn"], n.spawn) || !unit(n.spawn))
		return bad("bad spawn");

	double kill = 0.0;

	if (doc["kill"].get_double().get(kill) || !(kill < n.spawn.y))
		return bad("kill is not a height below the spawn");

	n.fall = static_cast<float>(n.spawn.y - kill);

	simdjson::ondemand::array finish;

	if (doc["finish"].get_array().get(finish))
		return bad("no finish");

	for (auto r : finish) {
		if (!row(r, n.finish.emplace_back()))
			return bad("bad finish point");
	}

	simdjson::ondemand::array nitro;

	if (const auto e = doc["nitro"].get_array().get(nitro); !e) {
		for (auto r : nitro) {
			if (!row(r, n.nitro.emplace_back()))
				return bad("bad nitro point");
		}
	} else if (e != simdjson::NO_SUCH_FIELD) {
		return bad("nitro is not a list");
	}

	simdjson::ondemand::array boxes;

	if (doc["boxes"].get_array().get(boxes))
		return bad("no boxes");

	for (auto r : boxes) {
		tbox& b = n.box.emplace_back();

		if (!row(r, b) || !unit(b))
			return bad("bad box");
	}

	if (n.box.empty())
		return bad("no boxes");

	trhash(n);
	t = std::move(n);
	return true;
}

void race::trflat(track& t) noexcept {
	t.name = "flat";
	t.box = {
		tbox{1, 0.0f, -0.25f, 900.0f, 0.0f, 0.0f, 0.0f, 1.0f, 100.0f, 0.25f, 1000.0f},
		tbox{2, 0.0f, 2.87f, 600.0f, -0.10452846f, 0.0f, 0.0f, 0.9945219f, 6.0f, 0.25f, 15.0f},
	};
	t.finish = {tpoint{0.0f, 1.0f, 1500.0f}};
	t.nitro = {tpoint{0.0f, 1.0f, 300.0f}};
	t.spawn = tpose{0.0f, 0.6f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
	t.fall = 50.0f;
	trhash(t);
}

void race::trwall(track& t) noexcept {
	trflat(t);
	t.name = "wall";
	t.finish.clear();
	t.nitro.clear();
	t.box.resize(1);
	t.box.append_range(std::views::iota(1u, 88u) | std::views::transform([](uint32_t i) static noexcept {
						   return tbox{2,
									   6.25f - 0.03f * static_cast<float>(i & 1),
									   2.0f,
									   50.0f + 20.0f * static_cast<float>(i),
									   0.0f,
									   0.0f,
									   0.0f,
									   1.0f,
									   0.25f,
									   2.0f,
									   10.0f};
					   }));
	trhash(t);
}
