#if defined(unix) || defined(__unix__) || defined(__unix)
#else
#include <string.h>

int optind;
int optopt;
int opterr;
char *optarg;

int getopt(int argc, char *const argv[], const char *optstring) {
	static char *next = NULL;
	char c;
	const char *cp;

	if (optind == 0)
		next = NULL;

	optarg = NULL;

	if (next == NULL || *next == '\0') {
		if (optind == 0)
			optind++;

		if (optind >= argc || argv[optind][0] != '-' || argv[optind][1] == '\0') {
			optarg = NULL;
			if (optind < argc)
				optarg = argv[optind];
			return -1;
		}

		if (strcmp(argv[optind], "--") == 0) {
			optind++;
			optarg = NULL;
			if (optind < argc)
				optarg = argv[optind];
			return -1;
		}

		next = argv[optind] + 1;
		optind++;
	}

	c = *next++;
	cp = strchr(optstring, c);

	if (cp == NULL || c == ':')
		return '?';

	if (cp[1] == ':') {
		if (*next) {
			optarg = next;
			next = NULL;
		}
		else if (optind < argc) {
			optarg = argv[optind];
			optind++;
		}
		else
			return '?';
	}

	return c;
}
#endif
