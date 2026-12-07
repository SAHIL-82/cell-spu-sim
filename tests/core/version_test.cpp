#include <gtest/gtest.h>

#include "spu/version.hpp"

TEST(Version, MatchesProjectVersion) { EXPECT_EQ(spu::version(), "0.0.0"); }
