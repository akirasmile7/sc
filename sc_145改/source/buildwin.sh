#! /bin/sh

./autogen.sh

export CXXFLAGS="-O2 -Wall -fno-rtti -std=c++11 -DNDEBUG"
export LDFLAGS=-static

./configure --host=x86_64-w64-mingw32
make clean all
x86_64-w64-mingw32-strip sc.exe
cp sc.exe ../sc-x64.exe

./configure --host=i686-w64-mingw32
make clean all
i686-w64-mingw32-strip sc.exe
cp sc.exe ../sc-x86.exe

hg purge --all

