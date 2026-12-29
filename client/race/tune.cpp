#include <client/race/tune.hpp>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_log.h>
#include <simdjson.h>
#include <algorithm>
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

	const auto root = [&](std::string_view name, auto v) noexcept {
		if (name == "tune")
			return ofields(v, tune);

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

	for (const char* sep = "\n"; const tfield& f : TF) {
		char num[16];
		const auto [end, _] = std::to_chars(num, num + sizeof num, c.tun.*f.m);

		s.append(std::exchange(sep, ",\n")).append(1, '"').append(f.name).append("\":").append(num, end);
	}

	s += "\n}}";

	const std::string tmp = std::string{path} + ".tmp";
	return SDL_SaveFile(tmp.c_str(), s.data(), s.size()) && SDL_RenamePath(tmp.c_str(), path);
}
