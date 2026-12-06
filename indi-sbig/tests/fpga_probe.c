/*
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

/*
 * Stands in for libsbig: a shared library that opens a file with fopen() or open().
 * Its calls only reach the driver's interposed functions if the executable exports
 * them, which is what has to work for libsbig.
 */

#include "fpga_probe.h"

#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

int fpga_probe_fopen_read(const char *path, char *buffer, int size)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL)
        return -1;
    size_t n = fread(buffer, 1, (size_t)size, file);
    fclose(file);
    return (int)n;
}

int fpga_probe_open_read(const char *path, char *buffer, int size)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    ssize_t n = read(fd, buffer, (size_t)size);
    close(fd);
    return (int)n;
}
