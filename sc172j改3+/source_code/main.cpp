#ifdef HAVE_CONFIG_H
#include "config.h"
#endif
#define _SCL_SECURE_NO_WARNINGS // VC++ C4996 警告の抑止
#define __STDC_FORMAT_MACROS
#include <inttypes.h>

#include "sca.h"
#include "scard.h"
#include "cipher.h"

#include <cstdlib>
#include <cstdarg>
#include <cstring>
#include <cerrno>
#include <ctime>
#include <cmath>

#include <algorithm>
#include <stdexcept>

#ifdef HAVE_SYS_STAT_H
#include <sys/stat.h> // for mkdir
#endif

#ifdef HAVE_UNISTD_H
#include <unistd.h> // for getopt
#endif

#ifdef _MSC_VER
#include "getopt.h"
#endif

#ifdef _WIN32
#define DEVICE_NULL std::fopen("NUL", "w")
#else
#define DEVICE_NULL std::fopen("/dev/null", "w")
#endif

// f*ckin preprocessor macro, for std::max and std::min
#undef max
#undef min

using sca::FPN;

namespace {
	enum {
		kEMM = 0,
		kECM,
		kCHK
	};

	bool		g_opt[0x80];
	bool		g_display[0x80];
	int			g_block_num;
	int			g_cmd_repeat_num = 1;
	int			g_cmd;
	int			g_sampling_count_limit;
	int			g_test_method;
	uint8_t		g_protocol;
	uint8_t		g_bgid;
	uint8_t		g_kwid;
	double		g_score_threshold = 2.0;
	FILE		*g_logf;
	FILE		*g_datf;
	FILE		*g_console = stdout;

	std::string	g_cmdline;
	std::string	g_round;
	std::string	g_basename;
	std::string	g_samplename; // -I, -Z

	constexpr char	g_cashfile[] = "fpcash.txt"; // 20240628 const -> constexpr

	sca::ut::SampleCapture g_samples[4]; // RawSamplerでsamplingするとここに記録する。ShufSampler用
}

#define DISPLAY_ENABLED(x) (g_display['a'] || g_display[x])

static std::string format(const char *fmt, ...) {
	char tmp[256];
	va_list ap;

	va_start(ap, fmt);
	std::vsnprintf(tmp, sizeof tmp, fmt, ap);
	va_end(ap);
	return tmp;
}

static std::string ordinal(const int n) { // 20240628 序数の英語誤表記を修正
	                                      // 20240628 int n -> const int n
	switch (n) {
	case 1:
	case 21:
	case 31:
	case 41:
	case 51:
	case 61:
	case 71:
		return format("%dst", n);
	case 2:
	case 22:
	case 32:
	case 42:
	case 52:
	case 62:
	case 72:
		return format("%dnd", n);
	case 3:
	case 23:
	case 33:
	case 43:
	case 53:
	case 63:
	case 73:
		return format("%drd", n);
	}
	return format("%dth", n);
}

class StopWatch {
	time_t _start;
	time_t _lap;

	static std::string tostring(const int sec) { // 20240628 int sec -> const int sec
		return format("%02d:%02d:%02d", sec / 3600, (sec % 3600) / 60, sec % 60);
	}

  public:
	StopWatch() {
		start();
	}

	void start() {
		const time_t now = std::time(NULL);

		_start = now;
		_lap = now;
	}

	std::string laptime() {
		const time_t now = std::time(NULL);
		double t = std::difftime(now, _lap);

		_lap = now;
		return tostring((int)t);
	}

	std::string elapsed() const {
		const time_t now = std::time(NULL);

		return tostring((int)std::difftime(now, _start));
	}
};

struct SmartCard2 : public SmartCard {
	int connect(int reader_index = 0) {
		int rc = SmartCard::connect(reader_index);

		if (rc < 0)
			return rc;

		// "AVR de SCR" 検出
		sca::Workbench::AVRdeSCR = std::strncmp(get_reader_name(), "AVR de SCR", 10) == 0;

		// カードが -w オプションで指定された Kw を持っているか確認
		if (g_opt['w'] && !sca::ut::is_kw_exists(*this, g_bgid, g_kwid)) {
			fprintf(stderr, "Kw%02x%02x does not exist in this card.\n", g_bgid, g_kwid);
			return -1;
		}

		return 0;
	}
};

static void setup(sca::Workbench &wb) {
	wb.set_test_method(g_test_method);

	switch (g_cmd) {
	case kEMM:
		wb._testee.setup_emm(g_block_num, wb._cardinfo.id, g_protocol);
		break;
	case kECM:
		wb._testee.setup_ecm(g_block_num, g_bgid, g_kwid, g_protocol);
		break;
	case kCHK:
		wb._testee.setup_chk(g_block_num, g_bgid, g_kwid, g_protocol);
		break;
	}
}

static void conprintf(const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	std::vfprintf(g_console, fmt, ap);
	va_end(ap);
}

static void teeprintf(const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	std::vfprintf(g_console, fmt, ap);
	va_end(ap);

	if (g_logf) {
		va_start(ap, fmt);
		std::vfprintf(g_logf, fmt, ap);
		va_end(ap);
	}
}

static std::string datetime() {
	char tmp[64];
	time_t timer = std::time(NULL);
	struct tm *timeptr = std::localtime(&timer);

	std::strftime(tmp, sizeof(tmp), "%Y-%m-%d %H:%M:%S", timeptr);
	return tmp;
}

static FILE *fopen(const std::string &path, const char *mode) {
	FILE *f = std::fopen(path.c_str(), mode);

	if (!f)
		throw std::runtime_error(std::string("fopen(\"") + path + "\"): " + std::strerror(errno));
	return f;
}

static void openlog(const sca::Workbench &wb, const SmartCard &card, bool infoOut = true) {
	if (g_opt['c']) {
		g_datf = stdout;
		g_logf = DEVICE_NULL;
		return;
	}

	const uint64_t idnum = g_opt['s'] ? 0 : wb._cardinfo.idnum; // -sでID秘匿
	const std::string bcasid(sca::ut::bcas_idnum2str(idnum));

	// g_basename
	{
		g_basename = bcasid;
#ifdef _WIN32
		CreateDirectoryA(g_basename.c_str(), 0);
#else
		mkdir(g_basename.c_str(), 0755);
#endif
		g_basename.push_back('/');

		if (g_cmd != 0)
			g_basename += format("kw%02x%02x", g_bgid, g_kwid);
		g_basename += format("p%x-", g_protocol & 4);
		g_basename += g_round;
	}

	g_logf = fopen(g_basename + ".txt", "at");
	g_datf = fopen(g_basename + ".dat", "at");

	if (!infoOut)
		return;

	static const char *cmd[] = { "EMM", "ECM", "CHK" };
	static constexpr char *subkey[] = { // 20240628 const -> constexpr
		"",
		"# subkey: %08x\n",
		"# subkey: %08x %08x\n",
		"# subkey: %08x %08x %08x\n"
	};
	const std::string start_time(datetime());

	std::fprintf(g_logf,/*  */ "Start: %s\n", start_time.c_str());
	std::fprintf(g_datf,/**/ "# Start: %s\n", start_time.c_str());

	std::fprintf(g_datf, "# Command Line: %s\n", g_cmdline.c_str());
	teeprintf(/*         */"Command Line: %s\n", g_cmdline.c_str());

	teeprintf("Performance Frequency: %g MHz (%g ns)\n", wb._frequency / 1000000, 1000000000 / wb._frequency);
	teeprintf("Card Reader: %s\n", card.get_reader_name());
	teeprintf("Card ID: %s [%c%03d]", bcasid.c_str(), wb._cardinfo.maker, wb._cardinfo.version);
	if (g_opt['i'])
		teeprintf(" (Group ID: %d / Card Type: %d)\n", wb._cardinfo.groupid, wb._cardinfo.type);
	else
		teeprintf("\n");
	teeprintf("Command: %s", cmd[g_cmd]);
	if (g_opt['w'])
		teeprintf(" Kw=%02x%02x", g_bgid, g_kwid);
	teeprintf(" protocol=%02x", g_protocol);
	teeprintf(" n_blocks=%d  transmit %d times per R-test\n", g_block_num, g_cmd_repeat_num);

	if (wb._round) {
		std::fprintf(g_datf, subkey[wb._round], wb._subkey[0], wb._subkey[1], wb._subkey[2]);
		teeprintf(/*       */subkey[wb._round], wb._subkey[0], wb._subkey[1], wb._subkey[2]);
	}
}

static void closelog(bool infoOut = true) {
	const std::string end_time(datetime());

	if (g_logf) {
		if (infoOut)
			std::fprintf(g_logf, "\nEnd: %s\n--\n", end_time.c_str());
		std::fclose(g_logf);
		g_logf = NULL;
	}

	if (g_datf) {
		if (infoOut)
			std::fprintf(g_datf, "# End: %s\n", end_time.c_str());
		std::fclose(g_datf);
		g_datf = NULL;
	}
}

static uint32_t extract_subkey(const sca::Fingerprint &fp) {
	uint32_t subkey;
	bool cached = false;
	int c;

	sca::ut::KeyCache::load(g_cashfile);

	if (sca::ut::KeyCache::fetch(fp, subkey)) {
		c = (subkey == 0) ? 0 : 1;
		cached = true;
	}
	else if (g_opt['l'])
		c = -1;
	else {
		conprintf("Began brute-force loop. Please be patient.\n");
		c = fp.extract_candidate(subkey);
		sca::ut::KeyCache::add(fp, c == 1 ? subkey : 0);
		sca::ut::KeyCache::save(g_cashfile);
	}

	teeprintf("%s -> ", fp.tocode().c_str());

	switch (c) {
	case -1:
		teeprintf("extraction process has been skipped\n");
		subkey = 0;
		break;
	case 0:
		teeprintf("failed%s\n", cached ? " (cached)" : "");
		subkey = 0;
		break;
	case 1:
		teeprintf("%08x%s\n", subkey, cached ? " (cached)" : "");
		break;
	default:
		teeprintf("%d candidates\n", c);
		if (FPN >= 33)
			teeprintf("This is a very rare case! Please report an above line to DTV board.\n");
		subkey = 0;
	}

	return subkey;
}

static bool reverse_key_scheduler(sca::Workbench &wb) {
	teeprintf(
		"\n"
		"  subkey: %08x %08x %08x %08x\n"
		"protocol: %02x\n"
		"reversed: ",
		wb._subkey[0], wb._subkey[1], wb._subkey[2], wb._subkey[3], g_protocol);

	uint64_t k;
	bool result = wb.reverse_schedule(k, g_protocol);

	if (result)
		teeprintf("%016" PRIx64 "\n", k);
	else
		teeprintf("invalid key\n");
	return result;
}

#ifdef _MSC_VER
#define popen _popen
#define pclose _pclose
#endif

static void plot(const double *sample, const std::string &title, const std::string &filename) {
	if (!g_opt['g'])
		return;

	FILE *gp = popen("gnuplot", "w");

	if (gp == NULL)
		return;

	const sca::Fingerprint fp(sample, 0);
	const sca::ut::Scorer si(sample, 0);

#if 0  // 0〜1に正規化したグラフ

#define N(x) (((x) - si.min) / (si.max - si.min))

#else  // 閾値が0にくるようにオフセットしたグラフ

#define N(x) (x)
	const double h0 = si.max - si.threshold;
	const double h1 = si.threshold - si.min;
	const double h = ((h0 > h1) ? h0 : h1) * 1.05;

	std::fprintf(gp, "set yrange [-%f:%f]\n", h, h);

#endif

	const char *title_ = title.c_str();
	const char *p = std::strrchr(title_, '/');

	if (p)
		title_ = p + 1;

	std::fprintf(gp, "set xrange [-1:%d]\n", FPN);
	std::fprintf(gp, "set output '%s.png'\n", filename.c_str());
	std::fprintf(gp, "set title '%s / %s'\n", title_, fp.tocode().c_str());
	std::fprintf(gp,
				 "set terminal png\n"
				 "set key off\n"
//				 "set style fill solid\n"
				 "set style histogram clustered\n"
				 "set grid xtics\n"
				 "set xtics 4\n"
				 "set xtics rotate by - 90\n"
				 "plot ");
	std::fprintf(gp, "%f lc rgb '#ff0000', ", N(si.threshold));
	std::fprintf(gp, "%f lc rgb '#0000ff', ", N(si.hi_average));
	std::fprintf(gp, "%f lc rgb '#0000ff', ", N(si.lo_average));
	std::fprintf(gp, "%f lc rgb '#00ff00', ", N(si.hi_min));
	std::fprintf(gp, "%f lc rgb '#00ff00', ", N(si.lo_max));
	std::fprintf(gp, "'-' using 1 with histogram lc rgb '#333333'\n");

	for (int i = 0; i < FPN; i++)
		std::fprintf(gp, "%f\n", N(sample[i]));
	std::fprintf(gp, "end\n");
#undef N
	pclose(gp);
}

class SamplerInterface {
  public:
	virtual bool sampling(double *sample_out) = 0;
	virtual ~SamplerInterface() {}
};

class RawSampler : public SamplerInterface {
	sca::Workbench &_wb;
	int _count;
  public:
	RawSampler(sca::Workbench &wb) : _wb(wb), _count(0) {}
	bool sampling(double *sample_out) {
		int order[FPN];

		for (int i = 0; i < FPN; i++)
			order[i] = i;
		std::random_shuffle(order, order + FPN);

		char bar[FPN + 1];

		std::memset(bar, '-', FPN);
		bar[FPN] = '\0';

		char fmt[80];

		_count++;
		if (g_sampling_count_limit <= 0)
			std::sprintf(fmt, "%%2d/%d [%%s] %d", FPN, _count);
		else
			std::sprintf(fmt, "%%2d/%d [%%s] %d/%d", FPN, _count, g_sampling_count_limit);

		for (int i = 0; i < FPN; i++) {
			const int x = order[i];

			if (DISPLAY_ENABLED('p')) {
				bar[x] = '+';
				conprintf(fmt, i + 1, bar);
				conprintf("\r");
			}

			sample_out[x] = _wb.test_R(sca::rvalue(x), g_cmd_repeat_num);

			if (DISPLAY_ENABLED('p')) {
				bar[x] = '*';
				conprintf(fmt, i + 1, bar);
				conprintf(" %.6f\r", sample_out[x]);
			}
		}

		for (int i = 0; i < FPN; i++)
			std::fprintf(g_datf, (i == FPN - 1) ? "%f\n" : "%f ", sample_out[i]);

		std::fflush(g_datf);

		g_samples[_wb._round].push(sample_out);

		return true;
	}
};

static void import(SamplerInterface &src, sca::ut::SampleCapture &dst) {
	double tmp[FPN];

	while (src.sampling(tmp))
		dst.push(tmp);
}

class ShufSampler : public SamplerInterface {
	const sca::ut::SampleCapture &_sample;
	std::vector<int> _shuf_index;
	int _index;

  public:

	ShufSampler(const sca::ut::SampleCapture &sample) : _sample(sample), _index(0) { }

	void rewind() {
		const int n = _sample.size();

		if ((int)_shuf_index.size() != n) {
			_shuf_index.resize(n);
			for (int i = 0; i < n; i++)
				_shuf_index[i] = i;
		}
		std::random_shuffle(_shuf_index.begin(), _shuf_index.end());
		_index = 0;
	}

	bool sampling(double *sample_out) {
		if (_index == (int)_shuf_index.size())
			return false;

		const int i = _shuf_index[_index++];
		const double *src = _sample[i];

		std::copy(src, src + FPN, sample_out);
		return true;
	}
};

class FileSampler : public SamplerInterface {
	FILE *_file;
  public:
	FileSampler(FILE *file) : _file(file) {}
	~FileSampler() {
		std::fclose(_file);
	}
	bool sampling(double *sample_out) {
		char linebuf[1024];

		for (;;) {
			char *p = std::fgets(linebuf, sizeof(linebuf), _file);
			if (!p)
				return false;
			if (!isdigit(p[0]))
				continue;
			for (int i = 0; i < FPN; i++) {
				char *n;
				sample_out[i] = std::strtod(p, &n);
				if (n == p)
					return false;
				while (*n && isspace(*n))
					n++;
				p = n;
			}
			break;
		}
		return true;
	}
};

class RoundTester {
  public:
	RoundTester(SamplerInterface &sampler);

	void main();

	const sca::ut::Candy *get_best() const {
		return _sweets.get_best();
	}

  private:

	static void candy_updated(const sca::ut::Candy *p) {
		char buf[128];

		std::sprintf(
			buf,
			"%s %.3f [%6.3f]%c %3d %.3f\n",
			p->tostring().c_str(),
			p->_latestscore,
			p->_totalscore,
			p->_mark,
			p->_encounter,
			p->_quality);
		if (g_logf)
			std::fprintf(g_logf, "%s", buf);
		if (DISPLAY_ENABLED('f'))
			conprintf("%s", buf);
	}

	static bool is_badfp(const sca::Fingerprint &fp) {
		return extract_subkey(fp) == 0;
	}

	typedef bool(*cond_t)(const RoundTester *s);

	SamplerInterface     &_sampler;
	cond_t                _isdone;
	double                _sample[FPN];
	sca::ut::MilleFeuille _sweets;
	int                   _sample_count;
	const sca::ut::Candy *_best;
	double                _bestscore;

	bool acquire_sample();
	void report_results();
	bool update_best();
	void plot_acc();

	static bool cond_score(const RoundTester *s) {
		const sca::ut::Candy *p = s->_sweets.get_best();

		return p->_totalscore >= g_score_threshold;
	}

	static bool cond_count(const RoundTester *s) {
		if (g_sampling_count_limit <= 0)
			return false;
		return s->_sample_count >= g_sampling_count_limit;
	}

	static bool cond_score_or_count(const RoundTester *s) {
		return cond_score(s) || cond_count(s);
	}
};

RoundTester::RoundTester(SamplerInterface &sampler) : _sampler(sampler) {
	_sweets.setfunc_candy_updated(candy_updated);

	if (g_opt['e'])
		_sweets.setfunc_is_badfp(is_badfp);

	if (g_opt['t'] && g_opt['x'])
		_isdone = cond_score_or_count;
	else if (g_opt['x'])
		_isdone = cond_count;
	else
		_isdone = cond_score;
}

void RoundTester::main() {
	_best = 0;
	_bestscore = 0;
	_sample_count = 0;

	do {
		if (!acquire_sample())
			break;
		_sample_count++;
		_sweets.update(_sample);

		if (update_best()) {
			if (!g_opt['I'])
				plot_acc();
		}
	}
	while (!_isdone(this));

	if (g_opt['c'] || _sample_count == 0)
		return;

	report_results();
}

static void sample_filter(double *smp) {
	if (g_opt['f'])
		sca::ut::cut_high_and_low(smp, 6);

	sca::ut::normalize(smp, smp, sca::ut::threshold_kmeans(smp));
}

bool RoundTester::acquire_sample() {
	if (!_sampler.sampling(_sample))
		return false;
	sample_filter(_sample);
#if 0
	if (!g_opt['I'])
		plot(_sample, g_round, "sample");
#endif
	return true;
}

bool RoundTester::update_best() {
	if (_best != _sweets.get_best()) {
		_best = _sweets.get_best();
		_bestscore = _best->_bestscore;
		return true;
	}
	else {
		if (_bestscore < _best->_bestscore) {
			_bestscore = _best->_bestscore;
			return true;
		}
	}
	return false;
}

void RoundTester::plot_acc() {
	const double *acc = _sweets.get_acc();
	const double base = sca::ut::threshold_kmeans(acc);

	double vec[FPN];

	for (int i = 0; i < FPN; i++)
		vec[i] = acc[i] - base;

	//char seq[32];
	//std::sprintf(seq, "-acc%04d-", _sample_count);
	std::string graph_title = g_basename + "-acc"; //+ seq;
	plot(vec, graph_title, graph_title);
}

void RoundTester::report_results() {
	const sca::ut::Candy *best = _sweets.get_best();

	if (DISPLAY_ENABLED('p'))
		conprintf("\n"); // "\r"により改行されてないので

	if (DISPLAY_ENABLED('g'))
		sca::ut::report(g_console, best->_unitv);

	if (g_logf)
		sca::ut::report(g_logf, best->_unitv);

	plot(best->_unitv, g_round, g_basename);

	sca::ut::Candy::vec_t fav(_sweets.collect_favorable());
	teeprintf("\n");
	teeprintf("%d samples has been acquired\n", _sample_count);
	teeprintf("%d fingerprints has been appeared\n", _sweets.total_candies_count());
	teeprintf("%d favorable fingerprints has been extracted\n", (int)fav.size());
	for (unsigned i = 0; i < fav.size(); i++) {
		sca::ut::Candy::vec_t::value_type p(fav[i]);
		teeprintf(
			"  #%-2d %s %.3f [%6.3f] %d\n", i + 1,
			p->tostring().c_str(),
			p->_bestscore,
			p->_totalscore,
			p->_encounter);
	}
	teeprintf("\n");
}

// recount sample
static int opt_I_main() {
	FILE *dat = stdin;

	if (g_samplename != "-")
		dat = fopen(g_samplename, "rt");

	g_round = g_basename = g_samplename;
	g_logf = DEVICE_NULL;

	FileSampler sampler(dat);
	RoundTester tester(sampler);
	tester.main();

	return EXIT_SUCCESS;
}

// key scheduler
static void opt_K_main(int argc, char **argv) {
	sca::Fingerprint fp;

	for (int arg_i = 1; arg_i < argc; arg_i++) {
		uint64_t key = /*std::*/strtoull(argv[arg_i], NULL, 16);

		if (g_opt['s']) {
			fp.init_by_subkey((uint32_t)key);
			std::printf("%08x %s\n", (uint32_t)key, fp.tostring().c_str());
			continue;
		}

		uint32_t kx[4];

		keysched00(key, kx, g_protocol);
		std::printf(">> %016" PRIx64 "\n", key);
		for (int i = 0; i < 4; ++i) {
			fp.init_by_subkey(kx[3 - i]);
			std::printf("subkey%d: %08x %s %s\n",
						i + 1, kx[3 - i], fp.tocode().c_str(), fp.tobitstr().c_str());
			if (g_opt['d'])  // debug: サブキーの一意性を調べる
				extract_subkey(fp);
			//一意性は確かなものと仮定してKeyCacheに追加
			//sca::ut::KeyCache::add(fp, kx[3 - i]);
		}
	}
	//sca::ut::KeyCache::save(g_cashfile);
}

// extract subkey
static void opt_E_main(int argc, char **argv) {
	sca::Fingerprint fp;

	for (int i = 1; i < argc; i++) {
		fp.init_by_code(argv[i]);
		std::printf(">> %s\n", fp.tostring().c_str());
		extract_subkey(fp);
	}
}

class FingerprintAggregator {
  public:
	struct Candidate : public sca::Fingerprint {
		int    count;
		double score;
		int    encounter;

		Candidate(uint64_t num = 0)
			: sca::Fingerprint(num)
			, count(0)
			, score(0)
			, encounter(0) {
		}

		void countup(const sca::ut::Candy *p) {
			count     += 1;
			score     += p->_totalscore;
			encounter += p->_encounter;
		}

		bool operator<(const Candidate &right) const {
			return count < right.count;
		}
	};

	int main(ShufSampler &sampler, int shuf_count);
	bool do_strict(sca::ut::SampleCapture &cap, int shuf_count, int verify_count);

	int size() const {
		return (int)v.size();
	}

	const Candidate &operator[](int i) const {
		return v.at(i);
	}

  private:

	static bool is_badfp(const sca::Fingerprint &fp) {
		uint32_t subkey;
		return sca::ut::KeyCache::fetch(fp, subkey) && subkey == 0;
	}

	std::vector<Candidate> v;
};

int FingerprintAggregator::main(ShufSampler &sampler, int shuf_count) {
	std::map<uint64_t, int> index_map;
	v.clear();

	sca::ut::KeyCache::load(g_cashfile);
	sca::ut::MilleFeuille sweets;
	sweets.setfunc_is_badfp(is_badfp);

	for (int loop = 0; loop < shuf_count; loop++) {
		double tmp[FPN];

		sweets.clear();
		sampler.rewind();
		while (sampler.sampling(tmp)) {
#if 1		// fpsqueezeの効果が絶大なので、フィルタのような小細工は無しでいいかも。
			sample_filter(tmp);
#endif
			sweets.update(tmp);
		}

		const sca::ut::Candy *best = sweets.get_best();

		if (!best) // no sample
			return 0;

		if (is_badfp(*best)) // subkeyが出ないと判っているfpは除外する
			continue;

		uint64_t fpnum = best->tonumber();
		int index;

		if (index_map.find(fpnum) == index_map.end()) {
			index = (int)v.size();
			index_map[fpnum] = index;
			v.push_back(Candidate(fpnum));
		}
		else
			index = index_map[fpnum];

		v[index].countup(best);
	}

	for (std::vector<Candidate>::iterator it = v.begin(); it != v.end(); it++) {
		it->score     /= it->count;
		it->encounter /= it->count;
	}

	std::sort(v.rbegin(), v.rend());

	return (int)v.size();
}

bool FingerprintAggregator::do_strict(sca::ut::SampleCapture &cap, int shuf_count, int verify_count) {
	ShufSampler shufsampler(cap);
	sca::Fingerprint first_fp;
	int count = 0;
	double score = 0;
	int encounter = 0;

	for (int verify = 0; verify < verify_count; verify++) {
		this->main(shufsampler, shuf_count);
		if (v.size() == 0)
			return false;

		if (verify == 0)
			first_fp = v[0];
		else if (v[0] != first_fp)
			return false;

		if (v.size() > 1 && v[0].count == v[1].count)
			return false;

		count += v[0].count;
		score += v[0].score;
		encounter += v[0].encounter;
	}

	count /= verify_count;
	score /= verify_count;
	encounter /= verify_count;

	v[0].count = count;
	v[0].score = score;
	v[0].encounter = encounter;

	return true;
}

// fpsqueeze.pl 相当の処理
static int opt_Z_main() {
	FILE *dat = stdin;

	if (g_samplename != "-")
		dat = fopen(g_samplename, "rt");

	sca::ut::SampleCapture cap;
	ShufSampler shufsampler(cap);
	FileSampler filesampler(dat);

	import(filesampler, cap);

	FingerprintAggregator ag;

	if (ag.main(shufsampler, 1000) <= 0)
		return EXIT_FAILURE;

	int n = ag.size();
	int total_count = 0;

	for (int i = 0; i < n; i++)
		total_count += ag[i].count;

	n = std::min(n, 5);
	for (int i = 0; i < n; i++) {
		const FingerprintAggregator::Candidate &c = ag[i];
		conprintf(
			"#%d %s [%6.3f] %6.2f%%\n",
			i + 1,
			c.tostring().c_str(),
			c.score,
			c.count * 100.0 / total_count);
	}
	conprintf("%d samples has proceeded, narrow downed to %d fingerprint(s).\n\n", cap.size(), ag.size());

	extract_subkey(ag[0]);

	return EXIT_SUCCESS;
}

static int sca_main(int argc, char **argv) {
	SmartCard2 card;

	if (card.connect(0) < 0)
		return EXIT_FAILURE;

	sca::Workbench wb(argc, argv, card);
	setup(wb);

	StopWatch sw;
	FingerprintAggregator ag;
	sca::Fingerprint loop_prev_fp;

	// メインループ
	for (int loop = 1; wb._round < 4; loop++, conprintf("\n\n")) {
		g_round = ordinal(wb._round + 1);
		openlog(wb, card, loop == 1);
		teeprintf("======== %s round ( %s time )\n", g_round.c_str(), ordinal(loop).c_str());

		// 1ラウンド測定
		{
			RawSampler raw_sampler(wb);
			RoundTester tester(raw_sampler);
			tester.main();
			if (g_opt['1'])
				break; // an one round only
			if (loop == 1)
				loop_prev_fp = *tester.get_best();
		}

		teeprintf("**** fingerprints narrow-down phase ( we have %d samples )\n", g_samples[wb._round].size());

		// 複数回集計し、第1位が変動しない事を確認
		if (ag.do_strict(g_samples[wb._round], 100, 25) == false) {
			teeprintf("unstable.\n");
			goto nextloop;
		}

		teeprintf("narrow downed to %d fingerprint(s).\n\n", ag.size());

		{
			const int sample_count = g_samples[wb._round].size();
			const int n = std::min(ag.size(), 3);
			int count_total_top3 = 0;

			for (int i = 0; i < n; i++)
				count_total_top3 += ag[i].count;

			// fpsqueeze.pl 処理結果表示(第3位まで)
			for (int i = 0; i < n; i++) {
				const FingerprintAggregator::Candidate &c = ag[i];

				teeprintf(
					"  #%d  %s [%6.3f] %-3d %5.1f%%\n",
					i + 1,
					c.tostring().c_str(),
					c.score,
					c.encounter,
					c.count * 100.0 / count_total_top3);
			}
			teeprintf("\n");

			// スコアが閾値未満ならハネる
			if (ag[0].score < g_score_threshold) {
				teeprintf("score is less than threshold. ( %.3f < %.3f )\n", ag[0].score, g_score_threshold);
				goto nextloop;
			}

			// ゴミカウント数ならハネる
			if (ag[0].encounter < 4) {
				teeprintf("encounter is too less.\n");
				goto nextloop;
			}

			// 前回のfpと違うならハネる
			if (loop_prev_fp != ag[0]) {
				teeprintf(
					"fingerprint is not same as previous. ( %s != %s )\n",
					ag[0].tocode().c_str(),
					loop_prev_fp.tocode().c_str());
				goto nextloop;
			}

			// 前回のfpと同一且つサンプル数が150以上なら合格
			if (sample_count >= 150)
				goto forward_round;

			// 第1位の出現率が規定値未満ならハネる
			{
				// サンプル数に応じてしきい値を決定
				const double threshold = std::max(95.0 - ((sample_count / 50.0) * 10), 60.0);
				const double rate = ag[0].count * 100.0 / count_total_top3;

				if (rate < threshold) {
					teeprintf("appearance rate is less than threshold. ( %.1f%% < %.1f%% )\n", rate, threshold);
					goto nextloop;
				}
			}

			// 第1位の出現数が規定値超え且つ前回のfpと同一なら合格
			goto forward_round;
		}

nextloop:
		// サンプル数が500を超えても収束しない場合はラウンドを巻き戻す
		if ((g_samples[wb._round].size() > 500) && (wb._round > 0)) {
			teeprintf("backward to previous round.\n");
			teeprintf("processing time %s\n", sw.laptime().c_str());
			g_samples[wb._round].clear();
			wb._round--;
			closelog();
			loop = 0;
			continue;
		}
		loop_prev_fp = ag[0];
		closelog(false);
		continue;

forward_round:
		wb._subkey[wb._round] = extract_subkey(ag[0]);
		if (wb._subkey[wb._round] == 0)
			goto nextloop;

		teeprintf("processing time %s\n", sw.laptime().c_str());
		if (++wb._round >= 4) {								// 最終ラウンドが完了の場合は key を求める
			reverse_key_scheduler(wb);
			teeprintf("\n");
			teeprintf("total processing time %s\n", sw.elapsed().c_str());
		}
		closelog();
		loop = 0;
	}

	return EXIT_SUCCESS;
}

static void usage(const char *cmd) {
	const char *p = std::strrchr(cmd, '/');

	if (!p)
		p = std::strrchr(cmd, '\\');
	if (p)
		cmd = p + 1;

	std::printf(
//		"--------------------------------------------------------------------------------"
		"使用法: %s [オプション] [subkey1 [subkey2 [subkey3 [subkey4]]]]\n"
		"  -C N     R-test のコマンドを指定します。 0=EMM 1=ECM 2=CHK  (初期値=0)\n"
		"  -w XXYY  ECM/CHK コマンドのワーク鍵 (Kw) を指定します。\n"
		"             XX:事業体識別(16進数) YY:ワーク鍵識別(16進数)\n"
		"             -C オプションが明示的に指定されていない場合、-C1 と同様に動作します。\n"
		"  -p N     プロトコル番号(16進数)を指定します。 R-test または -K オプションに影響します。\n"
		"  -n N     テストごとのコマンド数を指定します。 (初期値=1) [N_MAX として]\n"
		"  -b N     コマンド内の暗号ブロックの数を指定します。 [BLOCK_NUM として]\n"
		"             意味を理解できない場合は不使用がベターです。\n"
		"  -m N     R-test の測定方法を指定します。 0=各1回 1=連続  (初期値=0)\n"
		"  -c       サンプルを STDOUT に書き出します。画面出力はありません。\n"
		"  -I FILE  指定されたファイルをサンプル入力として再読み込みします。FILEは - 、読み込み STDIN\n"
		"  -t NUM   サンプリングのプロセスを終了させるスコアしきい値を指定します。 (初期値=2.0)\n"
		"  -x N     サンプリングのプロセスを終了させるサンプル数を指定します。\n"
		"             -t を明示的に指定した場合、カウントリミッターとして動作します。\n"
		"             0=無限大、-I オプションの使用に便利です。\n"
		"  -1       1ラウンドのみ実行。2ラウンド以降は実行しません。\n"
		"  -l       brute-force 抽出プロセスをスキップします。\n"
		"  -v FLAG  画面表示項目の FLAG を指定します。\n"
		"             [a]すべて [p]サンプリングの進行 [f]フィンガープリント [g]グラフ\n"
		"  -e       問題のあるフィンガープリントの早期検出を有効にします。\n"
		"  -f       high/low カットフィルターを有効にします。\n"
		"  -g       gnuplot を使用します。\n"
		"\n"
		"  -E       コマンドラインで指定された fp-code から subkey を抽出します。\n"
		"  -K       コマンドラインで指定された key から key schedule を転送します。\n"
		"\n"
		"  -i N     Group ID を指定します。 [N=1-7] (初期値=0)\n"
		"\n"
		"  -Z FILE  fpsqueeze.pl と同じ動作です。\n"
		"\n"
		"  -h       このメッセージを表示して終了します。\n"
		, cmd);
	std::exit(EXIT_FAILURE);
}

static void get_options(int argc, char **argv) {
	int opt;

	while ((opt = getopt(argc, argv, "C:w:p:n:b:m:cI:Z:t:x:i:1lv:efgEKh Asdr")) != -1) {
		g_opt[opt & 0x7f] = true;
		switch (opt) {
		case 't':
			g_score_threshold = std::strtod(optarg, NULL);
			break;
		case 'b':
			g_block_num = std::atoi(optarg);
			break;
		case 'C':
			g_cmd = std::atoi(optarg);
			if (g_cmd < 0 || g_cmd > 2)
				usage(argv[0]);
			break;
		case 'c':
			g_console = DEVICE_NULL;
			g_opt['1'] = true;
			break;
		case 'n':
			g_cmd_repeat_num = std::atoi(optarg);
			break;
		case 'p':
			g_protocol = std::strtoul(optarg, NULL, 16) & 0xff;
			break;
		case 'I':
		case 'Z':
			g_samplename = optarg;
			break;
		case 'm':
			g_test_method = std::atoi(optarg);
			break;
		case 'v': {
			const char *p = optarg;
			while (*p)
				g_display[*p++ & 0x7f] = true;
			break;
		}
		case 'w': {
			long kw = std::strtoul(optarg, NULL, 16);
			g_bgid = (kw >> 8) & 0xff;
			g_kwid = kw & 0xff;
			break;
		}
		case 'x':
			g_sampling_count_limit = std::atoi(optarg);
			break;
		case 'i': // Specify Group ID
			sca::Workbench::id_index = std::atoi(optarg);
			if (sca::Workbench::id_index < 1 || sca::Workbench::id_index > 7)
				usage(argv[0]);
			break;

		case 'h':
		case '?':
			usage(argv[0]);
		}
	}
}

static void opt_check_bad_pair(const char *pattern, ...) {
	int c = 0;
	va_list ap;
	va_start(ap, pattern);

	while (pattern) {
		const char *p = pattern;
		int first = *p++ & 0xff;

		if (!g_opt[first]) {
			pattern = va_arg(ap, const char *);
			continue;
		}
		while (*p) {
			int second = *p++ & 0xff;

			if (g_opt[second]) {
				std::printf("Can't use option -%c with -%c\n", first, second);
				c++;
			}
		}
		pattern = va_arg(ap, const char *);
	}

	va_end(ap);

	if (c)
		std::exit(EXIT_FAILURE);
}

int main(int argc, char **argv) {
	try {
		std::srand(static_cast<unsigned>(std::time(NULL)));
		std::setbuf(stdout, NULL);
		std::setbuf(stderr, NULL);
		std::atexit(sca::ut::KeyCache::teardown);

		for (int i = 1; i < argc; i++)
			g_cmdline += argv[i], g_cmdline += " ";
#if SCA_CPP11
		if (!g_cmdline.empty())
			g_cmdline.pop_back();
#else
		if (!g_cmdline.empty())
			g_cmdline.resize(g_cmdline.size() - 1);
#endif

		get_options(argc, argv);

		opt_check_bad_pair(
			"ZCIEK",
			"CIEK",
			"IEK",
			"EK",
			NULL);

		// 非オプション引数をargv前方へ詰める (argv[]にオプションは無かった事にする)
		if (optind > 1) {
			int i = optind, j = 1;

			while (i < argc)
				argv[j++] = argv[i++];
			argc -= optind - 1;
		}

		if (g_opt['w']) {
			if (!g_opt['C'])
				g_cmd = kECM;
		}
		else {
			switch (g_cmd) {
			case kECM:
			case kCHK:
				std::printf("Must specify -w option to using -C%d\n", g_cmd);
				return EXIT_FAILURE;
			}
		}

		if (!g_opt['p']) {
			switch (g_cmd) {
			case kEMM:
			case kECM:
				g_protocol = 0;
				break;
			case kCHK:
				g_protocol = 1;
				break;
			}
		}

		if (!g_opt['b']) {
			switch (g_cmd) {
			case kEMM:
				g_block_num = 13;
				break;
			case kECM:
			case kCHK:
				g_block_num = 14;
				break;
			}
		}

		// e/fp2skコマンド相当の動作
		if (g_opt['E']) {
			opt_E_main(argc, argv);
			return EXIT_SUCCESS;
		}

		// ファイルからサンプルを読んで再集計
		if (g_opt['I'])
			return opt_I_main();

		// ファイルからサンプルを読んで再集計(fpsqueeze.pl相当)
		if (g_opt['Z'])
			return opt_Z_main();

		// rksコマンドのパラメータ1個相当の動作
		if (g_opt['K']) {
			opt_K_main(argc, argv);
			return EXIT_SUCCESS;
		}

		// rksコマンド相当の動作
		if (argc >= 5) {
			sca::Workbench wb(argc, argv);

			reverse_key_scheduler(wb);
			return EXIT_SUCCESS;
		}

		return sca_main(argc, argv);
	}
	catch (std::runtime_error e) {
		std::fprintf(stderr, "\n%s\n", e.what());
		return EXIT_FAILURE;
	}
	catch (std::exception e) {
		std::fprintf(stderr, "\n%s\n", e.what());
		return EXIT_FAILURE;
	}
	catch (...) {
		std::fprintf(stderr, "\nException has occurred\n");
		return EXIT_FAILURE;
	}

	return EXIT_SUCCESS;
}
