#include <client/race/tune.hpp>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_log.h>
#include <simdjson.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <string_view>
#include <utility>

namespace {

	simdjson::error_code ofields(auto&& v, auto&& fn) noexcept {
		simdjson::ondemand::object o;

		if (const auto e = v.get_object().get(o))
			return e;

		for (auto r : o) {
			std::string_view name;

			if (const auto e = r.unescaped_key().get(name))
				return e;

			if (const auto e = fn(name, r.value()))
				return e;
		}

		return simdjson::SUCCESS;
	}

	simdjson::error_code aitems(auto&& v, auto&& fn) noexcept {
		simdjson::ondemand::array a;

		if (const auto e = v.get_array().get(a))
			return e;

		for (auto r : a) {
			if (const auto e = r.error())
				return e;

			if (const auto e = fn(r))
				return e;
		}

		return simdjson::SUCCESS;
	}

}

bool race::cfload(const char* path, conf& c) noexcept {
	c = {};

	const auto bad = [path](const char* why) noexcept {
		SDL_Log("race: %s: %s", path, why);
		return false;
	};

	const auto skip = [path](std::string_view name) noexcept {
		SDL_Log("race: %s: unknown name %.*s", path, static_cast<int>(name.size()), name.data());
		return simdjson::SUCCESS;
	};

	simdjson::padded_string text;
	simdjson::ondemand::parser parser;
	simdjson::ondemand::document doc;

	if (const auto e = simdjson::padded_string::load(path).get(text))
		return !SDL_GetPathInfo(path, nullptr) || bad(simdjson::error_message(e));

	if (const auto e = parser.iterate(text).get(doc))
		return bad(simdjson::error_message(e));

	conf n;

	const auto tune = [&](std::string_view name, auto v) noexcept {
		const auto f = std::ranges::find(TF, name, &tfield::name);

		if (f == TF.end())
			return skip(name);

		double x = 0.0;
		const auto e = v.get_double().get(x);

		n.tun.*f->m = static_cast<float>(std::clamp(x, double{f->lo}, double{f->hi}));
		return e;
	};

	const auto model = [&](auto v) noexcept {
		uint64_t m = 0;

		if (const auto e = v.get_uint64().get(m))
			return e;

		if (!std::in_range<uint32_t>(m))
			return simdjson::NUMBER_OUT_OF_RANGE;

		n.rmodels.push_back(static_cast<uint32_t>(m));
		return simdjson::SUCCESS;
	};

	const auto piece = [&](auto v) noexcept {
		uint64_t m = 0;
		std::array<double, 3> x{};
		uint32_t k = 0;
		bool ok = true;

		const auto e = aitems(v, [&](auto i) noexcept {
			ok = ok && k < 4 && !(k == 0 ? i.get_uint64().get(m) : i.get_double().get(x[k - 1]));
			++k;
			return simdjson::SUCCESS;
		});

		if (e && e != simdjson::INCORRECT_TYPE)
			return e;

		if (ok && k == 4 && std::in_range<uint32_t>(m))
			n.rpieces.push_back({static_cast<uint32_t>(m), static_cast<float>(x[0]), static_cast<float>(x[1]), static_cast<float>(x[2])});
		else
			SDL_Log("race: %s: a piece is not [model,x,y,z], skipping it", path);

		return simdjson::SUCCESS;
	};

	const auto root = [&](std::string_view name, auto v) noexcept {
		if (name == "tune")
			return ofields(v, tune);

		if (name == "models")
			return aitems(v, model);

		if (name == "pieces")
			return aitems(v, piece);

		if (name != "track")
			return skip(name);

		std::string_view s;
		const auto e = v.get_string().get(s);

		n.track = s;
		return e;
	};

	if (const auto e = ofields(doc, root))
		return bad(simdjson::error_message(e));

	if (!doc.at_end())
		return bad("text after the last brace");

	c = std::move(n);
	return true;
}

bool race::cfsave(const char* path, const conf& c) noexcept {
	std::string s = "{\"track\":\"";

	for (const char ch : c.track) {
		if (ch == '"' || ch == '\\')
			s += '\\';

		s += ch;
	}

	s += "\",\n\"tune\":{";

	const auto put = [&s](auto x) noexcept {
		char num[16];
		s.append(num, std::to_chars(num, num + sizeof num, x).ptr);
	};

	for (const char* sep = "\n"; const tfield& f : TF) {
		s.append(std::exchange(sep, ",\n")).append(1, '"').append(f.name).append("\":");
		put(c.tun.*f.m);
	}

	s += "\n},\n\"models\":[";

	for (const char* sep = ""; const uint32_t m : c.rmodels) {
		s += std::exchange(sep, ",");
		put(m);
	}

	s += "],\n\"pieces\":[";

	for (const char* sep = "["; const auto& [m, x, y, z] : c.rpieces) {
		s += std::exchange(sep, ",[");
		put(m);

		for (const float v : {x, y, z}) {
			s += ',';
			put(v);
		}

		s += ']';
	}

	s += "]}";

	const std::string tmp = std::string{path} + ".tmp";
	return SDL_SaveFile(tmp.c_str(), s.data(), s.size()) && SDL_RenamePath(tmp.c_str(), path);
}
