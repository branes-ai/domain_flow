// qr_householder_sure.cpp
//
// QR decomposition by Householder reflections as a System of Affine Recurrence Equations
// (issue #45, docs/SURE/qr_householder.sure):  A = Q * R  with Q = H_0 H_1 ... H_{N-1} kept
// in factored form, H_k = I - beta_k v_k v_k^T.
//
// This test parses the executable doc (the single source of truth) and checks, on the
// classic 3x3 input, on a tall 5x3 one, and on a 3x2 one with a zero pivot entry:
//   - the parsed structure and the derived confluence face normals
//   - with Q rebuilt from the reflectors V:  Q^T Q == I  and  Q R == A
//   - R equals the Gram-Schmidt factor (positive diagonal) up to a sign per row
//   - the free schedule is legal with latency N(N+3) on a square input; no small integer tau is
//   - the memory analysis agrees with the eviction run

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <dfa/sim/sure_parser.hpp>
#include <dfa/sim/legality.hpp>

using namespace sw::dfa;
using namespace sw::dfa::sim;

using Matrix = std::vector<std::vector<double>>;

namespace {

    // replace the one occurrence of `from` in `text`; a missing or repeated match means the
    // spec changed under the test
    void replaceOnce(std::string& text, const std::string& from, const std::string& to) {
        const std::size_t at = text.find(from);
        if (at == std::string::npos || text.find(from, at + 1) != std::string::npos)
            throw std::runtime_error("qr: expected exactly one '" + from + "' in the spec");
        text.replace(at, from.size(), to);
    }

    // the committed spec, re-targeted to the shape and values of A
    SureSpec specFor(const std::string& file, const Matrix& A) {
        std::ifstream ifs(std::string(SURE_DOCS_DIR) + "/" + file);
        if (!ifs) throw std::runtime_error("qr: cannot open " + file);
        std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        replaceOnce(text, "M = 3; N = 3;",
                    "M = " + std::to_string(A.size()) + "; N = " + std::to_string(A[0].size()) + ";");
        const std::size_t from = text.find("data A");
        if (from == std::string::npos) throw std::runtime_error("qr: no data binding for A");
        text.erase(from);
        text += "data A = {";
        for (const auto& row : A) for (double x : row) text += std::to_string(x) + ",";
        text += "};\n";
        return parseSureString(text);
    }

    // running maximum in which a NaN or infinity counts as an unbounded error; std::max(err, NaN)
    // would return err and let a broken result pass
    double worst(double err, double x) {
        return std::isfinite(x) ? std::max(err, x) : std::numeric_limits<double>::infinity();
    }

    double maxDiff(const Matrix& X, const Matrix& Y) {
        double err = 0;
        for (std::size_t i = 0; i < X.size(); ++i)
            for (std::size_t j = 0; j < X[i].size(); ++j) err = worst(err, std::abs(X[i][j] - Y[i][j]));
        return err;
    }

    Matrix multiply(const Matrix& X, const Matrix& Y) {
        Matrix Z(X.size(), std::vector<double>(Y[0].size(), 0.0));
        for (std::size_t i = 0; i < X.size(); ++i)
            for (std::size_t j = 0; j < Y[0].size(); ++j)
                for (std::size_t k = 0; k < Y.size(); ++k) Z[i][j] += X[i][k] * Y[k][j];
        return Z;
    }

    // max | Q^T Q - I |
    double orthoError(const Matrix& Q) {
        double err = 0;
        const std::size_t n = Q[0].size();
        for (std::size_t a = 0; a < n; ++a)
            for (std::size_t b = 0; b < n; ++b) {
                double d = 0;
                for (const auto& row : Q) d += row[a] * row[b];
                err = worst(err, std::abs(d - (a == b ? 1.0 : 0.0)));
            }
        return err;
    }

    // Q (thin, M x N) = H_0 H_1 ... H_{N-1} applied to the first N columns of the identity
    Matrix buildQ(const Matrix& V) {
        const std::size_t m = V.size(), n = V[0].size();
        Matrix Q(m, std::vector<double>(n, 0.0));
        for (std::size_t j = 0; j < n; ++j) Q[j][j] = 1.0;
        for (std::size_t k = n; k-- > 0;) {
            double vv = 0;
            for (std::size_t i = k; i < m; ++i) vv += V[i][k] * V[i][k];
            for (std::size_t j = 0; j < n; ++j) {
                double vq = 0;
                for (std::size_t i = k; i < m; ++i) vq += V[i][k] * Q[i][j];
                for (std::size_t i = k; i < m; ++i) Q[i][j] -= 2.0 / vv * vq * V[i][k];
            }
        }
        return Q;
    }

    bool checkFactorization(const SureSpec& spec, const Matrix& A) {
        const std::size_t m = A.size(), n = A[0].size();
        Matrix R(n, std::vector<double>(n, 0.0)), V(m, std::vector<double>(n, 0.0));
        SureSimulator<double> sim(spec.system);
        for (const auto& out : spec.outputs)
            for (const auto& p : out.region.enumerate()) {
                const std::vector<long> idx = out.elemIndex(p);
                (out.tensor == "R" ? R : V)[idx[0]][idx[1]] = out.eval(sim, p);
            }

        const Matrix Q = buildQ(V);
        const double ortho = orthoError(Q), recon = maxDiff(multiply(Q, R), A);

        // The factor with a positive diagonal is unique. Compute it by Cholesky of A^T A,
        // which shares nothing with the reflector arithmetic, and compare up to row signs.
        double signErr = 0;
        Matrix C(n, std::vector<double>(n, 0.0));
        for (std::size_t r = 0; r < n; ++r)
            for (std::size_t c = r; c < n; ++c) {
                double g = 0;
                for (std::size_t i = 0; i < m; ++i) g += A[i][r] * A[i][c];
                for (std::size_t t = 0; t < r; ++t) g -= C[t][r] * C[t][c];
                C[r][c] = (r == c) ? std::sqrt(g) : g / C[r][r];
                signErr = worst(signErr, std::abs(C[r][c] - (R[r][r] < 0 ? -1.0 : 1.0) * R[r][c]));
            }

        const bool ok = ortho < 1e-9 && recon < 1e-9 && signErr < 1e-8;
        std::cout << m << "x" << n << ": |Q^T Q - I| = " << ortho << "  |Q R - A| = " << recon
                  << "  |R - chol(A^T A)| up to row signs = " << signErr << ": " << (ok ? "PASS" : "FAIL") << "\n";
        return ok;
    }

} // namespace

int main() {
    bool ok = true;
    try {
        const SureSpec spec = parseSureFile(std::string(SURE_DOCS_DIR) + "/qr_householder.sure");

        // ---- parsed structure and derived face normals ----
        bool sok = (spec.indexNames == std::vector<std::string>{ "i", "j", "k" })
                && spec.tau.empty()
                && spec.system.equations().size() == 4;   // a, nrm, v, s
        using Normals = std::vector<std::pair<std::string, std::vector<int>>>;
        Normals in, out;
        for (const auto& f : spec.inputs)  in.push_back({ f.var, f.normal });
        for (const auto& f : spec.outputs) out.push_back({ f.tensor, f.normal });
        sok &= (in == Normals{ { "a", { 0, 0, -1 } }, { "nrm", { -1, 0, 1 } }, { "s", { -1, 0, 1 } } });
        sok &= (out == Normals{ { "R", { -1, 0, 1 } }, { "V", { 0, -1, 1 } } });
        std::cout << "structure and face normals: " << (sok ? "PASS" : "FAIL") << "\n";
        ok &= sok;

        // ---- factorization, square and tall ----
        ok &= checkFactorization(spec, { { 12, -51, 4 }, { 6, 167, -68 }, { -4, 24, -41 } });
        const Matrix A5 = { { 1, 2, -1 }, { 0, 3, 4 }, { 2, -2, 5 }, { -3, 1, 1 }, { 4, 0, 2 } };
        const SureSpec tall = specFor("qr_householder.sure", A5);
        ok &= checkFactorization(tall, A5);
        // full column rank, but x_0 = 0: sign(0) must be +1, or the reflector is wrong
        const Matrix Z = { { 0, 1 }, { 2, 0 }, { 0, 3 } };
        ok &= checkFactorization(specFor("qr_householder.sure", Z), Z);

        // ---- schedules and memory ----
        SureSimulator<double> sim(spec.system);
        const ExplicitSchedule freeSched = sim.computeFreeSchedule();
        const LivenessReport lr = sim.analyzeMemory(freeSched);
        long peak = 0;
        sim.run(freeSched, &peak);
        const bool mok = checkLegality(spec.system, freeSched).legal
                      && lr.latency == 18 && peak == lr.peakLiveValues;
        std::cout << "free schedule legal, latency " << lr.latency << " (expected 18), peak live "
                  << lr.peakLiveValues << " == eviction run: " << (mok ? "PASS" : "FAIL") << "\n";
        ok &= mok;

        bool none = true;
        for (int a = -3; a <= 3; ++a)
            for (int b = -3; b <= 3; ++b)
                for (int c = -3; c <= 3; ++c)
                    none &= !checkLegality(spec.system, LinearSchedule({ a, b, c })).legal
                         && !checkLegality(tall.system, LinearSchedule({ a, b, c })).legal;
        std::cout << "no linear tau in [-3,3]^3 is legal, square or tall: " << (none ? "PASS" : "FAIL") << "\n";
        ok &= none;
    } catch (const std::exception& e) {
        std::cout << "EXCEPTION: " << e.what() << "\n";
        ok = false;
    }

    std::cout << "\n" << (ok ? "PASS" : "FAIL") << "\n";
    return ok ? 0 : 1;
}
