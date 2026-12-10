#include <client/arpg/sim.hpp>
#include <simdjson.h>
#include <SDL3/SDL.h>
#include <cstdio>
#include <string_view>

namespace {

	bool split(std::string_view key, std::array<std::string_view, 5>& part, uint32_t& n) noexcept {
		n = 0;

		if (key.empty())
			return false;

		size_t p = 0;

		for (;;) {
			if (n == 5)
				return false;

			const size_t dot = key.find('.', p);

			if (dot == std::string_view::npos) {
				if (p == key.size())
					return false;

				part[n++] = key.substr(p);
				return true;
			}

			if (dot == p)
				return false;

			part[n++] = key.substr(p, dot - p);
			p = dot + 1;
		}
	}

	bool index(std::string_view s, uint32_t n, uint32_t& out) noexcept {
		if (s.empty() || s.size() > 3)
			return false;

		uint32_t v = 0;

		for (const char c : s) {
			if (c < '0' || c > '9')
				return false;

			v = v * 10u + static_cast<uint32_t>(c - '0');
		}

		if (v >= n)
			return false;

		out = v;
		return true;
	}

	const char* getf(simdjson::ondemand::value& v, float& out) noexcept {
		double d = 0.0;

		if (v.get_double().get(d))
			return "not a number";

		out = static_cast<float>(d);
		return nullptr;
	}

	const char* geti(simdjson::ondemand::value& v, int32_t& out) noexcept {
		simdjson::ondemand::json_type jt;

		if (v.type().get(jt) || jt != simdjson::ondemand::json_type::number)
			return "not a number";

		int64_t x = 0;

		if (v.get_int64().get(x) || x < INT32_MIN || x > INT32_MAX)
			return "not a whole number in range";

		out = static_cast<int32_t>(x);
		return nullptr;
	}

	const char* getu(simdjson::ondemand::value& v, uint32_t& out) noexcept {
		simdjson::ondemand::json_type jt;

		if (v.type().get(jt) || jt != simdjson::ondemand::json_type::number)
			return "not a number";

		uint64_t x = 0;

		if (v.get_uint64().get(x) || x > UINT32_MAX)
			return "not a whole number in range";

		out = static_cast<uint32_t>(x);
		return nullptr;
	}

	const char* tkey(std::string_view key, simdjson::ondemand::value& v, arpg::tuning& t) noexcept {
		std::array<std::string_view, 5> part{};
		uint32_t n = 0;

		if (!split(key, part, n))
			return "unknown key";

		uint32_t i = 0, j = 0;

#define TKF(x)                                                                                                                                       \
	if (f == #x)                                                                                                                                     \
		return getf(v, row.x);
#define TKI(x)                                                                                                                                       \
	if (f == #x)                                                                                                                                     \
		return geti(v, row.x);
#define TKU(x)                                                                                                                                       \
	if (f == #x)                                                                                                                                     \
		return getu(v, row.x);

		if (n == 1) {
			const std::string_view f = part[0];
			auto& row = t;
			ARPG_TSCALAR(TKF, TKI, TKU)
		} else if (n == 2) {
			if (part[0] == "vprice")
				return index(part[1], 3, i) ? geti(v, t.vprice[i]) : "index out of range";
			if (part[0] == "vrarw")
				return index(part[1], 3, i) ? getu(v, t.vrarw[i]) : "index out of range";

			if (part[0] == "bmask")
				return index(part[1], 3, i) ? getu(v, t.bmask[i]) : "index out of range";

			if (part[0] == "lvlxp")
				return index(part[1], arpg::NLEVEL, i) ? getu(v, t.lvlxp[i]) : "index out of range";

			if (part[0] == "khaz")
				return index(part[1], arpg::NKIND, i) ? getu(v, t.khaz[i]) : "index out of range";
		} else if (n == 3) {
			if (part[0] == "kind") {
				if (!index(part[1], arpg::NKIND, i))
					return "index out of range";

				const std::string_view f = part[2];
				auto& row = t.kind[i];
				ARPG_TKIND(TKF, TKI, TKU)
				return "unknown key";
			}

			if (part[0] == "atk") {
				if (!index(part[1], arpg::NKIND, i))
					return "index out of range";

				const std::string_view f = part[2];
				auto& row = t.atk[i];
				ARPG_TATTACK(TKF, TKI, TKU)
				return "unknown key";
			}

			if (part[0] == "aff") {
				if (!index(part[1], arpg::NAFF, i))
					return "index out of range";

				const std::string_view f = part[2];
				auto& row = t.aff[i];
				ARPG_TAFFIX(TKF, TKI, TKU)
				return "unknown key";
			}

			if (part[0] == "hk") {
				if (!index(part[1], arpg::NHKIND, i))
					return "index out of range";

				const std::string_view f = part[2];
				auto& row = t.hk[i];
				ARPG_THKIND(TKF, TKI, TKU)
				return "unknown key";
			}

			if (part[0] == "node") {
				if (!index(part[1], arpg::NNODE, i))
					return "index out of range";
				const std::string_view f = part[2];
				auto& row = t.node[i];
				ARPG_TNODE(TKF, TKI, TKU)
				return "unknown key";
			}

			if (part[0] == "eres")
				return index(part[1], arpg::NKIND, i) && index(part[2], arpg::NELEM, j) ? geti(v, t.eres[i][j]) : "index out of range";

			if (part[0] == "enc" && part[2] == "n")
				return index(part[1], arpg::NENC, i) ? getu(v, t.enc[i].n) : "index out of range";
		} else if (n == 5 && part[0] == "enc" && part[2] == "pt") {
			if (!index(part[1], arpg::NENC, i) || !index(part[3], arpg::NSPAWN, j))
				return "index out of range";

			const std::string_view f = part[4];
			auto& row = t.enc[i].pt[j];
			ARPG_TPOINT(TKF, TKI, TKU)
			return "unknown key";
		}

#undef TKF
#undef TKI
#undef TKU

		return "unknown key";
	}

}

bool arpg::tload(const char* path, tuning& t) noexcept {
	if (!path) {
		SDL_Log("arpg: tuning file %s: %s", "(null)", "cannot be read");
		return false;
	}

	simdjson::padded_string j;

	if (simdjson::padded_string::load(path).get(j)) {
		SDL_Log("arpg: tuning file %s: %s", path, "cannot be read");
		return false;
	}

	simdjson::ondemand::parser p;
	simdjson::ondemand::document d;
	simdjson::ondemand::object obj;

	if (p.iterate(j).get(d) || d.get_object().get(obj)) {
		SDL_Log("arpg: tuning file %s: %s", path, "not a JSON object");
		return false;
	}

	arpg::tuning n = t;

	for (auto r : obj) {
		std::string_view key;
		simdjson::ondemand::value value;

		if (r.error() || r.unescaped_key().get(key) || r.value().get(value)) {
			SDL_Log("arpg: tuning file %s: %s", path, "not valid JSON");
			return false;
		}

		if (const char* why = tkey(key, value, n)) {
			SDL_Log("arpg: tuning file %s: %.*s: %s", path, static_cast<int>(key.size()), key.data(), why);
			return false;
		}
	}

	if (!d.at_end()) {
		SDL_Log("arpg: tuning file %s: %s", path, "not valid JSON");
		return false;
	}

	t = n;
	return true;
}

bool arpg::tsave(const char* path, const tuning& t) noexcept {
	if (!path) {
		SDL_Log("arpg: tuning file %s: %s", "(null)", "cannot be written");
		return false;
	}

	std::FILE* f = std::fopen(path, "wb");

	if (!f) {
		SDL_Log("arpg: tuning file %s: %s", path, "cannot be written");
		return false;
	}

	std::fputs("{\n", f);

	bool first = true;
	char prefix[32] = "";
	char key[64] = "";

	auto putf = [&](const char* k, float v) noexcept {
		std::fprintf(f, "%s  \"%s\": %.9g", first ? "" : ",\n", k, static_cast<double>(v));
		first = false;
	};
	auto puti = [&](const char* k, int32_t v) noexcept {
		std::fprintf(f, "%s  \"%s\": %d", first ? "" : ",\n", k, static_cast<int>(v));
		first = false;
	};
	auto putu = [&](const char* k, uint32_t v) noexcept {
		std::fprintf(f, "%s  \"%s\": %u", first ? "" : ",\n", k, static_cast<unsigned>(v));
		first = false;
	};

#define TSF(x)                                                                                                                                       \
	{                                                                                                                                                \
		std::snprintf(key, sizeof(key), "%s%s", prefix, #x);                                                                                         \
		putf(key, row.x);                                                                                                                            \
	}
#define TSI(x)                                                                                                                                       \
	{                                                                                                                                                \
		std::snprintf(key, sizeof(key), "%s%s", prefix, #x);                                                                                         \
		puti(key, row.x);                                                                                                                            \
	}
#define TSU(x)                                                                                                                                       \
	{                                                                                                                                                \
		std::snprintf(key, sizeof(key), "%s%s", prefix, #x);                                                                                         \
		putu(key, row.x);                                                                                                                            \
	}

	{
		const auto& row = t;
		ARPG_TSCALAR(TSF, TSI, TSU)
	}

	for (uint32_t i = 0; i < arpg::NKIND; ++i) {
		std::snprintf(prefix, sizeof(prefix), "kind.%u.", static_cast<unsigned>(i));
		const auto& row = t.kind[i];
		ARPG_TKIND(TSF, TSI, TSU)
	}

	for (uint32_t i = 0; i < arpg::NKIND; ++i) {
		std::snprintf(prefix, sizeof(prefix), "atk.%u.", static_cast<unsigned>(i));
		const auto& row = t.atk[i];
		ARPG_TATTACK(TSF, TSI, TSU)
	}

	for (uint32_t i = 0; i < arpg::NAFF; ++i) {
		std::snprintf(prefix, sizeof(prefix), "aff.%u.", static_cast<unsigned>(i));
		const auto& row = t.aff[i];
		ARPG_TAFFIX(TSF, TSI, TSU)
	}

	for (uint32_t i = 0; i < arpg::NHKIND; ++i) {
		std::snprintf(prefix, sizeof(prefix), "hk.%u.", static_cast<unsigned>(i));
		const auto& row = t.hk[i];
		ARPG_THKIND(TSF, TSI, TSU)
	}

	for (uint32_t i = 0; i < 3; ++i) {
		std::snprintf(key, sizeof(key), "rarw.%u", static_cast<unsigned>(i));
		putu(key, t.rarw[i]);
	}

	for (uint32_t i = 0; i < 3; ++i) {
		std::snprintf(key, sizeof(key), "bmask.%u", static_cast<unsigned>(i));
		putu(key, t.bmask[i]);
	}

	for (uint32_t i = 0; i < arpg::NLEVEL; ++i) {
		std::snprintf(key, sizeof(key), "lvlxp.%u", static_cast<unsigned>(i));
		putu(key, t.lvlxp[i]);
	}

	for (uint32_t i = 0; i < arpg::NKIND; ++i) {
		std::snprintf(key, sizeof(key), "khaz.%u", static_cast<unsigned>(i));
		putu(key, t.khaz[i]);
	}

	for (uint32_t k = 0; k < arpg::NKIND; ++k) {
		for (uint32_t j = 0; j < arpg::NELEM; ++j) {
			std::snprintf(key, sizeof(key), "eres.%u.%u", static_cast<unsigned>(k), static_cast<unsigned>(j));
			puti(key, t.eres[k][j]);
		}
	}

	for (uint32_t i = 0; i < arpg::NNODE; ++i) {
		std::snprintf(prefix, sizeof(prefix), "node.%u.", static_cast<unsigned>(i));
		const auto& row = t.node[i];
		ARPG_TNODE(TSF, TSI, TSU)
	}
	for (uint32_t i = 0; i < 3; ++i) {
		std::snprintf(key, sizeof(key), "vprice.%u", static_cast<unsigned>(i));
		puti(key, t.vprice[i]);
	}
	for (uint32_t i = 0; i < 3; ++i) {
		std::snprintf(key, sizeof(key), "vrarw.%u", static_cast<unsigned>(i));
		putu(key, t.vrarw[i]);
	}

	for (uint32_t e = 0; e < arpg::NENC; ++e) {
		std::snprintf(key, sizeof(key), "enc.%u.n", static_cast<unsigned>(e));
		putu(key, t.enc[e].n);

		const uint32_t m = t.enc[e].n < arpg::NSPAWN ? t.enc[e].n : arpg::NSPAWN;

		for (uint32_t i = 0; i < m; ++i) {
			std::snprintf(prefix, sizeof(prefix), "enc.%u.pt.%u.", static_cast<unsigned>(e), static_cast<unsigned>(i));
			const auto& row = t.enc[e].pt[i];
			ARPG_TPOINT(TSF, TSI, TSU)
		}
	}

#undef TSF
#undef TSI
#undef TSU

	std::fputs("\n}\n", f);

	const bool err = std::ferror(f) != 0;

	if (std::fclose(f) != 0 || err) {
		SDL_Log("arpg: tuning file %s: %s", path, "cannot be written");
		return false;
	}

	return true;
}
