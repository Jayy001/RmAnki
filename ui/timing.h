#pragma once
// RMANKI_TIMING=1 prints "T <ms since start> ..." lines to stderr (start-up, core calls, render). Off by default: zero cost besides a flag test.
#include <QElapsedTimer>
#include <QtGlobal>
#include <cstdio>
inline bool tOn() { static const bool on = qEnvironmentVariableIsSet("RMANKI_TIMING"); return on; }
inline QElapsedTimer &tClock() { static QElapsedTimer t = [] { QElapsedTimer x; x.start(); return x; }(); return t; }
#define TLOG(...) do { if (tOn()) { fprintf(stderr, "T %6lld ms  ", (long long)tClock().elapsed()); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)
