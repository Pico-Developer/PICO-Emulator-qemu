#include "mini_cv.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <new>
#include <utility>
#include <vector>

namespace mini_cv_internal {

static constexpr double kEpsilon = 1e-12;

// Returns the element count for a dense row-major matrix.
std::size_t matCount(int rows, int cols) {
    return static_cast<std::size_t>(rows) * static_cast<std::size_t>(cols);
}

// Converts a 2D matrix coordinate into a flat row-major index.
std::size_t matIndex(int row, int col, int cols) {
    return static_cast<std::size_t>(row) * static_cast<std::size_t>(cols) +
           static_cast<std::size_t>(col);
}

// Checks whether the value is neither NaN nor infinite.
bool isFinite(double value) {
    return std::isfinite(value);
}

// Accepts only strictly positive matrix dimensions.
bool hasValidShape(int rows, int cols) {
    return rows > 0 && cols > 0;
}

// Verifies that the matrix and element coordinates are safe to access.
bool isValidIndex(const CvMat* mat, int row, int col) {
    return mat && hasValidShape(mat->rows, mat->cols) && row >= 0 &&
           col >= 0 && row < mat->rows && col < mat->cols;
}

// Checks that the matrix points to usable storage with a valid shape.
bool hasUsableData(const CvMat* mat) {
    return mat && hasValidShape(mat->rows, mat->cols) && mat->data.db;
}

// Verifies that every matrix entry is finite before numeric operations run.
bool hasFiniteData(const CvMat* mat) {
    if (!hasUsableData(mat)) {
        return false;
    }
    const std::size_t count = matCount(mat->rows, mat->cols);
    for (std::size_t i = 0; i < count; ++i) {
        if (!isFinite(mat->data.db[i])) {
            return false;
        }
    }
    return true;
}

// Verifies that every vector entry is finite before numeric operations run.
bool hasFiniteData(const std::vector<double>& values) {
    for (double value : values) {
        if (!isFinite(value)) {
            return false;
        }
    }
    return true;
}

}  // namespace mini_cv_internal

// Builds a non-owning matrix wrapper over caller-provided storage.
CvMat cvMat(int rows, int cols, int type, double* data) {  // NOLINT(readability-identifier-naming,google-objc-function-naming)
    CvMat mat;
    mat.rows = rows;
    mat.cols = cols;
    mat.type = type;
    mat.data.db = data;
    mat.owns_data = false;
    return mat;
}

// Allocates a new dense matrix and reports invalid input through nullptr.
CvMat* cvCreateMat(int rows, int cols, int type) {  // NOLINT(readability-identifier-naming,google-objc-function-naming)
    // Invalid dimensions are reported with a null pointer instead of exceptions.
    if (!mini_cv_internal::hasValidShape(rows, cols)) {
        return nullptr;
    }
    CvMat* mat = new (std::nothrow) CvMat();
    if (!mat) {
        return nullptr;
    }
    mat->rows = rows;
    mat->cols = cols;
    mat->type = type;
    mat->data.db =
            new (std::nothrow) double[mini_cv_internal::matCount(rows, cols)]();
    if (!mat->data.db) {
        delete mat;
        return nullptr;
    }
    mat->owns_data = true;
    return mat;
}

// Destroys a heap-allocated matrix and clears the caller handle.
void cvReleaseMat(CvMat** mat) {  // NOLINT(readability-identifier-naming,google-objc-function-naming)
    if (!mat || !*mat) {
        return;
    }
    if ((*mat)->owns_data) {
        delete[] (*mat)->data.db;
    }
    delete *mat;
    *mat = nullptr;
}

// Reads one matrix element and falls back to 0 for invalid requests.
double cvmGet(const CvMat* mat, int row, int col) {  // NOLINT(readability-identifier-naming,google-objc-function-naming)
    if (!mini_cv_internal::isValidIndex(mat, row, col) || !mat->data.db) {
        return 0.0;
    }
    return mat->data.db[mini_cv_internal::matIndex(row, col, mat->cols)];
}

// Writes one matrix element when both the index and value are valid.
void cvmSet(CvMat* mat, int row, int col, double value) {  // NOLINT(readability-identifier-naming,google-objc-function-naming)
    if (!mini_cv_internal::isValidIndex(mat, row, col) || !mat->data.db ||
        !mini_cv_internal::isFinite(value)) {
        return;
    }
    mat->data.db[mini_cv_internal::matIndex(row, col, mat->cols)] = value;
}

// Clears the matrix storage to zeros.
void cvSetZero(CvMat* mat) {  // NOLINT(readability-identifier-naming,google-objc-function-naming)
    if (!mini_cv_internal::hasUsableData(mat)) {
        return;
    }
    std::fill(mat->data.db,
              mat->data.db + mini_cv_internal::matCount(mat->rows, mat->cols),
              0.0);
}

// Computes a dense matrix product and zeroes the output on invalid input.
void cvMatMul(const CvMat* a, const CvMat* b, CvMat* c) {  // NOLINT(readability-identifier-naming,google-objc-function-naming)
    if (!mini_cv_internal::hasFiniteData(a) ||
        !mini_cv_internal::hasFiniteData(b) ||
        !mini_cv_internal::hasUsableData(c) || a->cols != b->rows ||
        c->rows != a->rows || c->cols != b->cols) {
        if (c) {
            cvSetZero(c);
        }
        return;
    }
    for (int i = 0; i < c->rows; ++i) {
        for (int j = 0; j < c->cols; ++j) {
            double sum = 0.0;
            for (int k = 0; k < a->cols; ++k) {
                sum += cvmGet(a, i, k) * cvmGet(b, k, j);
            }
            cvmSet(c, i, j, sum);
        }
    }
}

// Computes either src^T * src or src * src^T, matching legacy OpenCV usage.
void cvMulTransposed(const CvMat* src, CvMat* dst, int order) {  // NOLINT(readability-identifier-naming,google-objc-function-naming)
    if (!mini_cv_internal::hasFiniteData(src) ||
        !mini_cv_internal::hasUsableData(dst)) {
        if (dst) {
            cvSetZero(dst);
        }
        return;
    }
    if (order) {
        if (dst->rows != src->cols || dst->cols != src->cols) {
            cvSetZero(dst);
            return;
        }
        for (int i = 0; i < src->cols; ++i) {
            for (int j = 0; j < src->cols; ++j) {
                double sum = 0.0;
                for (int k = 0; k < src->rows; ++k) {
                    sum += cvmGet(src, k, i) * cvmGet(src, k, j);
                }
                cvmSet(dst, i, j, sum);
            }
        }
        return;
    }

    if (dst->rows != src->rows || dst->cols != src->rows) {
        cvSetZero(dst);
        return;
    }
    for (int i = 0; i < src->rows; ++i) {
        for (int j = 0; j < src->rows; ++j) {
            double sum = 0.0;
            for (int k = 0; k < src->cols; ++k) {
                sum += cvmGet(src, i, k) * cvmGet(src, j, k);
            }
            cvmSet(dst, i, j, sum);
        }
    }
}

namespace mini_cv_internal {

// Creates an identity matrix used by inversion and eigen decomposition.
std::vector<double> identityMatrix(int n) {
    if (n <= 0) {
        return {};
    }
    std::vector<double> matrix(mini_cv_internal::matCount(n, n), 0.0);
    for (int i = 0; i < n; ++i) {
        matrix[mini_cv_internal::matIndex(i, i, n)] = 1.0;
    }
    return matrix;
}

// Normalizes a vector in place while leaving degenerate input unchanged.
void normalizeVector(std::vector<double>* vector) {
    if (!vector || vector->empty() || !hasFiniteData(*vector)) {
        if (vector) {
            std::fill(vector->begin(), vector->end(), 0.0);
        }
        return;
    }
    double norm2 = 0.0;
    for (double value : *vector) {
        norm2 += value * value;
    }
    if (!isFinite(norm2) || norm2 <= std::numeric_limits<double>::epsilon()) {
        return;
    }
    const double invNorm = 1.0 / std::sqrt(norm2);
    if (!isFinite(invNorm)) {
        return;
    }
    for (double& value : *vector) {
        value *= invNorm;
    }
}

// Applies Gram-Schmidt orthonormalization to the matrix columns in place.
void orthonormalizeColumns(std::vector<double>* matrix, int rows, int cols) {
    if (!matrix || !hasValidShape(rows, cols) ||
        matrix->size() < mini_cv_internal::matCount(rows, cols) ||
        !hasFiniteData(*matrix)) {
        return;
    }
    // Degenerate columns are replaced with basis vectors to keep SVD output finite.
    for (int col = 0; col < cols; ++col) {
        std::vector<double> current(rows, 0.0);
        for (int row = 0; row < rows; ++row) {
            current[row] = (*matrix)[mini_cv_internal::matIndex(row, col, cols)];
        }
        for (int prev = 0; prev < col; ++prev) {
            double dot = 0.0;
            for (int row = 0; row < rows; ++row) {
                dot += current[row] *
                       (*matrix)[mini_cv_internal::matIndex(row, prev, cols)];
            }
            for (int row = 0; row < rows; ++row) {
                current[row] -= dot *
                                (*matrix)[mini_cv_internal::matIndex(row, prev, cols)];
            }
        }
        normalizeVector(&current);
        double norm2 = 0.0;
        for (double value : current) {
            norm2 += value * value;
        }
        if (!isFinite(norm2) || norm2 <= kEpsilon) {
            current.assign(rows, 0.0);
            if (col < rows) {
                current[col] = 1.0;
            }
            for (int prev = 0; prev < col; ++prev) {
                double dot = 0.0;
                for (int row = 0; row < rows; ++row) {
                    dot += current[row] *
                           (*matrix)[mini_cv_internal::matIndex(row, prev, cols)];
                }
                for (int row = 0; row < rows; ++row) {
                    current[row] -= dot *
                                    (*matrix)[mini_cv_internal::matIndex(row, prev, cols)];
                }
            }
            normalizeVector(&current);
        }
        for (int row = 0; row < rows; ++row) {
            (*matrix)[mini_cv_internal::matIndex(row, col, cols)] = current[row];
        }
    }
}

// Diagonalizes a symmetric matrix with Jacobi rotations and sorts outputs.
void jacobiEigenSymmetric(const std::vector<double>& input,
                                 int n,
                                 std::vector<double>* eigenvalues,
                                 std::vector<double>* eigenvectors) {
    if (!eigenvalues || !eigenvectors || n <= 0 ||
        input.size() < mini_cv_internal::matCount(n, n) ||
        !hasFiniteData(input)) {
        if (eigenvalues) {
            eigenvalues->clear();
        }
        if (eigenvectors) {
            eigenvectors->clear();
        }
        return;
    }
    std::vector<double> a = input;
    *eigenvectors = identityMatrix(n);
    const int maxIterations = std::max(16, n * n * 32);
    for (int iter = 0; iter < maxIterations; ++iter) {
        int p = 0;
        int q = 1;
        double maxOffDiag = 0.0;
        for (int i = 0; i < n; ++i) {
            for (int j = i + 1; j < n; ++j) {
                const double value =
                        std::abs(a[mini_cv_internal::matIndex(i, j, n)]);
                if (!isFinite(value)) {
                    eigenvalues->clear();
                    eigenvectors->clear();
                    return;
                }
                if (value > maxOffDiag) {
                    maxOffDiag = value;
                    p = i;
                    q = j;
                }
            }
        }
        if (maxOffDiag < kEpsilon) {
            break;
        }

        const double app = a[mini_cv_internal::matIndex(p, p, n)];
        const double aqq = a[mini_cv_internal::matIndex(q, q, n)];
        const double apq = a[mini_cv_internal::matIndex(p, q, n)];
        const double phi = 0.5 * std::atan2(2.0 * apq, aqq - app);
        const double c = std::cos(phi);
        const double s = std::sin(phi);
        if (!isFinite(c) || !isFinite(s)) {
            eigenvalues->clear();
            eigenvectors->clear();
            return;
        }

        for (int k = 0; k < n; ++k) {
            const double aik = a[mini_cv_internal::matIndex(p, k, n)];
            const double aqk = a[mini_cv_internal::matIndex(q, k, n)];
            a[mini_cv_internal::matIndex(p, k, n)] = c * aik - s * aqk;
            a[mini_cv_internal::matIndex(q, k, n)] = s * aik + c * aqk;
        }
        for (int k = 0; k < n; ++k) {
            const double akp = a[mini_cv_internal::matIndex(k, p, n)];
            const double akq = a[mini_cv_internal::matIndex(k, q, n)];
            a[mini_cv_internal::matIndex(k, p, n)] = c * akp - s * akq;
            a[mini_cv_internal::matIndex(k, q, n)] = s * akp + c * akq;
        }
        a[mini_cv_internal::matIndex(p, q, n)] = 0.0;
        a[mini_cv_internal::matIndex(q, p, n)] = 0.0;

        for (int k = 0; k < n; ++k) {
            const double vip =
                    (*eigenvectors)[mini_cv_internal::matIndex(k, p, n)];
            const double viq =
                    (*eigenvectors)[mini_cv_internal::matIndex(k, q, n)];
            (*eigenvectors)[mini_cv_internal::matIndex(k, p, n)] = c * vip - s * viq;
            (*eigenvectors)[mini_cv_internal::matIndex(k, q, n)] = s * vip + c * viq;
        }
    }

    eigenvalues->assign(n, 0.0);
    for (int i = 0; i < n; ++i) {
        (*eigenvalues)[i] = a[mini_cv_internal::matIndex(i, i, n)];
    }

    std::vector<int> order(n);
    for (int i = 0; i < n; ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&](int lhs, int rhs) {
        return (*eigenvalues)[lhs] > (*eigenvalues)[rhs];
    });

    std::vector<double> sortedValues(n, 0.0);
    std::vector<double> sortedVectors(mini_cv_internal::matCount(n, n), 0.0);
    for (int col = 0; col < n; ++col) {
        sortedValues[col] = (*eigenvalues)[order[col]];
        for (int row = 0; row < n; ++row) {
            sortedVectors[mini_cv_internal::matIndex(row, col, n)] =
                    (*eigenvectors)[mini_cv_internal::matIndex(row, order[col], n)];
        }
    }
    *eigenvalues = std::move(sortedValues);
    *eigenvectors = std::move(sortedVectors);
}

// Multiplies two dense row-major matrices represented as flat vectors.
std::vector<double> multiply(const std::vector<double>& a,
                                    int aRows,
                                    int aCols,
                                    const std::vector<double>& b,
                                    int bCols) {
    if (!hasValidShape(aRows, aCols) || !hasValidShape(aCols, bCols) ||
        a.size() < mini_cv_internal::matCount(aRows, aCols) ||
        b.size() < mini_cv_internal::matCount(aCols, bCols) ||
        !hasFiniteData(a) || !hasFiniteData(b)) {
        return {};
    }
    std::vector<double> c(mini_cv_internal::matCount(aRows, bCols), 0.0);
    for (int i = 0; i < aRows; ++i) {
        for (int j = 0; j < bCols; ++j) {
            double sum = 0.0;
            for (int k = 0; k < aCols; ++k) {
                sum += a[mini_cv_internal::matIndex(i, k, aCols)] *
                       b[mini_cv_internal::matIndex(k, j, bCols)];
            }
            c[mini_cv_internal::matIndex(i, j, bCols)] = sum;
        }
    }
    return c;
}

// Solves A * X = B by Gaussian elimination with partial pivoting.
bool solveLinearSystem(std::vector<double>* a,
                              std::vector<double>* b,
                              int n,
                              int rhsCols) {
    if (!a || !b || n <= 0 || rhsCols <= 0 ||
        a->size() < mini_cv_internal::matCount(n, n) ||
        b->size() < mini_cv_internal::matCount(n, rhsCols) ||
        !hasFiniteData(*a) || !hasFiniteData(*b)) {
        return false;
    }
    // Partial pivoting detects singular systems before calculating 1 / pivot.
    for (int pivot = 0; pivot < n; ++pivot) {
        int bestRow = pivot;
        double bestValue = std::abs((*a)[mini_cv_internal::matIndex(pivot, pivot, n)]);
        for (int row = pivot + 1; row < n; ++row) {
            const double value =
                    std::abs((*a)[mini_cv_internal::matIndex(row, pivot, n)]);
            if (value > bestValue) {
                bestValue = value;
                bestRow = row;
            }
        }
        if (!isFinite(bestValue) || bestValue < kEpsilon) {
            return false;
        }
        if (bestRow != pivot) {
            for (int col = 0; col < n; ++col) {
                std::swap((*a)[mini_cv_internal::matIndex(pivot, col, n)],
                          (*a)[mini_cv_internal::matIndex(bestRow, col, n)]);
            }
            for (int col = 0; col < rhsCols; ++col) {
                std::swap((*b)[mini_cv_internal::matIndex(pivot, col, rhsCols)],
                          (*b)[mini_cv_internal::matIndex(bestRow, col, rhsCols)]);
            }
        }

        const double pivotValue = (*a)[mini_cv_internal::matIndex(pivot, pivot, n)];
        if (!isFinite(pivotValue) || std::abs(pivotValue) < kEpsilon) {
            return false;
        }
        const double invPivot = 1.0 / pivotValue;
        if (!isFinite(invPivot)) {
            return false;
        }
        for (int col = pivot; col < n; ++col) {
            (*a)[mini_cv_internal::matIndex(pivot, col, n)] *= invPivot;
        }
        for (int col = 0; col < rhsCols; ++col) {
            (*b)[mini_cv_internal::matIndex(pivot, col, rhsCols)] *= invPivot;
        }

        for (int row = 0; row < n; ++row) {
            if (row == pivot) {
                continue;
            }
            const double factor =
                    (*a)[mini_cv_internal::matIndex(row, pivot, n)];
            if (!isFinite(factor)) {
                return false;
            }
            if (std::abs(factor) < kEpsilon) {
                continue;
            }
            for (int col = pivot; col < n; ++col) {
                (*a)[mini_cv_internal::matIndex(row, col, n)] -=
                        factor * (*a)[mini_cv_internal::matIndex(pivot, col, n)];
            }
            for (int col = 0; col < rhsCols; ++col) {
                (*b)[mini_cv_internal::matIndex(row, col, rhsCols)] -=
                        factor * (*b)[mini_cv_internal::matIndex(pivot, col, rhsCols)];
            }
        }
    }
    return true;
}

}  // namespace mini_cv_internal

// Inverts a square matrix by solving A * X = I.
int cvInvert(const CvMat* src, CvMat* dst, int /*method*/) {  // NOLINT(readability-identifier-naming,google-objc-function-naming)
    if (!mini_cv_internal::hasFiniteData(src) ||
        !mini_cv_internal::hasUsableData(dst) || src->rows != src->cols ||
        dst->rows != src->rows || dst->cols != src->cols) {
        if (dst) {
            cvSetZero(dst);
        }
        return 0;
    }
    std::vector<double> a(src->data.db,
                          src->data.db + mini_cv_internal::matCount(src->rows, src->cols));
    std::vector<double> b =
            mini_cv_internal::identityMatrix(src->rows);
    if (!mini_cv_internal::solveLinearSystem(&a, &b, src->rows, src->rows)) {
        cvSetZero(dst);
        return 0;
    }
    std::copy(b.begin(), b.end(), dst->data.db);
    return 1;
}

// Computes a lightweight SVD via eigen decomposition of A^T * A.
void cvSVD(const CvMat* src,  // NOLINT(readability-identifier-naming,google-objc-function-naming)
                  CvMat* w,
                  CvMat* u,
                  CvMat* v,
                  int flags) {
    if (!mini_cv_internal::hasFiniteData(src) ||
        !mini_cv_internal::hasUsableData(w) ||
        (u && !mini_cv_internal::hasUsableData(u)) ||
        (v && !mini_cv_internal::hasUsableData(v))) {
        if (w) {
            cvSetZero(w);
        }
        if (u) {
            cvSetZero(u);
        }
        if (v) {
            cvSetZero(v);
        }
        return;
    }
    const int m = src->rows;
    const int n = src->cols;
    if ((u && (u->rows > m || u->cols > m)) ||
        (v && (v->rows > n || v->cols > n))) {
        cvSetZero(w);
        if (u) {
            cvSetZero(u);
        }
        if (v) {
            cvSetZero(v);
        }
        return;
    }
    std::vector<double> a(src->data.db, src->data.db + mini_cv_internal::matCount(m, n));

    std::vector<double> ata(mini_cv_internal::matCount(n, n), 0.0);
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            double sum = 0.0;
            for (int k = 0; k < m; ++k) {
                sum += a[mini_cv_internal::matIndex(k, i, n)] *
                       a[mini_cv_internal::matIndex(k, j, n)];
            }
            ata[mini_cv_internal::matIndex(i, j, n)] = sum;
        }
    }

    std::vector<double> eigenvalues;
    std::vector<double> vCols;
    mini_cv_internal::jacobiEigenSymmetric(ata, n, &eigenvalues, &vCols);
    if (eigenvalues.size() < static_cast<std::size_t>(n) ||
        vCols.size() < mini_cv_internal::matCount(n, n) ||
        !mini_cv_internal::hasFiniteData(eigenvalues) ||
        !mini_cv_internal::hasFiniteData(vCols)) {
        cvSetZero(w);
        if (u) {
            cvSetZero(u);
        }
        if (v) {
            cvSetZero(v);
        }
        return;
    }

    std::vector<double> singularValues(n, 0.0);
    for (int i = 0; i < n; ++i) {
        const double value = std::sqrt(std::max(0.0, eigenvalues[i]));
        if (!mini_cv_internal::isFinite(value)) {
            cvSetZero(w);
            if (u) {
                cvSetZero(u);
            }
            if (v) {
                cvSetZero(v);
            }
            return;
        }
        singularValues[i] = value;
    }

    if (w->cols == 1) {
        for (int i = 0; i < w->rows; ++i) {
            w->data.db[i] = i < n ? singularValues[i] : 0.0;
        }
    } else {
        cvSetZero(w);
        const int diag = std::min(std::min(w->rows, w->cols), n);
        for (int i = 0; i < diag; ++i) {
            cvmSet(w, i, i, singularValues[i]);
        }
    }

    if (v) {
        for (int row = 0; row < v->rows; ++row) {
            for (int col = 0; col < v->cols; ++col) {
                cvmSet(v, row, col, vCols[mini_cv_internal::matIndex(row, col, n)]);
            }
        }
    }

    if (!u) {
        return;
    }

    std::vector<double> uCols(mini_cv_internal::matCount(m, m), 0.0);
    for (int col = 0; col < std::min(m, n); ++col) {
        std::vector<double> current(m, 0.0);
        // Skip near-zero singular values to avoid division by zero.
        if (singularValues[col] > mini_cv_internal::kEpsilon) {
            for (int row = 0; row < m; ++row) {
                double sum = 0.0;
                for (int k = 0; k < n; ++k) {
                    sum += a[mini_cv_internal::matIndex(row, k, n)] *
                           vCols[mini_cv_internal::matIndex(k, col, n)];
                }
                current[row] = sum / singularValues[col];
            }
            if (!mini_cv_internal::hasFiniteData(current)) {
                current.assign(m, 0.0);
                if (col < m) {
                    current[col] = 1.0;
                }
            }
        } else if (col < m) {
            current[col] = 1.0;
        }
        mini_cv_internal::normalizeVector(&current);
        for (int row = 0; row < m; ++row) {
            uCols[mini_cv_internal::matIndex(row, col, m)] = current[row];
        }
    }
    for (int col = std::min(m, n); col < m; ++col) {
        uCols[mini_cv_internal::matIndex(col, col, m)] = 1.0;
    }
    mini_cv_internal::orthonormalizeColumns(&uCols, m, m);

    if (flags & CV_SVD_U_T) {
        for (int row = 0; row < u->rows; ++row) {
            for (int col = 0; col < u->cols; ++col) {
                cvmSet(u, row, col, uCols[mini_cv_internal::matIndex(col, row, m)]);
            }
        }
        return;
    }

    for (int row = 0; row < u->rows; ++row) {
        for (int col = 0; col < u->cols; ++col) {
            cvmSet(u, row, col, uCols[mini_cv_internal::matIndex(row, col, m)]);
        }
    }
}

// Solves a least-squares style normal equation for a single right-hand side.
int cvSolve(const CvMat* a, const CvMat* b, CvMat* x, int /*method*/) {  // NOLINT(readability-identifier-naming,google-objc-function-naming)
    if (!mini_cv_internal::hasFiniteData(a) ||
        !mini_cv_internal::hasFiniteData(b) ||
        !mini_cv_internal::hasUsableData(x) || a->rows != b->rows ||
        b->cols != 1 || x->cols != 1 || x->rows != a->cols) {
        if (x) {
            cvSetZero(x);
        }
        return 0;
    }

    std::vector<double> ata(mini_cv_internal::matCount(a->cols, a->cols), 0.0);
    std::vector<double> atb(static_cast<std::size_t>(a->cols), 0.0);
    for (int i = 0; i < a->cols; ++i) {
        for (int j = 0; j < a->cols; ++j) {
            double sum = 0.0;
            for (int k = 0; k < a->rows; ++k) {
                sum += cvmGet(a, k, i) * cvmGet(a, k, j);
            }
            ata[mini_cv_internal::matIndex(i, j, a->cols)] = sum;
        }
        double rhs = 0.0;
        for (int k = 0; k < a->rows; ++k) {
            rhs += cvmGet(a, k, i) * cvmGet(b, k, 0);
        }
        atb[static_cast<std::size_t>(i)] = rhs;
    }

    if (!mini_cv_internal::solveLinearSystem(&ata, &atb, a->cols, 1)) {
        cvSetZero(x);
        return 0;
    }
    for (int i = 0; i < x->rows; ++i) {
        cvmSet(x, i, 0, atb[static_cast<std::size_t>(i)]);
    }
    return 1;
}
