#include "statistics.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace stats {
namespace {

/// Neumaier-improved Kahan compensated summation. Tracks the low-order
/// digits that a plain running sum loses, which keeps results accurate for
/// datasets with large magnitude swings (e.g. +1e16, +1, -1e16).
class CompensatedSum {
public:
    void add(double value) {
        const double t = sum_ + value;
        if (std::abs(sum_) >= std::abs(value)) {
            compensation_ += (sum_ - t) + value;
        } else {
            compensation_ += (value - t) + sum_;
        }
        sum_ = t;
    }

    double value() const { return sum_ + compensation_; }

private:
    double sum_ = 0.0;
    double compensation_ = 0.0;
};

void validate(const std::vector<double>& values) {
    if (values.empty()) {
        throw std::invalid_argument("values must not be empty");
    }
    for (double value : values) {
        if (!std::isfinite(value)) {
            throw std::invalid_argument("values must be finite numbers");
        }
    }
}

std::vector<double> sorted_copy(const std::vector<double>& values) {
    std::vector<double> sorted(values);
    std::sort(sorted.begin(), sorted.end());
    return sorted;
}

std::vector<double> compute_modes(const std::vector<double>& values) {
    std::unordered_map<double, std::size_t> frequency;
    frequency.reserve(values.size());
    std::size_t highest = 0;
    for (double value : values) {
        highest = std::max(highest, ++frequency[value]);
    }

    // With more than one element and no repeated value there is no mode.
    // Otherwise every value reaching the highest frequency is a mode.
    if (highest == 1 && values.size() > 1) {
        return {};
    }
    std::vector<double> modes;
    for (const auto& [value, count] : frequency) {
        if (count == highest) {
            modes.push_back(value);
        }
    }
    std::sort(modes.begin(), modes.end());
    return modes;
}

}  // namespace

double percentile(const std::vector<double>& sorted_values, double p) {
    if (sorted_values.empty()) {
        throw std::invalid_argument("percentile of an empty dataset");
    }
    if (p < 0.0 || p > 100.0) {
        throw std::invalid_argument("percentile must be in [0, 100]");
    }
    if (sorted_values.size() == 1) {
        return sorted_values.front();
    }
    // Linear interpolation between closest ranks ("Type 7", NumPy default):
    //   rank = p/100 * (n - 1)
    //   result = x[floor(rank)] + (rank - floor(rank)) * (x[ceil(rank)] - x[floor(rank)])
    const double rank = (p / 100.0) * static_cast<double>(sorted_values.size() - 1);
    const double lower_rank = std::floor(rank);
    const double upper_rank = std::ceil(rank);
    const double fraction = rank - lower_rank;
    const double lower = sorted_values[static_cast<std::size_t>(lower_rank)];
    const double upper = sorted_values[static_cast<std::size_t>(upper_rank)];
    return lower + (upper - lower) * fraction;
}

DescriptiveResult analyze(std::vector<double> values) {
    validate(values);

    CompensatedSum sum;
    double minimum = values.front();
    double maximum = values.front();
    for (double value : values) {
        sum.add(value);
        minimum = std::min(minimum, value);
        maximum = std::max(maximum, value);
    }
    const double total = sum.value();
    const double mean = total / static_cast<double>(values.size());

    // Two-pass variance around the mean: deviations keep the squared terms
    // small, which avoids the overflow a naive sum-of-squares would hit.
    CompensatedSum squared_deviation;
    for (double value : values) {
        const double deviation = value - mean;
        squared_deviation.add(deviation * deviation);
    }
    const double ssd = squared_deviation.value();
    if (!std::isfinite(ssd)) {
        throw std::overflow_error("variance computation overflowed");
    }

    const double n = static_cast<double>(values.size());
    const double population_variance = ssd / n;
    const bool has_sample_stats = values.size() > 1;
    const double sample_variance =
        has_sample_stats ? ssd / (n - 1.0)
                         : std::numeric_limits<double>::quiet_NaN();

    DescriptiveResult result;
    result.count = values.size();
    result.sum = total;
    result.mean = mean;
    result.minimum = minimum;
    result.maximum = maximum;
    result.range = maximum - minimum;
    result.population_variance = population_variance;
    result.sample_variance = sample_variance;
    result.population_stddev = std::sqrt(population_variance);
    result.sample_stddev = has_sample_stats ? std::sqrt(sample_variance)
                                            : std::numeric_limits<double>::quiet_NaN();
    result.mode = compute_modes(values);

    const std::vector<double> sorted = sorted_copy(values);
    result.median = percentile(sorted, 50.0);
    return result;
}

DistributionResult distribution(std::vector<double> values) {
    validate(values);
    const std::vector<double> sorted = sorted_copy(values);

    DistributionResult result;
    result.q1 = percentile(sorted, 25.0);
    result.q2 = percentile(sorted, 50.0);
    result.q3 = percentile(sorted, 75.0);
    result.iqr = result.q3 - result.q1;
    result.lower_fence = result.q1 - 1.5 * result.iqr;
    result.upper_fence = result.q3 + 1.5 * result.iqr;

    for (double value : sorted) {
        if (value < result.lower_fence || value > result.upper_fence) {
            result.outliers.push_back(value);
        }
    }

    for (double p : {10.0, 25.0, 50.0, 75.0, 90.0}) {
        result.percentiles.push_back(percentile(sorted, p));
    }
    return result;
}

}  // namespace stats
