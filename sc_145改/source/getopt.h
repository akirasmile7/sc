#pragma once

#ifdef __cplusplus
extern "C" {
#endif

extern int optind;
extern int optopt;
extern int opterr;
extern char *optarg;

extern int getopt(int argc, char *const argv[], const char *optstring);

#ifdef __cplusplus
}
#endif
