#pragma once
#include <SDL3/SDL_log.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <core/rvk.hpp>
#include <cstdint>
#include <functional>
#include <inplace_vector>
#include <limits>
#include <mdspan>
#include <numbers>
#include <ranges>
#include <span>
#include <vector>

struct envset {
	std::array<glm::vec4, ENVLIGHTS> dir{};
	std::array<glm::vec4, ENVLIGHTS> col{};
	uint32_t n = 0;
};
inline envset g_env{};

struct elight {
	float amount = 0.6f;
	uint32_t dirs = ENVLIGHTS;
};
inline elight g_light{};

inline double elum(const auto& c) noexcept {
	return 0.2126 * c.x + 0.7152 * c.y + 0.0722 * c.z;
}

inline void epick(const float* px, uint32_t w, uint32_t h) {
	struct region {
		glm::uvec2 lo{};
		glm::uvec2 hi{};
		glm::dvec3 col{};
		glm::dvec4 sum{};
		double spread = 0.0;
		int axis = 0;
		uint32_t cut = 0;
	};

	constexpr double pi = std::numbers::pi;
	const double area = 2.0 * pi * pi / (static_cast<double>(w) * h);
	const std::mdspan<const float, std::extents<size_t, std::dynamic_extent, std::dynamic_extent, 3>> img{px, h, w};

	const auto trig = [](uint32_t n, double from, double turn) {
		const auto at = [=](uint32_t i) {
			const double a = from + turn * (i + 0.5) / n;
			return glm::dvec2{std::cos(a), std::sin(a)};
		};
		return std::views::iota(0u, n) | std::views::transform(at) | std::ranges::to<std::vector>();
	};
	const auto ring = trig(w, -pi, 2.0 * pi);
	const auto arc = trig(h, 0.0, pi);

	const auto spread = [](const glm::dvec4& s) { return s.w > 0.0 ? s.w - (s.x * s.x + s.y * s.y + s.z * s.z) / s.w : 0.0; };

	std::vector<glm::dvec4> line(w + h);
	const auto scan = [&](glm::uvec2 lo, glm::uvec2 hi) {
		region r{.lo = lo, .hi = hi};
		std::ranges::fill(line, glm::dvec4{});

		for (uint32_t y = lo.y; y < hi.y; ++y) {
			const double up = arc[y].x, side = arc[y].y;

			for (uint32_t x = lo.x; x < hi.x; ++x) {
				const glm::dvec3 light = glm::dvec3{img[y, x, 0], img[y, x, 1], img[y, x, 2]} * (area * side);
				const glm::dvec4 s = glm::dvec4{side * ring[x].x, up, side * ring[x].y, 1.0} * elum(light);
				line[x] += s;
				line[w + y] += s;
				r.col += light;
			}

			r.sum += line[w + y];
		}
		r.spread = spread(r.sum);

		double least = std::numeric_limits<double>::max();
		for (const int a : {0, 1}) {
			glm::dvec4 run{};

			for (uint32_t i = lo[a] + 1; i < hi[a]; ++i) {
				run += line[a * w + i - 1];

				if (const double both = spread(run) + spread(r.sum - run); both < least) {
					least = both;
					r.axis = a;
					r.cut = i;
				}
			}
		}

		return r;
	};

	std::inplace_vector<region, ENVLIGHTS> regs;
	regs.push_back(scan({0u, 0u}, {w, h}));
	const double stop = 0.001 * regs.front().sum.w;

	while (regs.size() < ENVLIGHTS) {
		const auto top = std::ranges::max_element(regs, {}, &region::spread);
		if (!(top->spread > stop))
			break;

		const region r = *top;
		glm::uvec2 end = r.hi, next = r.lo;
		end[r.axis] = next[r.axis] = r.cut;

		*top = scan(r.lo, end);
		regs.push_back(scan(next, r.hi));
	}

	std::ranges::sort(regs, std::greater{}, [](const region& r) { return r.sum.w; });

	g_env = {};
	for (const region& r : regs)
		if (const glm::dvec3 v{r.sum}; glm::dot(v, v) > 0.0) {
			g_env.dir[g_env.n] = glm::vec4{glm::normalize(v), 0.0f};
			g_env.col[g_env.n++] = glm::vec4{r.col, 0.0f};
		}
}

inline void escale(glm::vec3 flat) {
	const auto lights = std::views::zip(g_env.dir, g_env.col) | std::views::take(g_env.n);
	const auto lit = [&](const glm::dvec3& nor) {
		double sum = 0.0;
		for (const auto& [dir, col] : lights)
			sum += elum(col) * std::max(0.0, glm::dot(nor, glm::dvec3{dir}));

		return sum;
	};

	glm::dvec3 way{};
	double all = 0.0, most = 0.0;
	for (const auto& [dir, col] : lights) {
		way += glm::dvec3{dir} * elum(col);
		all += elum(col);
		most = std::max(most, lit(glm::dvec3{dir}));
	}

	if (glm::dot(way, way) > 0.0)
		most = std::max(most, lit(glm::normalize(way)));

	const double share = all > 0.0 ? 100.0 * elum(g_env.col[0]) / all : 0.0;

	if (most > 0.0) {
		const float scale = static_cast<float>(elum(flat) / most);
		for (auto [_, col] : lights)
			col *= scale;
	} else {
		g_env.n = 0;
	}

	SDL_Log("[rview2] env map: %u lights, the strongest has %.0f %% and stands %.0f degrees above the horizon",
			g_env.n,
			share,
			glm::degrees(std::asin(static_cast<double>(g_env.dir[0].y))));
}
