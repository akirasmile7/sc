#ifdef HAVE_CONFIG_H
#include "config.h"
#endif
#define __STDC_FORMAT_MACROS
#include <inttypes.h>

#include "sca.h"
#include "cipher.h"

#include <ctime>
#include <cmath>
#include <cstring>

#include <algorithm>
#include <functional>
#include <stdexcept>

#if defined(HAVE_UNISTD_H)
#include <unistd.h>
#endif

#if defined(__linux__)
#include <sched.h>
#endif

#ifdef _MSC_VER
#include <intrin.h> // for __rdtscp
#endif

bool sca::Workbench::AVRdeSCR = false; // "AVR de SCR" 有効/無効フラグ

#if defined(_WIN32) || defined(__CYGWIN__)
#include <winbase.h> // for QueryPerformance
#define QUERY_PERF_WIN 1

namespace {
	static uint64_t query_perf_frequency_win() {
		LARGE_INTEGER li;

		::QueryPerformanceFrequency(&li);
		return li.QuadPart;
	}
	static uint64_t query_perf_counter_win() {
		LARGE_INTEGER li;

		::QueryPerformanceCounter(&li);
		return li.QuadPart;
	}
}
#endif

#if defined(HAVE_CLOCK_GETTIME)
#define QUERY_PERF_POSIX 1
namespace {
#if defined(CLOCK_MONOTONIC_RAW)
	const clockid_t clk_id = CLOCK_MONOTONIC_RAW;
#else
	const clockid_t clk_id = CLOCK_MONOTONIC;
#endif
	static uint64_t query_perf_frequency_posix() {
		timespec ts;

		::clock_getres(clk_id, &ts);
		return 1000000000ULL / ts.tv_nsec;
	}
	static uint64_t query_perf_counter_posix() {
		timespec ts;

		::clock_gettime(clk_id, &ts);
		return ts.tv_sec * 1000000000ULL + ts.tv_nsec;
	}
}
#endif

#if defined(_MSC_VER) || defined(__GNUC__)
#if defined(_M_IX86) || defined(_M_X64) || defined(__i386) || defined(__x86_64)
#define QUERY_PERF_TSC 1
namespace {
	static inline uint64_t time_stamp_counter() {
#if defined(_MSC_VER)
		return __rdtsc();
#elif defined(__GNUC__)
		uint32_t eax, edx;
		__asm volatile("rdtsc": "=a"(eax), "=d"(edx): : "%ecx", "memory");
		return ((uint64_t)edx << 32) | eax;
#endif
	}

	static uint64_t query_perf_frequency_tsc() {
		static uint64_t freq = 0;

		if (freq)
			return freq;

		freq = time_stamp_counter();
#if defined(HAVE_UNISTD_H)
		sleep(1);
#else
		Sleep(1000);
#endif
		freq = time_stamp_counter() - freq;
		freq /= 1000000ULL;
		freq *= 1000000ULL;

		return freq;
	}

	static uint64_t query_perf_counter_tsc() {
		return time_stamp_counter();
	}
}
#endif
#endif

namespace {
	static const struct {
		uint64_t(*freq)();
		uint64_t(*count)();
	} query_perf[] = {
#ifdef QUERY_PERF_TSC
		{ query_perf_frequency_tsc, query_perf_counter_tsc },
#endif
#ifdef QUERY_PERF_WIN
		{ query_perf_frequency_win, query_perf_counter_win },
#endif
#ifdef QUERY_PERF_POSIX
		{ query_perf_frequency_posix, query_perf_counter_posix },
#endif
	};

	class Affinity {
		static Affinity instance;
#if defined(__linux__)
		cpu_set_t default_cpu_set;
#endif
		Affinity() {
#if defined(__linux__)
			sched_getaffinity(0, sizeof(default_cpu_set), &default_cpu_set);
			set();
#elif defined(_WIN32) || defined(__CYGWIN__)
			SetThreadAffinityMask(GetCurrentThread(), 1);
#endif
		}
	  public:
		static void set() {
#if defined(__linux__)
			cpu_set_t mask;
			CPU_ZERO(&mask);
			CPU_SET(0, &mask);
			sched_setaffinity(0, sizeof(mask), &mask);
#endif
		}
		static void revert() {
#if defined(__linux__)
			sched_setaffinity(0, sizeof(instance.default_cpu_set), &instance.default_cpu_set);
#endif
		}
	};
	Affinity Affinity::instance;

	static double average(const sca::DVec &a) {
		sca::DVec::const_iterator it(a.begin());
		double sum(0);

		while (it != a.end())
			sum += *it++;
		return sum / a.size();
	}

	static inline bool is_high(double value, double threshold) {
		return value > threshold;
	}

	template <class T1, class T2>
	bool less2nd(const std::pair<T1, T2> &lhs, const std::pair<T1, T2> &rhs) {
		return lhs.second < rhs.second;
	}

	class K_Means {
		static constexpr int k = 2; // 20240629 const -> constexpr

		struct cluster_t {
			double center;
			std::vector<int> node;
		};

		const double *data;
		std::vector<int> node;
		cluster_t cluster[k];

		int assignment();
		int assign_node(int node_i);
		void update();

	  public:
		K_Means(const double *a, int n) {
			main(a, n);
		}

		int operator[](int i) const {
			return node[i];
		}

		double center(int i) const {
			return cluster[i].center;
		}

		void main(const double *a, int n);
	};

	void K_Means::main(const double *a, int n) {
		data = a;
		node.clear();
		for (int i = 0; i < n; i++)
			node.push_back(-1);

		//static_assert(k == 2);
		cluster[0].center = *std::min_element(a, a + n);
		cluster[1].center = *std::max_element(a, a + n);

		while (assignment())
			update();
	}

	int K_Means::assignment() {
		for (int i = 0; i < k; i++)
			cluster[i].node.clear();

		int moved = 0;
		const int n = static_cast<int>(node.size());

		for (int i = 0; i < n; i++)
			moved += assign_node(i);

		return moved;
	}

	int K_Means::assign_node(int node_i) {
		const double value = data[node_i];
		int cluster_i = 0;
		double min_d = std::fabs(value - cluster[0].center);

		for (int i = 1; i < k; i++) {
			double d = std::fabs(value - cluster[i].center);

			if (min_d > d) {
				min_d = d;
				cluster_i = i;
			}
		}

		cluster[cluster_i].node.push_back(node_i);

		if (node[node_i] == cluster_i)
			return 0;

		node[node_i] = cluster_i;

		return 1;
	}

	void K_Means::update() {
		for (int i = 0; i < k; i++) {
			cluster_t *p = &cluster[i];
			double sum = 0;
			const int n = static_cast<int>(p->node.size());

			for (int j = 0; j < n; j++)
				sum += data[p->node[j]];
			p->center = sum / n;
		}
	}

	static constexpr char code_char_set[] = // 20240629 const -> constexpr
		"0123456789"
		"ABCDEFGHIJKLMNOPQRSTUVWXYZ"
		"abcdefghijklmnopqrstuvwxyz";

	// 6=[30:35] 7=[36:41] 8=[42:47] 9=[48:53] 10=[54:59] 11=[60:64]
	const int MIN_CODE_DIGITS = 6;

	static void hexdump(const uint8_t *p, const uint8_t *e) {
		std::fprintf(stderr, "\n");
		int c = 0;

		while (p < e) {
			bool lf = ((c++ & 15) == 15) || ((p + 1) == e);
			std::fprintf(stderr, lf ? "%02x\n" : "%02x ", *p++);
		}
	}

} // namespace

///--------------------------------------------------------------------------
/// sca

uint32_t sca::rvalue(int i) {
	if (i < 32)
		return uint32_t(1) << i;

	static constexpr uint32_t extR[32] = { // 20240629 const -> constexpr
		0,
		0x55555555,
		0xaaaaaaaa,
		0xffffffff,
	};

	return extR[31 & i];
}

///--------------------------------------------------------------------------
/// sca::ut

uint16_t sca::ut::check_response(LPCBYTE rbuf, DWORD rsize, LONG result) {
	char hexcode[16];

	if (result != SCARD_S_SUCCESS) {
		std::sprintf(hexcode, "%x", (int)result);
		throw std::runtime_error(std::string("SCardTransmit() failed with ") + hexcode);
	}

	if (rsize < 2)
		throw std::runtime_error("response length too short");

	if (rbuf[rsize - 2] != 0x90 || rbuf[rsize - 1] != 0x00) {
		hexdump(rbuf, rbuf + rsize);
		std::sprintf(hexcode, "%02x%02x", rbuf[rsize - 2], rbuf[rsize - 1]);
		throw std::runtime_error(std::string("bad response with ") + hexcode);
	}

	if (rsize < 6) {
		hexdump(rbuf, rbuf + rsize);
		throw std::runtime_error("response length less than 6 bytes");
	}

	return (rbuf[4] << 8) | rbuf[5]; // bcas return code
}

std::string sca::ut::bcas_idnum2str(uint64_t idnum) {
	const uint16_t lo = idnum & 0xffff;
	const uint8_t card_type = idnum >> (64 - 3);

	idnum <<= 3; /* mask the card_type */
	idnum >>= (16 + 3);

	uint16_t part[5];

	part[4] = lo % 10000;
//	part[3] = lo / 10000;
//	part[3] += 10 * (idnum % 1000), idnum /= 1000;
	part[3] = (lo / 10000) + 10 * (idnum % 1000), idnum /= 1000;  // 20240629 1行にまとめ
	part[2] = idnum % 10000, idnum /= 10000;
	part[1] = idnum % 10000, idnum /= 10000;
	part[0] = 1000 * card_type + (uint16_t)idnum;

	char str[32];

	std::sprintf(str, "%04d-%04d-%04d-%04d-%04d", part[0], part[1], part[2], part[3], part[4]);

	return str;
}

bool sca::ut::is_kw_exists(SCARDHANDLE hCard, uint8_t bgid, uint8_t kwid) {
	const uint8_t cmd[] = {
		0x90, 0x3c, 0x00, 0x00,
		0x08,
		0xff, 0xff, 0x01, bgid, kwid, 0x00, 0x00, 0x00,
		0x00
	};
	BYTE rbuf[256];
	DWORD rsize = sizeof(rbuf);
	LONG result = SCardTransmit(hCard, SCARD_PCI_T1, cmd, sizeof(cmd), NULL, rbuf, &rsize);
	uint16_t rc = check_response(rbuf, rsize, result);

	return rc != 0xa103;
}

double sca::ut::threshold_smax(const double *sample) {
	constexpr int except = 1; // 20240629 const -> constexpr
	double vec[FPN];

	std::copy(sample, sample + FPN, vec);
	std::sort(vec, vec + FPN);

	int i = except;
	double threshold = (vec[i] + vec[i + 1]) / 2;
	double max_diff = vec[i + 1] - vec[i];

	while (++i < FPN - 1 - except) {
		const double diff = vec[i + 1] - vec[i];

		if (max_diff < diff) {
			max_diff = diff;
			threshold = (vec[i] + vec[i + 1]) / 2;
		}
	}

	return threshold;
}

double sca::ut::threshold_kmeans(const double *sample) {
	const K_Means c(sample, FPN);
	double lo_max = c.center(0);
	double hi_min = c.center(1);

	for (int i = 0; i < FPN; i++) {
		const double v = sample[i];

		if (c[i] == 1) {
			if (hi_min > v) hi_min = v;
		}
		else {
			if (lo_max < v) lo_max = v;
		}
	}

	return (lo_max + hi_min) / 2;
}

void sca::ut::normalize(double *dst, const double *src, double shift) {
	double sum_squar = 0;

	for (int i = 0; i < FPN; i++)
		sum_squar += (src[i] - shift) * (src[i] - shift);

	const double q = 1 / std::sqrt(sum_squar);

	for (int i = 0; i < FPN; i++)
		dst[i] = (src[i] - shift) * q;
}

double sca::ut::dotproduct(const double *v0, const double *v1) {
	double d = 0;

	for (int i = 0; i < FPN; i++)
		d += v0[i] * v1[i];
	return d;
}

void sca::ut::cut_high_and_low(double *sample, int n) {
	std::vector< std::pair<int, double> > vi;

	for (int i = 0; i < FPN; i++)
		vi.push_back(std::make_pair(i, sample[i]));
	std::sort(vi.begin(), vi.end(), less2nd<int, double>);

	const double lo = sample[vi[n].first];
	const double hi = sample[vi[FPN - 1 - n].first];

	for (int i = 0; i < n; i++) {
		int j = FPN - 1 - i;
		sample[vi[i].first] = lo;
		sample[vi[j].first] = hi;
	}
}

void sca::ut::report(FILE *out, const double *sample, double threshold) {
	std::vector< std::pair<int, double> > vi;

	for (int i = 0; i < FPN; i++)
		vi.push_back(std::make_pair(i, sample[i]));
	std::sort(vi.begin(), vi.end(), less2nd<int, double>);

	const double min = *std::min_element(sample, sample + FPN);
	const double max = *std::max_element(sample, sample + FPN);

	double t = (threshold - min) / (max - min);

	constexpr int w = 70; // 20240629 const -> constexpr
	const int x = static_cast<int>(t * w + 0.5);

	for (int i = 0; i < FPN; i++) {
		t = (vi[i].second - min) / (max - min);

		char bar[100] = { 0 };
		int n = static_cast<int>(w * t + 0.5);

		std::memset(bar, is_high(vi[i].second, threshold) ? '+' : '-', n);
		if (n <= x) {
			while (n < x)
				bar[n++] = ' ';
			bar[x + 1] = '\0';
		}
		bar[x] = '|';
		std::fprintf(out, "[%2d]%.2f %s\n", vi[i].first, t, bar);
	}
}

uint64_t sca::ut::code2number(const std::string &code) {
	const unsigned base = sizeof(code_char_set) - 1;
	const char *pcode = code.c_str();
	uint64_t num = 0;

	while (*pcode) {
		const char *ch = std::strchr(code_char_set, *pcode++);

		if (!ch)
			continue;
		num *= base;
		num += ch - code_char_set;
	}

	return num;
}

std::string sca::ut::number2code(uint64_t num) {
	const unsigned base = sizeof(code_char_set) - 1;
	char code[32];
	int i = 0;

	while (num) {
		code[i++] = code_char_set[num % base];
		num /= base;
	}

	while (i < MIN_CODE_DIGITS)
		code[i++] = code_char_set[0];
	code[i] = '\0';

	std::reverse(code, code + i);

	return code;
}

///--------------------------------------------------------------------------
/// sca::ut::Scorer

sca::ut::Scorer::Scorer(const double *sample, double threshold) : threshold(threshold) {
	DVec lo, hi;

	for (int i = 0; i < FPN; i++) {
		if (is_high(sample[i], threshold))
			hi.push_back(sample[i]);
		else
			lo.push_back(sample[i]);
	}

	if (hi.empty() || lo.empty())
		throw std::runtime_error("bad threshold");

	min = *std::min_element(sample, sample + FPN);
	max = *std::max_element(sample, sample + FPN);

	hi_min = *std::min_element(hi.begin(), hi.end());
	lo_max = *std::max_element(lo.begin(), lo.end());

	hi_average = ::average(hi);
	lo_average = ::average(lo);

	separation_score = (hi_min - lo_max) / (max - min);
}

///--------------------------------------------------------------------------
/// sca::ut::Candy

sca::ut::Candy::Candy(uint64_t fpnum)
	: Fingerprint(fpnum), _encounter(0), _mark(OBSCURE), _bestscore(0), _totalscore(0) {
	uint32_t key;

	if (KeyCache::fetch(fpnum, key) && key == 0) {
		_mark = NO_SUBKEY;
		std::fill(_idealv, _idealv + FPN, 0);
		return;
	}

	// Fingerprint(fpnum)として理想のベクトル -> _idealv
	toarray(_idealv);
	ut::normalize(_idealv, _idealv, 0.5);
}

void sca::ut::Candy::update(const double *unitvec, double quality) {
	_encounter++;

	double q = quality;

	//q = -2 * (q * q * q) + 3 * (q * q);
	q = q * q; // 低い値はより低く
	//q = q * q * q;
	_quality = q;

#if 1	// 顕著な違いは無さそうなので従来の方法で。

	// hi/loの分離度をスコアとする
	double score = Scorer(unitvec, 0);
#else

	// 理想との類似度をスコアとする
	double score = ut::dotproduct(_idealv, unitvec);
#endif

	score *= q;

	_latestscore = score;
	_totalscore += score;
	if (_bestscore < score) {
		_bestscore = score;
		std::copy(unitvec, unitvec + FPN, _unitv);
	}
}

///--------------------------------------------------------------------------
/// sca::ut::MilleFeuille

void sca::ut::MilleFeuille::clear() {
	std::fill(_acc, _acc + FPN, 0);

	map_t::const_iterator it(_candies.begin());

	while (it != _candies.end()) {
		delete it->second;
		++it;
	}

	_candies.clear();
	_favorable.clear();
	_best = 0;
}

void sca::ut::MilleFeuille::update(const double *sample) {
	for (int i = 0; i < FPN; i++)
		_acc[i] += sample[i];

	const double t1 = threshold_smax(_acc);
	const double t2 = threshold_kmeans(_acc);
	const Fingerprint fp1(_acc, t1);
	const Fingerprint fp2(_acc, t2);

	// バランスのkmeans、分離度のsmax、
	// 共に良ければv1,v2は同じベクトルになる。
	double v1[FPN];
	double v2[FPN];

	normalize(v1, _acc, t1);
	normalize(v2, _acc, t2);

	Candy *c1 = _candies[fp1];

	if (!c1)
		_candies[fp1] = c1 = new Candy(fp1);

	Candy *c2 = _candies[fp2]; // fp1==fp2のときc1==c2

	if (!c2)
		_candies[fp2] = c2 = new Candy(fp2);

	if (fp1 == fp2 && _is_badfp(fp1))
		c1->_mark = Candy::NO_SUBKEY;

	// 有望な候補は_favorableへ
	if (fp1 == fp2 && c1->_mark != Candy::NO_SUBKEY) {
		// たまたまスコアが高いだけの_bestにupdate_bestで負けるのを阻止する
		if (_favorable.empty())
			_best = c1;

		c1->_mark = Candy::FAVORABLE;
		_favorable.insert(c1);
	}

	// v1,v2の類似度を_accの品質指標とする
	double q = dotproduct(v1, v2);
	q = (q > 1) ? 1 : q;
	q = (q < 0) ? 0 : q;

	// c1==c2のケースで2度updateさてしまうがそれは意図した振る舞い
	c1->update(v1, q), _candy_updated(c1); // smaxから1票
	c2->update(v2, q), _candy_updated(c2); // kmeansから1票

	update_best(c1);
	update_best(c2);
}

void sca::ut::MilleFeuille::update_best(const Candy *p) {
	if (!_best) {
		_best = p;
		return;
	}

	// favorableが現れたら以後のnot favorableは対象外
	if (!_favorable.empty() && _favorable.find(p) == _favorable.end())
		return;

	if (Candy::less_ptr(_best, p))
		_best = p;
}

sca::ut::Candy::vec_t sca::ut::MilleFeuille::collect_favorable() const {
	Candy::vec_t tmp;
	set_t::const_iterator it(_favorable.begin());

	while (it != _favorable.end()) {
		const Candy *p = *(it++);

		if (p->_encounter <= 2) // 出現1回(_encounter==2)は十中八九ゴミ
			continue;
		tmp.push_back(p);
	}

	std::sort(tmp.rbegin(), tmp.rend(), Candy::less_ptr);

	return tmp;
}

///--------------------------------------------------------------------------
/// sca::ut::KeyCache

sca::ut::KeyCache *sca::ut::KeyCache::instance_ = 0;

sca::ut::KeyCache *sca::ut::KeyCache::singleton() {
	if (!instance_)
		instance_ = new KeyCache;
	return instance_;
}

sca::ut::KeyCache::KeyCache() {} // private constructor

uint32_t sca::ut::KeyCache::digest() const {
	if (!instance_)
		return 0;

	KeyCache *self = instance_;

	uint32_t d = 0;

	std::map<uint64_t, uint32_t>::const_iterator it(self->_map.begin());
	while (it != self->_map.end()) {
		d = round00((uint32_t)(it->first >> 32), d, 0);
		d = round00((uint32_t)(it->first), d, 0);
		d = round00(it->second, d, 0);
		++it;
	}

	//printf("digest=%08x\n", d);

	return d;
}

bool sca::ut::KeyCache::fetch(uint64_t fp, uint32_t &key) {
	if (!instance_)
		return false;

	KeyCache *self = instance_;
	std::map<uint64_t, uint32_t>::const_iterator it(self->_map.find(fp));

	if (it == self->_map.end())
		return false;

	key = it->second;

	return true;
}

void sca::ut::KeyCache::add(uint64_t fp, uint32_t key) {
	KeyCache *self = singleton();
	uint32_t check;

	if (fetch(fp, check) && check != key)
		throw std::runtime_error("rotten cash");

	self->_map[fp] = key;
}

void sca::ut::KeyCache::load(const std::string &filename) {
	KeyCache *self = singleton();
	FILE *f = std::fopen(filename.c_str(), "rt");

	if (!f) {
		self->_latest_digest = self->digest();
		return;
	}

	char linebuf[1024];

	while (std::fgets(linebuf, sizeof(linebuf), f)) {
		uint64_t n;
		uint32_t k;
		int r = std::sscanf(linebuf, "%" SCNx64 " %" SCNx32, &n, &k);

		switch (r) {
		case 1:
			self->_map[n] = 0;
			break;
		case 2:
			self->_map[n] = k;
			break;
		}
	}
	std::fclose(f);

	self->_latest_digest = self->digest();
}

void sca::ut::KeyCache::save(const std::string &filename) {
	KeyCache *self = singleton();
	uint32_t before = self->_latest_digest;

	// 他プロセスによるキャッシュ更新の可能性があるのでマージ
	// self->_latest_digestの更新も兼ねる
	load(filename);

	if (self->_latest_digest == before)
		return;

	FILE *f = std::fopen(filename.c_str(), "wt");

	if (!f)
		return;

	std::map<uint64_t, uint32_t>::const_iterator it(self->_map.begin());

	while (it != self->_map.end()) {
		if (it->second)
			std::fprintf(f, "%09" PRIx64 " %08" PRIx32 "\n", it->first, it->second);
		else
			std::fprintf(f, "%09" PRIx64 "\n", it->first);
		++it;
	}

	std::fclose(f);
}

void sca::ut::KeyCache::teardown() {
	delete instance_;
	instance_ = 0;
}

///--------------------------------------------------------------------------
/// sca::CommandTemplate

void sca::CommandTemplate::setup_emm(int nblock, const uint8_t cardid[6], uint8_t protocol) {
	_nblock = nblock;
	_expected_return_code = 0xa107;

//	const unsigned emmlen = 6 + 1 + 1 + (BLOCKSIZE * nblock); //20240629pending 6 + 1 + 1 は8にしていいのか？
	const unsigned emmlen = 8 + (BLOCKSIZE * nblock); //20240629 6 + 1 + 1 は8に変更

	if (emmlen > 0xff)
		throw std::runtime_error("nblock too long");

//	_command.resize(4 + 1 + emmlen + 1); //20240629pending 4 + 1 + emmlen + 1は6 + emmlenにしていいのか？
	_command.resize(6 + emmlen); //20240629 4 + 1 + emmlen + 1は6 + emmlenに変更
	uint8_t *p = _command.data();

	*p++ = 0x90;
	*p++ = 0x36;
	*p++ = 0x00;
	*p++ = 0x00;
	*p++ = 0xff & emmlen;

	std::memcpy(p, cardid, 6), p += 6;
	*p++ = 0xff & (emmlen - (6 + 1));
	*p++ = protocol;

	_offset_of_payload = static_cast<int>(p - _command.data());
}

void sca::CommandTemplate::setup_ecm(int nblock, uint8_t bgid, uint8_t kid, uint8_t protocol) {
	_nblock = nblock;
	_expected_return_code = 0xa106;

//	const unsigned ecmlen = 1 + 1 + 1 + (BLOCKSIZE * nblock); //20240629pending 1 + 1 + 1 + は 3 にしていいのか？
	const unsigned ecmlen = 3 + (BLOCKSIZE * nblock); //20240629 1 + 1 + 1 + は 3 に変更

	if (ecmlen > 0xff)
		throw std::runtime_error("nblock too long");

//	_command.resize(4 + 1 + ecmlen + 1); //20240629pending 4 + 1 + ecmlen + 1 は 6 + ecmlen にしていいのか？
	_command.resize(6 + ecmlen); //20240629 4 + 1 + ecmlen + 1 は 6 + ecmlen に変更
	uint8_t *p = _command.data();

	*p++ = 0x90;
	*p++ = 0x34;
	*p++ = 0x00;
	*p++ = 0x00;
	*p++ = 0xff & ecmlen;

	*p++ = protocol;
	*p++ = bgid;
	*p++ = kid;

	_offset_of_payload = static_cast<int>(p - _command.data());
}

void sca::CommandTemplate::setup_chk(int nblock, uint8_t bgid, uint8_t kid, uint8_t protocol) {
	_nblock = nblock;
	_expected_return_code = 0xa104;

//	const unsigned cvilen = 2 + 1 + 1 + 1 + (BLOCKSIZE * nblock); //20240629pending 2 + 1 + 1 + 1 + は 5 + にしていいのか？
	const unsigned cvilen = 5 + (BLOCKSIZE * nblock); //20240629 2 + 1 + 1 + 1 + は 5 + に変更

	if (cvilen > 0xff)
		throw std::runtime_error("nblock too long");

//	_command.resize(4 + 1 + cvilen + 1); //20240629pending 4 + 1 + cvilen + 1 は 6 + cvilenにしていいのか？
	_command.resize(6 + cvilen); //20240629 4 + 1 + cvilen + 1 は 6 + cvilenに変更
	uint8_t *p = _command.data();

	*p++ = 0x90;
	*p++ = 0x3c;
	*p++ = 0x00;
	*p++ = 0x00;
	*p++ = 0xff & cvilen;

	*p++ = 0xff;
	*p++ = 0xff;
	*p++ = protocol;
	*p++ = bgid;
	*p++ = kid;

	_offset_of_payload = static_cast<int>(p - _command.data());
}

///--------------------------------------------------------------------------
/// sca::Fingerprint

void sca::Fingerprint::init_by_sample(const double *a, double threshold) {
	_num = 0;
	for (int i = 0; i < FPN; i++)
		_num <<= 1, _num |= is_high(a[i], threshold) ? 1 : 0;
}

void sca::Fingerprint::init_by_subkey(uint32_t k) {
	_num = 0;
	for (int i = 0; i < FPN; i++)
		_num <<= 1, _num |= round00parity(rvalue(i), k);
}

std::string sca::Fingerprint::tobitstr() const {
	char vec[FPN];

	toarray(vec);

	char bitstr[FPN + (FPN / 4) + 1];
	char *p = bitstr;

	for (int i = 0; i < FPN; i++) {
		*p++ = '0' + vec[i];
		if ((i & 3) == 3 && i != (FPN - 1))
			*p++ = '-';
	}
	*p = '\0';

	return bitstr;
}

static inline int _round00parity(uint32_t x, uint32_t k) {
	x = (0xffff & (x + k)) | ((x >> 16) + (k >> 16)) << 16;
	x = (x & 0xf0f0f0f0) >> 4 | (x & 0x0f0f0f0f) << 4;
	x &= (k << 1) | (k >> 31);
	x ^= x >> 16;
	x ^= x >> 8;
	x ^= x >> 4;
	x ^= x >> 2;
	x ^= x >> 1;
	return x & 1;
}

int sca::Fingerprint::extract_candidate(uint32_t &out) const {
	char vec[FPN];

	toarray(vec);

	Affinity::revert();

#if defined(_WIN32) || defined(__CYGWIN__)
	// プロセス優先度が高いままだとOSがフリーズしたかのような状態になるので一時的に下げる。
	const HANDLE hProcess = ::GetCurrentProcess();
	const DWORD dwPriorityClass = ::GetPriorityClass(hProcess);

	::SetPriorityClass(hProcess, IDLE_PRIORITY_CLASS);
#endif

	int c = 0;

#ifdef _OPENMP
	#pragma omp parallel for
#endif
	for (int64_t n = 0; n < 0x100000000; n++) {
		const uint32_t k = static_cast<uint32_t>(n);

		for (int i = 0; i < FPN; i++) {
			if (_round00parity(sca::rvalue(i), k) ^ vec[i])
				goto next;
		}
#ifdef _OPENMP
		#pragma omp critical
#endif
		{
			out = k; // 候補が複数出たら負け
			++c;
		}
next:
		continue;
	}

#if defined(_WIN32) || defined(__CYGWIN__)
	::SetPriorityClass(hProcess, dwPriorityClass);
#endif

	Affinity::set();

	return c;
}

///--------------------------------------------------------------------------
/// sca::Workbench

sca::Workbench::Workbench(int argc, char **argv, SCARDHANDLE hCard)
	: _card(hCard), _round(argc - 1), _test_R_ptr(&Workbench::test_R_type1) {

	std::fill(_subkey, _subkey + 4, 0);

	switch (argc) {
	default:
		throw std::runtime_error("wrong number of parameter");
	case 5:
		_subkey[3] = std::strtoul(argv[4], NULL, 16);
	case 4:
		_subkey[2] = std::strtoul(argv[3], NULL, 16);
	case 3:
		_subkey[1] = std::strtoul(argv[2], NULL, 16);
	case 2:
		_subkey[0] = std::strtoul(argv[1], NULL, 16);
	case 1:
		break;
	}

	// rks(逆鍵スケ)モードならばこれ以降の処理は不要。
	// _frequencyを求める際にsleep()してしまうのでそれを回避したい。
	if (argc == 5) return;

#if SCA_CPP11
	static_assert(sizeof(query_perf) != 0, "query_perf[] empty");
#endif
	_query_perf_counter = query_perf[0].count;

	_frequency = sca::Workbench::AVRdeSCR ?
				 SCardIsValidContext(1) :
				 static_cast<double>(query_perf[0].freq());

	_count2ms = 1000.0 / _frequency;

#if SCA_CPP11
	std::random_device rd;
	std::vector<uint32_t> sv(256);
	std::generate(sv.begin(), sv.end(), std::ref(rd));
	std::seed_seq ss(sv.begin(), sv.end());

	_mt.seed(ss);
#else
	{
		const int n = 256;
		uint32_t seed[n];
		std::generate(seed, seed + n, std::rand);

		_mt.init(seed, n);
	}
#endif

	if (_card) {
		retrieve_card_information();
#if defined(_WIN32) || defined(__CYGWIN__)
		::SetPriorityClass(::GetCurrentProcess(), REALTIME_PRIORITY_CLASS);
#elif defined(HAVE_UNISTD_H)
		nice(-20);
#endif
	}
}

// id_indexにGroup ID 1から7を設定するとGroup IDに対応するSCAが可能です。
// Group IDとはcard typeではなく、casinfoで表示されるcard_id[]に表示されるインデックスのことです。
// 無効なインデックスを設定すると有効なGroup IDの最大値が設定されます。
// Group IDが登録されていないカードに対してGroup IDを指定すると主ID(id_index = 0)で実行されます。
int sca::Workbench::id_index = 0;

void sca::Workbench::retrieve_card_information() {
	constexpr uint8_t IDI[] = { 0x90, 0x32, 0x00, 0x00, 0x00 }; // 20240629 const -> constexpr
	uint8_t rbuf[128];
	DWORD rsize = sizeof(rbuf);
	LONG result = SCardTransmit(_card, SCARD_PCI_T1, IDI, sizeof(IDI), NULL, rbuf, &rsize);
	uint16_t rc = ut::check_response(rbuf, rsize, result);

	if (rc != 0x2100) {
		char hexcode[16];

		std::sprintf(hexcode, "%04x", rc);
		throw std::runtime_error(std::string("failed with return code ") + hexcode);
	}

	const int id_num = rbuf[6];

	if (id_index >= id_num)
		id_index = id_num - 1;

	int ofs = id_index * 10;

	_cardinfo.maker = rbuf[7 + ofs];
	_cardinfo.version = rbuf[8 + ofs];
	_cardinfo.type = rbuf[9 + ofs] >> (8 - 3);
	std::memcpy(_cardinfo.id, &rbuf[9 + ofs], 6);

	uint64_t id = 0;

	for (int i = 0; i < 8; i++)
		id <<= 8, id |= rbuf[9 + ofs + i];

	_cardinfo.idnum = id;
}

void sca::Workbench::set_test_method(int type_n) {
	switch (type_n) {
	default:
		throw std::runtime_error("sca::Workbench::set_test_method: invalid argument");
	case 0:
		_test_R_ptr = sca::Workbench::AVRdeSCR ?
					  &Workbench::test_R_type1_with_AVRdeSCR :
					  &Workbench::test_R_type1;
		break;
	case 1:
		_test_R_ptr = &Workbench::test_R_type2;
		break;
	}
}

double sca::Workbench::test_R_type1(uint32_t R, int nrepeat) {
	uint64_t total_count = 0;
	const BYTE *const sbuf = _testee.cmd_data();
	const DWORD ssize = static_cast<DWORD>(_testee.cmd_bytes());

	for (int i = 0; i < nrepeat; i++) {
		// fill blocks in testee
		uint8_t *p = _testee.payload_begin();

		while (p < _testee.payload_end()) {
			scablock00(p, _subkey, _round, _mt(), R);
			p += BLOCKSIZE;
		}

		uint8_t rbuf[128];
		DWORD rsize = sizeof(rbuf);

		// measure
		uint64_t start, end;

		start = _query_perf_counter();

		LONG result = SCardTransmit(_card, SCARD_PCI_T1, sbuf, ssize, NULL, rbuf, &rsize);

		end = _query_perf_counter();

		total_count += end - start;

		uint16_t rc = ut::check_response(rbuf, rsize, result);

		if (rc != _testee.expected_return_code()) {
			hexdump(sbuf, sbuf + ssize);
			hexdump(rbuf, rbuf + rsize);
			std::fprintf(stderr, "unexpected return code %04x\n", rc);
		}
	}

	return total_count * _count2ms / nrepeat;
}

double sca::Workbench::test_R_type2(uint32_t R, int nrepeat) {
	// expand command byte sequence in the pool
	_pool.reserve(_testee.cmd_bytes() * nrepeat);
	_pool.clear();
	for (int i = 0; i < nrepeat; i++) {
		uint8_t *p = _testee.payload_begin();

		while (p < _testee.payload_end()) {
			scablock00(p, _subkey, _round, _mt(), R);
			p += BLOCKSIZE;
		}
		_pool.insert(_pool.end(), _testee.cmd_begin(), _testee.cmd_end());
	}

	const uint16_t expected_rc = _testee.expected_return_code();
	const uint8_t *p = _pool.data();
	const DWORD step = static_cast<DWORD>(_testee.cmd_bytes());

	// measure
	uint64_t start, end;

	start = _query_perf_counter();
	{
		for (int i = 0; i < nrepeat; i++) {
			uint8_t rbuf[128];
			DWORD rsize = sizeof(rbuf);
			LONG result = SCardTransmit(_card, SCARD_PCI_T1, p, step, NULL, rbuf, &rsize);
#if 1
			uint16_t rc = ut::check_response(rbuf, rsize, result);

			if (rc != expected_rc) {
				hexdump(p, p + step);
				hexdump(rbuf, rbuf + rsize);
				std::fprintf(stderr, "unexpected return code %04x\n", rc);
				throw std::runtime_error("test_R_type2 failed");
			}
#endif
			p += step;
		}
	}
	end = _query_perf_counter();

	const uint64_t total_count = end - start;

	return total_count * _count2ms / nrepeat;
}

double sca::Workbench::test_R_type1_with_AVRdeSCR(uint32_t R, int nrepeat) {
	uint64_t total_count = 0;
	const BYTE *const sbuf = _testee.cmd_data();
	const DWORD ssize = static_cast<DWORD>(_testee.cmd_bytes());

	for (int i = 0; i < nrepeat; i++) {
		// fill blocks in testee
		uint8_t *p = _testee.payload_begin();

		while (p < _testee.payload_end()) {
			scablock00(p, _subkey, _round, _mt(), R);
			p += BLOCKSIZE;
		}

		uint8_t rbuf[128];
		DWORD rsize = sizeof(rbuf);

		// measure
		LONG result = SCardTransmit(_card, SCARD_PCI_T1, sbuf, ssize, NULL, rbuf, &rsize);

		total_count += SCardIsValidContext(0);

		uint16_t rc = ut::check_response(rbuf, rsize, result);

		if (rc != _testee.expected_return_code()) {
			hexdump(sbuf, sbuf + ssize);
			hexdump(rbuf, rbuf + rsize);
			std::fprintf(stderr, "unexpected return code %04x\n", rc);
		}
	}

	return total_count * _count2ms / nrepeat;
}

bool sca::Workbench::reverse_schedule(uint64_t &key, uint8_t protocol) const {
	uint32_t kx1[4];
	uint32_t kx2[4];

	kx1[0] = _subkey[3];
	kx1[1] = _subkey[2];
	key = rkeysched00(kx1, protocol);
	keysched00(key, kx2, protocol);
	kx1[2] = _subkey[1];
	kx1[3] = _subkey[0];
	return std::memcmp(kx1, kx2, sizeof(kx1)) == 0;
}

