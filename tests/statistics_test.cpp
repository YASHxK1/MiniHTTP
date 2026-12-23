#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

#include "statistics.hpp"

using stats::analyze;
using stats::distribution;
using stats::percentile;

namespace {

std::vector<double> sorted_asc(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v;
}

}  // namespace

TEST(StatisticsAnalyze, NormalDataset) {
    const auto r = analyze({10, 20, 30, 40, 50, 60});
    EXPECT_EQ(r.count, 6u);
    EXPECT_DOUBLE_EQ(r.sum, 210.0);
    EXPECT_DOUBLE_EQ(r.mean, 35.0);
    EXPECT_DOUBLE_EQ(r.median, 35.0);
    EXPECT_DOUBLE_EQ(r.minimum, 10.0);
    EXPECT_DOUBLE_EQ(r.maximum, 60.0);
    EXPECT_DOUBLE_EQ(r.range, 50.0);
    EXPECT_NEAR(r.population_variance, 1750.0 / 6.0, 1e-12);
    EXPECT_NEAR(r.sample_variance, 1750.0 / 5.0, 1e-12);
    EXPECT_NEAR(r.population_stddev, std::sqrt(1750.0 / 6.0), 1e-12);
    EXPECT_NEAR(r.sample_stddev, std::sqrt(350.0), 1e-12);
}

TEST(StatisticsAnalyze, NegativeValues) {
    const auto r = analyze({-5.0, -1.0, -1.0, -8.0});
    EXPECT_DOUBLE_EQ(r.sum, -15.0);
    EXPECT_DOUBLE_EQ(r.mean, -3.75);
    EXPECT_DOUBLE_EQ(r.minimum, -8.0);
    EXPECT_DOUBLE_EQ(r.maximum, -1.0);
    EXPECT_DOUBLE_EQ(r.range, 7.0);
    EXPECT_DOUBLE_EQ(r.median, -3.0);  // (-5 + -1) / 2
    EXPECT_DOUBLE_EQ(r.population_variance, 8.6875);  // 34.75 / 4
    EXPECT_NEAR(r.sample_variance, 34.75 / 3.0, 1e-12);
}

TEST(StatisticsAnalyze, DuplicateValues) {
    const auto r = analyze({2.0, 2.0, 2.0, 2.0});
    EXPECT_EQ(r.count, 4u);
    EXPECT_DOUBLE_EQ(r.mean, 2.0);
    EXPECT_DOUBLE_EQ(r.median, 2.0);
    EXPECT_EQ(r.mode, std::vector<double>({2.0}));
    EXPECT_DOUBLE_EQ(r.population_variance, 0.0);
    EXPECT_DOUBLE_EQ(r.sample_variance, 0.0);
}

TEST(StatisticsAnalyze, ModeSingleRepeatedValue) {
    EXPECT_EQ(analyze({7, 3, 7, 8, 7}).mode, std::vector<double>({7.0}));
}

TEST(StatisticsAnalyze, ModeMultipleModesReturnedSorted) {
    EXPECT_EQ(analyze({3, 1, 2, 2, 1}).mode, std::vector<double>({1.0, 2.0}));
}

TEST(StatisticsAnalyze, NoModeWhenNothingRepeats) {
    // All six values are distinct: no mode, by convention an empty list.
    EXPECT_TRUE(analyze({10, 20, 30, 40, 50, 60}).mode.empty());
}

TEST(StatisticsAnalyze, SingleElementDataset) {
    const auto r = analyze({42.0});
    EXPECT_EQ(r.count, 1u);
    EXPECT_DOUBLE_EQ(r.sum, 42.0);
    EXPECT_DOUBLE_EQ(r.mean, 42.0);
    EXPECT_DOUBLE_EQ(r.median, 42.0);
    EXPECT_DOUBLE_EQ(r.minimum, 42.0);
    EXPECT_DOUBLE_EQ(r.maximum, 42.0);
    EXPECT_DOUBLE_EQ(r.range, 0.0);
    EXPECT_DOUBLE_EQ(r.population_variance, 0.0);
    EXPECT_DOUBLE_EQ(r.population_stddev, 0.0);
    EXPECT_TRUE(std::isnan(r.sample_variance));  // undefined for n = 1
    EXPECT_TRUE(std::isnan(r.sample_stddev));
    EXPECT_EQ(r.mode, std::vector<double>({42.0}));
}

TEST(StatisticsAnalyze, EmptyDatasetThrows) {
    EXPECT_THROW(analyze({}), std::invalid_argument);
}

TEST(StatisticsAnalyze, NonFiniteValuesThrow) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    EXPECT_THROW(analyze({1.0, nan}), std::invalid_argument);
    EXPECT_THROW(analyze({inf}), std::invalid_argument);
    EXPECT_THROW(analyze({-inf, 1.0}), std::invalid_argument);
}

TEST(StatisticsAnalyze, CompensatedSumHandlesCancellation) {
    // A naive running sum returns exactly 0 here; compensated summation
    // recovers the true mean of 1/3.
    const auto r = analyze({1e16, 1.0, -1e16});
    EXPECT_NEAR(r.mean, 1.0 / 3.0, 1e-6);
    EXPECT_DOUBLE_EQ(r.sum, 1.0);
}

TEST(StatisticsAnalyze, VarianceOverflowIsReported) {
    // Squared deviations exceed the double range: must throw, not return inf.
    EXPECT_THROW(analyze({1e200, -1e200, 1e200, -1e200}), std::overflow_error);
}

TEST(StatisticsDistribution, QuartilesUseLinearInterpolation) {
    const auto r = distribution({10, 20, 30, 40, 50, 60});
    EXPECT_NEAR(r.q1, 22.5, 1e-12);  // rank 1.25 -> 20 + 0.25*10
    EXPECT_DOUBLE_EQ(r.q2, 35.0);
    EXPECT_NEAR(r.q3, 47.5, 1e-12);  // rank 3.75 -> 40 + 0.75*10
    EXPECT_DOUBLE_EQ(r.iqr, 25.0);
    EXPECT_DOUBLE_EQ(r.lower_fence, -15.0);
    EXPECT_DOUBLE_EQ(r.upper_fence, 85.0);
    EXPECT_TRUE(r.outliers.empty());
    EXPECT_NEAR(r.percentiles[0], 15.0, 1e-12);  // p10, rank 0.5
    EXPECT_DOUBLE_EQ(r.percentiles[2], 35.0);    // p50
    EXPECT_NEAR(r.percentiles[4], 55.0, 1e-12);  // p90, rank 4.5
}

TEST(StatisticsDistribution, OutlierDetectionWithFifteenIqrRule) {
    const auto r = distribution({1, 2, 3, 4, 5, 100});
    // Q1 = 2.25, Q3 = 4.75, IQR = 2.5, fences = [-1.5, 8.5]
    EXPECT_EQ(r.outliers, std::vector<double>({100.0}));
    EXPECT_DOUBLE_EQ(r.lower_fence, -1.5);
    EXPECT_DOUBLE_EQ(r.upper_fence, 8.5);
}

TEST(StatisticsDistribution, NegativeOutlierDetected) {
    const auto r = distribution({-100, 1, 2, 3, 4, 5});
    EXPECT_EQ(r.outliers, std::vector<double>({-100.0}));
}

TEST(StatisticsDistribution, SingleElementDataset) {
    const auto r = distribution({7.0});
    EXPECT_DOUBLE_EQ(r.q1, 7.0);
    EXPECT_DOUBLE_EQ(r.q2, 7.0);
    EXPECT_DOUBLE_EQ(r.q3, 7.0);
    EXPECT_DOUBLE_EQ(r.iqr, 0.0);
    EXPECT_TRUE(r.outliers.empty());
}

TEST(StatisticsDistribution, EmptyDatasetThrows) {
    EXPECT_THROW(distribution({}), std::invalid_argument);
}

TEST(StatisticsPercentile, LinearInterpolationBetweenRanks) {
    const auto sorted = sorted_asc({1, 2, 3, 4});
    EXPECT_DOUBLE_EQ(percentile(sorted, 0.0), 1.0);
    EXPECT_NEAR(percentile(sorted, 25.0), 1.75, 1e-12);
    EXPECT_DOUBLE_EQ(percentile(sorted, 50.0), 2.5);
    EXPECT_DOUBLE_EQ(percentile(sorted, 100.0), 4.0);
}

TEST(StatisticsPercentile, ExactRanksNeedNoInterpolation) {
    const auto sorted = sorted_asc({5, 10, 15});
    EXPECT_DOUBLE_EQ(percentile(sorted, 50.0), 10.0);  // exact middle rank
}

TEST(StatisticsPercentile, InvalidPercentileThrows) {
    const auto sorted = sorted_asc({1, 2, 3});
    EXPECT_THROW(percentile(sorted, -0.1), std::invalid_argument);
    EXPECT_THROW(percentile(sorted, 100.1), std::invalid_argument);
}
