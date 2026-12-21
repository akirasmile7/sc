#ifdef HAVE_CONFIG_H
#include "config.h"
#endif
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
	std::string g_samplename; // -I

	const char cashfile[] = "fpcash.txt";
}

#define DISPLAY_ENABLED(x) (g_display['a'] || g_display[x])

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

static void openlog(const sca::Workbench &wb, const SmartCard &card) {
	if (g_opt['c']) {
		g_datf = stdout;
		g_logf = DEVICE_NULL;
		return;
	}

	const uint64_t idnum = g_opt['s'] ? 0 : wb._cardinfo.idnum;

	const std::string bcasid(sca::ut::bcas_idnum2str(idnum));

	// g_basename
	{
		char tmp[64];

		std::sprintf(tmp, "%" PRId64, idnum >> 16);
		g_basename = tmp;
#if 1
#ifdef _WIN32
		CreateDirectoryA(tmp, 0);
#else
		mkdir(tmp, 0755);
#endif
		g_basename.push_back('/');
#else
		g_basename.push_back('-');
#endif

		if (g_cmd != 0) {
			std::sprintf(tmp, "kw%02x%02x", g_bgid, g_kwid);
			g_basename += tmp;
		}

		std::sprintf(tmp, "p%x", g_protocol & 4);
		g_basename += tmp;

		g_basename.push_back('-');
		g_basename += g_round;
	}

	g_logf = fopen(g_basename + ".txt", "at");
	g_datf = fopen(g_basename + ".dat", "at");

	static const char *cmd[] = { "EMM", "ECM", "CHK" };
	static const char *subkey[] = {
		"",
		"# subkey: %08x\n",
		"# subkey: %08x %08x\n",
		"# subkey: %08x %08x %08x\n"
	};
	const std::string start_time(datetime());

	std::fprintf(g_logf,   "Start: %s\n", start_time.c_str());
	std::fprintf(g_datf, "# Start: %s\n", start_time.c_str());

	std::fprintf(g_datf, "# Command Line: %s\n", g_cmdline.c_str());
	teeprintf(/*         */"Command Line: %s\n", g_cmdline.c_str());

	teeprintf("Performance Frequency: %g MHz (%g ns)\n", wb._frequency / 1000000, 1000000000 / wb._frequency);
	teeprintf("Card Reader: %s\n", card.get_reader_name());
	teeprintf("Card ID: %s [%c%03d]\n", bcasid.c_str(), wb._cardinfo.maker, wb._cardinfo.version);
	teeprintf("Command: %s", cmd[g_cmd]);
	if (g_opt['w']) teeprintf(" Kw=%02x%02x", g_bgid, g_kwid);
	teeprintf(" protocol=%02x", g_protocol);
	teeprintf(" n_blocks=%d  transmit %d times per R-test\n", g_block_num, g_cmd_repeat_num);

	if (wb._round) {
		std::fprintf(g_datf, subkey[wb._round], wb._subkey[0], wb._subkey[1], wb._subkey[2]);
		teeprintf(/*       */subkey[wb._round], wb._subkey[0], wb._subkey[1], wb._subkey[2]);
	}
}

static void closelog() {
	const std::string end_time(datetime());

	if (g_logf) {
		std::fprintf(g_logf, "\nEnd: %s\n--\n", end_time.c_str());
		std::fclose(g_logf);
		g_logf = NULL;
	}

	if (g_datf) {
		std::fprintf(g_datf, "# End: %s\n", end_time.c_str());
		std::fclose(g_datf);
		g_datf = NULL;
	}
}

static uint32_t extract_subkey(const sca::Fingerprint &fp) {
	uint32_t subkey;
	bool cached = false;
	int c;

	sca::ut::KeyCache::load(cashfile);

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
		sca::ut::KeyCache::save(cashfile);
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
			teeprintf("This is a very rare case! Please report an above line to DTV borad.\n");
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
	if (p) title_ = p + 1;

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
			std::sprintf(fmt, "%%2d/%d [%%s] %d\r", FPN, _count);
		else
			std::sprintf(fmt, "%%2d/%d [%%s] %d/%d\r", FPN, _count, g_sampling_count_limit);

		for (int i = 0; i < FPN; i++) {
			const int x = order[i];

			if (DISPLAY_ENABLED('p')) {
				bar[x] = '+';
				conprintf(fmt, i + 1, bar);
			}

			sample_out[x] = _wb.test_R(sca::rvalue(x), g_cmd_repeat_num);

			if (DISPLAY_ENABLED('p')) {
				bar[x] = '*';
				conprintf(fmt, i + 1, bar);
			}
		}

		for (int i = 0; i < FPN; i++)
			std::fprintf(g_datf, (i == FPN - 1) ? "%f\n" : "%f ", sample_out[i]);
		std::fflush(g_datf);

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

	uint32_t main();

	struct {
		bool bad_subkey; // 前段サブキーの不良
		// [TODO] 前段不良判定は未実装
	} _result;

  private:

	class MilleFeuille : public sca::ut::MilleFeuille {
		void candy_updated(const sca::ut::Candy *p) {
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
		bool is_badfp(const sca::Fingerprint &fp) {
			if (g_opt['e'])
				return extract_subkey(fp) == 0;
			return false;
		}
	};

	typedef bool(*cond_t)(const RoundTester *s);

	SamplerInterface &_sampler;
	cond_t			  _isdone;
	double			  _sample[FPN];
	MilleFeuille	  _sweets;
	int				  _sample_count;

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
	if (g_opt['t'] && g_opt['x'])
		_isdone = cond_score_or_count;
	else if (g_opt['x'])
		_isdone = cond_count;
	else
		_isdone = cond_score;

	_result.bad_subkey = false;
}

uint32_t RoundTester::main() {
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
		return 0;

	report_results();

	return extract_subkey(*_sweets.get_best());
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
	std::reverse(fav.begin(), fav.end());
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

bool RoundTester::acquire_sample() {
	if (!_sampler.sampling(_sample))
		return false;

	if (g_opt['f'])
		sca::ut::cut_high_and_low(_sample, 6);

	sca::ut::normalize(_sample, _sample, sca::ut::threshold_kmeans(_sample));

#if 0
	if (!g_opt['I'])
		plot(_sample, g_round, "sample");
#endif

	return true;
}

static int sca_main(int argc, char **argv) {
	SmartCard card;

	if (card.connect(0) < 0)
		return EXIT_FAILURE;

	if (g_opt['w'] && !sca::ut::is_kw_exists(card, g_bgid, g_kwid)) {
		std::printf("Kw%02x%02x is not exists in this card.\n", g_bgid, g_kwid);
		return EXIT_FAILURE;
	}

	sca::Workbench wb(argc, argv, card);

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

	sca::ut::KeyCache::load(cashfile);

	bool succeeded = false;

	while (wb._round < 4) {
		const char *ordinal[] = { "1st", "2nd", "3rd", "4th" };
		g_round = ordinal[wb._round];
		conprintf("======== %s round\n", g_round.c_str());

		openlog(wb, card);

		RawSampler sampler(wb);
		RoundTester tester(sampler);
		wb._subkey[wb._round] = tester.main();
		succeeded = wb._subkey[wb._round] != 0;

		if (succeeded && wb._round == 3)
			succeeded = reverse_key_scheduler(wb);

		closelog();

		if (g_opt['1'])
			break; // an one round only

		conprintf("\n");

		if (succeeded) {
			wb._round++;
			continue;
		}

		if (g_opt['r']) {
			if (wb._round > 0 && tester._result.bad_subkey)
				wb._round--;
			continue;
		}

		if (!succeeded)
			break;
	}

	sca::ut::KeyCache::teardown();

	return succeeded ? EXIT_SUCCESS : wb._round + 1;
}

// recount sample
static int opt_I_main() {
	FILE *dat = stdin;

	if (g_samplename != "-")
		dat = fopen(g_samplename, "rt");

	g_round = g_basename = g_samplename;
	g_logf = DEVICE_NULL;

	sca::ut::KeyCache::load(cashfile);

	FileSampler sampler(dat);
	RoundTester tester(sampler);
	tester.main();

	sca::ut::KeyCache::teardown();

	return EXIT_SUCCESS;
}

// key scheduler
static void opt_K_main(int argc, char **argv) {
	sca::Fingerprint fp;

	sca::ut::KeyCache::load(cashfile);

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

	sca::ut::KeyCache::teardown();
}

// extract subkey
static void opt_E_main(int argc, char **argv) {
	sca::Fingerprint fp;

	sca::ut::KeyCache::load(cashfile);

	for (int i = 1; i < argc; i++) {
		fp.init_by_code(argv[i]);
		std::printf(">> %s\n", fp.tostring().c_str());
		extract_subkey(fp);
	}

	sca::ut::KeyCache::teardown();
}

static void usage(const char *cmd) {
	const char *p = std::strrchr(cmd, '/');
	if (!p) p = std::strrchr(cmd, '\\');
	if (p) cmd = p + 1;

	std::printf(
//		"--------------------------------------------------------------------------------"
		"usage: %s [option] [subkey1 [subkey2 [subkey3 [subkey4]]]]\n"
		"  -C N     Specify command for R-test. 0=EMM 1=ECM 2=CHK  (Default=0)\n"
		"  -w XXYY  Specify work key (Kw) for ECM/CHK command.\n"
		"             XX:BroadcastGroupId(hex) YY:WorkKeyId(hex)\n"
		"             If -C option is not specified explicitly, behave as with -C1.\n"
		"  -p N     Specify protocol number (hex). Affect R-test or -K option\n"
		"  -n N     Specify number of commands per test.  (Default=1) [as N_MAX]\n"
		"  -b N     Specify number of cipher blocks in a command.  [as BLOCK_NUM]\n"
		"             Do not use if you do not know well.\n"
		"  -m N     Specify R-test measurement method. 0=Each-One 1=Batch  (Default=0)\n"
		"  -c       Write sample to STDOUT, no anything reports.\n"
		"  -I FILE  Recount the specified file as sample input. FILE is -, read STDIN\n"
		"  -t NUM   Specify score threshold for sampling process exit.  (Default=2.0)\n"
		"  -x N     Specify sample count number for sampling process exit.\n"
		"             If with -t specified explicitly, behave as the count limiter.\n"
		"             0=Infinity, useful for using -I option.\n"
		"  -1       An one round only, no automatically progress.\n"
		"  -l       Skip brute-force extraction process.\n"
		"  -v FLAG  Specify flag of verbose displaying item.\n"
		"             [a]All [p]Sampling progress [f]Fingerprint [g]Graph\n"
		"  -e       Strive for early detection of bad FP.\n"
		"  -f       Enable high/low cut filter.\n"
		"  -g       Using gnuplot.\n"
		"\n"
		"  -E       Extract the subkey from fp-code specified in command line.\n"
		"  -K       Forward key schedule from key specified in command line.\n"
		"\n"
		"  -h       Display this message and exit.\n"
		, cmd);
	std::exit(EXIT_FAILURE);
}

static void get_options(int argc, char **argv) {
	int opt;
	while ((opt = getopt(argc, argv, "C:w:p:n:b:m:cI:t:x:1lv:efgEKh sdr")) != -1) {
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
			"CIEK",
			"IEK",
			"EK",
			0);

		// argv[]にオプションは無かった事にする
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

		// rksコマンドのパラメータ1個相当の動作
		if (g_opt['K']) {
			opt_K_main(argc, argv);
			return EXIT_SUCCESS;
		}

		// rksコマンド相当の動作
		if (argc == 5) {
			sca::Workbench wb(argc, argv);
			reverse_key_scheduler(wb);
			return EXIT_SUCCESS;
		}

		// ファイルからサンプルを読んで再集計
		if (g_opt['I'])
			return opt_I_main();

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

//	return EXIT_SUCCESS;
}
