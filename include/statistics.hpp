#pragma once

#include <cstddef>
#include <stdexcept>
#include <vector>

namespace stats {

struct DescriptiveResult {
    std::size_t count = 0;
    double sum = 0.0;
    double mean = 0.0;
    double median = 0.0;
    std::vector<double> mode;  // all tied modes; empty when no value repeats
    double minimum = 0.0;
    double maximum = 0.0;
    double range = 0.0;
    double population_variance = 0.0;
    double sample_variance = 0.0;   // NaN when count == 1 (undefined)
    double population_stddev = 0.0;
    double sample_stddev = 0.0;     // NaN when count == 1 (undefined)
};

struct DistributionResult {
    double q1 = 0.0;
    double q2 = 0.0;
    double q3 = 0.0;
    double iqr = 0.0;
    double lower_fence = 0.0;  // q1 - 1.5 * iqr
    double upper_fence = 0.0;  // q3 + 1.5 * iqr
    std::vector<double> outliers;  // values outside the fences, ascending
    // Percentiles 10, 25, 50, 75, 90 (in that order).
    std::vector<double> percentiles;
};

/// Computes full descriptive statistics.
///
/// @throws std::invalid_argument if `values` is empty or contains a
///         non-finite number.
/// @throws std::overflow_error if an intermediate result overflows.
DescriptiveResult analyze(std::vector<double> values);

/// Computes quartiles, percentiles and 1.5*IQR outlier fences.
/// Percentile method: linear interpolation between closest ranks
/// ("Type 7" / NumPy default), so Q2 equals the median.
///
/// @throws std::invalid_argument / std::overflow_error as for analyze().
DistributionResult distribution(std::vector<double> values);

/// Percentile of an ascending-sorted sample using linear interpolation.
/// `p` must be in [0, 100].
double percentile(const std::vector<double>& sorted_values, double p);

}  // namespace stats
