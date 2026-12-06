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

#pragma once

#include <string>

/*
 * libsbig opens the FPGA file of the 8300 family (stfga.bin) at a fixed path,
 * /lib/firmware/stfga.bin, and uploads it to the camera on every connect. If the
 * file is missing, libsbig skips the upload without reporting an error, and the
 * camera answers commands but never sends image data.
 *
 * Sandboxed packages such as Flatpak cannot provide a file at that path. On Linux
 * this driver therefore interposes the open functions libsbig uses: when libsbig
 * opens the vendor path for reading and no file exists there, the copy installed
 * with libsbig (option SBIG_INSTALL_FPGA_DATA) is opened instead. Opens for writing
 * and every other path are passed through unchanged.
 */
namespace sbig_fpga
{

/** The path compiled into libsbig. */
extern const char *const VendorPath;

/** Where libsbig installs stfga.bin with SBIG_INSTALL_FPGA_DATA, under the driver's prefix. */
const char *fallbackPath();

/**
 * @brief resolve Decide which file to open for a path that libsbig asks for.
 * @param path Path passed to fopen/open. May be nullptr.
 * @param vendorPath Path compiled into libsbig.
 * @param fallback Installed copy of the file.
 * @param exists Function telling whether a file exists.
 * @return fallback if path is vendorPath, no file exists there and fallback exists; otherwise path.
 */
const char *resolve(const char *path, const char *vendorPath, const char *fallback, bool (*exists)(const char *));

/** resolve() with the paths in use and a real file system check. */
const char *resolve(const char *path);

/**
 * @brief findFile Look for the FPGA file at the vendor path, then at the fallback path.
 * @param found Set to the path of the file found.
 * @return true if one of the two paths holds a readable file.
 */
bool findFile(std::string &found);

/** Replace the vendor and fallback paths, for unit tests only. nullptr restores the default. */
void setPathsForTesting(const char *vendorPath, const char *fallback);

}
