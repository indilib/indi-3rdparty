/*
    SBIG CCD driver: locating the FPGA file stfga.bin

    Copyright (C) 2026 Jasem Mutlaq (mutlaqja AT ikarustech DOT com)

    This library is free software; you can redistribute it and/or modify
    it under the terms of the GNU Lesser General Public License as published
    by the Free Software Foundation; either version 2.1 of the License, or
    (at your option) any later version.

    This library is distributed in the hope that it will be useful, but
    WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
    or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
    License for more details.

    You should have received a copy of the GNU Lesser General Public License
    along with this library; if not, write to the Free Software Foundation,
    Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301 USA
*/

// The interposed open() and fopen() below must match glibc's plain declarations,
// without the fortify wrappers or the renaming to open64()/fopen64(). glibc refuses
// _TIME_BITS=64 without _FILE_OFFSET_BITS=64, so it goes too when a build sets it;
// nothing in this file uses time_t.
#undef _FORTIFY_SOURCE
#undef _FILE_OFFSET_BITS
#undef _TIME_BITS

#include "sbig_fpga.h"

#include "config.h"

#include <atomic>
#include <cstring>
#include <unistd.h>

#ifdef __linux__
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#endif

namespace sbig_fpga
{

const char *const VendorPath = "/lib/firmware/stfga.bin";

namespace
{

std::atomic<const char *> testVendorPath { nullptr };
std::atomic<const char *> testFallbackPath { nullptr };

const char *vendorPathInUse()
{
    const char *path = testVendorPath.load();
    return path != nullptr ? path : VendorPath;
}

bool fileExists(const char *path)
{
    return access(path, F_OK) == 0;
}

}

const char *fallbackPath()
{
    const char *path = testFallbackPath.load();
    return path != nullptr ? path : SBIG_FPGA_DATA_PATH;
}

const char *resolve(const char *path, const char *vendorPath, const char *fallback, bool (*exists)(const char *))
{
    if (path == nullptr || vendorPath == nullptr || fallback == nullptr || strcmp(path, vendorPath) != 0)
        return path;

    // A file at the vendor path always wins, so normal installs behave as before.
    if (exists(vendorPath) || !exists(fallback))
        return path;

    return fallback;
}

const char *resolve(const char *path)
{
    return resolve(path, vendorPathInUse(), fallbackPath(), fileExists);
}

bool findFile(std::string &found)
{
    const char *const candidates[] = { vendorPathInUse(), fallbackPath() };
    for (const char *path : candidates)
    {
        if (access(path, R_OK) == 0)
        {
            found = path;
            return true;
        }
    }
    return false;
}

void setPathsForTesting(const char *vendorPath, const char *fallback)
{
    testVendorPath.store(vendorPath);
    testFallbackPath.store(fallback);
}

}

#ifdef __linux__

// libsbig imports fopen() and open() on every architecture, and the fortified
// __open_2() on arm64. Definitions in the executable take precedence over libc's
// for calls from libsbig; each one only swaps the path of a read-only open and
// calls the libc version.

namespace
{

template <typename Function>
Function nextSymbol(const char *name)
{
    return reinterpret_cast<Function>(dlsym(RTLD_NEXT, name));
}

const char *resolveForRead(const char *path, bool readOnly)
{
    return readOnly ? sbig_fpga::resolve(path) : path;
}

bool isReadOnlyMode(const char *mode)
{
    return mode != nullptr && mode[0] == 'r' && strchr(mode, '+') == nullptr;
}

bool isReadOnlyFlags(int flags)
{
    return (flags & O_ACCMODE) == O_RDONLY && (flags & O_CREAT) == 0;
}

}

extern "C" FILE *fopen(const char *path, const char *mode)
{
    using Fopen = FILE * (*)(const char *, const char *);
    static const Fopen next = nextSymbol<Fopen>("fopen");
    if (next == nullptr)
    {
        errno = ENOSYS;
        return nullptr;
    }
    return next(resolveForRead(path, isReadOnlyMode(mode)), mode);
}

extern "C" int open(const char *path, int flags, ...)
{
    using Open = int (*)(const char *, int, ...);
    static const Open next = nextSymbol<Open>("open");
    if (next == nullptr)
    {
        errno = ENOSYS;
        return -1;
    }

    // The mode argument is only present when the call may create a file.
    mode_t mode = 0;
#ifdef __OPEN_NEEDS_MODE
    if (__OPEN_NEEDS_MODE(flags))
#else
    if ((flags & O_CREAT) != 0)
#endif
    {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }
    return next(resolveForRead(path, isReadOnlyFlags(flags)), flags, mode);
}

extern "C" int __open_2(const char *path, int flags)
{
    using Open2 = int (*)(const char *, int);
    static const Open2 next = nextSymbol<Open2>("__open_2");
    if (next == nullptr)
    {
        errno = ENOSYS;
        return -1;
    }
    return next(resolveForRead(path, isReadOnlyFlags(flags)), flags);
}

#endif
