#! /bin/sh
#libtoolize -icf
aclocal
autoheader
autoconf
automake --foreign --add-missing

