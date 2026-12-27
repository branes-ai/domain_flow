// qr_sure.cpp
//
// QR decomposition by Modified Gram-Schmidt as a System of Affine Recurrence
// Equations (issue #45, docs/SURE/qr.md):  A = Q * R,  Q orthonormal, R upper triangular.
//
// Part 1 parses the executable doc docs/SURE/qr.sure (the single source of truth) and checks:
//   - the parsed structure and the derived confluence face normals
//   - R against the exact factor of the classic 3x3 example, Q^T Q == I and Q R == A
//   - a tall 5x3 input against a direct Modified Gram-Schmidt reference
//   - the free schedule is legal, and no small integer tau is
//   - the memory analysis agrees with the eviction run
//
// Part 2 runs a hand-built formulation that keeps every variable at its natural rank
// (v 3D, q / r / the reductions 2D, the norm 1D). The DSL shares one domain between all
// variables, so this mixed-rank system can only be built through the C++ API:
//
//   partial vector (column j after removing projections onto q_0..q_{k-1}):
//     v(i,j,k) = v(i,j,k-1) - r(k-1,j)*q(i,k-1)        1 <= k <= j
//     v(i,j,0) = A(i,j)                                (boundary)
//
//   off-diagonal coefficient  r(t,j) = sum_i q(i,t) * v(i,j,t),  t < j:
//     sr(i,t,j) = sr(i-1,t,j) + q(i,t)*v(i,j,t)        boundary i<0 : 0
//     r(t,j)    = sr(m-1,t,j)
//
//   diagonal coefficient (column norm)  rho(j) = || v(.,j,j) ||:
//     sn(i,j) = sn(i-1,j) + v(i,j,j)^2                 boundary i<0 : 0
//     rho(j)  = sqrt( sn(m-1,j) )
//
//   normalized column:  q(i,j) = v(i,j,j) / rho(j)
//
//   R(t,j) = r(t,j) for t<j ;  R(j,j) = rho(j) ;  0 for t>j.

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include <dfa/sim/sure_parser.hpp>
#include <dfa/sim/sure_simulator.hpp>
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

    // direct Modified Gram-Schmidt reference
    void referenceMgs(const Matrix& A, Matrix& Q, Matrix& R) {
        const std::size_t m = A.size(), n = A[0].size();
        Q = A;
        R.assign(n, std::vector<double>(n, 0.0));
        for (std::size_t j = 0; j < n; ++j) {
            for (std::size_t k = 0; k < j; ++k) {
                for (std::size_t i = 0; i < m; ++i) R[k][j] += Q[i][k] * Q[i][j];
                for (std::size_t i = 0; i < m; ++i) Q[i][j] -= R[k][j] * Q[i][k];
            }
            double nrm = 0;
            for (std::size_t i = 0; i < m; ++i) nrm += Q[i][j] * Q[i][j];
            R[j][j] = std::sqrt(nrm);
            for (std::size_t i = 0; i < m; ++i) Q[i][j] /= R[j][j];
        }
    }

    // read Q and R out of the three output confluences of qr.sure
    void factors(const SureSpec& spec, std::size_t m, std::size_t n, Matrix& Q, Matrix& R) {
        Q.assign(m, std::vector<double>(n, 0.0));
        R.assign(n, std::vector<double>(n, 0.0));
        SureSimulator<double> sim(spec.system);
        for (const auto& out : spec.outputs)
            for (const auto& p : out.region.enumerate()) {
                const std::vector<long> idx = out.elemIndex(p);
                const double v = out.eval(sim, p);
                if (out.tensor == "Q")          Q[idx[0]][idx[1]] = v;
                else if (out.tensor == "Rdiag") R[idx[0]][idx[0]] = v;
                else                            R[idx[0]][idx[1]] = v;   // Roff
            }
    }

    bool checkSpec() {
        bool ok = true;
        const SureSpec spec = parseSureFile(std::string(SURE_DOCS_DIR) + "/qr.sure");

        // ---- parsed structure and derived face normals ----
        bool sok = (spec.indexNames == std::vector<std::string>{ "i", "j", "k" })
                && spec.tau.empty()
                && spec.system.equations().size() == 4;   // v, srp, snorm, qhat
        using Normals = std::vector<std::pair<std::string, std::vector<int>>>;
        Normals in, out;
        for (const auto& f : spec.inputs)  in.push_back({ f.var, f.normal });
        for (const auto& f : spec.outputs) out.push_back({ f.tensor, f.normal });
        sok &= (in == Normals{ { "v", { 0, 0, -1 } }, { "srp", { 0, 0, -1 } }, { "srp", { -1, 0, 0 } },
                               { "snorm", { -1, 0, 0 } }, { "qhat", { 0, -1, 0 } } });
        sok &= (out == Normals{ { "Q", { 0, -1, 1 } }, { "Rdiag", { 0, -1, 1 } }, { "Roff", { 1, 0, 0 } } });
        std::cout << "qr.sure structure and face normals: " << (sok ? "PASS" : "FAIL") << "\n";
        ok &= sok;

        // ---- classic 3x3: exact R, orthonormal Q, Q R == A ----
        const Matrix A3 = { { 12, -51, 4 }, { 6, 167, -68 }, { -4, 24, -41 } };
        Matrix Q, R;
        factors(spec, 3, 3, Q, R);
        const bool f3 = maxDiff(R, { { 14, 21, -14 }, { 0, 175, -70 }, { 0, 0, 35 } }) < 1e-9
                     && maxDiff(multiply(Q, R), A3) < 1e-9 && orthoError(Q) < 1e-9;
        std::cout << "3x3: exact R, Q^T Q == I, Q R == A: " << (f3 ? "PASS" : "FAIL") << "\n";
        ok &= f3;

        // ---- tall 5x3 against the direct reference ----
        const Matrix A5 = { { 1, 2, -1 }, { 0, 3, 4 }, { 2, -2, 5 }, { -3, 1, 1 }, { 4, 0, 2 } };
        const SureSpec tall = specFor("qr.sure", A5);
        Matrix Qref, Rref;
        factors(tall, 5, 3, Q, R);
        referenceMgs(A5, Qref, Rref);
        const bool f5 = maxDiff(R, Rref) < 1e-9 && maxDiff(Q, Qref) < 1e-9
                     && maxDiff(multiply(Q, R), A5) < 1e-9 && orthoError(Q) < 1e-9;
        std::cout << "5x3: matches the direct MGS reference: " << (f5 ? "PASS" : "FAIL") << "\n";
        ok &= f5;

        // ---- schedules: free is legal with latency 2N(M+1); no single tau is legal ----
        for (const auto& [s, latency] : { std::pair<const SureSpec*, long>{ &spec, 24 }, { &tall, 36 } }) {
            SureSimulator<double> sim(s->system);
            const ExplicitSchedule freeSched = sim.computeFreeSchedule();
            const LivenessReport lr = sim.analyzeMemory(freeSched);
            long peak = 0;
            sim.run(freeSched, &peak);
            const bool mok = checkLegality(s->system, freeSched).legal
                          && lr.latency == latency && peak == lr.peakLiveValues;
            std::cout << "free schedule legal, latency " << lr.latency << " (expected " << latency
                      << "), peak live " << lr.peakLiveValues << " == eviction run: " << (mok ? "PASS" : "FAIL") << "\n";
            ok &= mok;
        }
        bool none = true;
        for (int a = -3; a <= 3; ++a)
            for (int b = -3; b <= 3; ++b)
                for (int c = -3; c <= 3; ++c)
                    none &= !checkLegality(spec.system, LinearSchedule({ a, b, c })).legal;
        std::cout << "no linear tau in [-3,3]^3 is legal: " << (none ? "PASS" : "FAIL") << "\n";
        return ok && none;
    }

    bool checkMixedRank() {
        const int m = 3, n = 3;
        std::vector<std::vector<double>> Amat = {
            { 12, -51,   4 },
            {  6, 167, -68 },
            { -4,  24, -41 }
        };

        RecurrenceSystem<double> sys;

        // A: input operand (i,j) -> A[i][j]
        sys.add(Equation<double>{
            "A", Domain{}, {}, nullptr,
            [&](const IndexPoint& p) { return Amat[p[0]][p[1]]; }
        });

        // v(i,j,k): domain  0<=i<m, 0<=j<n, 1<=k<=j
        {
            Domain dom(3);
            dom.axis(0, 0, m).axis(1, 0, n).axis(2, 0, n);
            dom.add({ std::vector<int>{0, 0, 1},  1, HalfSpace::GE });   // k >= 1
            dom.add({ std::vector<int>{0, -1, 1}, 0, HalfSpace::LE });   // k - j <= 0
            sys.add(Equation<double>{
                "v", dom,
                { { "v", AffineDependency::shift({ 0, 0, -1 }) },                      // v(i,j,k-1)
                  { "r", AffineDependency::map({{0,0,1},{0,1,0}}, { -1, 0 }) },        // r(k-1,j)
                  { "q", AffineDependency::map({{1,0,0},{0,0,1}}, {  0,-1 }) } },      // q(i,k-1)
                [](const std::vector<double>& t, const IndexPoint&) { return t[0] - t[1] * t[2]; },
                [&](const IndexPoint& p) { return Amat[p[0]][p[1]]; }                 // v(i,j,0) = A(i,j)
            });
        }

        // sr(i,t,j): reduction for r,  domain 0<=i<m, 0<=t<n, t<j<n
        {
            Domain dom(3);
            dom.axis(0, 0, m).axis(1, 0, n).axis(2, 0, n);
            dom.add({ std::vector<int>{0, -1, 1}, 1, HalfSpace::GE });   // j - t >= 1
            sys.add(Equation<double>{
                "sr", dom,
                { { "sr", AffineDependency::shift({ -1, 0, 0 }) },                         // sr(i-1,t,j)
                  { "q",  AffineDependency::map({{1,0,0},{0,1,0}}, { 0, 0 }) },            // q(i,t)
                  { "v",  AffineDependency::map({{1,0,0},{0,0,1},{0,1,0}}, { 0,0,0 }) } }, // v(i,j,t)
                [](const std::vector<double>& t, const IndexPoint&) { return t[0] + t[1] * t[2]; },
                [](const IndexPoint&) { return 0.0; }                                     // i<0 : 0
            });
        }

        // r(t,j) = sr(m-1,t,j),  domain 0<=t<n, t<j<n
        {
            Domain dom(2);
            dom.axis(0, 0, n).axis(1, 0, n);
            dom.add({ std::vector<int>{-1, 1}, 1, HalfSpace::GE });      // j - t >= 1
            sys.add(Equation<double>{
                "r", dom,
                { { "sr", AffineDependency::map({{0,0},{1,0},{0,1}}, { m - 1, 0, 0 }) } },
                [](const std::vector<double>& t, const IndexPoint&) { return t[0]; },
                [](const IndexPoint&) { return 0.0; }
            });
        }

        // sn(i,j): reduction for the column norm,  domain 0<=i<m, 0<=j<n
        sys.add(Equation<double>{
            "sn", Domain(2).axis(0, 0, m).axis(1, 0, n),
            { { "sn", AffineDependency::shift({ -1, 0 }) },                          // sn(i-1,j)
              { "v",  AffineDependency::map({{1,0},{0,1},{0,1}}, { 0, 0, 0 }) } },   // v(i,j,j)
            [](const std::vector<double>& t, const IndexPoint&) { return t[0] + t[1] * t[1]; },
            [](const IndexPoint&) { return 0.0; }
        });

        // rho(j) = sqrt(sn(m-1,j)),  domain 0<=j<n
        sys.add(Equation<double>{
            "rho", Domain(1).axis(0, 0, n),
            { { "sn", AffineDependency::map({{0},{1}}, { m - 1, 0 }) } },
            [](const std::vector<double>& t, const IndexPoint&) { return std::sqrt(t[0]); },
            [](const IndexPoint&) { return 0.0; }
        });

        // q(i,j) = v(i,j,j) / rho(j),  domain 0<=i<m, 0<=j<n
        sys.add(Equation<double>{
            "q", Domain(2).axis(0, 0, m).axis(1, 0, n),
            { { "v",   AffineDependency::map({{1,0},{0,1},{0,1}}, { 0, 0, 0 }) },    // v(i,j,j)
              { "rho", AffineDependency::map({{0,1}}, { 0 }) } },                    // rho(j)
            [](const std::vector<double>& t, const IndexPoint&) { return t[0] / t[1]; },
            [](const IndexPoint&) { return 0.0; }
        });

        // ---- evaluate Q and R ----
        SureSimulator<double> sim(sys);
        std::vector<std::vector<double>> Q(m, std::vector<double>(n, 0));
        std::vector<std::vector<double>> R(n, std::vector<double>(n, 0));
        for (int i = 0; i < m; ++i)
            for (int j = 0; j < n; ++j)
                Q[i][j] = sim.eval("q", IndexPoint({ i, j }));
        for (int j = 0; j < n; ++j) {
            R[j][j] = sim.eval("rho", IndexPoint({ j }));
            for (int t = 0; t < j; ++t)
                R[t][j] = sim.eval("r", IndexPoint({ t, j }));
        }

        auto printMat = [](const char* tag, const std::vector<std::vector<double>>& Mx) {
            std::cout << tag << ":\n";
            for (const auto& row : Mx) {
                std::cout << "  ";
                for (double x : row) std::cout << (std::abs(x) < 1e-12 ? 0.0 : x) << "\t";
                std::cout << "\n";
            }
        };
        printMat("Q", Q);
        printMat("R", R);

        // ---- verification ----
        bool ok = true;
        double maxQR = 0, maxOrtho = 0;
        for (int i = 0; i < m; ++i)
            for (int j = 0; j < n; ++j) {
                double qr = 0;
                for (int t = 0; t < n; ++t) qr += Q[i][t] * R[t][j];     // (Q R)[i][j]
                maxQR = worst(maxQR, std::abs(qr - Amat[i][j]));
            }
        for (int a = 0; a < n; ++a)
            for (int b = 0; b < n; ++b) {
                double d = 0;
                for (int i = 0; i < m; ++i) d += Q[i][a] * Q[i][b];      // (Q^T Q)[a][b]
                maxOrtho = worst(maxOrtho, std::abs(d - (a == b ? 1.0 : 0.0)));
            }
        std::cout << "\nmax|Q*R - A|   = " << maxQR << "\n";
        std::cout << "max|Q^T*Q - I| = " << maxOrtho << "\n";
        ok &= (maxQR < 1e-9) && (maxOrtho < 1e-9);

        // ---- memory cardinality under the free schedule ----
        // A single global linear tau is ill-defined across the heterogeneous index
        // spaces here (v is 3D, q/r/sn 2D, rho 1D), so we use the free schedule, which
        // is well-defined for any recurrence system.
        ExplicitSchedule freeSched = sim.computeFreeSchedule();
        LivenessReport fr = sim.analyzeMemory(freeSched);
        long freePeak = 0;
        sim.run(freeSched, &freePeak);
        std::cout << "\nfree schedule: peakLiveValues=" << fr.peakLiveValues
                  << "  latency=" << fr.latency
                  << "  work=" << fr.totalValues
                  << "  (run footprint=" << freePeak << ")\n";
        std::cout << "  per-variable peak live: ";
        for (const auto& [var, pk] : fr.peakPerVar) std::cout << var << "=" << pk << " ";
        std::cout << "\n";
        ok &= (freePeak == fr.peakLiveValues);

        // ---- schedule legality: the free schedule is legal by construction ----
        std::cout << "\nLegality:\n  free schedule : " << checkLegality(sys, freeSched) << "\n";
        ok &= checkLegality(sys, freeSched).legal;

        std::cout << "mixed-rank formulation: " << (ok ? "PASS" : "FAIL") << "\n";
        return ok;
    }

} // namespace

int main() {
    bool ok = true;
    try {
        ok &= checkSpec();
        std::cout << "\n";
        ok &= checkMixedRank();
    } catch (const std::exception& e) {
        std::cout << "EXCEPTION: " << e.what() << "\n";
        ok = false;
    }

    std::cout << "\n" << (ok ? "PASS" : "FAIL") << "\n";
    return ok ? 0 : 1;
}
