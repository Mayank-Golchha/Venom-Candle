#include "utils/Log.h"

#include <cstdarg>
#include <cstdio>

namespace vc::log {
namespace {

void writeLine(const char* prefix, const char* format, std::va_list args)
{
    std::fputs(prefix, stderr);
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

} // namespace

void info(const char* format, ...)
{
    std::va_list args;
    va_start(args, format);
    writeLine("[info]  ", format, args);
    va_end(args);
}

void warn(const char* format, ...)
{
    std::va_list args;
    va_start(args, format);
    writeLine("[warn]  ", format, args);
    va_end(args);
}

void error(const char* format, ...)
{
    std::va_list args;
    va_start(args, format);
    writeLine("[error] ", format, args);
    va_end(args);
}

} // namespace vc::log
