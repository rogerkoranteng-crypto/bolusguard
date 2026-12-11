// Small helpers shared by the supervisor's source files. Not part of the public API.
#pragma once
#include <cstdarg>
#include <cstdint>
#include <cstdio>

#include "supervisor.h"

namespace bg::detail {

constexpr int64_t kMin = 60000;

inline void vfmt(char* out, size_t cap, const char* fmt, va_list ap) { std::vsnprintf(out, cap, fmt, ap); }

struct U {  // short-lived formatted units
    char s[24];
    explicit U(int32_t cu) { format_units(cu, s, sizeof s); }
};

}  // namespace bg::detail
