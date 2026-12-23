#include "matrix.hpp"

#include <algorithm>
#include <cmath>

namespace matrix {
namespace {

/// Relative pivot tolerance for singularity detection, scaled by the
/// matrix magnitude so it works for both tiny and huge entries.
constexpr double kSingularityTolerance = 1e-12;

double max_abs_entry(const std::vector<double>& data) {
    double largest = 0.0;
    for (double value : data) {
        largest = std::max(largest, std::abs(value));
    }
    return largest;
}

}  // namespace

Matrix::Matrix(std::size_t rows, std::size_t cols, double fill)
    : rows_(rows), cols_(cols), data_(rows * cols, fill) {}

Matrix Matrix::identity(std::size_t n) {
    Matrix result(n, n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        result.at(i, i) = 1.0;
    }
    return result;
}

void Matrix::require_square(const char* operation) const {
    if (!is_square()) {
        throw std::invalid_argument(std::string(operation) +
                                    " requires a square matrix, got " +
                                    std::to_string(rows_) + "x" +
                                    std::to_string(cols_));
    }
}

Matrix Matrix::transpose() const {
    Matrix result(cols_, rows_);
    for (std::size_t row = 0; row < rows_; ++row) {
        for (std::size_t col = 0; col < cols_; ++col) {
            result.at(col, row) = at(row, col);
        }
    }
    return result;
}

double Matrix::trace() const {
    require_square("trace");
    double sum = 0.0;
    for (std::size_t i = 0; i < rows_; ++i) {
        sum += at(i, i);
    }
    return sum;
}

std::vector<double> Matrix::diagonal() const {
    std::vector<double> result(std::min(rows_, cols_));
    for (std::size_t i = 0; i < result.size(); ++i) {
        result[i] = at(i, i);
    }
    return result;
}

double Matrix::determinant() const {
    require_square("determinant");
    if (rows_ == 0) {
        throw std::invalid_argument("determinant of an empty matrix");
    }
    if (rows_ == 1) {
        return at(0, 0);
    }

    // LU decomposition with partial pivoting, in place on a copy.
    const std::size_t n = rows_;
    std::vector<double> lu = data_;
    double determinant = 1.0;

    for (std::size_t col = 0; col < n; ++col) {
        std::size_t pivot_row = col;
        double pivot_magnitude = std::abs(lu[col * n + col]);
        for (std::size_t row = col + 1; row < n; ++row) {
            const double magnitude = std::abs(lu[row * n + col]);
            if (magnitude > pivot_magnitude) {
                pivot_magnitude = magnitude;
                pivot_row = row;
            }
        }
        if (pivot_magnitude == 0.0) {
            return 0.0;  // exactly singular
        }
        if (pivot_row != col) {
            for (std::size_t c = 0; c < n; ++c) {
                std::swap(lu[col * n + c], lu[pivot_row * n + c]);
            }
            determinant = -determinant;  // each row swap flips the sign
        }

        determinant *= lu[col * n + col];

        for (std::size_t row = col + 1; row < n; ++row) {
            const double factor = lu[row * n + col] / lu[col * n + col];
            for (std::size_t c = col; c < n; ++c) {
                lu[row * n + c] -= factor * lu[col * n + c];
            }
        }
    }

    if (!std::isfinite(determinant)) {
        throw std::overflow_error("determinant computation overflowed");
    }
    return determinant;
}

Matrix Matrix::inverse() const {
    require_square("inverse");
    if (rows_ == 0) {
        throw std::invalid_argument("inverse of an empty matrix");
    }

    const std::size_t n = rows_;
    const double tolerance =
        kSingularityTolerance * std::max(max_abs_entry(data_), 1.0);

    // Gauss-Jordan elimination on the augmented matrix [A | I].
    Matrix augmented(n, 2 * n);
    for (std::size_t row = 0; row < n; ++row) {
        for (std::size_t col = 0; col < n; ++col) {
            augmented.at(row, col) = at(row, col);
        }
        augmented.at(row, n + row) = 1.0;
    }

    for (std::size_t col = 0; col < n; ++col) {
        std::size_t pivot_row = col;
        double pivot_magnitude = std::abs(augmented.at(col, col));
        for (std::size_t row = col + 1; row < n; ++row) {
            const double magnitude = std::abs(augmented.at(row, col));
            if (magnitude > pivot_magnitude) {
                pivot_magnitude = magnitude;
                pivot_row = row;
            }
        }
        if (pivot_magnitude <= tolerance) {
            throw std::runtime_error(
                "matrix is singular and cannot be inverted");
        }
        if (pivot_row != col) {
            for (std::size_t c = 0; c < 2 * n; ++c) {
                std::swap(augmented.at(col, c), augmented.at(pivot_row, c));
            }
        }

        const double pivot = augmented.at(col, col);
        for (std::size_t c = 0; c < 2 * n; ++c) {
            augmented.at(col, c) /= pivot;
        }

        for (std::size_t row = 0; row < n; ++row) {
            if (row == col) {
                continue;
            }
            const double factor = augmented.at(row, col);
            if (factor == 0.0) {
                continue;
            }
            for (std::size_t c = 0; c < 2 * n; ++c) {
                augmented.at(row, c) -= factor * augmented.at(col, c);
            }
        }
    }

    Matrix result(n, n);
    for (std::size_t row = 0; row < n; ++row) {
        for (std::size_t col = 0; col < n; ++col) {
            result.at(row, col) = augmented.at(row, n + col);
        }
    }
    return result;
}

Matrix add(const Matrix& a, const Matrix& b) {
    if (a.rows() != b.rows() || a.cols() != b.cols()) {
        throw std::invalid_argument(
            "addition requires matching dimensions: " +
            std::to_string(a.rows()) + "x" + std::to_string(a.cols()) +
            " vs " + std::to_string(b.rows()) + "x" + std::to_string(b.cols()));
    }
    Matrix result(a.rows(), a.cols());
    for (std::size_t i = 0; i < a.rows(); ++i) {
        for (std::size_t j = 0; j < a.cols(); ++j) {
            result.at(i, j) = a.at(i, j) + b.at(i, j);
        }
    }
    return result;
}

Matrix subtract(const Matrix& a, const Matrix& b) {
    if (a.rows() != b.rows() || a.cols() != b.cols()) {
        throw std::invalid_argument(
            "subtraction requires matching dimensions: " +
            std::to_string(a.rows()) + "x" + std::to_string(a.cols()) +
            " vs " + std::to_string(b.rows()) + "x" + std::to_string(b.cols()));
    }
    Matrix result(a.rows(), a.cols());
    for (std::size_t i = 0; i < a.rows(); ++i) {
        for (std::size_t j = 0; j < a.cols(); ++j) {
            result.at(i, j) = a.at(i, j) - b.at(i, j);
        }
    }
    return result;
}

Matrix multiply(const Matrix& a, const Matrix& b) {
    if (a.cols() != b.rows()) {
        throw std::invalid_argument(
            "multiplication requires inner dimensions to match: " +
            std::to_string(a.rows()) + "x" + std::to_string(a.cols()) +
            " times " + std::to_string(b.rows()) + "x" +
            std::to_string(b.cols()));
    }
    // i-k-j traversal: the innermost loop walks both matrices contiguously,
    // which is cache-friendly and lets the accumulator stay in registers.
    Matrix result(a.rows(), b.cols(), 0.0);
    for (std::size_t i = 0; i < a.rows(); ++i) {
        for (std::size_t k = 0; k < a.cols(); ++k) {
            const double a_ik = a.at(i, k);
            if (a_ik == 0.0) {
                continue;
            }
            for (std::size_t j = 0; j < b.cols(); ++j) {
                result.at(i, j) += a_ik * b.at(k, j);
            }
        }
    }
    return result;
}

Matrix scalar_multiply(const Matrix& a, double scalar) {
    Matrix result(a.rows(), a.cols());
    for (std::size_t i = 0; i < a.rows(); ++i) {
        for (std::size_t j = 0; j < a.cols(); ++j) {
            result.at(i, j) = a.at(i, j) * scalar;
        }
    }
    return result;
}

}  // namespace matrix
