/*
    Tests for locating the SBIG FPGA file stfga.bin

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

#include "sbig_fpga.h"
#include "fpga_probe.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>

namespace
{

const char *const Vendor   = "/vendor/stfga.bin";
const char *const Fallback = "/fallback/stfga.bin";

bool nothingExists(const char *)
{
    return false;
}
bool everythingExists(const char *)
{
    return true;
}
bool onlyFallbackExists(const char *path)
{
    return strcmp(path, Fallback) == 0;
}

}

TEST(SbigFpgaResolve, RedirectsVendorPathWhenOnlyTheFallbackExists)
{
    EXPECT_STREQ(sbig_fpga::resolve(Vendor, Vendor, Fallback, onlyFallbackExists), Fallback);
}

TEST(SbigFpgaResolve, KeepsVendorPathWhenItExists)
{
    EXPECT_STREQ(sbig_fpga::resolve(Vendor, Vendor, Fallback, everythingExists), Vendor);
}

TEST(SbigFpgaResolve, KeepsVendorPathWhenNeitherExists)
{
    EXPECT_STREQ(sbig_fpga::resolve(Vendor, Vendor, Fallback, nothingExists), Vendor);
}

TEST(SbigFpgaResolve, PassesOtherPathsThroughUnchanged)
{
    const char *other = "/home/user/.indi/SBIG CCD_config.xml";
    EXPECT_EQ(sbig_fpga::resolve(other, Vendor, Fallback, onlyFallbackExists), other);
    EXPECT_EQ(sbig_fpga::resolve("/vendor/stfga.bin.old", Vendor, Fallback, onlyFallbackExists),
              std::string("/vendor/stfga.bin.old"));
    EXPECT_EQ(sbig_fpga::resolve(nullptr, Vendor, Fallback, onlyFallbackExists), nullptr);
}

TEST(SbigFpgaPaths, VendorPathIsTheOneCompiledIntoLibsbig)
{
    EXPECT_STREQ(sbig_fpga::VendorPath, "/lib/firmware/stfga.bin");
}

/*
 * The interposed fopen()/open() tested end to end with real files. The calls come from
 * the fpga_probe shared library, as libsbig's do.
 */
class SbigFpgaRedirect : public ::testing::Test
{
    protected:
        void SetUp() override
        {
            std::string pattern = ::testing::TempDir() + "sbig-fpga-XXXXXX";
            ASSERT_NE(mkdtemp(&pattern[0]), nullptr);
            dir      = pattern;
            vendor   = dir + "/firmware-stfga.bin";
            fallback = dir + "/share-stfga.bin";
            sbig_fpga::setPathsForTesting(vendor.c_str(), fallback.c_str());
        }

        void TearDown() override
        {
            sbig_fpga::setPathsForTesting(nullptr, nullptr);
            unlink(vendor.c_str());
            unlink(fallback.c_str());
            rmdir(dir.c_str());
        }

        static void writeFile(const std::string &path, const char *content)
        {
            FILE *file = std::fopen(path.c_str(), "wb");
            ASSERT_NE(file, nullptr);
            std::fputs(content, file);
            std::fclose(file);
        }

        static std::string readWithFopen(const std::string &path)
        {
            char buffer[32] = {0};
            int n = fpga_probe_fopen_read(path.c_str(), buffer, sizeof(buffer) - 1);
            return n < 0 ? std::string("<failed>") : std::string(buffer, n);
        }

        static std::string readWithOpen(const std::string &path)
        {
            char buffer[32] = {0};
            int n = fpga_probe_open_read(path.c_str(), buffer, sizeof(buffer) - 1);
            return n < 0 ? std::string("<failed>") : std::string(buffer, n);
        }

        std::string dir, vendor, fallback;
};

TEST_F(SbigFpgaRedirect, OpensTheFallbackWhenTheVendorFileIsMissing)
{
    writeFile(fallback, "fallback");
    EXPECT_EQ(readWithFopen(vendor), "fallback");
    EXPECT_EQ(readWithOpen(vendor), "fallback");
}

TEST_F(SbigFpgaRedirect, OpensTheVendorFileWhenItExists)
{
    writeFile(fallback, "fallback");
    writeFile(vendor, "vendor");
    EXPECT_EQ(readWithFopen(vendor), "vendor");
    EXPECT_EQ(readWithOpen(vendor), "vendor");
}

TEST_F(SbigFpgaRedirect, FailsLikeBeforeWhenNeitherFileExists)
{
    EXPECT_EQ(readWithFopen(vendor), "<failed>");
    EXPECT_EQ(readWithOpen(vendor), "<failed>");
}

TEST_F(SbigFpgaRedirect, DoesNotRedirectWrites)
{
    writeFile(fallback, "fallback");
    writeFile(vendor, "vendor");   // opened with "wb": must create the vendor file
    EXPECT_EQ(access(vendor.c_str(), F_OK), 0);
    EXPECT_EQ(readWithFopen(fallback), "fallback");
}

TEST_F(SbigFpgaRedirect, LeavesOtherFilesAlone)
{
    writeFile(fallback, "fallback");
    std::string other = dir + "/other.txt";
    writeFile(other, "other");
    EXPECT_EQ(readWithFopen(other), "other");
    EXPECT_EQ(readWithOpen(other), "other");
    unlink(other.c_str());
}

TEST_F(SbigFpgaRedirect, FindFileReportsWhichCopyIsUsed)
{
    std::string found;
    EXPECT_FALSE(sbig_fpga::findFile(found));

    writeFile(fallback, "fallback");
    ASSERT_TRUE(sbig_fpga::findFile(found));
    EXPECT_EQ(found, fallback);

    writeFile(vendor, "vendor");
    ASSERT_TRUE(sbig_fpga::findFile(found));
    EXPECT_EQ(found, vendor);
}

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
