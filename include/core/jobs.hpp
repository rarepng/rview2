#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <inplace_vector>
#include <limits>
#include <memory>
#include <new>
#include <numeric>
#include <semaphore>
#include <span>
#include <string_view>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>

#include <SDL3/SDL.h>
#include <cpu_relax.hpp>
#include <dbg/metrics.hpp>
#include <dbg/trace.hpp>
#include <rpmalloc.h>
#include <tracy/Tracy.hpp>

inline constexpr size_t cacheline = std::hardware_destructive_interference_size;
inline constexpr size_t MWTHREADS = 64uz;

namespace detail {
	struct ct_msg {
		char buf[96]{};
		size_t len = 0;

		constexpr const char* data() const noexcept {
			return buf;
		}
		constexpr size_t size() const noexcept {
			return len;
		}
	};

	consteval ct_msg make_limit_msg(std::string_view prefix, size_t actual, size_t limit) noexcept {
		ct_msg m;
		auto put = [&](std::string_view sv) noexcept {
			for (char c : sv)
				m.buf[m.len++] = c;
		};
		auto put_num = [&](size_t v) noexcept {
			char tmp[24]{};
			size_t n = 0;
			do {
				tmp[n++] = static_cast<char>('0' + (v % 10uz));
				v /= 10uz;
			} while (v != 0);
			while (n > 0)
				m.buf[m.len++] = tmp[--n];
		};
		put(prefix);
		put_num(actual);
		put(" bytes (max ");
		put_num(limit);
		put(")");
		return m;
	}
}

template <typename F>
	requires std::is_nothrow_invocable_v<F&>
struct [[nodiscard]] scope_exit {
	[[no_unique_address]] F fn;

	constexpr explicit scope_exit(F f) noexcept : fn(std::move(f)) {}
	constexpr ~scope_exit() noexcept {
		fn();
	}

	scope_exit(const scope_exit&) = delete;
	scope_exit& operator=(const scope_exit&) = delete;
};

struct alignas(8) job {
	void (*exec)(std::byte*) noexcept {nullptr};
	alignas(8) std::byte payload[48]{};

	job() = default;

	template <typename F> static job make(F&& f) noexcept {
		using df = std::decay_t<F>;
		static_assert(sizeof(df) <= sizeof(payload), detail::make_limit_msg("job payload overflow: lambda is ", sizeof(df), sizeof(payload)));
		static_assert(alignof(df) <= 8uz, detail::make_limit_msg("job alignment overflow: lambda requires ", alignof(df), 8uz));
		static_assert(std::is_trivially_copyable_v<df>, "lambda captures must be trivially copyable (no std::string, no smart pointers)");
		static_assert(std::is_nothrow_invocable_v<df&>, "jobs must not throw: mark the lambda noexcept");

		job j;
		j.exec = [](std::byte* ptr) static noexcept { (*std::launder(reinterpret_cast<df*>(ptr)))(); };
		std::construct_at(reinterpret_cast<df*>(j.payload), std::forward<F>(f));
		return j;
	}

	inline void rdispose() noexcept {
		if (auto fn = std::exchange(exec, nullptr))
			fn(payload);
	}
};

static_assert(sizeof(job) == 56uz, "job must stay 56 bytes so seq + job is exactly one 64-byte cache line");

template <typename T, size_t Capacity>
	requires(std::has_single_bit(Capacity) && std::is_nothrow_move_assignable_v<T>)
struct lfmpmc {
	struct alignas(cacheline) cell {
		std::atomic<size_t> seq;
		T data;
	};

	static_assert(!std::is_same_v<T, job> || sizeof(cell) == 64uz, "seq + job must pack into exactly one 64-byte cache line");

	static constexpr size_t bmask = Capacity - 1uz;

	std::array<cell, Capacity> buffer;

	alignas(cacheline) std::atomic<size_t> eqpos{0};
	alignas(cacheline) std::atomic<size_t> dqpos{0};

	lfmpmc() noexcept {
		for (size_t i = 0; i < Capacity; ++i)
			buffer[i].seq.store(i, std::memory_order::relaxed);
	}

	template <typename U = T>
		requires std::is_nothrow_assignable_v<T&, U&&>
	[[gnu::always_inline]] inline bool push(U&& data) noexcept {
		using enum std::memory_order;
		cell* ccell = nullptr;
		size_t pos = eqpos.load(relaxed);

		for (;;) {
			ccell = &buffer[pos & bmask];
			const size_t seq = ccell->seq.load(acquire);
			const auto dif = static_cast<std::ptrdiff_t>(seq) - static_cast<std::ptrdiff_t>(pos);

			if (dif == 0) {
				if (eqpos.compare_exchange_weak(pos, pos + 1uz, relaxed))
					break;
			} else if (dif < 0) {
				return false;
			} else {
				pos = eqpos.load(relaxed);
			}
		}

		ccell->data = std::forward<U>(data);
		ccell->seq.store(pos + 1uz, release);
		return true;
	}

	bool pop(T& data) noexcept {
		using enum std::memory_order;
		cell* ccell = nullptr;
		size_t pos = dqpos.load(relaxed);

		for (;;) {
			ccell = &buffer[pos & bmask];
			const size_t seq = ccell->seq.load(acquire);
			const auto dif = static_cast<std::ptrdiff_t>(seq) - static_cast<std::ptrdiff_t>(pos + 1uz);

			if (dif == 0) {
				if (dqpos.compare_exchange_weak(pos, pos + 1uz, relaxed))
					break;
			} else if (dif < 0) {
				if (pos == eqpos.load(relaxed))
					return false;
				rview::core::cpu_relax();
			} else {
				pos = dqpos.load(relaxed);
			}
		}

		data = std::move(ccell->data);
		ccell->seq.store(pos + bmask + 1uz, release);
		return true;
	}
};

enum struct tdphase : int { logic = 0, graph = 1, pline = 2, buffer = 4, vma = 8, device = 16, instance = 32, window = 64 };

struct teardown {
	teardown(const teardown&) = delete;
	teardown& operator=(const teardown&) = delete;
	teardown() = default;

	struct node {
		node* next;
		int phase;
		std::move_only_function<void()> func;
	};

	static node* closed() noexcept {
		return reinterpret_cast<node*>(static_cast<std::uintptr_t>(1));
	}

	[[gnu::always_inline]] inline bool enqueue(tdphase phase, std::move_only_function<void()>&& func) {
		using enum std::memory_order;
		node* n = new node{nullptr, std::to_underlying(phase), std::move(func)};
		node* head = pqueue.load(acquire);

		do {
			if (head == closed()) {
				func = std::move(n->func);
				delete n;
				return false;
			}
			n->next = head;
		} while (!pqueue.compare_exchange_weak(head, n, acq_rel, acquire));

		return true;
	}

	[[gnu::always_inline]] inline void fdie() {
		using enum std::memory_order;
		node* head = pqueue.exchange(closed(), acq_rel);
		if (head == closed())
			return;

		dead.store(true, release);

		// 8 fixed phase buckets (0, 1, 2, 4, 8, 16, 32, 64) > zero-alloc O(N) stable LIFO per phase
		std::array<node*, 8> bhead{};
		std::array<node*, 8> btail{};

		for (node* n = head; n != nullptr;) {
			node* next = n->next;
			n->next = nullptr;

			const size_t idx = std::min<size_t>(std::bit_width(static_cast<unsigned>(n->phase)), bhead.size() - 1uz);
			if (btail[idx])
				btail[idx]->next = n;
			else
				bhead[idx] = n;
			btail[idx] = n;

			n = next;
		}

		for (node* list : bhead) {
			for (node* n = list; n != nullptr; n = n->next)
				n->func();
		}

		for (node* list : bhead) {
			for (node* n = list; n != nullptr;) {
				node* next = n->next;
				delete n;
				n = next;
			}
		}
	}

	~teardown() {
		node* head = pqueue.exchange(closed(), std::memory_order::acq_rel);
		while (head != nullptr && head != closed()) {
			node* next = head->next;
			delete head;
			head = next;
		}
	}

	std::atomic<bool> dead{false};
	std::atomic<node*> pqueue{nullptr};
};

struct sjguard {
	std::atomic<int>& counter;

	explicit sjguard(std::atomic<int>& c) noexcept : counter(c) {}
	~sjguard() noexcept {
		counter.fetch_sub(1, std::memory_order::release);
	}
	sjguard(const sjguard&) = delete;
	sjguard& operator=(const sjguard&) = delete;
};

struct jsarena {
	std::unique_ptr<char[]> buffer;
	size_t capacity = 0;
	alignas(cacheline) std::atomic<size_t> offset{0};

	[[gnu::always_inline]] inline explicit jsarena(size_t size) : buffer{std::make_unique_for_overwrite<char[]>(size)}, capacity{size} {}

	[[gnu::always_inline]] inline const char* pstring(std::string_view str) noexcept {
		const size_t need = str.size() + 1uz;
		const size_t start = offset.fetch_add(need, std::memory_order::relaxed);

		if (start > capacity || need > capacity - start) [[unlikely]] {
			SDL_LogCritical(SDL_LOG_CATEGORY_APPLICATION, "Arena out of memory!");
			std::abort();
		}

		char* dest = buffer.get() + start;
		std::memcpy(dest, str.data(), str.size());
		dest[str.size()] = '\0';
		return dest;
	}

	[[gnu::always_inline]] inline void reset() noexcept {
		offset.store(0, std::memory_order::relaxed);
	}
};

struct alignas(cacheline) tlarena {
	struct blk {
		std::unique_ptr<uint8_t[]> data;
		size_t capacity;
		size_t offset = 0;

		explicit blk(size_t cap) : data{std::make_unique_for_overwrite<uint8_t[]>(cap)}, capacity{cap} {}
	};

	std::inplace_vector<blk, 16> blocks;
	size_t dbsize = 0;
	size_t cbidx = 0;

	tlarena() = default;

	void init(size_t ibsize) {
		dbsize = ibsize;
		blocks.emplace_back(ibsize);
	}

	void prewarm() noexcept {
		for (auto& block : blocks)
			std::memset(block.data.get(), 0, block.capacity);
	}

	[[nodiscard]] void* allocate(size_t size, size_t align = 64uz) {
		assert(std::has_single_bit(align));
		[[assume(align != 0uz && (align & (align - 1uz)) == 0uz)]];

		if (blocks.empty()) [[unlikely]]
			init(dbsize > 0 ? dbsize : 8uz * 1024uz * 1024uz);

		auto calc_pad = [align](const blk* b) noexcept -> size_t {
			const auto addr = reinterpret_cast<std::uintptr_t>(b->data.get() + b->offset);
			return (0uz - addr) & (align - 1uz);
		};

		blk* cblk = &blocks[cbidx];
		size_t padding = calc_pad(cblk);

		for (size_t avail = cblk->capacity - cblk->offset; padding > avail || size > avail - padding; avail = cblk->capacity - cblk->offset)
			[[unlikely]] {
			if (cbidx + 1uz == blocks.size()) {
				if (blocks.size() == blocks.capacity()) [[unlikely]] {
					SDL_LogCritical(SDL_LOG_CATEGORY_APPLICATION, "tlarena: exceeded %zu blocks", blocks.capacity());
					std::abort();
				}
				const size_t grown = std::saturating_mul(cblk->capacity, 2uz);
				const size_t ncap = std::max(std::max(dbsize, grown), std::saturating_add(size, align));
				blocks.emplace_back(ncap);
			}

			cblk = &blocks[++cbidx];
			padding = calc_pad(cblk);
		}

		cblk->offset += padding;
		void* ptr = cblk->data.get() + cblk->offset;
		cblk->offset += size;
		return ptr;
	}

	template <typename T, size_t Align = std::max(alignof(T), 64uz)>
		requires(std::has_single_bit(Align) && std::is_implicit_lifetime_v<T> && std::default_initializable<T>)
	[[nodiscard]] std::span<T> alloc_span(size_t count) {
		if (count == 0)
			return {};
		void* raw = allocate(sizeof(T) * count, Align);
		auto* ptr = std::assume_aligned<Align>(static_cast<T*>(raw));
		std::uninitialized_default_construct_n(ptr, count);
		return {ptr, count};
	}

	template <typename T, typename... Args>
		requires std::constructible_from<T, Args...>
	[[nodiscard]] T& emplace(Args&&... args) {
		void* raw = allocate(sizeof(T), alignof(T));
		return *std::construct_at(static_cast<T*>(raw), std::forward<Args>(args)...);
	}

	void reset() noexcept {
		for (auto& block : blocks)
			block.offset = 0;
		cbidx = 0;
	}

	void trim() noexcept {
		reset();
		if (blocks.size() > 1uz)
			blocks.erase(blocks.begin() + 1, blocks.end());
	}
};

[[gnu::always_inline]] inline bool cidle(std::atomic<int>& nidle) noexcept {
	using enum std::memory_order;
	int n = nidle.load(seq_cst);
	while (n > 0) {
		if (nidle.compare_exchange_weak(n, n - 1, seq_cst))
			return true;
	}
	return false;
}

struct park_driver {
	template <uint32_t Spins = 0> void run_park_loop(this auto& self, std::atomic<int>& idle, auto& sem, auto&&... ctx) {
		using enum std::memory_order;
		for (;;) {
			self.drain_zone(ctx...);

			if (!self.running.load(acquire))
				break;

			if constexpr (Spins > 0) {
				bool found = false;
				for (uint32_t i = 0; i < Spins && !found; ++i) {
					rview::core::cpu_relax();
					found = self.drain_one(ctx...);
				}
				if (found)
					continue;
			}

			idle.fetch_add(1, seq_cst);
			std::atomic_thread_fence(seq_cst);

			if (self.drain_one(ctx...) || !self.running.load(seq_cst)) {
				if (cidle(idle))
					continue;
			}

			rpmalloc_thread_collect();
			self.wait_on(sem, ctx...);
		}
	}
};

// high: short work a frame is waiting for. low: anything that can run long (file io, parsing, uploads, baking).
enum struct jprio { high, low, load, io };

struct threadpool : park_driver {
	inline static constexpr uint32_t HPQCAP = 1024;
	inline static constexpr uint32_t LPQCAP = 4096;
	inline static constexpr uint32_t LDQCAP = 4096;
	inline static constexpr uint32_t IOQCAP = 64;
	inline static constexpr int MLOADS = 4;
	inline static constexpr uint32_t WSPINS = 0;
	inline static constexpr uint32_t HWORKERS = 2;

	threadpool() = default;

	void init() {
		using enum std::memory_order;
		if (isrun() || !workers.empty() || stopped.load(acquire)) {
			SDL_Log("threadpool already initialized");
			return;
		}

		const uint32_t nthreads =
			std::clamp(std::saturating_sub(std::thread::hardware_concurrency(), 2u), 2u, static_cast<uint32_t>(MWTHREADS - 2uz));
		const uint32_t nlow = nthreads > HWORKERS ? nthreads - HWORKERS : 1u;

		running.store(true, release);

		for (uint32_t i = 0; i < nthreads; ++i) {
			try {
				workers.emplace_back(&threadpool::wloop, this, i < nlow);
			} catch (const std::system_error& e) {
				SDL_LogCritical(SDL_LOG_CATEGORY_APPLICATION, "failed to spawn worker %u:\n %s", i, e.what());
			}
		}
	}

	bool isrun() const noexcept {
		return running.load(std::memory_order::acquire);
	}

	void sjoin() {
		using enum std::memory_order;
		if (stopped.exchange(true, seq_cst))
			return;

		running.store(false, seq_cst);
		std::atomic_thread_fence(seq_cst);

		while (cidle(nidle))
			javail.release();
		while (cidle(hnidle))
			hjavail.release();

		for (auto& w : workers) {
			if (w.joinable())
				w.join();
		}

		while (hexec(true) || iexec() || lexec()) {}
	}

	~threadpool() {
		sjoin();
	}

	template <typename F> void enqueue(F&& f, jprio priority = jprio::high) {
		using enum std::memory_order;
		job njob = job::make(std::forward<F>(f));

		if (stopped.load(acquire)) [[unlikely]] {
			njob.rdispose();
			return;
		}

		gm.jenq(priority != jprio::high);

		bool full = false;
		auto push_into = [&]<size_t N>(lfmpmc<job, N>& q) noexcept {
			while (!q.push(njob)) {
				full = true;
				if (!hexec(hlow()))
					rview::core::cpu_relax();
			}
		};

		if (priority == jprio::high)
			push_into(hpqueue);
		else if (priority == jprio::low)
			push_into(lpqueue);
		else if (priority == jprio::load)
			push_into(ldqueue);
		else
			push_into(ioqueue);

		if (full) [[unlikely]]
			nfull.fetch_add(1, relaxed);

		std::atomic_thread_fence(seq_cst);

		if ((priority == jprio::high || priority == jprio::io) && cidle(hnidle)) {
			hjavail.release();
			gm.jrel(true);
		} else if (cidle(nidle)) {
			gm.jrel(false);
			javail.release();
		}

		if (stopped.load(seq_cst)) [[unlikely]] {
			while (hexec(true) || iexec() || lexec()) {}
		}
	}

	bool hlow() const noexcept {
		return tlow || !running.load(std::memory_order::acquire);
	}

	void jrun(job& cjob, bool is_low) noexcept {
		scope_exit _{[plow = std::exchange(tlow, is_low)] noexcept { tlow = plow; }};
		scope_exit _{[mt = gm.jbegin(), is_low] noexcept { gm.jend(mt, is_low); }};
		cjob.rdispose();
	}

	bool hexec(bool lowok = true) noexcept {
		if (job cjob; hpqueue.pop(cjob)) {
			jrun(cjob, false);
			return true;
		}

		if (lowok) {
			if (job cjob; lpqueue.pop(cjob)) {
				jrun(cjob, true);
				return true;
			}
		}

		return false;
	}

	bool iexec() noexcept {
		if (job cjob; ioqueue.pop(cjob)) {
			jrun(cjob, true);
			return true;
		}

		return false;
	}

	bool lexec() noexcept {
		using enum std::memory_order;

		for (;;) {
			int n = nload.load(seq_cst);

			do {
				if (n >= MLOADS)
					return false;
			} while (!nload.compare_exchange_weak(n, n + 1, seq_cst));

			job cjob;
			const bool got = ldqueue.pop(cjob);

			if (got)
				jrun(cjob, true);

			nload.fetch_sub(1, seq_cst);

			if (got)
				return true;

			if (ldqueue.eqpos.load(seq_cst) == ldqueue.dqpos.load(seq_cst))
				return false;
		}
	}

	void wjobs(std::atomic<int>& pcount) noexcept {
		const uint64_t mt = gm.wjbegin();
		while (pcount.load(std::memory_order::acquire) > 0) {
			if (!hexec(hlow()))
				rview::core::cpu_relax();
		}
		gm.wjend(mt);
	}

	void msample() const noexcept {
		using enum std::memory_order;
		auto depth = []<size_t N>(const lfmpmc<job, N>& q) static noexcept {
			const auto d = static_cast<std::ptrdiff_t>(q.eqpos.load(relaxed) - q.dqpos.load(relaxed));
			return std::saturating_cast<uint32_t>(d);
		};

		gm.jsample(depth(hpqueue),
				   depth(lpqueue) + depth(ldqueue),
				   static_cast<uint32_t>(nidle.load(relaxed)),
				   static_cast<uint32_t>(hnidle.load(relaxed)),
				   nfull.load(relaxed));
	}

	void pfor(uint32_t total, uint32_t bsize, std::function_ref<void(uint32_t, uint32_t) const noexcept> fn) {
		if (total == 0)
			return;
		if (bsize == 0) [[unlikely]]
			bsize = total;

		const uint32_t nbatches = static_cast<uint32_t>((static_cast<uint64_t>(total) + bsize - 1u) / bsize);
		if (nbatches == 1u) {
			fn(0u, total);
			return;
		}

		assert(nbatches - 1u <= static_cast<uint32_t>(std::numeric_limits<int>::max()));
		std::atomic<int> pcount{static_cast<int>(nbatches - 1u)};

		for (uint32_t i = 0; i < nbatches - 1u; ++i) {
			const uint32_t bstart = i * bsize;
			const uint32_t bend = bstart + bsize;

			enqueue([fn, pc = &pcount, bstart, bend]() noexcept {
				scope_exit _{[pc] noexcept { pc->fetch_sub(1, std::memory_order::release); }};
				fn(bstart, bend);
			});
		}

		fn((nbatches - 1u) * bsize, total);
		wjobs(pcount);
	}

	void drain_zone(bool lowok) noexcept {
		ZoneScopedN("jobexec");
		while (hexec(false) || iexec() || (lowok && (hexec(true) || lexec()))) {}
	}
	bool drain_one(bool lowok) noexcept {
		return hexec(false) || iexec() || (lowok && (hexec(true) || lexec()));
	}
	void wait_on(auto& sem, bool lowok) noexcept {
		const uint64_t mt = mnow();
		sem.acquire();
		gm.jwoke(mt, !lowok, running.load(std::memory_order::relaxed));
	}

	lfmpmc<job, HPQCAP> hpqueue;
	lfmpmc<job, LPQCAP> lpqueue;
	lfmpmc<job, LDQCAP> ldqueue;
	lfmpmc<job, IOQCAP> ioqueue;

	alignas(cacheline) std::atomic<int> hnidle{0};
	std::counting_semaphore<std::numeric_limits<std::ptrdiff_t>::max()> hjavail{0};

	alignas(cacheline) std::atomic<int> nidle{0};
	std::counting_semaphore<std::numeric_limits<std::ptrdiff_t>::max()> javail{0};

	alignas(cacheline) std::atomic<bool> running{false};
	std::atomic<bool> stopped{false};

	alignas(cacheline) std::atomic<uint64_t> nfull{0};

	alignas(cacheline) std::atomic<int> nload{0};

	alignas(cacheline) std::inplace_vector<std::thread, MWTHREADS> workers;
	inline static thread_local bool tlow = false;

	void wloop(bool lowok) {
		rdebug::set_thread_name("worker");
		rpmalloc_thread_initialize();
		scope_exit _{[] noexcept { rpmalloc_thread_finalize(1); }};

		gm.wkind(lowok ? 1 : 2);
		run_park_loop<WSPINS>(lowok ? nidle : hnidle, lowok ? javail : hjavail, lowok);
	}
};

struct gcworker : park_driver {
	gcworker() = default;

	void init() {
		using enum std::memory_order;
		if (worker.joinable() || running.load(acquire) || stopped.load(acquire)) {
			SDL_Log("reaper init() called but was already running");
			return;
		}

		running.store(true, release);
		try {
			worker = std::thread(&gcworker::loop, this);
		} catch (const std::system_error& e) {
			SDL_LogCritical(SDL_LOG_CATEGORY_APPLICATION, "OS rejected reaper std::thread creation:\n %s", e.what());
			running.store(false, release);
		}
	}

	void sjoin() {
		using enum std::memory_order;
		if (stopped.exchange(true, seq_cst))
			return;

		running.store(false, seq_cst);
		std::atomic_thread_fence(seq_cst);

		if (cidle(nidle))
			iavail.release();
		if (worker.joinable())
			worker.join();

		while (hexec()) {}
	}

	~gcworker() {
		sjoin();
	}

	template <typename F> void enqueue(F&& f) {
		using enum std::memory_order;
		job njob = job::make(std::forward<F>(f));

		if (stopped.load(acquire)) [[unlikely]] {
			njob.rdispose();
			return;
		}

		while (!queue.push(njob)) {
			if (tself == this || !running.load(acquire))
				hexec();
			else
				rview::core::cpu_relax();
		}

		std::atomic_thread_fence(seq_cst);

		if (cidle(nidle))
			iavail.release();

		if (stopped.load(seq_cst)) [[unlikely]] {
			while (hexec()) {}
		}
	}

	bool hexec() noexcept {
		if (job cjob; queue.pop(cjob)) {
			cjob.rdispose();
			return true;
		}
		return false;
	}

	void drain_zone() noexcept {
		ZoneScopedN("reaper_gc");
		while (hexec()) {}
	}
	bool drain_one() noexcept {
		return hexec();
	}
	void wait_on(auto& sem) noexcept {
		sem.acquire();
	}

	lfmpmc<job, 1024> queue;

	alignas(cacheline) std::atomic<int> nidle{0};
	std::counting_semaphore<std::numeric_limits<std::ptrdiff_t>::max()> iavail{0};

	alignas(cacheline) std::atomic<bool> running{false};
	std::atomic<bool> stopped{false};

	std::thread worker;
	inline static thread_local const gcworker* tself = nullptr;

	void loop() {
		rdebug::set_thread_name("reaper");
		rpmalloc_thread_initialize();
		scope_exit _{[] noexcept { rpmalloc_thread_finalize(1); }};

		tself = this;
		run_park_loop<0>(nidle, iavail);
	}
};

// destruction order (last declared dies first)

alignas(cacheline) inline std::array<std::atomic<bool>, 8192> gctokens{}; // magic

inline std::atomic<int> gaiojobs{0};
inline teardown gexitq;
inline jsarena gjstrings(1024uz * 1024uz);

inline std::array<tlarena, MWTHREADS> gtlarenas;
inline std::atomic<uint32_t> gacount{0};
inline thread_local uint32_t taidx = 0xFFFFFFFFu;

// temp memory for any job that requires [[invoke]]
inline tlarena& ctlarena() {
	if (taidx == 0xFFFFFFFFu) [[unlikely]] {
		const uint32_t idx = gacount.fetch_add(1u, std::memory_order::relaxed);

		if (idx >= MWTHREADS) [[unlikely]] {
			SDL_LogCritical(SDL_LOG_CATEGORY_APPLICATION, "ctlarena: out of thread arena slots (%u)", static_cast<unsigned>(MWTHREADS));
			std::abort();
		}

		taidx = idx;
		gtlarenas[taidx].init(8uz * 1024uz * 1024uz);
	}

	return gtlarenas[taidx];
}

// idk which is better, fan out or this but here it is exclusively for GC
inline gcworker greaper{};

inline threadpool gjobs{};
