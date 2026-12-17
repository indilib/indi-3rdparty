#include <gtest/gtest.h>
#include <vector>
#include "kepler_rows.h"

// Row layout as reported by a GSENSE6060 frame (meta data): 32 pre and 24 post reference pixels per row.
static const uint64_t PRE_REF = 32, POST_REF = 24;

// Unpacked rows of sensorWidth image pixels between the reference pixels. Image pixel = row * 1000 + column.
static std::vector<uint16_t> makeRows(uint64_t sensorWidth, uint64_t rows)
{
    std::vector<uint16_t> image;
    for (uint64_t row = 0; row < rows; row++)
    {
        image.insert(image.end(), PRE_REF, 0xAAAA);
        for (uint64_t col = 0; col < sensorWidth; col++)
            image.push_back(row * 1000 + col);
        image.insert(image.end(), POST_REF, 0xBBBB);
    }
    return image;
}

TEST(KeplerRows, removesPreAndPostReferencePixels)
{
    const uint64_t width = 5, rows = 3, stride = PRE_REF + width + POST_REF;
    std::vector<uint16_t> image = makeRows(width, rows);

    ASSERT_EQ(extractRowPixels(image.data(), image.size(), stride, PRE_REF, width), width * rows);
    for (uint64_t row = 0; row < rows; row++)
        for (uint64_t col = 0; col < width; col++)
            EXPECT_EQ(image[row * width + col], row * 1000 + col) << "row " << row << " col " << col;
}

// A camera without column ROI support sends full sensor rows for a subframe.
TEST(KeplerRows, extractsSubframeColumnsFromFullRows)
{
    const uint64_t sensorWidth = 20, rows = 3, x = 7, width = 6, stride = PRE_REF + sensorWidth + POST_REF;
    std::vector<uint16_t> image = makeRows(sensorWidth, rows);

    ASSERT_EQ(extractRowPixels(image.data(), image.size(), stride, PRE_REF + x, width), width * rows);
    for (uint64_t row = 0; row < rows; row++)
        for (uint64_t col = 0; col < width; col++)
            EXPECT_EQ(image[row * width + col], row * 1000 + x + col) << "row " << row << " col " << col;
}

TEST(KeplerRows, leavesImageWithoutReferencePixels)
{
    std::vector<uint16_t> image = {1, 2, 3, 4, 5, 6};
    ASSERT_EQ(extractRowPixels(image.data(), image.size(), 3, 0, 3), 6u);
    EXPECT_EQ(image, (std::vector<uint16_t> {1, 2, 3, 4, 5, 6}));
}

TEST(KeplerRows, leavesImageIfFrameDoesNotFitInRow)
{
    std::vector<uint16_t> image = {1, 2, 3, 4, 5, 6};
    ASSERT_EQ(extractRowPixels(image.data(), image.size(), 3, 1, 3), 6u);
    EXPECT_EQ(image, (std::vector<uint16_t> {1, 2, 3, 4, 5, 6}));
}

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
