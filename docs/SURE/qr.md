# QR Decomposition as a Recurrence System

To provide a recurrence-equation formulation for QR decomposition in the same style as the matrix multiplication (matmul) example, we need to express the QR decomposition algorithm in a way that captures its data dependencies and computations as a system of equations. Let’s derive this step-by-step, ensuring the formulation aligns with the Domain Flow Architecture (DFA) methodology and matches the provided matmul structure.

:::caution[This is a SARE, not a SURE]
Unlike `matmul`, Modified Gram-Schmidt QR does **not** reduce to a System of
*Uniform* Recurrence Equations. Two dependencies are **affine**, not
constant-offset: each projection coefficient `r_kj` is a **reduction whose result
is broadcast** back across the whole column, and every column reads the *previous*
column's completed `q`. So the executable `docs/SURE/qr.sure` is a System of
*Affine* Recurrence Equations (SARE) — there is no global linear schedule, only the
free one, and the [animation](#watch-the-schedule) shows the resulting non-planar
wavefront. The step-by-step derivation below is kept for its pedagogical value but
uses "uniform" loosely; the honest classification is **affine**. The closest thing
to a uniform QR is the Gentleman–Kung Givens-rotation array
([compared below](#three-ways-to-factor)). This
uniform-vs-affine distinction is not academic: it is exactly what decides whether
an operator **tiles** across KPUs without global communication.
:::

## Understanding QR Decomposition

QR decomposition factorizes a matrix $ A $ (of size $ m \times n $, where $ m \geq n $) into a matrix $ Q $ with orthonormal columns and an upper triangular matrix $ R $, such that $ A = QR $. Modified Gram-Schmidt (MGS) — the numerically stable Gram-Schmidt variant used here — computes the **reduced (thin)** factorization: $ Q \in \mathbb{R}^{m \times n} $ (the $ n $ orthonormal vectors $ q_j $) and $ R \in \mathbb{R}^{n \times n} $ upper triangular. (Completing $ Q $ to a full $ m \times m $ orthogonal matrix is a separate step MGS does not perform.) We focus on MGS for an $ m \times n $ matrix, as it lends itself to a regular computational structure.

## Modified Gram-Schmidt Overview

For an input matrix $ A = [a_1, a_2, \ldots, a_n] $ with columns $ a_j $, MGS iteratively computes:
- Orthogonal vectors $ q_j $ (columns of $ Q $).
- Upper triangular entries $ r_{ij} $ (elements of $ R $).

The process can be summarized as:
1. For each column $ j = 1 $ to $ n $:
   - Initialize $ v_j = a_j $.
   - For each $ i = 1 $ to $ j $:
     - Compute $ r_{ij} = q_i^T v_j $ (projection coefficient).
     - Update $ v_j = v_j - r_{ij} q_i $ (orthogonalization).
   - Compute $ r_{jj} = \| v_j \|_2 $.
   - Normalize $ q_j = v_j / r_{jj} $.

## Formulating a Recurrence System for QR Decomposition

To express this as a recurrence system, we need:
- **Index space**: Define the iteration domain over indices, similar to $ (i,j,k) $ in matmul.
- **Variables**: Define arrays for inputs ($ A $), intermediate results ($ V $), and outputs ($ Q $, $ R $).
- **Equations**: Express computations as recurrence equations. (Note: some MGS dependencies are *affine*, not uniform — the reduction broadcasts and the previous-column read — as the caution above explains.)
- **Domain constraints**: Specify bounds for indices, e.g., $ 0 \leq i < m $, $ 0 \leq j < n $.

### Step 1: Define the Index Space

The MGS algorithm involves:
- Iterating over columns $ j = 0 $ to $ n-1 $ (for each column of $ A $).
- For each $ j $, iterating over rows $ i = 0 $ to $ m-1 $ (for vector elements).
- For orthogonalization, iterating over previous columns $ k = 0 $ to $ j-1 $ (for projections).

The primary computation involves three indices:
- $ i $: Row index (0 to $ m-1 $).
- $ j $: Column index being processed (0 to $ n-1 $).
- $ k $: Index for orthogonalization steps (0 to $ j $).

This suggests a 3D index space $ (i, j, k) $, similar to the matmul SURE, but we’ll adjust the role of $ k $.

### Step 2: Define Variables

We define the following arrays:
- **Input**: $ a(i, j) $, the input matrix $ A $ of size $ m \times n $.
- **Intermediates**:
  - $ v(i, j, k) $: Intermediate vectors during orthogonalization.
  - $ r(i, j, k) $: Coefficients $ r_{ij} $ for $ i \leq j $.
- **Outputs**:
  - $ q(i, j) $: Orthogonal matrix $ Q $ (columns $ q_j $).
  - $ r(i, j) $: Upper triangular matrix $ R $.

### Step 3: Express Computations as Recurrence Equations

We break down the MGS steps into recurrence equations (with the affine dependencies noted above).

1. **Initialize $ v_j = a_j $**:
   For each column $ j $, the initial vector is the column of $ A $.
   $$
   v(i, j, 0) = a(i, j)
   $$
   Here, $ k=0 $ indicates the start of orthogonalization.

2. **Compute $ r_{ij} = q_i^T v_j $**:
   For each $ j $, and for each $ k = 0 $ to $ j-1 $, compute the projection:
   $$
   r(k, j, k) = \sum_{i=0}^{m-1} q(i, k) \cdot v(i, j, k)
   $$
   This is a reduction over $ i $, which we’ll handle by introducing an auxiliary array to compute the sum incrementally.

3. **Update $ v_j = v_j - r_{ij} q_i $**:
   Update the vector after each projection:
   $$
   v(i, j, k+1) = v(i, j, k) - r(k, j, k) \cdot q(i, k)
   $$
   For $ k = 0 $ to $ j-1 $.

4. **Compute $ r_{jj} = \| v_j \|_2 $**:
   After orthogonalization (at $ k = j $):
   $$
   r(j, j, j) = \sqrt{\sum_{i=0}^{m-1} v(i, j, j)^2}
   $$
   Another reduction over $ i $.

5. **Normalize $ q_j = v_j / r_{jj} $**:
   $$
   q(i, j) = v(i, j, j) / r(j, j, j)
   $$

### Step 4: Handle Reductions

The reductions (sums for $ r_{ij} $ and $ r_{jj} $) require iterating over $ i $. To make dependencies uniform, we introduce partial sum arrays:
- $ s_r(i, j, k) $: Partial sum for $ r(k, j, k) $.
- $ s_norm(i, j, j) $: Partial sum for the norm computation.

For $ r_{ij} $:
$$
s_r(i, j, k) = 
\begin{cases} 
q(i, k) \cdot v(i, j, k) & \text{if } i = 0 \\
s_r(i-1, j, k) + q(i, k) \cdot v(i, j, k) & \text{if } i > 0 
\end{cases}
$$
$$
r(k, j, k) = s_r(m-1, j, k)
$$

For $ r_{jj} $:
$$
s_norm(i, j, j) = 
\begin{cases} 
v(i, j, j)^2 & \text{if } i = 0 \\
s_norm(i-1, j, j) + v(i, j, j)^2 & \text{if } i > 0 
\end{cases}
$$
$$
r(j, j, j) = \sqrt{s_norm(m-1, j, j)}
$$

### Step 5: Define the Domain

The index space is:
$$
(i, j, k) \mid 0 \leq i < m, 0 \leq j < n, 0 \leq k \leq j
$$
- $ i $: Rows of the matrix ($ 0 \leq i < m $).
- $ j $: Columns of the matrix ($ 0 \leq j < n $).
- $ k $: Orthogonalization step ($ 0 \leq k \leq j $), since we process up to $ j $ projections, and $ k = j $ is used for the norm and normalization.

## Final Formulation (v2 confluence DSL)

The derivation above sketches the algorithm with case splits (`if i = 0`),
partial-domain equations (`v(i,j,0) = a(i,j)`, `r(k,j,k) = ...`), and
mixed-rank outputs (`q(i,j)` is 2D while `v(i,j,k)` is 3D). None of that
survives contact with the Domain Flow discipline: every equation must be a
*total* recurrence over the shared domain, base cases must enter through
oriented input confluences on the halo, and results must leave through
oriented output confluences on faces of the domain. The refined,
executable formulation (`docs/SURE/qr.sure`):

```text
M = 3; N = 3;

system ((i,j,k) | 0 <= i < M, 0 <= j < N, 0 <= k < N, k <= j) {
    v(i,j,k)     = v(i,j,k-1) - srp(M-1,j,k-1) * qhat(i,k-1,k-1);   // orthogonalize
    srp(i,j,k)   = srp(i-1,j,k) + qhat(i,k,k) * v(i,j,k);           // r_kj reduction
    snorm(i,j,k) = snorm(i-1,j,k) + v(i,j,k) * v(i,j,k);            // ||v_j||^2 reduction
    qhat(i,j,k)  = v(i,j,k) / sqrt(snorm(M-1,j,k));                 // normalize
}

input A[M][N] ((i,j,k) | 0 <= i < M, 0 <= j < N, k = -1)             : v(i,j,k) = A[i][j];
input         ((i,j,k) | M-1 <= i < M, 0 <= j < N, k = -1)           : srp(i,j,k) = 0;
input         ((i,j,k) | 0 <= j < N, 0 <= k < N, k <= j, i = -1)     : srp(i,j,k) = 0;
input         ((i,j,k) | 0 <= j < N, 0 <= k < N, k <= j, i = -1)     : snorm(i,j,k) = 0;
input         ((i,j,k) | 0 <= i < M, -1 <= k < 0, j = -1)            : qhat(i,j,k) = 0;

output Q[M][N]    ((i,j,k) | 0 <= i < M, 0 <= j < N, 0 <= k < N, k - j = 0)   : Q[i][j] = qhat(i,j,k);
output Rdiag[N]   ((i,j,k) | M-1 <= i < M, 0 <= j < N, 0 <= k < N, k - j = 0) : Rdiag[j] = sqrt(snorm(i,j,k));
output Roff[N][N] ((i,j,k) | 0 <= j < N, 0 <= k < N, k < j, i = M-1)          : Roff[k][j] = srp(i,j,k);
```

Run it:

```console
$ dfactl --sure docs/SURE/qr.sure
  input  A -> v  normal (0,0,-1)
  ...
  output Q <- qhat  normal (0,-1,1)
  output Rdiag <- snorm  normal (0,-1,1)
  output Roff <- srp  normal (1,0,0)
  Q[0][0] = 0.857143 ... Rdiag[0] = 14 ... Roff[0][1] = 21 ...
```

## The refinements, one by one

1. **Case splits become input confluences.** `v(i,j,0) = a(i,j)` is not a
   separate equation: the recurrence `v(i,j,k) = v(i,j,k-1) - ...` simply
   *escapes* the domain at `k = 0`, and the input confluence on the `k = -1`
   halo face supplies `A[i][j]` there. The subtractive term vanishes on that
   first step because its own taps escape to zero-valued faces: `srp` on the
   `k = -1` face, and `qhat` at the corner points `(i,-1,-1)`.

2. **The corner escape and the one-equality rule.** A face has exactly one
   equality (codimension 1). The `qhat` escape lands on the codimension-2
   set `(i,-1,-1)` — the trick is to pin the second coordinate with
   *inequalities*: `((i,j,k) | 0 <= i < M, -1 <= k < 0, j = -1)` has the
   single equality `j = -1` while `-1 <= k < 0` confines `k` exactly.

3. **Reductions are first-class recurrence variables.** The derivation's
   `s_r` and `s_norm` partial sums become `srp` and `snorm`, seeded to zero
   through their `i = -1` faces and read where the reduction completes, on
   the `i = M-1` face. The completed value is fetched with an *affine*
   (broadcast) tap `srp(M-1, j, k-1)` — a constant row index, which is what
   makes this a SARE rather than a pure uniform system.

4. **`q` is uniformized as `qhat` over the whole domain.** The 2D output
   `q(i,j)` of the sketch cannot live in a 3D system. Instead `qhat`
   normalizes `v` by the running column norm at *every* point; the only
   points other equations ever tap are the diagonal `(i,k,k)`, where
   `qhat(i,k,k) = v_k / ||v_k|| = q(i,k)` exactly. The off-diagonal values
   are uniformization slack: computed, never consumed. This is the classic
   space-time trade of embedding a lower-dimensional value in the full
   domain.

5. **`R` leaves through two oriented faces.** The sketch's `r(k,j,k)`
   conflates two different results. The off-diagonal projection
   coefficients `r_kj` (k < j) complete where the reduction ends and exit
   through the `i = M-1` face with outward normal `(1,0,0)`; the diagonal
   norms `r_jj` exit through the *diagonal* face `k = j` (outward normal
   `(0,-1,1)`), the same face `Q` leaves through. Non-axis-aligned output
   faces are exactly why face regions are equality-pinned constraint sets
   rather than named box sides.

6. **No global linear schedule.** Affine taps alone do not rule out a linear
   schedule: [LU](lu.md) has them and still admits one. Here the obstruction is
   the end of the norm reduction. At `i = M-1`, `qhat(M-1,j,k)` reads
   `snorm(M-1,j,k)`, a value computed at the *same* index point. The dependence
   vector is zero, so `tau.theta = 0` for every `tau`, and no single `tau` can
   order the two. `qr.sure` therefore declares no `tau` and runs under the free
   schedule. Index-set splitting (piecewise schedules) is the standard remedy and
   remains future work.

## Verification

`qr.sure` binds the classic 3x3 example `A = [[12,-51,4],[6,167,-68],[-4,24,-41]]`
with the exact factorization `R = [[14,21,-14],[0,175,-70],[0,0,35]]`.
`src/dfa/tests/sim/qr_sure.cpp` (CTest `test_qr_sure`) parses this spec and checks

- the derived face normals of all eight confluences;
- `R` against the exact factor, and against a direct Modified Gram-Schmidt on a
  tall 5x3 input;
- `Q^T Q = I` and `Q R = A` to machine precision;
- that the free schedule is legal and that no small integer `tau` is;
- that the predicted peak memory equals the footprint of the eviction run.

The same test runs a second, hand-built formulation that keeps every variable at
its natural rank (`v` 3D, `q` and the reductions 2D, the norm 1D). It has the same
factors but is not expressible in the DSL, whose variables share one domain.

## Schedule and memory

Only the free schedule applies, so there is no linear schedule to compare it with.
For the bundled `M = N = 3` it needs 24 steps for 72 values and holds at most 17 of
them at once. At `M = N = 8` it needs 144 steps for 1152 values, with a peak of 127.
Two facts explain these numbers:

- **Latency is `2N(M+1)`**, that is `O(MN)`. Every projection step waits for two
  `O(M)` reductions in sequence, first the norm and then the projection
  coefficient, and the `N` steps are themselves sequential.
- **Memory is dominated by `v`** (112 of the 127 live values at size 8): the columns
  not yet orthogonalized must all be held while the pivot column is reduced.

## Watch the schedule

QR is a far harder animation than `matmul`, and a good stress test of the
approach. It is a genuine SARE: **affine (broadcast) taps** — `srp(M-1,j,k-1)`,
the completed reduction, and `qhat(i,k-1,k-1)`, the previous column's `q` — mean **no
global linear schedule exists**, so this is the *free* (data-flow-earliest)
schedule. The domain is a **triangular prism** (`k ≤ j`), and the four flowing
variables (`v` orthogonalization, `srp` and `snorm` reductions, `qhat`
normalization) light up as the wavefront threads the sequential Gram-Schmidt
dependencies — column `j` cannot start until the earlier columns' `q`s exist — so
the front is markedly less regular than matmul's flat diagonal plane. Shown at
M = N = 8 (latency 144). Press play, or scrub; drag to orbit.

<div class="schedule-anim" data-src="schedules/qr-free.json" data-height="460" data-fps="4"></div>

## Reduced dependency graph

The [reduced dependency graph](reduced_dependency_graph.md) (RDG) has one node per
variable and one arc per dependence. Of the ten arcs, four are affine, and they are
exactly the ones discussed above:

| arc | dependence map | role |
| --- | --- | --- |
| `snorm → qhat` | `(i,j,k) ↦ (M-1,j,k)` | the completed norm, broadcast along the column |
| `srp → v` | `(i,j,k) ↦ (M-1,j,k-1)` | the completed coefficient `r_kj`, broadcast along the column |
| `qhat → srp` | `(i,j,k) ↦ (i,k,k)` | `q_k`, broadcast across the columns |
| `qhat → v` | `(i,j,k) ↦ (i,k-1,k-1)` | `q_{k-1}`, broadcast across the columns |

<div class="rdg" data-src="rdg/qr.json" data-height="560"></div>

## The Householder variant

Gram-Schmidt builds `Q` by *orthogonalizing* columns. Householder QR instead
*triangularizes* `A` with orthogonal reflections, which keeps `Q` orthogonal to
machine precision even when `A` is ill-conditioned. This is the method behind
LAPACK's `geqrf`. Step `k` takes the trailing pivot column `x = a(k:M-1, k)` and
reflects it onto a multiple of `e_k`:

$$
v = x + \operatorname{sign}(x_k)\,\lVert x \rVert\, e_k, \qquad
\beta = \frac{2}{v^{\mathsf T} v} = \frac{1}{\lVert x \rVert^2 + \lvert x_k \rvert\,\lVert x \rVert}, \qquad
a_j \leftarrow a_j - \beta\,(v^{\mathsf T} a_j)\,v \quad (j \ge k).
$$

Here $\operatorname{sign}(0) = +1$: a zero pivot entry is legitimate in a full-rank `A`, and
both `v` and the closed form for `beta` need a nonzero sign. That closed form avoids a third reduction for `v^T v`. The executable
spec, `docs/SURE/qr_householder.sure`, holds the whole factorization in
one domain:

```text
system ((i,j,k) | 0 <= i < M, 0 <= j < N, 0 <= k < N, k <= i, k <= j) {
    nrm(i,j,k | j = k)      = nrm(i-1,j,k) + a(i,j,k-1) * a(i,j,k-1);      // ||x||^2 reduction
    v(i,j,k | j = k, i = k) = a(i,j,k-1)
                            + select(gt(0, a(i,j,k-1)), -1, 1) * sqrt(nrm(M-1,j,k));
    v(i,j,k | j = k, i > k) = a(i,j,k-1);
    s(i,j,k)                = s(i-1,j,k) + v(i,k,k) * a(i,j,k-1);          // v^T a_j reduction
    a(i,j,k)                = a(i,j,k-1) - v(i,k,k) * s(M-1,j,k)
                            / (nrm(M-1,k,k) + abs(a(k,k,k-1)) * sqrt(nrm(M-1,k,k)));
}
```

Three points distinguish it from the MGS system:

- **The domain shrinks in `i` as well as in `j`.** Reflector `k` touches only rows
  `i >= k`, so the reductions are seeded on the *slanted* halo face `i - k = -1`
  rather than on `i = -1`. The computed volume is a square pyramid instead of a
  prism, with fewer values (480 against 1152 at size 8).
- **The reflector lives only on the pivot column.** Per-equation domains restrict
  `nrm` and `v` to `j = k`, and `v` is piecewise: its head entry `i = k` carries the
  sign shift, its tail is a copy. MGS has to compute `qhat` everywhere and use only
  the diagonal.
- **`Q` stays factored.** `R` leaves through the `i = k` face, one row per step, and
  the reflectors `V` through the `j = k` face. An explicit `Q` is the product
  `H_0 H_1 ... H_{N-1}` applied to the identity, which most uses (`Q^T b` in least
  squares, for example) never need.

It has the same kind of obstruction to a linear schedule as MGS: `a(M-1,j,k)` reads
the completed reduction `s(M-1,j,k)` at its own index point, for square and tall
inputs alike. A column whose trailing part is entirely zero
divides by zero, so `A` must have full column rank, as for MGS.

The signs of the rows of `R` follow the pivot signs, so `R` matches the MGS factor
only up to a sign per row: here `[[-14,-21,14],[0,-175,70],[0,0,35]]`. CTest
`test_qr_householder_sure` rebuilds `Q` from `V` and checks `Q^T Q = I`, `Q R = A`,
and that sign relation, on a square and on a tall input.

<div class="rdg" data-src="rdg/qr_householder.json" data-height="560"></div>

<div class="schedule-anim" data-src="schedules/qr_householder-free.json" data-height="460" data-fps="4"></div>

## Three ways to factor

All three specs are in the catalog. The numbers are the simulator's, for the free
schedule at `M = N = 8`:

| | MGS (`qr.sure`) | Householder (`qr_householder.sure`) | Givens (`qr_givens.sure`) |
| --- | --- | --- | --- |
| `Q` | explicit | factored (`V`) | implicit (the rotations) |
| values computed | 1152 | 480 | 576 |
| free latency | 144 | 88 | 15 |
| peak live values | 127 | 100 | 123 |
| affine taps | reduction and column broadcasts | reduction and column broadcasts | rotation broadcast along the row |
| linear schedule | none | none | `[1,1,1]` |

MGS and Householder both reduce over a column and broadcast the result back, once per
pivot, which costs them `O(N^2)` steps on a square matrix. Givens has no reduction at
all: each rotation combines neighbouring values, so its latency is the wavefront
length `M + N - 1` and a linear schedule exists. This is why the Givens array is the
form that tiles, as [Uniformization](../scaling/uniformization.md) shows, and why
[least squares](lstsq.md) builds on it.

## Notes

- The reductions are linear chains along `i` (O(m) depth); a balanced
  reduction tree would shorten the critical path but needs log-indexed
  dependencies outside the affine form — a representation question for the
  DFA, not the DSL.
- The formulation assumes `m >= n` (thin QR) and a full-rank `A` (the
  normalization divides by the running column norm).
- `docs/SURE/qr_givens.sure` is still formally a SARE: the rotation is read
  from the pivot column by an affine tap. That tap is a pure broadcast along the row,
  so it can be pipelined to nearest neighbours in hardware.

For a short summary with the animations side by side, see
[**QR factorization**](qr_factorization.md) under *SURE Algorithms → Linear Algebra*.
