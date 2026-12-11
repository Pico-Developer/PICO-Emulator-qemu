#pragma once

static constexpr int CV_64F = 0;
static constexpr int CV_SVD = 1;
static constexpr int CV_SVD_MODIFY_A = 1 << 1;
static constexpr int CV_SVD_U_T = 1 << 2;

struct CvMatData {
    double* db = nullptr;
};

struct CvMat {
    int rows = 0;
    int cols = 0;
    int type = CV_64F;
    CvMatData data;
    bool owns_data = false;
};

// Wraps externally owned storage in a lightweight matrix descriptor.
CvMat cvMat(int rows, int cols, int type, double* data);  // NOLINT(readability-identifier-naming,google-objc-function-naming)
// Allocates a new dense matrix and zero-initializes its storage.
CvMat* cvCreateMat(int rows, int cols, int type);  // NOLINT(readability-identifier-naming,google-objc-function-naming)
// Releases a matrix created by cvCreateMat() and clears the caller pointer.
void cvReleaseMat(CvMat** mat);  // NOLINT(readability-identifier-naming,google-objc-function-naming)
// Returns one matrix element, or 0 when the request is invalid.
double cvmGet(const CvMat* mat, int row, int col);  // NOLINT(readability-identifier-naming,google-objc-function-naming)
// Writes one matrix element when the target location and value are valid.
void cvmSet(CvMat* mat, int row, int col, double value);  // NOLINT(readability-identifier-naming,google-objc-function-naming)
// Fills the full matrix with zeros.
void cvSetZero(CvMat* mat);  // NOLINT(readability-identifier-naming,google-objc-function-naming)
// Computes the standard matrix product c = a * b.
void cvMatMul(const CvMat* a, const CvMat* b, CvMat* c);  // NOLINT(readability-identifier-naming,google-objc-function-naming)
// Computes either src^T * src or src * src^T depending on order.
void cvMulTransposed(const CvMat* src, CvMat* dst, int order);  // NOLINT(readability-identifier-naming,google-objc-function-naming)
// Inverts a square matrix and returns 1 on success, 0 on failure.
int cvInvert(const CvMat* src, CvMat* dst, int method);  // NOLINT(readability-identifier-naming,google-objc-function-naming)
// Computes a compact SVD decomposition for the given dense matrix.
void cvSVD(const CvMat* src, CvMat* w, CvMat* u, CvMat* v, int flags);  // NOLINT(readability-identifier-naming,google-objc-function-naming)
// Solves a linear system and returns 1 on success, 0 on failure.
int cvSolve(const CvMat* a, const CvMat* b, CvMat* x, int method);  // NOLINT(readability-identifier-naming,google-objc-function-naming)
