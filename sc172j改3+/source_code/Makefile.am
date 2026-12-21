AUTOMAKE_OPTIONS = foreign
noinst_PROGRAMS = sc

sc_SOURCES = main.cpp sca.cpp sca.h cipher.c cipher.h mt19937.h scard.h

if USING_PCSC
sc_CXXFLAGS = $(PCSC_CFLAGS)
sc_LDADD    = $(PCSC_LIBS)
endif

EXTRA_DIST = getopt.c getopt.h fpsqueeze.pl

