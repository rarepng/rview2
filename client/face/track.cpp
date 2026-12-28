#include <client/face/track.hpp>
#include <dbg/trace.hpp>
#include <SDL3/SDL.h>
#include <onnxruntime_c_api.h>
#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <numeric>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>

namespace face {
	namespace {
		struct euro {
			float lo;
			float k;
		};

		constexpr euro ESHAPE{1.5f, 2.0f};
		constexpr euro EROT{1.0f, 3.0f};
		constexpr euro EPOS{1.0f, 3.0f};

		constexpr int DN = 128;
		constexpr int MN = 256;
		constexpr int NBOX = 896;
		constexpr int NPTS = 478;
		constexpr int NFEED = 146;
		constexpr int NCALM = 30;
		constexpr int NTURN = 10;
		constexpr float GROW = 1.5f;
		constexpr float SURE = 0.0f;
		constexpr uint8_t FRESH = 4;
		constexpr uint64_t EARLY = 2'000'000;
		constexpr uint64_t RETRY = 2'000'000'000;
		constexpr size_t PREFIX = std::string_view("SDL_PIXELFORMAT_").size();

		constexpr std::array FEED{0,   1,	4,	 5,	  6,   7,	8,	 10,  13,  14,	17,	 21,  33,  37,	39,	 40,  46,  52,	53,	 54,  55,
								  58,  61,	63,	 65,  66,  67,	70,	 78,  80,  81,	82,	 84,  87,  88,	91,	 93,  95,  103, 105, 107, 109,
								  127, 132, 133, 136, 144, 145, 146, 148, 149, 150, 152, 153, 154, 155, 157, 158, 159, 160, 161, 162, 163,
								  168, 172, 173, 176, 178, 181, 185, 191, 195, 197, 234, 246, 249, 251, 263, 267, 269, 270, 276, 282, 283,
								  284, 285, 288, 291, 293, 295, 296, 297, 300, 308, 310, 311, 312, 314, 317, 318, 321, 323, 324, 332, 334,
								  336, 338, 356, 361, 362, 365, 373, 374, 375, 377, 378, 379, 380, 381, 382, 384, 385, 386, 387, 388, 389,
								  390, 397, 398, 400, 402, 405, 409, 415, 454, 466, 468, 469, 470, 471, 472, 473, 474, 475, 476, 477};
		static_assert(FEED.size() == NFEED);

		constexpr std::array STIFF{4, 5, 6, 10, 21, 33, 54, 67, 109, 127, 133, 162, 168, 195, 197, 234, 251, 263, 284, 297, 338, 356, 362, 389, 454};
		constexpr size_t EARR = std::ranges::find(STIFF, 234) - STIFF.begin();
		constexpr size_t EARL = std::ranges::find(STIFF, 454) - STIFF.begin();
		static_assert(EARR < STIFF.size() && EARL < STIFF.size());

		constexpr auto slip = [](const auto& t) -> size_t {
			return std::ranges::adjacent_find(t, [](int a, int b) { return a < 0 || b <= a || b >= NPTS; }) - t.begin();
		};
		static_assert(slip(FEED) == FEED.size());
		static_assert(slip(STIFF) == STIFF.size());

		enum struct rim : uint8_t { black, edge };

		struct quad {
			float x;
			float y;
			float side;
			float ang;
		};

		struct still {
			std::array<glm::vec3, STIFF.size()> v;
			glm::vec3 c;
			float size;
			float ears;
		};

		struct tracker {
			fpose out{};
			quad spot{};
			still calm{};
			still sum{};
			glm::quat last{};
			int left{};
			bool ready{};
			bool on{};
			bool broke{};
		};

		struct alignas(64) cell {
			fpose p;
		};

		struct net {
			OrtSession* ses{};
			std::array<char*, 4> name{};
			std::array<OrtValue*, 4> val{};
			size_t n{};
		};

		struct want {
			float* buf;
			size_t n;
			size_t rank;
			std::array<int64_t, 4> dim;

			template <size_t N, std::same_as<int>... D> consteval want(float (&b)[N], D... d) : buf(b), n(N), rank(sizeof...(D)), dim{d...} {
				if (rank && (1uz * ... * d) != N)
					std::unreachable();
			}
		};

		struct dims {
			std::array<int64_t, 8> at{};
			size_t rank{};
			size_t n{};
		};

		const glm::quat UNIT(1.0f, glm::vec3(0.0f));

		alignas(64) float dpix[DN * DN * 3];
		alignas(64) float dbox[NBOX * 16];
		alignas(64) float dsure[NBOX];
		alignas(64) float mpix[MN * MN * 3];
		alignas(64) float mpts[NPTS * 3];
		alignas(64) float msure[1];
		alignas(64) float tongue[1];
		alignas(64) float sxy[NFEED * 2];
		alignas(64) float sout[NSHAPES];
		std::array<glm::vec3, NPTS> pts;
		tracker trk;

		std::array<cell, 3> cells;
		alignas(64) std::atomic<uint8_t> post{1};
		alignas(64) uint8_t wr{0};
		alignas(64) uint8_t rd{2};

		std::jthread worker;
		std::atomic<fstate> phase{fstate::off};
		std::atomic<bool> again{false};
		std::atomic<bool> gone{false};
		std::atomic<SDL_CameraID> eye{0};

		const OrtApi* api{};
		OrtEnv* env{};
		OrtSessionOptions* opts{};
		OrtMemoryInfo* mem{};
		OrtAllocator* heap{};
		net finder;
		net mesher;
		net shaper;

		bool good(OrtStatus* s, const char* who = "onnxruntime") {
			if (!s)
				return true;
			std::printf("face: %s: %s\n", who, api->GetErrorMessage(s));
			api->ReleaseStatus(s);
			return false;
		}

		dims omeasure(OrtTypeInfo* ti) {
			dims d;
			const OrtTensorTypeAndShapeInfo* si = nullptr;
			ONNXTensorElementDataType ty = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
			const bool ok = good(api->CastTypeInfoToTensorInfo(ti, &si)) && si && good(api->GetTensorElementType(si, &ty)) &&
							ty == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT && good(api->GetDimensionsCount(si, &d.rank)) && d.rank <= d.at.size() &&
							good(api->GetDimensions(si, d.at.data(), d.rank));

			api->ReleaseTypeInfo(ti);
			if (!ok)
				return {};

			d.n = 1;
			for (size_t i = 0; i < d.rank; ++i) {
				d.at[i] = std::max<int64_t>(d.at[i], 1);
				d.n *= static_cast<size_t>(d.at[i]);
			}
			return d;
		}

		bool fits(const want& w, const dims& d) {
			return d.n == w.n && (!w.rank || (d.rank == w.rank && std::equal(w.dim.begin(), w.dim.begin() + w.rank, d.at.begin())));
		}

		bool obind(net& m, size_t i, const char* path, std::initializer_list<want> ws, uint32_t& left) {
			const auto name = i ? api->SessionGetOutputName : api->SessionGetInputName;
			const auto type = i ? api->SessionGetOutputTypeInfo : api->SessionGetInputTypeInfo;
			const size_t k = i ? i - 1 : 0;
			OrtTypeInfo* ti = nullptr;

			if (!good(name(m.ses, k, heap, &m.name[i]), path) || !good(type(m.ses, k, &ti), path))
				return false;

			const dims d = omeasure(ti);
			uint32_t bit = 1;

			for (const want& w : ws) {
				if ((left & bit) && fits(w, d)) {
					left ^= bit;
					return good(api->CreateTensorWithDataAsOrtValue(
									mem, w.buf, w.n * sizeof(float), d.at.data(), d.rank, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &m.val[i]),
								path);
				}
				bit <<= 1;
			}

			std::string s;
			for (size_t j = 0; j < d.rank; ++j)
				s += (j ? "x" : "") + std::to_string(d.at[j]);
			std::printf("face: %s: %s is %s, the tracker can't use that\n", path, m.name[i], s.empty() ? "no float tensor" : s.c_str());
			return false;
		}

		bool oload(net& m, const char* path, const want& in, std::initializer_list<want> outs) {
			size_t len = 0;
			void* const raw = SDL_LoadFile(path, &len);

			if (!raw) {
				std::printf("face: %s: %s\n", path, SDL_GetError());
				return false;
			}

			const bool up = good(api->CreateSessionFromArray(env, raw, len, opts, &m.ses), path);
			SDL_free(raw);

			size_t ni = 0;
			if (!up || !good(api->SessionGetInputCount(m.ses, &ni), path) || !good(api->SessionGetOutputCount(m.ses, &m.n), path))
				return false;
			if (ni != 1 || m.n != outs.size()) {
				std::printf("face: %s has %zu inputs and %zu outputs instead of 1 and %zu\n", path, ni, m.n, outs.size());
				return false;
			}

			uint32_t left = 1;
			bool ok = obind(m, 0, path, {in}, left);

			left = (1u << outs.size()) - 1;
			for (size_t i = 1; ok && i <= m.n; ++i)
				ok = obind(m, i, path, outs, left);
			return ok;
		}

		bool oinit() {
			if (!api) {
				constexpr const char* LIB = std::is_same_v<ORTCHAR_T, wchar_t> ? "onnxruntime.dll" : "libonnxruntime.so";
				const char* const base = SDL_GetBasePath();
				SDL_SharedObject* const lib = base ? SDL_LoadObject((std::string(base) + LIB).c_str()) : nullptr;
				const auto root = lib ? reinterpret_cast<decltype(&OrtGetApiBase)>(SDL_LoadFunction(lib, "OrtGetApiBase")) : nullptr;

				if (!root) {
					std::printf("face: %s\n", SDL_GetError());
					return false;
				}

				api = root()->GetApi(ORT_API_VERSION);
				if (!api) {
					std::printf("face: %s is version %s and has no api %d\n", LIB, root()->GetVersionString(), ORT_API_VERSION);
					return false;
				}
			}

			return good(api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "face", &env)) && good(api->DisableTelemetryEvents(env)) &&
				   good(api->CreateSessionOptions(&opts)) && good(api->SetIntraOpNumThreads(opts, 1)) && good(api->SetInterOpNumThreads(opts, 1)) &&
				   good(api->SetSessionExecutionMode(opts, ORT_SEQUENTIAL)) && good(api->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_ALL)) &&
				   good(api->AddSessionConfigEntry(opts, "session.intra_op.allow_spinning", "0")) &&
				   good(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem)) && good(api->GetAllocatorWithDefaultOptions(&heap)) &&
				   oload(finder, "resources/face/face_detector.onnx", want(dpix, 1, DN, DN, 3), {want(dbox, 1, NBOX, 16), want(dsure, 1, NBOX, 1)}) &&
				   oload(mesher,
						 "resources/face/face_landmarks_detector.onnx",
						 want(mpix, 1, MN, MN, 3),
						 {want(mpts), want(msure, 1, 1, 1, 1), want(tongue, 1, 1)}) &&
				   oload(shaper, "resources/face/face_blendshapes.onnx", want(sxy, 1, NFEED, 2), {want(sout)});
		}

		void oquit() {
			if (!api)
				return;

			for (net* m : {&finder, &mesher, &shaper}) {
				for (OrtValue* v : m->val)
					api->ReleaseValue(v);
				for (char* s : m->name) {
					if (s)
						(void)good(api->AllocatorFree(heap, s));
				}
				api->ReleaseSession(m->ses);
				*m = {};
			}

			api->ReleaseMemoryInfo(std::exchange(mem, nullptr));
			api->ReleaseSessionOptions(std::exchange(opts, nullptr));
			api->ReleaseEnv(std::exchange(env, nullptr));
		}

		bool orun(net& m) {
			trk.broke = !good(api->Run(m.ses, nullptr, m.name.data(), m.val.data(), 1, m.name.data() + 1, m.n, m.val.data() + 1));
			return !trk.broke;
		}

		template <typename T> uint32_t peek(const uint8_t* p) {
			T v;
			std::memcpy(&v, p, sizeof(v));
			return v;
		}

		template <SDL_PixelFormat F, int N, rim R> void crop(const SDL_Surface& p, const quad& q, float* __restrict dst) {
			constexpr bool isrgb = F == SDL_PIXELFORMAT_XRGB8888;
			constexpr bool isyuy = F == SDL_PIXELFORMAT_YUY2;
			static_assert(isrgb || isyuy || F == SDL_PIXELFORMAT_NV12);
			constexpr int STEP = isrgb ? 4 : isyuy ? 2 : 1;
			constexpr int NEXT = isyuy ? 16 : 8;
			constexpr int UAT = isyuy ? 8 : 0;
			constexpr int VAT = isyuy ? 24 : 8;
			constexpr int HALF = 1 << 15;
			constexpr float LO = N == DN ? -1.0f : 0.0f;
			constexpr float K = (1.0f - LO) / 255.0f;
			constexpr float KY = (isrgb ? K : K * 255.0f / 219.0f) / 65536.0f;
			constexpr float KC = K * 255.0f / 224.0f;
			constexpr float BASE = isrgb ? LO : LO - KY * (16 << 16);
			constexpr float MID = 0.5f - N * 0.5f;
			using word = std::conditional_t<F == SDL_PIXELFORMAT_NV12, uint16_t, uint32_t>;

			const auto fix = [](float v) { return static_cast<int32_t>(std::lrint(v * 65536.0f)); };
			const float cf = std::cos(q.ang) * q.side / N;
			const float sf = std::sin(q.ang) * q.side / N;
			const int32_t c = fix(cf);
			const int32_t s = fix(sf);
			const int32_t mx = ((p.w - 1) << 16) - 1;
			const int32_t my = ((p.h - 1) << 16) - 1;
			const int32_t pitch = p.pitch;
			const uint8_t* const px = static_cast<const uint8_t*>(p.pixels);
			int32_t rx = fix(q.x - 0.5f + MID * (cf - sf));
			int32_t ry = fix(q.y - 0.5f + MID * (cf + sf));

			for (int j = 0; j < N; ++j, rx -= s, ry += c, dst += N * 3) {
				int32_t at[N];
				[[maybe_unused]] int32_t ch[N];
				int32_t fx[N];
				int32_t fy[N];
				uint32_t w[4][N];

				for (int i = 0; i < N; ++i) {
					const int32_t x = std::clamp(rx + i * c, 0, mx);
					const int32_t y = std::clamp(ry + i * s, 0, my);

					at[i] = (y >> 16) * pitch + (x >> 16) * STEP;
					fx[i] = (x >> 8) & 255;
					fy[i] = (y >> 8) & 255;
					if constexpr (isyuy)
						ch[i] = ((y + HALF) >> 16) * pitch + ((x + HALF) >> 17) * 4;
					else if constexpr (!isrgb)
						ch[i] = p.h * pitch + ((y + HALF) >> 17) * ((pitch + 1) & ~1) + ((x + HALF) >> 17) * 2;
				}

				for (int i = 0; i < N; ++i) {
					const uint8_t* const t = px + at[i];

					w[0][i] = peek<word>(t);
					w[1][i] = peek<word>(t + pitch);
					if constexpr (isrgb) {
						w[2][i] = peek<word>(t + STEP);
						w[3][i] = peek<word>(t + pitch + STEP);
					} else {
						w[2][i] = peek<word>(px + ch[i]);
					}
				}

				for (int i = 0; i < N; ++i) {
					const auto lin = [&](int a, int b, int d, int e) {
						const int t = a * 256 + (b - a) * fx[i];
						const int u = d * 256 + (e - d) * fx[i];
						return static_cast<float>(t * 256 + (u - t) * fy[i]) * KY + BASE;
					};
					float r;
					float g;
					float b;

					if constexpr (isrgb) {
						const auto chan = [&](int k) {
							return lin((w[0][i] >> k) & 255, (w[2][i] >> k) & 255, (w[1][i] >> k) & 255, (w[3][i] >> k) & 255);
						};
						r = chan(16);
						g = chan(8);
						b = chan(0);
					} else {
						const float l = lin(w[0][i] & 255, (w[0][i] >> NEXT) & 255, w[1][i] & 255, (w[1][i] >> NEXT) & 255);
						const float u = static_cast<float>(static_cast<int>((w[2][i] >> UAT) & 255) - 128) * KC;
						const float v = static_cast<float>(static_cast<int>((w[2][i] >> VAT) & 255) - 128) * KC;
						r = l + 1.402f * v;
						g = l - 0.344136f * u - 0.714136f * v;
						b = l + 1.772f * u;
					}

					if constexpr (R == rim::black) {
						const bool in = static_cast<uint32_t>(rx + i * c + HALF) < (static_cast<uint32_t>(p.w) << 16) &&
										static_cast<uint32_t>(ry + i * s + HALF) < (static_cast<uint32_t>(p.h) << 16);
						r = in ? r : LO;
						g = in ? g : LO;
						b = in ? b : LO;
					}

					dst[i * 3] = std::clamp(r, LO, 1.0f);
					dst[i * 3 + 1] = std::clamp(g, LO, 1.0f);
					dst[i * 3 + 2] = std::clamp(b, LO, 1.0f);
				}
			}
		}

		bool sane(const quad& q) {
			return q.side > 1.0f && std::abs(q.x) + std::abs(q.y) + std::abs(q.ang) + q.side < 16384.0f;
		}

		constexpr float ease(const euro& e, float gap, float dt) {
			const float w = 2.0f * std::numbers::pi_v<float> * (e.lo * dt + e.k * gap);
			return w / (1.0f + w);
		}

		glm::quat turn(const glm::mat3& a, glm::quat q) {
			for (int i = 0; i < NTURN; ++i) {
				const glm::mat3 r = glm::mat3_cast(q);
				const glm::vec3 w = (glm::cross(r[0], a[0]) + glm::cross(r[1], a[1]) + glm::cross(r[2], a[2])) /
									(std::abs(glm::dot(r[0], a[0]) + glm::dot(r[1], a[1]) + glm::dot(r[2], a[2])) + 1e-9f);
				const float ang = glm::length(w);

				if (ang < 1e-6f)
					break;
				q = glm::normalize(glm::angleAxis(ang, w / ang) * q);
			}
			return q;
		}

		template <SDL_PixelFormat F> bool find(const SDL_Surface& p) {
			ZoneScopedN("face find");
			constexpr int SPLIT = 16 * 16 * 2;
			static_assert(SPLIT + 8 * 8 * 6 == NBOX);
			const quad all{p.w * 0.5f, p.h * 0.5f, static_cast<float>(std::max(p.w, p.h)), 0.0f};

			crop<F, DN, rim::black>(p, all, dpix);
			if (!orun(finder))
				return false;

			const int best = static_cast<int>(std::ranges::max_element(dsure) - dsure);
			if (!(dsure[best] >= SURE))
				return false;

			const bool fine = best < SPLIT;
			const int n = fine ? 16 : 8;
			const int tile = fine ? best / 2 : (best - SPLIT) / 6;
			const float* const b = dbox + best * 16;
			const auto at = [&](int i) {
				return glm::vec2(all.x + ((tile % n + 0.5f) / n + b[i] / DN - 0.5f) * all.side,
								 all.y + ((tile / n + 0.5f) / n + b[i + 1] / DN - 0.5f) * all.side);
			};
			const glm::vec2 mid = at(0);
			const glm::vec2 line = at(6) - at(4);

			trk.spot = {mid.x, mid.y, GROW * std::max(b[2], b[3]) / DN * all.side, std::atan2(line.y, line.x)};
			return sane(trk.spot);
		}

		template <SDL_PixelFormat F> bool take(const SDL_Surface& p) {
			ZoneScopedN("face crop");
			crop<F, MN, rim::edge>(p, trk.spot, mpix);
			return true;
		}

		bool mesh() {
			ZoneScopedN("face mesh");
			if (!orun(mesher) || !(msure[0] >= SURE))
				return false;

			constexpr float BIG = std::numeric_limits<float>::max();
			const quad q = trk.spot;
			const float k = q.side / MN;
			const float c = std::cos(q.ang) * k;
			const float s = std::sin(q.ang) * k;
			glm::vec2 lo(BIG);
			glm::vec2 hi(-BIG);

			for (int i = 0; i < NPTS; ++i) {
				const float u = mpts[i * 3] - MN * 0.5f;
				const float v = mpts[i * 3 + 1] - MN * 0.5f;
				const glm::vec2 at(q.x + u * c - v * s, q.y + u * s + v * c);

				pts[i] = glm::vec3(at, mpts[i * 3 + 2] * k);
				lo = glm::min(lo, at);
				hi = glm::max(hi, at);
			}

			const glm::vec2 mid = (lo + hi) * 0.5f;
			const glm::vec2 size = hi - lo;
			const glm::vec3 line = pts[263] - pts[33];

			trk.spot = {mid.x, mid.y, GROW * std::max(size.x, size.y), std::atan2(line.y, line.x)};
			return sane(trk.spot);
		}

		bool shapes(float dt, bool raw) {
			ZoneScopedN("face shapes");
			for (int i = 0; i < NFEED; ++i) {
				sxy[i * 2] = pts[FEED[i]].x;
				sxy[i * 2 + 1] = pts[FEED[i]].y;
			}
			if (!orun(shaper))
				return false;

			sout[0] = std::clamp(tongue[0], 0.0f, 1.0f);
			for (int i = 0; i < NSHAPES; ++i) {
				float& y = trk.out.shape[i];
				const float gap = sout[i] - y;
				y = raw ? sout[i] : y + gap * ease(ESHAPE, std::abs(gap), dt);
			}
			return true;
		}

		bool pose(float dt, bool raw) {
			ZoneScopedN("face pose");
			constexpr float SHARE = 1.0f / STIFF.size();
			std::array<glm::vec3, STIFF.size()> v;
			glm::vec3 c(0.0f);
			float size = 0.0f;

			for (size_t i = 0; i < v.size(); ++i) {
				const glm::vec3& p = pts[STIFF[i]];
				v[i] = glm::vec3(p.x, -p.y, -p.z);
				c += v[i];
			}
			c *= SHARE;
			for (glm::vec3& p : v) {
				p -= c;
				size += glm::dot(p, p);
			}
			size = std::sqrt(size * SHARE);
			for (glm::vec3& p : v)
				p /= size;

			if (again.exchange(false, std::memory_order_relaxed)) {
				trk.sum = {};
				trk.left = NCALM;
			}

			if (trk.left > 0) {
				for (size_t i = 0; i < v.size(); ++i)
					trk.sum.v[i] += v[i];
				trk.sum.c += c;
				trk.sum.size += size;

				if (--trk.left == 0) {
					constexpr float PART = 1.0f / NCALM;
					trk.calm = trk.sum;
					for (glm::vec3& p : trk.calm.v)
						p *= PART;
					trk.calm.c *= PART;
					trk.calm.size *= PART;
					trk.calm.ears = glm::distance(trk.calm.v[EARR], trk.calm.v[EARL]) * trk.calm.size;
					trk.last = UNIT;
					trk.ready = true;
				}
			}

			glm::quat r = UNIT;
			glm::vec3 d(0.0f);

			if (trk.ready) {
				glm::mat3 a(0.0f);
				for (size_t i = 0; i < v.size(); ++i)
					a += glm::outerProduct(v[i], trk.calm.v[i]);
				trk.last = turn(a, trk.last);
				r = trk.last;
				d = (c - trk.calm.c) / trk.calm.ears;
				d.z = size / trk.calm.size - 1.0f;
			}

			if (raw) {
				trk.out.rot = r;
				trk.out.pos = d;
				return true;
			}

			if (glm::dot(trk.out.rot, r) < 0.0f)
				r = -r;
			const glm::quat gap = r - trk.out.rot;
			const float ang = 4.0f * std::asin(std::min(1.0f, glm::length(gap) * 0.5f));
			const glm::vec3 go = d - trk.out.pos;

			trk.out.rot = glm::normalize(trk.out.rot + gap * ease(EROT, ang, dt));
			trk.out.pos += go * ease(EPOS, glm::length(go), dt);
			return true;
		}

		void send() {
			cells[wr].p = trk.out;
			wr = post.exchange(static_cast<uint8_t>(wr | FRESH), std::memory_order_acq_rel) & 3;
		}

		void lose(uint64_t t, const std::array<float, 5>& ms) {
			if (!std::exchange(trk.out.found, false))
				return;
			trk.out.ms = ms;
			trk.out.t = t;
			send();
		}

		template <SDL_PixelFormat F> void step(const SDL_Surface& p, uint64_t t) {
			std::array<float, 5> ms{};
			const auto timed = [&ms](size_t i, auto&& fn) {
				const uint64_t t0 = SDL_GetTicksNS();
				const bool ok = fn();
				ms[i] = static_cast<float>(SDL_GetTicksNS() - t0) * 1e-6f;
				return ok;
			};

			trk.on = (trk.on || timed(0, [&] { return find<F>(p); })) && timed(1, [&] { return take<F>(p); }) && timed(2, mesh);

			if (!trk.on) {
				lose(t, ms);
				phase.store(fstate::looking, std::memory_order_relaxed);
				return;
			}

			const bool raw = !trk.out.found;
			const float dt = static_cast<float>(std::saturating_sub(t, trk.out.t)) * 1e-9f;

			if (!timed(3, [&] { return shapes(dt, raw); }))
				return;
			timed(4, [&] { return pose(dt, raw); });

			trk.out.ms = ms;
			trk.out.t = t;
			trk.out.found = true;
			send();
			phase.store(fstate::tracking, std::memory_order_relaxed);
		}

		double rate(const SDL_CameraSpec& s) {
			return s.framerate_denominator > 0 ? static_cast<double>(s.framerate_numerator) / s.framerate_denominator : 0.0;
		}

		SDL_CameraSpec cpick(SDL_CameraID id, const fcfg& cfg) {
			SDL_CameraSpec got{SDL_PIXELFORMAT_XRGB8888, SDL_COLORSPACE_SRGB, cfg.w, cfg.h, cfg.fps, 1};
			std::tuple best{INT_MAX, true, 0.0};
			int n = 0;
			SDL_CameraSpec** const all = SDL_GetCameraSupportedFormats(id, &n);

			for (int i = 0; all && i < n; ++i) {
				const SDL_CameraSpec& s = *all[i];
				const bool nv = s.format == SDL_PIXELFORMAT_NV12;
				if ((!nv && s.format != SDL_PIXELFORMAT_YUY2) || rate(s) < cfg.fps - 1)
					continue;

				const std::tuple key{std::abs(s.width - cfg.w) + std::abs(s.height - cfg.h), nv, rate(s)};
				if (key < best) {
					best = key;
					got = s;
				}
			}
			SDL_free(all);
			return got;
		}

		bool SDLCALL onevent(void*, SDL_Event* e) {
			if (e->type == SDL_EVENT_CAMERA_DEVICE_REMOVED && e->cdevice.which == eye.load(std::memory_order_relaxed))
				gone.store(true, std::memory_order_relaxed);
			return true;
		}

		SDL_Camera* copen(const std::stop_token& st, const fcfg& cfg, SDL_CameraSpec& got) {
			int n = 0;
			SDL_CameraID* const ids = SDL_GetCameras(&n);
			if (!ids)
				return nullptr;

			const SDL_CameraID id = cfg.cam < static_cast<uint32_t>(n) ? ids[cfg.cam] : 0;
			SDL_free(ids);
			if (!id) {
				SDL_SetError("no camera %u, SDL lists %d", cfg.cam, n);
				return nullptr;
			}

			got = cpick(id, cfg);
			gone.store(false, std::memory_order_relaxed);
			eye.store(id, std::memory_order_relaxed);

			SDL_Camera* const cam = SDL_OpenCamera(id, &got);
			if (!cam)
				return nullptr;

			int may = SDL_GetCameraPermissionState(cam);
			while (!may && !st.stop_requested()) {
				SDL_Delay(10);
				may = SDL_GetCameraPermissionState(cam);
			}
			if (may <= 0) {
				SDL_CloseCamera(cam);
				SDL_SetError("no permission for camera %u", cfg.cam);
				return nullptr;
			}

			const char* const name = SDL_GetCameraName(id);
			std::printf("face: %s, %s %dx%d, %.2f pictures/s\n",
						name ? name : "camera",
						SDL_GetPixelFormatName(got.format) + PREFIX,
						got.width,
						got.height,
						rate(got));
			return cam;
		}

		void cloop(const std::stop_token& st, SDL_Camera* cam, const SDL_CameraSpec& spec) {
			const auto go = spec.format == SDL_PIXELFORMAT_YUY2	  ? &step<SDL_PIXELFORMAT_YUY2>
							: spec.format == SDL_PIXELFORMAT_NV12 ? &step<SDL_PIXELFORMAT_NV12>
																  : &step<SDL_PIXELFORMAT_XRGB8888>;
			const uint64_t gap = static_cast<uint64_t>(1e9 / std::max(rate(spec), 1.0));
			uint64_t came = 0;
			uint64_t last = 0;
			bool waited = true;

			while (!st.stop_requested() && !gone.load(std::memory_order_relaxed) && !trk.broke) {
				SDL_Surface* pic = nullptr;
				uint64_t t = 0;
				uint64_t ts = 0;

				while (SDL_Surface* s = SDL_AcquireCameraFrame(cam, &ts)) {
					if (pic)
						SDL_ReleaseCameraFrame(cam, pic);
					pic = s;
					t = ts;
				}

				if (!pic) {
					waited = true;
					SDL_Delay(1);
					continue;
				}

				const uint64_t now = SDL_GetTicksNS();
				came = waited ? now : std::min(now, came + (t - last));
				last = t;
				waited = false;

				go(*pic, t);
				SDL_ReleaseCameraFrame(cam, pic);

				if (const uint64_t rest = std::saturating_sub(came + gap - EARLY, SDL_GetTicksNS()))
					SDL_DelayNS(rest);
			}
		}

		void work(std::stop_token st, fcfg cfg) {
			rdebug::set_thread_name("face");
			trk = {};
			trk.out.rot = UNIT;
			trk.last = UNIT;
			trk.left = NCALM;

			if (oinit()) {
				SDL_AddEventWatch(onevent, nullptr);

				for (bool told = false; !st.stop_requested() && !trk.broke;) {
					SDL_CameraSpec spec{};

					if (SDL_Camera* const cam = copen(st, cfg, spec)) {
						told = false;
						phase.store(fstate::looking, std::memory_order_relaxed);
						cloop(st, cam, spec);
						lose(SDL_GetTicksNS(), {});
						trk.on = false;
						SDL_CloseCamera(cam);
						SDL_SetError("camera %u is gone, unplugged or taken by another program", cfg.cam);
					}
					if (st.stop_requested() || trk.broke)
						break;

					phase.store(fstate::nocam, std::memory_order_relaxed);
					if (!std::exchange(told, true))
						std::printf("face: %s\n", SDL_GetError());
					for (const uint64_t end = SDL_GetTicksNS() + RETRY; !st.stop_requested() && SDL_GetTicksNS() < end;)
						SDL_Delay(20);
				}

				SDL_RemoveEventWatch(onevent, nullptr);
			}

			oquit();
			phase.store(fstate::off, std::memory_order_relaxed);
		}
	}

	void start(const fcfg& cfg) {
		if (state() != fstate::off)
			return;
		stop();

		if (!SDL_InitSubSystem(SDL_INIT_CAMERA)) {
			std::printf("face: %s\n", SDL_GetError());
			return;
		}

		post.fetch_and(3, std::memory_order_relaxed);
		again.store(false, std::memory_order_relaxed);
		phase.store(fstate::loading, std::memory_order_relaxed);
		worker = std::jthread(work, cfg);
	}

	void stop() {
		if (!worker.joinable())
			return;
		worker.request_stop();
		worker.join();
		SDL_QuitSubSystem(SDL_INIT_CAMERA);
	}

	bool latest(fpose& p) {
		if (!(post.load(std::memory_order_relaxed) & FRESH))
			return false;
		rd = post.exchange(rd, std::memory_order_acq_rel) & 3;
		p = cells[rd].p;
		return true;
	}

	void center() {
		again.store(true, std::memory_order_relaxed);
	}

	fstate state() {
		return phase.load(std::memory_order_relaxed);
	}
}
