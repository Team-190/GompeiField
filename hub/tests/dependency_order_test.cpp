#include "gompeifield/supervisor/dependency_order.hpp"

#include <gtest/gtest.h>

namespace {

using gompeifield::supervisor::DependencyNode;
using gompeifield::supervisor::orderByDependencies;
using Ids = std::vector<std::string>;

TEST(DependencyOrder, EmptyIsFine) {
  const auto result = orderByDependencies({});
  EXPECT_TRUE(result.ok());
  EXPECT_TRUE(result.order.empty());
}

TEST(DependencyOrder, IndependentToolsStartInIdOrder) {
  const auto result = orderByDependencies({{"zeta", {}}, {"alpha", {}}, {"mid", {}}});
  ASSERT_TRUE(result.ok()) << result.describe();
  EXPECT_EQ(result.order, (Ids{"alpha", "mid", "zeta"}));
}

TEST(DependencyOrder, DependenciesStartFirst) {
  const auto result = orderByDependencies({
      {"groundtruth", {"fieldradio", "timesync"}},
      {"fieldradio", {}},
      {"timesync", {"fieldradio"}},
      {"hellofield", {}},
  });
  ASSERT_TRUE(result.ok()) << result.describe();
  EXPECT_EQ(result.order, (Ids{"fieldradio", "hellofield", "timesync", "groundtruth"}));
}

TEST(DependencyOrder, MissingDependency) {
  const auto result = orderByDependencies({{"groundtruth", {"cameras"}}});
  EXPECT_FALSE(result.ok());
  ASSERT_EQ(result.missing.size(), 1U);
  EXPECT_EQ(result.missing[0].second, "cameras");
  EXPECT_TRUE(result.order.empty());
  EXPECT_NE(result.describe().find("isn't installed"), std::string::npos);
}

TEST(DependencyOrder, DuplicateIds) {
  const auto result = orderByDependencies({{"a", {}}, {"a", {}}});
  EXPECT_FALSE(result.ok());
  EXPECT_EQ(result.duplicateIds, Ids{"a"});
  EXPECT_NE(result.describe().find("\"a\" is installed more than once"), std::string::npos);
}

TEST(DependencyOrder, ReportsCycle) {
  const auto result = orderByDependencies({{"a", {"b"}}, {"b", {"c"}}, {"c", {"a"}}, {"d", {}}});
  EXPECT_FALSE(result.ok());
  EXPECT_TRUE(result.order.empty());
  ASSERT_EQ(result.cycle.size(), 4U);
  EXPECT_EQ(result.cycle.front(), result.cycle.back());
  EXPECT_NE(result.describe().find("dependency cycle: "), std::string::npos) << result.describe();
}

TEST(DependencyOrder, CycleBehindAChain) {
  // x -> y -> z -> y: the cycle is y/z, not x.
  const auto result = orderByDependencies({{"x", {"y"}}, {"y", {"z"}}, {"z", {"y"}}});
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.cycle, (Ids{"y", "z", "y"}));
}

TEST(DependencyOrder, CycleNextToADependencyThatsFine) {
  const auto result = orderByDependencies({{"a", {"aa", "b"}}, {"aa", {}}, {"b", {"a"}}});
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.cycle, (Ids{"a", "b", "a"}));
}

TEST(DependencyOrder, NamesADuplicateOnce) {
  const auto result = orderByDependencies({{"a", {}}, {"a", {}}, {"a", {}}});
  EXPECT_EQ(result.duplicateIds, Ids{"a"});
}

TEST(DependencyOrder, CyclePastToolsAlreadyLookedAt) {
  // Both a and ab need aa, which is fine, and so is 0.
  const auto result = orderByDependencies(
      {{"0", {}}, {"a", {"aa", "ab"}}, {"aa", {}}, {"ab", {"aa", "b"}}, {"b", {"a"}}});
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.cycle, (Ids{"a", "ab", "b", "a"}));
}

}  // namespace
