#include <gtest/gtest.h>

#include <cmath>
#include <stdexcept>
#include <vector>

#include "matrix.hpp"

using namespace matrix;

namespace {

Matrix from_rows(std::vector<std::vector<double>> rows) {
    const std::size_t r = rows.size();
    const std::size_t c = rows.empty() ? 0 : rows[0].size();
    Matrix m(r, c);
    for (std::size_t i = 0; i < r; ++i) {
        for (std::size_t j = 0; j < c; ++j) {
            m.at(i, j) = rows[i][j];
        }
    }
    return m;
}

void expect_near_matrix(const Matrix& a, const Matrix& b, double tolerance = 1e-9) {
    ASSERT_EQ(a.rows(), b.rows());
    ASSERT_EQ(a.cols(), b.cols());
    for (std::size_t i = 0; i < a.rows(); ++i) {
        for (std::size_t j = 0; j < a.cols(); ++j) {
            EXPECT_NEAR(a.at(i, j), b.at(i, j), tolerance)
                << "mismatch at (" << i << ", " << j << ")";
        }
    }
}

}  // namespace

TEST(MatrixAddition, SquareMatrices) {
    const auto result = add(from_rows({{1, 2}, {3, 4}}), from_rows({{10, 20}, {30, 40}}));
    expect_near_matrix(result, from_rows({{11, 22}, {33, 44}}));
}

TEST(MatrixAddition, RectangularMatrices) {
    const auto result = add(from_rows({{1, 2, 3}}), from_rows({{4, 5, 6}}));
    expect_near_matrix(result, from_rows({{5, 7, 9}}));
}

TEST(MatrixAddition, DimensionMismatchThrows) {
    EXPECT_THROW(add(from_rows({{1, 2}}), from_rows({{1}, {2}})), std::invalid_argument);
    EXPECT_THROW(add(from_rows({{1, 2}, {3, 4}}), from_rows({{1, 2, 3}, {4, 5, 6}})),
                 std::invalid_argument);
}

TEST(MatrixSubtraction, SquareMatrices) {
    const auto result = subtract(from_rows({{10, 20}, {30, 40}}), from_rows({{1, 2}, {3, 4}}));
    expect_near_matrix(result, from_rows({{9, 18}, {27, 36}}));
}

TEST(MatrixSubtraction, DimensionMismatchThrows) {
    EXPECT_THROW(subtract(from_rows({{1}}), from_rows({{1, 2}})), std::invalid_argument);
}

TEST(MatrixMultiplication, RectangularInnerDimensionsMatch) {
    // (2x3) * (3x2) = (2x2)
    const auto result = multiply(from_rows({{1, 2, 3}, {4, 5, 6}}),
                                 from_rows({{7, 8}, {9, 10}, {11, 12}}));
    expect_near_matrix(result, from_rows({{58, 64}, {139, 154}}));
}

TEST(MatrixMultiplication, InnerDimensionMismatchThrows) {
    EXPECT_THROW(multiply(from_rows({{1, 2}}), from_rows({{1, 2}})),
                 std::invalid_argument);
}

TEST(MatrixMultiplication, ByIdentityPreservesMatrix) {
    const auto a = from_rows({{1.5, -2.0}, {0.25, 8.0}});
    expect_near_matrix(multiply(a, Matrix::identity(2)), a);
    expect_near_matrix(multiply(Matrix::identity(2), a), a);
}

TEST(MatrixMultiplication, NegativeAndZeroEntries) {
    const auto result = multiply(from_rows({{-1, 0}, {2, -3}}), from_rows({{4, -5}, {0, 6}}));
    expect_near_matrix(result, from_rows({{-4, 5}, {8, -28}}));
}

TEST(MatrixScalarMultiply, ScalesEveryEntry) {
    const auto result = scalar_multiply(from_rows({{1, -2}, {3.5, 0}}), 2.0);
    expect_near_matrix(result, from_rows({{2, -4}, {7, 0}}));
}

TEST(MatrixTranspose, RectangularMatrixSwapsShape) {
    const auto result = from_rows({{1, 2, 3}, {4, 5, 6}}).transpose();
    EXPECT_EQ(result.rows(), 3u);
    EXPECT_EQ(result.cols(), 2u);
    expect_near_matrix(result, from_rows({{1, 4}, {2, 5}, {3, 6}}));
}

TEST(MatrixTranspose, DoubleTransposeIsIdentity) {
    const auto a = from_rows({{1, 2}, {3, 4}, {5, 6}});
    expect_near_matrix(a.transpose().transpose(), a);
}

TEST(MatrixDeterminant, KnownTwoByTwo) {
    EXPECT_DOUBLE_EQ(from_rows({{1, 2}, {3, 4}}).determinant(), -2.0);
}

TEST(MatrixDeterminant, KnownThreeByThree) {
    const auto m = from_rows({{6, 1, 1}, {4, -2, 5}, {2, 8, 7}});
    EXPECT_DOUBLE_EQ(m.determinant(), -306.0);
}

TEST(MatrixDeterminant, SingularMatrixIsZero) {
    EXPECT_DOUBLE_EQ(from_rows({{1, 2}, {2, 4}}).determinant(), 0.0);
}

TEST(MatrixDeterminant, RowSwapSignFlipHandledByPivoting) {
    // The larger first-column entry sits in row 2, forcing a pivot swap.
    EXPECT_DOUBLE_EQ(from_rows({{1, 2}, {3, 4}}).determinant(), -2.0);
    EXPECT_DOUBLE_EQ(from_rows({{0, 1}, {1, 0}}).determinant(), -1.0);
}

TEST(MatrixDeterminant, NonSquareThrows) {
    EXPECT_THROW(from_rows({{1, 2, 3}, {4, 5, 6}}).determinant(),
                 std::invalid_argument);
}

TEST(MatrixInverse, KnownTwoByTwo) {
    const auto result = from_rows({{4, 7}, {2, 6}}).inverse();
    expect_near_matrix(result, from_rows({{0.6, -0.7}, {-0.2, 0.4}}));
}

TEST(MatrixInverse, TimesOriginalEqualsIdentity) {
    const auto a = from_rows({{3, 0, 2}, {0, 1, 4}, {5, 6, 0}});
    expect_near_matrix(multiply(a, a.inverse()), Matrix::identity(3), 1e-9);
    expect_near_matrix(multiply(a.inverse(), a), Matrix::identity(3), 1e-9);
}

TEST(MatrixInverse, SingularThrows) {
    EXPECT_THROW(from_rows({{1, 2}, {2, 4}}).inverse(), std::runtime_error);
}

TEST(MatrixInverse, NumericallySingularThrows) {
    // Second pivot is ~1e-12, below the scaled tolerance 4e-12.
    EXPECT_THROW(from_rows({{1, 2}, {2, 4.000000000001}}).inverse(),
                 std::runtime_error);
}

TEST(MatrixInverse, NonSquareThrows) {
    EXPECT_THROW(from_rows({{1, 2, 3}, {4, 5, 6}}).inverse(), std::invalid_argument);
}

TEST(MatrixTrace, SquareMatrix) {
    EXPECT_DOUBLE_EQ(from_rows({{1, 2}, {3, 4}}).trace(), 5.0);
    EXPECT_DOUBLE_EQ(from_rows({{2, 0, 0}, {0, -3, 0}, {0, 0, 4}}).trace(), 3.0);
}

TEST(MatrixTrace, NonSquareThrows) {
    EXPECT_THROW(from_rows({{1, 2, 3}}).trace(), std::invalid_argument);
}

TEST(MatrixIdentity, Generation) {
    const auto id = Matrix::identity(3);
    EXPECT_EQ(id.rows(), 3u);
    EXPECT_EQ(id.cols(), 3u);
    expect_near_matrix(id, from_rows({{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}));
}

TEST(MatrixDiagonal, RectangularExtraction) {
    const auto diagonal = from_rows({{1, 2, 3}, {4, 5, 6}}).diagonal();
    EXPECT_EQ(diagonal, std::vector<double>({1.0, 5.0}));
}

TEST(MatrixPrecision, LargeMagnitudeEntries) {
    // Well-scaled but large-magnitude: pivoting keeps this accurate.
    const auto a = from_rows({{1e8, 1.0}, {1.0, 1e8}});
    const auto a_inv = a.inverse();
    expect_near_matrix(multiply(a, a_inv), Matrix::identity(2), 1e-12);
}

TEST(MatrixPrecision, InverseOfFractionalEntries) {
    const auto a = from_rows({{0.1, 0.2}, {0.3, 0.4}});
    expect_near_matrix(multiply(a, a.inverse()), Matrix::identity(2), 1e-12);
}
