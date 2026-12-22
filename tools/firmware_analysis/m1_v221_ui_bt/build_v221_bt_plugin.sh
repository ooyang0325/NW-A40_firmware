#!/bin/sh
set -eu
cd "$(dirname "$0")"
: "${QTDIR:?Set QTDIR to the Sony Qt 5.6 ARM SDK prefix}"
: "${CXX:?Set CXX to the ARM cross compiler using libc++ ABI}"
"$QTDIR/bin/moc" v221_bt_plugin.cpp -o v221_bt_plugin.moc
"$CXX" -std=c++11 -fPIC -shared -O2 -fvisibility=hidden \
  -I"$QTDIR/include" -I"$QTDIR/include/QtCore" -I"$QTDIR/include/QtQml" \
  v221_bt_plugin.cpp -L"$QTDIR/lib" -lQt5Qml -lQt5Core -ldl -o libv221bt.so
