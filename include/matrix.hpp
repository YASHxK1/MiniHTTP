#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

namespace matrix {

/// Dense row-major matrix. All operations validate dimensions and throw
/// std::invalid_argument on incompatible shapes; inverse() throws
/// std::runtime_error for singular matrices.
class Matrix {
public:
    Matrix() = default;
    /// Creates a rows x cols matrix filled with `fill`.
    Matrix(std::size_t rows, std::size_t cols, double fill = 0.0);

    static Matrix identity(std::size_t n);

    std::size_t rows() const { return rows_; }
    std::size_t cols() const { return cols_; }
    bool empty() const { return rows_ == 0 || cols_ == 0; }
    bool is_square() const { return rows_ == cols_; }

    double& at(std::size_t row, std::size_t col) {
        return data_[row * cols_ + col];
    }
    double at(std::size_t row, std::size_t col) const {
        return data_[row * cols_ + col];
    }

    Matrix transpose() const;

    /// Sum of the main diagonal. Requires a square matrix.
    double trace() const;

    /// Main diagonal values, length min(rows, cols).
    std::vector<double> diagonal() const;

    /// Determinant via LU decomposition with partial pivoting.
    /// Requires a square matrix.
    double determinant() const;

    /// Inverse via Gauss-Jordan elimination with partial pivoting.
    /// Requires a square, non-singular matrix.
    /// @throws std::runtime_error if the matrix is singular within tolerance.
    Matrix inverse() const;

private:
    void require_square(const char* operation) const;

    std::size_t rows_ = 0;
    std::size_t cols_ = 0;
    std::vector<double> data_;  // row-major, size rows_ * cols_
};

Matrix add(const Matrix& a, const Matrix& b);
Matrix subtract(const Matrix& a, const Matrix& b);
Matrix multiply(const Matrix& a, const Matrix& b);
Matrix scalar_multiply(const Matrix& a, double scalar);

}  // namespace matrix
