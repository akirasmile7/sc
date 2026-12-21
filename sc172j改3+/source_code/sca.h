#pragma once

#include <stdint.h>

#include <vector>
#include <map>
#include <set>
#include <string>

#include <cstdio>
#include <cstddef>
#include <cassert>

#include <winscard.h>

#define SCA_CPP11 (__cplusplus >= 201103) || (_MSC_VER >= 1800)

#if SCA_CPP11
#include <random>
#else
#include "mt19937.h"
#endif

namespace sca {

	constexpr int FPN = 33; // number of Fingerprint elements // 20240629 const -> constexpr
	constexpr int BLOCKSIZE = 2 * sizeof(uint32_t);           // 20240629 const -> constexpr

	typedef std::vector<uint8_t> ByteArray;
	typedef std::vector<double> DVec;

	namespace ut {
		uint16_t check_response(LPCBYTE rbuf, DWORD rsize, LONG result);
		bool is_kw_exists(SCARDHANDLE hCard, uint8_t bgid, uint8_t kwid);

		double threshold_smax(const double *sample);
		double threshold_kmeans(const double *sample);

		void normalize(double *dst, const double *src, double shift = 0);
		double dotproduct(const double *v0, const double *v1);

		void cut_high_and_low(double *sample, int n);

		void report(FILE *out, const double *sample, double threshold = 0);

		uint64_t code2number(const std::string &code);
		std::string number2code(uint64_t num);
		std::string bcas_idnum2str(uint64_t idnum);
	}

	uint32_t rvalue(int i);

	class CommandTemplate {
		int       _nblock;
		int       _offset_of_payload;
		uint16_t  _expected_return_code;
		ByteArray _command;
	  public:
		void setup_emm(int nblock, const uint8_t cardid[6], uint8_t protocol);
		void setup_ecm(int nblock, uint8_t bgid, uint8_t kid, uint8_t protocol);
		void setup_chk(int nblock, uint8_t bgid, uint8_t kid, uint8_t protocol);

		uint8_t *payload_begin() {
			return _command.data() + _offset_of_payload;
		}

		uint8_t *payload_end() {
			return payload_begin() + _nblock * BLOCKSIZE;
		}

		uint16_t expected_return_code() const {
			return _expected_return_code;
		}

		ByteArray::const_iterator cmd_begin() const {
			return _command.begin();
		}

		ByteArray::const_iterator cmd_end() const {
			return _command.end();
		}

		const uint8_t *cmd_data() const {
			return _command.data();
		}

		int cmd_bytes() const {
			return static_cast<int>(_command.size());
		}
	};

	class Fingerprint {
		uint64_t _num;
	  public:
		Fingerprint(uint64_t num = 0) : _num(num) {}
		Fingerprint(const double *a, double threshold) {
			init_by_sample(a, threshold);
		}

		void init_by_number(uint64_t num) {
			_num = num;
		}

		void init_by_code(const std::string &code) {
			_num = ut::code2number(code);
		}

		void init_by_sample(const double *a, double threshold);
		void init_by_subkey(uint32_t k);

		int extract_candidate(uint32_t &out) const;

		std::string tobitstr() const;

		template <typename T>
		void toarray(T &a) const {
			for (int i = 0; i < FPN; i++)
				a[FPN - 1 - i] = static_cast<char>(1 & (_num >> i));
		}

		std::string tocode() const {
			return ut::number2code(_num);
		}

		std::string tostring() const {
			return tobitstr() + " " + tocode();
		}

		uint64_t tonumber() const {
			return _num;
		}

		operator uint64_t() const {
			return _num;
		}
	};

	struct Workbench {
		const SCARDHANDLE	_card;

		struct {
			uint8_t			maker;
			uint8_t			version;
			uint8_t			id[6];
			uint64_t		idnum;
			int				groupid;
			uint8_t			type;
		}					_cardinfo;

		int					_round;
		uint32_t			_subkey[4];
		CommandTemplate		_testee;

		double				_frequency;
		double				_count2ms;

#if SCA_CPP11
		std::mt19937		_mt;
#else
		mt19937				_mt;
#endif

		static int id_index; // -iオプション
		static bool	AVRdeSCR; // "AVR de SCR" 有効/無効フラグ

		Workbench(int argc, char **argv, SCARDHANDLE hCard = 0);

		void set_test_method(int type_n);

		double test_R(uint32_t R, int nrepeat) {
			return (this->*_test_R_ptr)(R, nrepeat);
		}

		bool reverse_schedule(uint64_t &key, uint8_t protocol = 0) const;

	  private:
		void retrieve_card_information();
		double test_R_type1(uint32_t R, int nrepeat);
		double test_R_type2(uint32_t R, int nrepeat);
		double test_R_type1_with_AVRdeSCR(uint32_t R, int nrepeat);
		uint64_t (*_query_perf_counter)();

		ByteArray			_pool; // for test_R_type2
		double (Workbench::*_test_R_ptr)(uint32_t R, int n);
	};

	namespace ut {
		struct Scorer {
			Scorer(const double *sample, double threshold);
			double threshold;
			double min;
			double max;
			double hi_min;
			double lo_max;
			double hi_average;
			double lo_average;
			double separation_score;
			operator double() const {
				return separation_score;
			}
		};

		struct Candy : public Fingerprint { // Fingerprint candidate -> Candy
			enum mark {
				OBSCURE   = ' ',
				FAVORABLE = '*',
				NO_SUBKEY = '-',
			};

			int    _encounter;
			mark   _mark;
			double _latestscore;
			double _bestscore;
			double _totalscore;
			double _idealv[FPN];
			double _unitv[FPN];
			double _quality;

			typedef std::vector<const Candy *> vec_t;

			Candy(uint64_t fpnum);

			void update(const double *unitvec, double quality);

			static bool less_ptr(const Candy *a, const Candy *b) {
				return a->_totalscore < b->_totalscore;
			}
		};

		class MilleFeuille {
			typedef std::map<uint64_t, Candy *> map_t;
			typedef std::set<const Candy *> set_t;

			double       _acc[FPN];
			map_t        _candies;
			set_t        _favorable;
			const Candy *_best;
			void       (*_candy_updated)(const Candy *);
			bool       (*_is_badfp)(const Fingerprint &);

			static void default_candy_updated(const Candy *p) {
				(void)p;
			}

			static bool default_is_badfp(const Fingerprint &fp) {
				(void)fp;
				return false;
			}

			void update_best(const Candy *p);
		  public:
			MilleFeuille()
				: _candy_updated(default_candy_updated)
				, _is_badfp(default_is_badfp) {
				clear();
			}

			virtual ~MilleFeuille() {
				clear();
			}

			void clear();

			void update(const double *sample);

			void setfunc_candy_updated(void(*candy_updated)(const Candy *)) {
				_candy_updated = candy_updated ? candy_updated : default_candy_updated;
			}

			void setfunc_is_badfp(bool(*is_badfp)(const Fingerprint &)) {
				_is_badfp = is_badfp ? is_badfp : default_is_badfp;
			}

			const double *get_acc() const {
				return _acc;
			}

			const Candy *get_best() const {
				return _best;
			}

			Candy::vec_t collect_favorable() const;

			int total_candies_count() const {
				return static_cast<int>(_candies.size());
			}

		  private:
			MilleFeuille(const MilleFeuille &);
			MilleFeuille &operator=(const MilleFeuille &);
		};

		class KeyCache {
			std::map<uint64_t, uint32_t> _map;
			uint32_t _latest_digest;
			static KeyCache *instance_;
			static KeyCache *singleton();
			KeyCache();
			uint32_t digest() const;
		  public:
			static bool fetch(uint64_t fp, uint32_t &key);
			static void add(uint64_t fp, uint32_t key);
			static void load(const std::string &filename);
			static void save(const std::string &filename);
			static void teardown();
		};

		class SampleCapture {
			DVec v;
		  public:
			void clear() {
				v.clear();
			}
			int size() const {
				return static_cast<int>(v.size() / FPN);
			}
			const double *operator[](int index) const {
				assert(index >= 0 && index < size());
				return v.data() + index * FPN;
			}
			void push(const double *sample) {
				const double *end = sample + FPN;
				while (sample < end)
					v.push_back(*sample++);
			}
		};
	}
}
