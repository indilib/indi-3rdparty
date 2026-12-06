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

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** Read up to size bytes of path with fopen()/fread(). Returns the byte count, or -1. */
int fpga_probe_fopen_read(const char *path, char *buffer, int size);

/** Read up to size bytes of path with open()/read(). Returns the byte count, or -1. */
int fpga_probe_open_read(const char *path, char *buffer, int size);

#ifdef __cplusplus
}
#endif
