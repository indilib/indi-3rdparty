/*
    INDI Driver for Kepler sCMOS camera.
    Row pixel extraction, kept free of the SDK so it can be tested without a camera.

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
*/

#pragma once

#include <cstdint>
#include <cstring>

/**
 * @brief Keep only the frame pixels of each row of an unpacked image, in place.
 * @param image Unpacked image.
 * @param pixels Number of pixels in the image.
 * @param stride Number of pixels in each unpacked row, reference pixels included.
 * @param offset Position of the first frame pixel in each unpacked row.
 * @param width Number of frame pixels in each row.
 * @return Number of pixels left in the image. If the frame does not fit in a row, the image does not change.
 */
inline uint64_t extractRowPixels(uint16_t *image, uint64_t pixels, uint64_t stride, uint64_t offset, uint64_t width)
{
    if (stride == 0 || offset + width > stride || (offset == 0 && width == stride))
        return pixels;

    const uint64_t rows = pixels / stride;
    for (uint64_t row = 0; row < rows; row++)
        memmove(image + row * width, image + row * stride + offset, width * sizeof(uint16_t));
    return rows * width;
}
