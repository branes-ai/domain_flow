# Decoupling a Domain Flow Program from the Machine That Runs It

**Status:** Proposal, for review. Decided so far: the binder chooses the tile (§6.7), and the `.dfp` compiler stays in
kpu-sim v0.12.0, after hand derivations in v0.11.0 (§7). Written 2026-12-26 against
`branes-ai/domain_flow` @ `005816e` and `stillwater-sc/kpu-sim` @ `ca86a7b`.
**Question:** how do we ship one Domain Flow program that runs correctly on KPUs older and newer than the one it was
written for, and runs well on each?
**Builds on** (all in kpu-sim):
[parametric-domain-flow-program.md](https://github.com/stillwater-sc/kpu-sim/blob/main/docs/plans/parametric-domain-flow-program.md)
(Model A, decisions A1–A4 and D1–D5),
[block-algebra-programs.md](https://github.com/stillwater-sc/kpu-sim/blob/main/docs/plans/block-algebra-programs.md)
(the first `.dfp` slice), and
[ADR 0002](https://github.com/stillwater-sc/kpu-sim/blob/main/docs/architecture/adr/0002-csp-interpretations-and-virtual-platform.md)
(CSP is derived, never the source).

## 1. Summary

1. **`csp 2` is the wrong thing to ship.** It is the machine's assembly, as the kpu-sim plan already says. The mesh,
   the slots, the tile and the order are all numbers in it. In our runs a bound matmul moved between decks only when
   both decks had the same mesh and enough slots, and a larger mesh always refused it (§2).
2. **No fixed tile size ports.** For one 64³ int8 matmul on four existing decks, every tile size from 8 to 64 is
   refused by at least one deck. So the tile has to be chosen when the program is bound, not when it is written.
3. **CUDA's answer does not transfer directly.** CUDA scales because blocks may not depend on each other. Domain Flow's
   value is in the dependences between neighbours. We need a weaker invariant: the tiles form an *acyclic* graph. For
   uniform dependences that is a finite check which mentions no size and no machine (§5).
4. **The target:** ship a `.dfp` holding the recurrence system, a legality certificate, one or more schedule families
   with *named* parameters, and a machine-profile requirement. A binder turns it into `csp 2` for one problem and one
   deck. `csp 2` becomes a cache entry (§6).
5. **The binder chooses the tile** (decided 2026-12-26, §6.7). kpu-sim's plan had recommended that it only check the
   author's tile.
6. **The largest technical risk is ranking, not legality.** The fastest timing model, L-T1, picked schedules up to
   4.6x slower than the best one at L-CA. L-T2 was much better, but not perfect (§2.3).
7. **Derive by hand before writing the compiler.** Four derivation studies in kpu-sim v0.11.0 decide what the `.dfp`
   compiler in v0.12.0 has to represent (§7).

## 2. Where we are: measurements on today's simulator

All numbers here were measured for this document with `kpu-run` and `kpu-csp-gen`, built at the commit above.
Appendix A has the commands. The problem is C = A·B, int8 in, int32 out, M = N = K = 64 unless stated.

| Deck | Mesh | PE array | L3 slots/node | L2 slots |
|---|---|---|---|---|
| `kpu_dmm_1x1` | 1x1 | 64x64 | 16 | 8 |
| `kpu_dmm_1x1_s1` | 1x1 | 128x128 | 128 | 16 |
| `kpu_dmm_2x2` | 2x2 | 64x64 per node | 16 | 8 |
| `kpu_dmm_4x4` | 4x4 | 64x64 per node | 16 | 8 |

### 2.1 A bound program does not move

Each program was generated for one deck and then run on all four. "refused" gives the checker's rule.

| Bound for | on 1x1 | on 1x1_s1 | on 2x2 | on 4x4 |
|---|---|---|---|---|
| 1x1, T = 32 | 1927 clocks | 1654 clocks | refused, D0 | refused, D0 |
| 1x1_s1, T = 16 | refused, D4 | 6924 clocks | refused, D0 | refused, D0 |
| 2x2, T = 32 | refused, D0 | refused, D0 | 1048 clocks | refused, D0 |
| 4x4, T = 16 | refused, D0 | refused, D0 | refused, D0 | 801 clocks |

- **D0** is the mesh check. It is not a formality: rewriting the header from `mesh(2x2)` to `mesh(4x4)` fails D2, because
  node numbers and one-hop links are baked into the body.
- **Slots behave better.** The 2x2 program needs 8 L3 slots a node. With 8, 12, 16 or 64 it runs, always in 1048 clocks.
  With 7 it is refused. So more slots are tolerated and never used.

Refusing is the right behaviour for a bound format. The gap is that nothing above it can be re-bound.

### 2.2 No single tile size works everywhere

L-CA clocks, best of one or two rounds of L2 buffers. "—" means the generator refused.

| Tile T | 1x1 | 1x1_s1 | 2x2 | 4x4 |
|---|---|---|---|---|
| 8 | — (slots) | — (slots) | — (slots) | 3027 |
| 16 | — (slots) | 6636 | 2080 | **661** |
| 32 | **1836** | **1524** | **984** | — (does not divide) |
| 64 | 2388 | not runnable at L-CA | — (does not divide) | — (does not divide) |

- **Every row has a gap**, so a program with T written into it cannot cover all four decks, whatever T is.
- **"Use the array's edge" is not a safe default.** At 64³ an edge of 64 is 30% slower than the best on the 1x1 and
  impossible on the 2x2 and 4x4. The 1x1_s1's edge is 128, larger than the whole matrix. At 128³ an edge of 64 wins on
  the 2x2 (3479 clocks) and is still impossible on the 4x4.
- **The best tile also moves with the problem.** On the 4x4 it is 16 at 64³ and 32 at 128³ (2687 clocks).
- **The values do port.** Seven bindings across the four decks and four tile sizes produced the same C, bit for bit.
  That is expected for integers. §6.5 covers floating point.

### 2.3 The fast timing models can pick the wrong tile

Suppose the binder picks the candidate with the lowest makespan at a cheaper level. Efficiency is the best L-CA clocks
divided by the clocks of the pick.

| 64³ on | Best at L-CA | L-T1's pick | L-T2's pick |
|---|---|---|---|
| 1x1 | T=32, 1836 | T=32, 1927 (0.95) | T=64, 2388 (0.77) |
| 1x1_s1 | T=32, 1524 | T=16, 6924 (0.22) | T=32, 1654 (0.92) |
| 2x2 | T=32, 984 | T=16, 2080 (0.47) | T=32, 984 (1.00) |
| 4x4 | T=16, 661 | T=8, 3027 (0.22) | T=16, 661 (1.00) |
| **Harmonic mean** | 1.00 | **0.33** | **0.91** |

The harmonic mean is the performance-portability metric of Pennycook, Sewall and Lee, which is zero if any platform
fails [27]. At 128³, on the three decks swept, L-T1's picks scored 0.71. L-T2's scored 1.00, after excluding one
candidate it ranked first and L-CA cannot run.

Both models print "uncalibrated", so this is not a defect report. It does mean **a binder must not rank with L-T1 as it
stands.** It is also a small sample: one operator and two sizes.

### 2.4 Two limits a binder will hit

- **Slots grow with the problem.** Once a node's C tiles do not fit L2, today's generator holds its whole A and B panels
  in L3. On the 1x1, 256³ binds with `--tile 64 --tile-k 256`, and 512³ with the same tile needs 34 slots of 16. No
  hardware minimum makes that schedule work for every size. An outer blocking is required (§6.2).
- **A program can pass every check and still not run.** 256³ at T = 64 on the 2x2 passes the checker, L-B, L-T1 and L-T2,
  and then L-CA stops with a Combiner north-FIFO overflow. 128³ on the 1x1 does the same. With 8 L2 banks instead of 4
  the 2x2 program completes, so the likely cause is that results reach the L2 faster than its banks take them, as
  [kpu-sim #953](https://github.com/stillwater-sc/kpu-sim/issues/953) predicted. Whether that rate is a modelling error
  or the machine's limit is open: [kpu-sim #1018](https://github.com/stillwater-sc/kpu-sim/issues/1018). Until it is
  settled, a binder must confirm its choice at L-CA (§6.3 gives the one exception).

## 3. What "decoupled" means: five separate bindings

Portability arguments go wrong when these are treated as one property.

| # | What is bound | Question for a KPU |
|---|---|---|
| 1 | **Encoding** | Which instruction format does the binary carry? |
| 2 | **Extent** | How many nodes, PEs and slots? |
| 3 | **Granularity** | What tile, what buffering? |
| 4 | **Order** | Which tile runs when? |
| 5 | **Communication** | Who sends to whom, over which links? |

Two directions matter. **Forward:** an old program runs on a new machine. **Backward:** a new program runs on an old one.
For each binding, ask who makes it and when: the author, the compiler, the installer, the loader or the hardware.

## 4. How each system does it

Each section gives the mechanism, code, and what leaks. The examples were checked as follows: the MPI program was
compiled and run on five grids; the CUDA, HIP and OpenCL kernels were checked with Clang 18 (CUDA and HIP against stub
headers, so syntax and types only). The Brook, CAL, Halide and host-side OpenCL snippets follow their documentation and
were **not** compiled.

### 4.1 Brook (Stanford, 2004): hide the machine

**Mechanism.** Computation is a kernel applied to every element of a stream. The program never names a processor. The
compiler and runtime virtualize the graphics hardware [1]: a stream larger than a texture is wrapped, and a kernel with
more outputs than the hardware allows is split into passes. Backends were OpenGL, DirectX and a CPU reference [1].

```c
// Brook: extent comes from the stream. There is no processor count, tile or order to write.
kernel void saxpy(float a, float x<>, float y<>, out float r<>) {
    r = a * x + y;                       // runs once per element, in any order
}
reduce void sum(float v<>, reduce float r<>) {
    r = r + v;                           // must be associative and commutative [2]
}

float x<1024, 1024>, y<1024, 1024>, r<1024, 1024>, total;
streamRead(x, px);  streamRead(y, py);
saxpy(2.0f, x, y, r);
sum(r, total);
```

**What leaks:** performance. In the paper's own test, splitting for outputs cost roughly half the throughput [1].

**For us:** hiding everything gives portability without predictability. Communication between elements is not
expressible except by gather, which is the part Domain Flow exists to express.

### 4.2 CTM, CAL and IL (ATI/AMD, 2006–2008): expose the machine, then add a layer

**Mechanism.** CTM gave direct access to the native instruction set and memory [3]. It grew out of a "data parallel
virtual machine" by Peercy, Segal and Gerstmann, described as policy-free, low-level access [4]. By September 2007 AMD
presented two layers: a device-specific HAL and a device-independent CAL [5]. CAL compiled an intermediate language, AMD
IL, for a target named at run time [6].

```cpp
// CAL: the kernel is IL text, and the target is a run-time argument.
calInit();
CALdevice device;   calDeviceOpen(&device, 0);
CALcontext ctx;     calCtxCreate(&ctx, device);

CALobject obj;  CALimage image;  CALmodule module;  CALfunc entry;  CALevent event;
calclCompile(&obj, CAL_LANGUAGE_IL, il_source, device_info.target);   // the encoding is bound here
calclLink(&image, &obj, 1);
calModuleLoad(&module, ctx, image);
calModuleGetEntry(&entry, ctx, module, "main");
CALdomain domain{0, 0, width, height};                                // the extent, from the problem
calCtxRunProgram(&event, ctx, entry, &domain);
```

**What leaks:** with CTM's native path, everything. With IL, the resource limits and memory layout.

**For us:** the often-repeated claim that AMD never had a portable layer is wrong. AMD documented a "forward-compatible
interface" in 2008 [6]. What it lacked was continuity (§4.5).

### 4.3 CUDA (NVIDIA, 2007): restrict the program until it scales

**Mechanism.** Two independent ones.

1. **Encoding, by a virtual ISA.** PTX is translated to the target's instructions at install time or by the driver.
   Its first stated goal is a stable ISA across GPU generations [9]. A patent by Nickolls, Buck and others describes the
   design: a virtual architecture, plus a translator that maps virtual threads onto whatever the hardware has. If the
   target supports fewer threads than a block needs, the translator combines them [8].
2. **Extent, by a semantic restriction.** Blocks must run correctly in any order, in parallel or in series. Only the
   runtime knows the processor count [7].

```cpp
// One thread block computes one T x T tile of C. The grid is sized by the PROBLEM.
template <int T>
__global__ void gemm_tile(const float* A, const float* B, float* C, int M, int N, int K)
{
    __shared__ float b[T][T];                             // on-chip, private to this block
    const int i = blockIdx.y * T + threadIdx.y;
    const int j = blockIdx.x * T + threadIdx.x;
    float acc = 0.0f;
    for (int k0 = 0; k0 < K; k0 += T) {
        const int k = k0 + threadIdx.y;
        b[threadIdx.y][threadIdx.x] = (k < K && j < N) ? B[k * N + j] : 0.0f;
        __syncthreads();                                  // legal: inside a block
        if (i < M && j < N)
            for (int t = 0; t < T && k0 + t < K; ++t)
                acc += A[i * K + k0 + t] * b[t][threadIdx.x];
        __syncthreads();
    }
    if (i < M && j < N) C[i * N + j] = acc;               // no block reads another block's result
}

void launch(const float* A, const float* B, float* C, int M, int N, int K)
{
    constexpr int T = 16;                                 // the programmer's constant, not the machine's
    const dim3 grid((N + T - 1) / T, (M + T - 1) / T), block(T, T);
    gemm_tile<T><<<grid, block>>>(A, B, C, M, N, K);      // same call on 1 SM or 200
}
```

```bash
# Native code for one architecture, plus PTX for the ones that do not exist yet.
nvcc -gencode arch=compute_80,code=sm_80 -gencode arch=compute_80,code=compute_80 gemm.cu
```

**Compatibility.** PTX from an equal or earlier architecture runs on a newer GPU. A native binary (cubin) runs only
within its major version, at the same or a later minor version [10].

**What leaks:**
- **Granularity.** `T = 16` is the author's number. It keeps working on new hardware, but nothing re-tunes it.
- **Specialized units.** PTX built for an "a" target such as `sm_90a` runs on that compute capability only, with no
  forward compatibility. Later "f" targets extend it to a family [10]. These are needed mainly to program Tensor Cores
  directly. **NVIDIA's abstraction gave way at matrix hardware, which is all a KPU is.**

**For us:** copy the two-mechanism structure. Do not copy the independence rule, because it forbids the nearest-neighbour
flow that makes a systolic matmul cheap.

### 4.4 HIP (AMD): source portability

**Mechanism.** HIP is CUDA's model and API shape in source form, compiled per vendor. It inherits block independence, so
extent is decoupled exactly as in CUDA. Encoding is not: classically, each GPU architecture is a separate build target.

```cpp
// The wave width is read at run time. Code that hard-codes 32 or 64 is what does not port.
__global__ void wave_id(int* out)
{
    const int lane = threadIdx.x % warpSize;              // 64 on gfx9, 32 on gfx10 and later
    out[blockIdx.x * blockDim.x + threadIdx.x] = lane;
}
```

```bash
# One native code object per architecture. A GPU that is not on the list cannot run the binary.
clang++ -x hip --offload-arch=gfx942 --offload-arch=gfx950 app.hip -o app
```

**What leaks:** the wave width. `warpSize` is 64 on gfx9 and 32 on gfx10 and later AMD GPUs, and 32 on NVIDIA [13].

**For us:** source portability needs the source, a compiler and a rebuild at every site. It is not what ships to robots in
the field.

### 4.5 ROCm (AMD): the portable layer, dropped and rebuilt

**Mechanism, over time:**

| Period | Shipped form | Status |
|---|---|---|
| HSA era | HSAIL, a virtual ISA finalized to native code, designed to be portable across vendors and generations [11] | Replaced. In July 2017 the ROCm team described the new LLVM compiler as emitting GCN code directly, with no HSAIL stage [12] |
| ROCm, classic | Fat binary of native code objects | Works only on the listed architectures |
| LLVM generic targets | One object per *group*, such as `gfx11-generic` | Uses only the features common to the group [15] |
| SPIR-V (`amdgcnspirv`) | Portable IR, compiled at first launch | Current; AMD's July 2026 write-up requires ROCm 7.2 or later [14] |

```bash
clang++ -x hip --offload-arch=amdgcnspirv app.hip -o app      # one artifact, lowered on the device
```
```cpp
// Architecture checks move from the preprocessor to load time. (Not compiled here: needs a recent ROCm Clang.)
if (__builtin_amdgcn_processor_is("gfx950")) fast_path(x);    // resolved when the SPIR-V is lowered [14][16]
else                                         portable_path(x);
```

**Measured by AMD** on an MI350X [14]:
- First launch: 83 ms with SPIR-V, against 0.6 ms for the native object.
- Steady state: about 277 ms, against 266–268 ms.
- A binary built for gfx942 and gfx950 did not load on a gfx1201 card.

**What leaks:** the same things as HIP, plus JIT time. `warpSize` is not a compile-time constant on this path [16].

**For us:** three lessons.
1. Retrofitting an IR forces every `#ifdef` on the architecture to be rewritten. Start without them.
2. Budget the binding cost, and cache the result.
3. A portable layer is worth only as much as the vendor's commitment to keep it.

### 4.6 OpenCL (Khronos): portable semantics, queried machine

**Mechanism.** The kernel ships as source or as SPIR-V, and the driver compiles it. The host *queries* the device and
adapts. SPIR-V was optional in OpenCL 3.0 and is mandatory in 3.1 [17], announced in May 2026 [18].

```c
// The host asks for the group size; the kernel never assumes it.
__kernel void gemm(__global const float* restrict A, __global const float* restrict B,
                   __global float* restrict C, int N, int K)
{
    const int i = get_global_id(0), j = get_global_id(1);
    float acc = 0.0f;
    for (int k = 0; k < K; ++k) acc += A[i * K + k] * B[k * N + j];
    C[i * N + j] = acc;
}
```
```cpp
// Granularity is a run-time value: ask, or pass nullptr and let the implementation choose.
std::size_t multiple = 0;
clGetKernelWorkGroupInfo(kernel, device, CL_KERNEL_PREFERRED_WORK_GROUP_SIZE_MULTIPLE,
                         sizeof multiple, &multiple, nullptr);
const std::size_t global[2] = {M, N};
clEnqueueNDRangeKernel(queue, kernel, 2, nullptr, global, /*local=*/nullptr, 0, nullptr, nullptr);
```

**What leaks:** performance. Du et al. state that OpenCL was designed for programming portability and that performance is
not necessarily portable; they reached nearly half of peak for GEMM on both of their GPUs [19]. A separate study of tuned
OpenCL and CUDA kernels found that even between two NVIDIA GPUs, a BiCG kernel tuned for a GTX 750 reached 70% of the
tuned speed on an RTX 2080 Ti [20].

**For us:** querying the machine is necessary and insufficient. Something has to turn the answers into a schedule.

### 4.7 MPI (1994 on): name the communication, not the machine

**Mechanism.** The process count arrives at launch. The program names *groups* and *functions over them*. A virtual
topology depends only on the application, and mapping it to hardware is explicitly outside the standard's scope [21].

```cpp
// SUMMA: the grid's shape comes from outside; rows and columns are communicators.
#include <mpi.h>
#include <iostream>
#include <vector>

int main(int argc, char** argv) {
    MPI_Init(&argc, &argv);
    int p = 0;
    MPI_Comm_size(MPI_COMM_WORLD, &p);

    int dims[2] = {0, 0};
    MPI_Dims_create(p, 2, dims);                                   // P x Q chosen at launch
    const int periods[2] = {0, 0};
    MPI_Comm grid, row, col;
    MPI_Cart_create(MPI_COMM_WORLD, 2, dims, periods, /*reorder=*/1, &grid);   // the binder hook
    const int keep_row[2] = {0, 1}, keep_col[2] = {1, 0};
    MPI_Cart_sub(grid, keep_row, &row);
    MPI_Cart_sub(grid, keep_col, &col);

    int me = 0, at[2];
    MPI_Comm_rank(grid, &me);
    MPI_Cart_coords(grid, me, 2, at);
    const int P = dims[0], Q = dims[1], N = 24;                    // P and Q must divide N here
    const int m = N / P, n = N / Q;

    const auto A = [](int i, int j) { return double((i + 2 * j) % 7); };
    const auto B = [](int i, int j) { return double((3 * i + j) % 5); };
    std::vector<double> C(m * n, 0.0), a(m), b(n);
    for (int k = 0; k < N; ++k) {                                  // panel width 1, for brevity
        const int qk = k / n, pk = k / m;                          // the owners, algebraic in P and Q
        if (at[1] == qk) for (int i = 0; i < m; ++i) a[i] = A(at[0] * m + i, k);
        if (at[0] == pk) for (int j = 0; j < n; ++j) b[j] = B(k, at[1] * n + j);
        MPI_Bcast(a.data(), m, MPI_DOUBLE, qk, row);               // intent; topology is the library's
        MPI_Bcast(b.data(), n, MPI_DOUBLE, pk, col);
        for (int i = 0; i < m; ++i)
            for (int j = 0; j < n; ++j) C[i * n + j] += a[i] * b[j];
    }
    double local = 0, sum = 0;
    for (int i = 0; i < m; ++i)
        for (int j = 0; j < n; ++j) local += C[i * n + j] * (1 + (at[0] * m + i) * N + at[1] * n + j);
    MPI_Reduce(&local, &sum, 1, MPI_DOUBLE, MPI_SUM, 0, grid);
    if (me == 0) std::cout << P << 'x' << Q << " grid, weighted checksum " << sum << '\n';
    MPI_Finalize();
}
```

Run unmodified on 1, 2, 4, 6 and 12 processes, it chose grids of 1x1, 2x1, 2x2, 3x2 and 4x3 and printed the same
checksum each time. The algorithm is SUMMA [23].

**What leaks:**
- **Mapping quality.** `reorder` permits the library to optimize placement, and an implementation may ignore it [22].
- **Encoding.** For decades, binaries were tied to one MPI implementation. MPI 5.0, June 2025, added a standard ABI
  [24][25].

**For us:** this is the closest model for binding 5, and decisions D1–D5 already adopt its vocabulary. Two differences:
KPU memory is scarce, so every hold must be counted, and every hop costs energy, so topology must be reported.

### 4.8 Two systems that separate the schedule

**Sequoia** (Stanford, 2006; Mike Houston of the Brook team is a co-author) writes tasks over an abstract memory
hierarchy and keeps the machine-specific mapping apart [26]. **Halide** (MIT, 2012) states the algorithm once and the
schedule separately [28]. Model A follows this split.

```cpp
// Halide: everything but the last statement is the algorithm. The last is one schedule of many, all with the same result.
Func smooth_x, smooth;  Var x, y, tx, ty;
smooth_x(x, y) = (in(x, y) + in(x + 1, y)) / 2;
smooth(x, y)   = (smooth_x(x, y) + smooth_x(x, y + 1)) / 2;
smooth.tile(x, y, tx, ty, 128, 64).vectorize(tx, 8).parallel(y);
```

**What leaks:** the numbers 128, 64 and 8. The schedule is separate but still machine-specific, so a new machine needs a
new schedule or an autotuner. A `.dfp` with `block 16;` in it has the same problem.

### 4.9 Side by side

| | Encoding | Extent | Granularity | Order | Communication |
|---|---|---|---|---|---|
| Brook | compiler, per backend | runtime | compiler | free | not expressible |
| CTM | author (native) | author | author | author | author |
| CAL + IL | driver | domain, at launch | author | free within the domain | not expressible |
| CUDA + PTX | driver, forward only | runtime, both ways | **author** | free between blocks | forbidden between blocks |
| HIP, native | compiler, listed GPUs | runtime | **author** | as CUDA | as CUDA |
| HIP + SPIR-V | driver, forward | runtime | **author** | as CUDA | as CUDA |
| OpenCL | driver | runtime | queried or author | as CUDA | as CUDA |
| MPI | ABI since 5.0 | launch | author, algebraic in P | author | **named**, mapped by the library |
| Halide | compiler | compiler | **author**, apart from the algorithm | author, checked | implied by the schedule |
| **`csp 2` today** | number | number | number | number | number |
| **Target** | binder | binder | **binder** | checked by certificate, chosen by binder | named; topology by binder |

No earlier system fills the granularity column automatically and still states communication. That combination is the new
work here.

**The MasPar precedent.** In the abstract of his 1990 MP-1 paper, Nickolls says the scalability of such machines protects
the customer's software investment while successive products get faster, along two axes: faster processors and more of
them [29]. That is the forward-compatibility principle, stated 17 years before CUDA. Secondary sources describe the MP-2
as binary compatible with the MP-1 [30].

## 5. The invariant that replaces block independence

CUDA's rule is sufficient for scaling and stronger than necessary. For a system of uniform recurrences [31] with
dependence vectors D (consumer minus producer):

1. **Causality.** There is a schedule vector τ with τ·d ≥ 1 for every d in D.
2. **Atomic tiles.** The tiling's hyperplane normals H satisfy H·d ≥ 0 for every d in D. This is the condition of Irigoin
   and Triolet [32].

If both hold, with H square and nonsingular, tiles can run one at a time or many at once, and no two tiles wait on each
other. **Neither condition
mentions M, N, K, the tile size, the mesh or the slots.** So it is checked once, by the author's compiler, and holds for
every machine, including ones not yet designed.

| | CUDA block independence | Domain Flow certificate |
|---|---|---|
| Rule | no dependences between blocks | the dependences between tiles form no cycle |
| Checked by | nobody; it is the author's promise | the compiler |
| Allows neighbour flow | no | yes |
| Order freedom | any | any order that respects the tile graph |

`dfactl` already checks condition 1 by enumerating the edges at one size, and rejects τ = (1,1,0) for matmul. The step
needed is to check the vectors instead of the edges, and to add condition 2.

**The limits of this argument:**
- **It is a liveness result only with enough storage.** Acyclic tiles still deadlock if a schedule needs more slots than
  a node has. The certificate must come with a slot bound (§6.2).
- **It covers uniform dependences only.** An affine dependence, such as a reduction result broadcast to every row, must
  be uniformized first or lowered to a collective (see [uniformization](scaling/uniformization.md) and
  [halo vs collective](scaling/halo-vs-collective.md)).
- **It therefore does not cover full LU yet.** `lu.sure` has affine dependences, and `lu_propagate.sure` makes only one
  elimination step uniform. Its header gives the reason: `.sure` has no *internal confluence*, so a later step cannot
  seed a propagation from a computed value. Either the language gains one, or the certificate is extended to affine
  dependences by checking τ and H over the vertices and rays of each dependence's domain. For LU's trailing update the
  dependence is (i−k, j−k, 1) with k < i and k < j, which is nonnegative everywhere, so rectangular cuts pass that test.
- **It does not cover data-dependent control.** A pivot must travel as a streamed value, as in Model A's LU
  schedule.

**Prior art for the binding step.** Partitioning recurrences onto arrays of fixed size goes back to Moldovan and Fortes
[33] and Darte [34], and Zimmermann unified the two standard schemes, LSGP and LPGS [35]. Teich, Tanase and Hannig do it
symbolically: tile and schedule are parametric at compile time, and once the array size is known a few comparisons select
the schedule, with no recompilation [36][37]. Their results are for uniform dependences on tightly coupled processor
arrays. They do not cover our slot credits or DRAM.

## 6. Target design

### 6.1 Three layers, one of which ships

```text
 .sure  (domain_flow)      the recurrence system and its confluences. No sizes.
    │   certify            tau.d >= 1, H.d >= 0 ; refuses, naming the dependence
    ▼
 .dfp   ◄── THIS SHIPS     system + certificate + schedule families + profile.
    │                      Every machine or problem quantity is a NAME.
    │   bind(program, problem, deck)          at install, at load, or ahead of time
    ▼
 .csp   (csp 2)            one problem, one deck. A cache entry, never the source.
    │
    ▼
 L-B (values) · L-T1 · L-T2 · L-CA (clocks)
```

In CUDA's terms, `.dfp` is the PTX and `csp 2` is the cubin.

### 6.2 What a portable program contains

The syntax is a sketch. The recurrence part follows today's `.sure` grammar, and the schedule part follows D1.

```text
program matmul(M, N, K) {                                   // extents are parameters
  system ((i,j,k) | 0 <= i < M, 0 <= j < N, 0 <= k < K) {
    a(i,j,k) = a(i,j-1,k);
    b(i,j,k) = b(i-1,j,k);
    c(i,j,k) = c(i,j,k-1) + a(i,j-1,k) * b(i-1,j,k);
  }
  input  A[M][K] int8  ((i,j,k) | j = -1)  : a = A[i][k];
  input  B[K][N] int8  ((i,j,k) | i = -1)  : b = B[k][j];
  output C[M][N] int32 ((i,j,k) | k = K-1) : C[i][j] = c;

  certificate { tau = [1,1,1];  cuts = i, j, k; }           // re-checked by the binder, not trusted
  numerics    { reduce c along k : ordered; }               // §6.5
}

schedule streamed_c for matmul on grid G(2D) with tile (Tm, Tn, Tk) {
  dist    C = blocked(G);
  stream  a over G.row, b over G.col;
  bound   l3 = 2*a_tiles + 2*b_tiles + 4;                   // slots per node, checked against the deck
}

schedule outer_blocked for matmul on grid G(2D) with tile (Tm, Tn, Tk), panel (Mc, Nc, Kc) {
  repeat  streamed_c over blocks of (Mc, Nc, Kc);           // partial C returns to DRAM
  bound   l3 = constant in M, N, K;                         // so every problem size binds somewhere
}

requires profile kpu.base.1 { op gemm<int8, int8, int32>; }
```

**WRONG vs CORRECT:**

```text
WRONG    block 16;                          // the author's machine
CORRECT  with tile (Tm, Tn, Tk)             // named here, chosen at binding

WRONG    prefer Tm = 32;   as a requirement // refuses the 4x4 in §2.2
CORRECT  hint Tm = 32;                      // ignored when infeasible or slower, and reported

WRONG    trust the certificate in the file  // a corrupt or hostile file deadlocks the fabric
CORRECT  re-check it: a rank test on the cuts, then a few dot products per dependence
```

**At least one family must have a slot bound that is constant in the problem size.** Otherwise §2.4's failure returns at
some larger N. This is a requirement on the operator library, and the generator does not meet it today.

### 6.3 The binder

ADR 0002 §3.1 declares `lower_to_csp(const DomainFlowProgram&, const LoweringOptions&)`, with tiling carried in the
options. A portable program needs the problem and the deck as inputs. Proposed:

```cpp
struct BindError { std::string constraint, operand; std::int64_t needed, available; };

struct BoundProgram {
    CspProgram    csp;
    BindingReport report;     // family, tile, slots, hops, uses per tile, predicted clocks, rejected candidates
};

// Pure: same inputs, same bytes. That is what makes the result cacheable.
std::variant<BoundProgram, BindError>
bind(const PortableProgram&, const Problem&, const DeploymentSpec&, const BindOptions& = {});
```

**Steps:** (1) re-check the certificate; (2) match the profile; (3) enumerate families and tiles; (4) drop the
infeasible, keeping the reason; (5) rank; (6) allocate slots and emit; (7) run D0–D4 on the result; (8) confirm it at
L-CA.

**When a check in step 7 or 8 fails,** the binder rejects that candidate, records why, and returns to step 6 with the
next in rank. If none is left it returns a `BindError` with the last constraint that failed.

**One exception to step 8:** an operator that L-CA cannot run at all, as with LU today. The binding is returned, and the
report marks it *unconfirmed* and names the operator. It is for simulation and development only. It must not be shipped
or enter the cache of shipped bindings.

**Step 8 is temporary.** It is there because D0–D4 miss the overflow in kpu-sim #1018 (§2.4). It can go once a static
check refuses every program that L-CA would fault on, whether that check is a stricter `receiver_refusal` or a FIFO
guarantee in the profile (§6.4).

**Cache key:** the program's digest, the problem, the deployment digest (kpu-sim already computes one), the effective
`BindOptions` with defaults filled in, and the binder's version. Every input to `bind` must be in the key. Leaving out the
version is the classic JIT-cache bug.

**When to bind.** Q5 recommends ahead of time and at launch from one compiler. For Branes products, install time should be
the default: a drone should not pay a search at launch. Binding at launch remains for sizes known only then. While step 8
is needed, bind ahead of time and ship the cached `csp 2` for known decks, because a cycle-accurate run is too heavy for
an installer.

A complete, small instance follows. It holds the portable part and the machine part apart, and the certificate is a
compile-time constant, tested against four systems that it must refuse. It was compiled with
`g++ -std=c++20 -Wall -Wextra` and run.

```cpp
// One portable matmul, bound to whatever deck it is given. C++20, no dependencies.
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <vector>

using Vec = std::array<int, 3>;                       // (i, j, k)
constexpr int dot(Vec a, Vec b) { return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]; }

// ---- the portable part: no extent, no tile, no machine ---------------------------------
struct Recurrence {
    std::span<const Vec> deps;                        // consumer minus producer, constant vectors
    Vec tau;                                          // a schedule witness
    std::span<const Vec> cuts;                        // normals of the tiling hyperplanes
};
constexpr std::array matmul_deps{Vec{0,1,0}, Vec{1,0,0}, Vec{0,0,1}};    // a, b, c
constexpr std::array matmul_cuts{Vec{1,0,0}, Vec{0,1,0}, Vec{0,0,1}};
constexpr Recurrence matmul{matmul_deps, {1,1,1}, matmul_cuts};

constexpr int det(Vec a, Vec b, Vec c) {
    return a[0]*(b[1]*c[2] - b[2]*c[1]) - a[1]*(b[0]*c[2] - b[2]*c[0]) + a[2]*(b[0]*c[1] - b[1]*c[0]);
}

// The certificate. It never mentions M, N, K or T, so it holds for every size and every deck.
constexpr bool certified(const Recurrence& r) {
    if (r.cuts.size() != 3 || det(r.cuts[0], r.cuts[1], r.cuts[2]) == 0) return false;   // H square, nonsingular
    const auto causal = [&](Vec d) { return dot(r.tau, d) >= 1; };
    const auto atomic = [&](Vec d) { return std::ranges::all_of(r.cuts, [&](Vec h) { return dot(h, d) >= 0; }); };
    return std::ranges::all_of(r.deps, [&](Vec d) { return causal(d) && atomic(d); });
}
static_assert(certified(matmul));

// What it must refuse.
constexpr std::array singular_cuts{Vec{1,0,0}, Vec{0,1,0}, Vec{1,1,0}};     // k is never cut
constexpr std::array<Vec, 1> skewed_deps{Vec{1,-1,0}};                        // crosses the j cut backwards
static_assert(!certified({matmul_deps, {1,1,1}, {}}));                      // no cuts at all
static_assert(!certified({matmul_deps, {1,1,1}, singular_cuts}));
static_assert(!certified({matmul_deps, {1,1,0}, matmul_cuts}));             // tau does not order c
static_assert(!certified({skewed_deps, {2,1,1}, matmul_cuts}));             // causal, but tiles would wait on each other

// ---- the machine and the problem: known only at bind time ------------------------------
struct Deck    { std::string_view name; int P, Q, l3_slots, l2_slots; };
struct Problem { int M, N, K; };
struct Binding { int T, a, b, l3_need; };             // a x b C tiles per node

// Edge-streamed, C stationary. L2 holds a + b operand tiles and a*b accumulators. When they do
// not fit, C is done in sub-blocks, and each node keeps its whole A and B panels in L3.
std::optional<Binding> bind(Problem p, Deck d, int T) {
    const auto tiles = [T](int n) { return (n + T - 1) / T; };
    if (d.l2_slots < 3) return std::nullopt;          // one C tile needs an A, a B and an accumulator
    const int m = tiles(p.M), n = tiles(p.N), k = tiles(p.K);
    if (m % d.P || n % d.Q) return std::nullopt;      // C must divide over the mesh
    const int a = m / d.P, b = n / d.Q, transit = d.P > 1 ? 2 : 0;
    const bool whole = a + b + a*b <= d.l2_slots;
    const int need = (whole ? 2*a + 2*b : (a + b) * k) + 2 + transit;
    if (need > d.l3_slots) return std::nullopt;
    return Binding{T, a, b, need};
}

int main() {
    constexpr Problem p{64, 64, 64};
    constexpr std::array decks{Deck{"1x1", 1,1,16,8}, Deck{"1x1_s1", 1,1,128,16},
                               Deck{"2x2", 2,2,16,8}, Deck{"4x4", 4,4,16,8}};
    for (const auto& d : decks)
        for (int T : {8, 16, 32, 64})
            if (const auto x = bind(p, d, T))
                std::cout << d.name << "  T=" << x->T << "  C tiles/node " << x->a << 'x' << x->b
                          << "  L3 slots " << x->l3_need << '/' << d.l3_slots << '\n';
}
```

Its output:

```text
1x1  T=32  C tiles/node 2x2  L3 slots 10/16
1x1  T=64  C tiles/node 1x1  L3 slots 6/16
1x1_s1  T=16  C tiles/node 4x4  L3 slots 34/128
1x1_s1  T=32  C tiles/node 2x2  L3 slots 10/128
1x1_s1  T=64  C tiles/node 1x1  L3 slots 6/128
2x2  T=16  C tiles/node 2x2  L3 slots 12/16
2x2  T=32  C tiles/node 1x1  L3 slots 8/16
4x4  T=8  C tiles/node 2x2  L3 slots 12/16
4x4  T=16  C tiles/node 1x1  L3 slots 8/16
```

Nine combinations are accepted and seven refused. **All 16 decisions match `kpu-csp-gen`'s** for the same decks and tiles.
That validates the feasibility rule for this one schedule family at 64³. It says nothing about ranking.

### 6.4 The machine side of the contract

Portability is a promise by both sides. A KPU profile, `kpu.base.N`, should guarantee:

| Guarantee | Why |
|---|---|
| Minimum L3 and L2 slots per node, and slot bytes | The liveness bound needs a floor. The streamed matmul above needs 8 L3 slots a node on a mesh with one C tile per node |
| Minimum depth for every FIFO a program can fill | §2.4's overflow: a limit no rule names |
| A base operator set, with number formats | So a program knows what exists |
| One-hop neighbour links on a 2D grid, any P x Q ≥ 1 x 1 | The certificate's flows need them |

The numbers are an architecture decision. They constrain Peyto, Pehoe and Baikal alike, so they should be set
deliberately and not inherited from the current decks.

**Extensions.** An operator beyond the base must ship with a lowering to base operators:

```text
op gemm_mx8  extends kpu.base.1  fallback { convert; gemm<int8,int8,int32>; scale; }
```

A program that uses an extension without a fallback is marked machine-specific by the tools. That is NVIDIA's "a" suffix,
made visible at build time. The fallback must also state whether its result is bit-identical.

### 6.5 Numerics

Changing the tile can change floating-point results, because it can change the order of a reduction. kpu-sim has already
met this: accumulating onto a running result and merging separate partials round differently in fp32.

| Clause | The binder may | Result across machines |
|---|---|---|
| `exact` | reorder freely | bit-identical: integers without overflow, or an exact accumulator such as a quire |
| `ordered` | choose any tile that keeps the k order; no partial merges | bit-identical, if the PEs' arithmetic is the same |
| `reassociable(tol)` | reorder and merge partials | within `tol` of L-B |

`ordered` should be the default for floating point. It is a guarantee CUDA does not offer, and it comes from the
recurrence, which fixes the order of accumulation.

### 6.6 Versioning

| Case | Behaviour |
|---|---|
| Old `.dfp`, new KPU | binds, provided new profiles are supersets. A profile never loses a guarantee |
| New `.dfp`, old KPU, base profile only | binds |
| New `.dfp`, old KPU, extension with a fallback | binds through the fallback, and the report says so |
| New `.dfp`, old KPU, extension without one | refused, naming the operator |
| Old `csp 2`, new KPU | not supported. Re-bind |

### 6.7 What changes in the existing plans

| Existing position | Change | Evidence | Status |
|---|---|---|---|
| Q4: the binder checks first; a search comes later | It chooses the tile from the start. An author's tile is a hint | §2.2: every fixed tile fails somewhere | **Decided** 2026-12-26 |
| `.dfp` takes `block 16;`, by default the target's array edge | No literal. The default is the binder's choice, not the edge | §2.2: an edge of 64 is infeasible on the 2x2 and 4x4 at 64³ | Follows from the first |
| `.dfp` starts from a block loop nest | Start from the `.sure` system, and keep the nest as a schedule family | §5: the certificate needs the dependences, which a loop nest does not state | Proposed. E1 tests it |

The first two need matching edits in kpu-sim's `parametric-domain-flow-program.md` and `block-algebra-programs.md`.

## 7. Experiment plan for kpu-sim

Each step has a pass criterion and a result that would change the design. The portability score is the harmonic mean of
efficiency over a deck set, and 0 if any deck fails [27].

| Milestone | Steps | What it produces |
|---|---|---|
| **v0.11.0** | E0 baseline, E1 derivations, E2 ranking, E3 certificate | Experience, and a field list for the `.dfp` IR. **No `.dfp` parser or compiler** |
| **v0.12.0** | E4 compiler, E5 compatibility, E6 pivoting, E7 extensions | One shipped artifact, bound on every deck |

**The deck sets.** *Known:* the four in §2. *Held out:* never used for tuning, so they stand in for future machines.
Include the non-square 2x4 deck in `docs/analysis/domain-flow-program-models/bind/`, a 1x4, an 8x8, a slot-starved 2x2,
and one with half the DRAM bandwidth. The 2x4 already runs a 128³ matmul at T = 32 in 2876 clocks.

### 7.1 v0.11.0: derive by hand, measure, and learn what to represent

**E0. Baseline** — done; §2 and Appendix A. *Remaining:* check the sweep in as `tools/analysis/portability_sweep.py`.

**E1. Four DFP-to-CSP derivations**

Each study starts from a recurrence system and ends at a `csp 2` program that runs. A person makes the choices, and a
short script emits the text, as `bind_matmul.py` does today. The scripts are throwaway. The records are the product.

| Study | Program | What it should teach |
|---|---|---|
| D-a | matmul, C stationary, edge-streamed | Whether a derivation can reproduce the generator's program. This is the control |
| D-b | matmul, A stationary, partial C moving | Whether a second projection of the *same* recurrences needs anything new. Partial results move, so numerics matter (§6.5) |
| D-c | matmul with an outer blocking | Whether one family can have a slot bound that is constant in M, N and K (§2.4) |
| D-d | LU without pivoting, from `lu.sure` and `lu_propagate.sure` | Whether the approach survives a shrinking domain, several kinds of block operation, and affine dependences that must be propagated first |

- **Do:** derive each for the 1x1, 2x2 and 4x4 decks, at two problem sizes where they bind.
- **Record, for every number in the emitted program,** where it came from: the *problem*, the *deck*, a *choice*, or
  *computed* from those. Record every constraint that rejected a choice.
- **Pass:** every derived program passes the checker and gives L-B's reference values. D-a's L-CA clocks are within 5% of
  the generator's. Every number has one origin.
- **Would change the design:** a number that has no origin in those four classes. The program model is then missing
  something. If the hand derivation of D-d needs facts that the `.sure` text does not hold, starting `.dfp` from `.sure`
  is wrong, and the third row of §6.7 is withdrawn.
- **Output:** the union of the *choice* rows is the schedule family's parameter list, and the *computed* rows are the
  binder's work. Together they are the specification for E4.

D-d starts from a known gap: `.sure` cannot state multi-step LU as a uniform system (§5). The study should report which
way out is cheaper, internal confluences or an affine certificate.

D-d runs at L-B and L-T1, because LU's hardware support at L-CA is v0.12.0 work.
[kpu-sim #826](https://github.com/stillwater-sc/kpu-sim/issues/826), a native LU generator, is also in v0.11.0, so the two
should share their block operations and not be built twice.

**E2. Ranking**
- **Do:** sweep all feasible bindings at L-CA for about five matmul shapes, square and rectangular. Compare the picks of
  L-T1, L-T2 and a closed-form model that counts fills, streams, drains and the L2's write rate against the deck.
- **Pass:** a model cheap enough for install time scores ≥ 0.90 on the held-out decks, with no deck below 0.75.
- **Would change the design:** if none passes, ship per-deck tuning tables from L-CA, and treat a new deck as needing a
  tuning run. That weakens forward compatibility to "correct at once, fast after tuning", and we should say so.
- It uses the existing generator, so it does not wait for E1.

**E3. Certificate** (in domain_flow)
- **Build:** a symbolic check over dependence vectors in `include/dfa/sim/legality.hpp`, next to today's enumerated one.
- **Pass:** both agree on every uniform system in `docs/SURE/`. Seeded faults are caught: τ = (1,1,0) for matmul, and a
  rectangular cut of a system with the dependence (1,−1).
- **Stretch:** the affine form of the check, on `lu.sure` and `cholesky.sure`.
- **Would change the design:** a large share of the catalog that is not uniform and cannot be uniformized.

**Gate to v0.12.0.** Start the compiler when E1's origin tables are complete, E2 has a ranking model or a recorded
failure, and #1018 has an answer.

### 7.2 v0.12.0: the `.dfp` compiler

**E4. One artifact, many decks**
- **Build:** `include/sw/kpu/program/dfp/` (IR, certificate check, feasibility, choice) and `tools/dfp-bind/`. The matmul
  back end is the existing `generate_distributed_gemm`, as decision A4 has it.
- **Input:** one `matmul.dfp`, with no number in it that depends on a machine or a problem.
- **Pass:** the same file, by SHA-256, binds at 64³, 128³, 256³ and 512³ on every known deck. All results match L-B's.
  The binder's choices are no slower than E1's hand derivations.
- **Would change the design:** a deck that needs an edit to the file.

**E5. Compatibility matrix**
- **Do:** bind on the held-out decks, and on decks varied one resource at a time: mesh, slots, slot size, array, banks,
  bandwidth. At exactly the stated slot bound L-B must complete, and one slot below it the binder must refuse.
- **Pass:** no binding that the binder accepts fails at any level. More resources never make the chosen binding slower by
  more than 5%.
- **Would change the design:** an accepted binding that fails, as in §2.4, means that the profile is missing a guarantee.
  A deadlock at or above the bound means that the liveness argument in §5 is wrong.

**E6. Beyond uniform: LU with partial pivoting**
- **Do:** express it with the pivot as a streamed value, and bind it on 1x1, 2x2, 2x4 and 4x4. The hand bindings in
  `06-binding-lu.md` are the reference.
- **Pass:** L-B gives P·A = L·U on every deck from one file, and L-CA agrees once LU runs there.
- **Would change the design:** a pivot that forces a machine quantity into the program.

**E7. Extensions and numerics**
- **Do:** add one extension operator with a fallback, and bind it on a deck without the operator. Run fp32 matmul under
  `ordered` across all decks.
- **Pass:** the fallback binds and is reported. `ordered` results are bit-identical across decks. Today's levels limit
  where fp32 can run at L-CA, so check at L-B first.

**Decision gate.** After E4 and E5, decide whether `.dfp` is the shipping format. Before then, publish no format promise.
AMD's history in §4.5 is the cost of publishing one and withdrawing it.

## 8. Open questions

1. **Where does the binder live?** ADR 0002 puts lowering on the compiler side, in domain_flow. The deck schema and
   generator are in kpu-sim. Recommendation: prototype in kpu-sim, and move it once the interface in §6.3 is stable.
2. **What are the `kpu.base.1` minimums?** E1 (study D-c) and E5 supply data. The choice is architectural.
3. **Is the certificate enough for composed graphs?** An edge between operators with different tilings needs a reshuffle
   (see [composition](scaling/composition.md)). This document covers one operator.
4. **Does energy rank tiles as clocks do?** Everything here ranks on clocks. For the product, energy may matter more.
5. **What does tag matching capacity add?** §5 counts slots. If matching storage per PE is finite, it needs its own bound.

## 9. References

**How these were checked, 2026-12-26.** *Read*: the page or document was opened and supports the claim made here.
*Record*: bibliographic details were confirmed from an index, abstract or publisher record, and the full text was not
read. Long specifications were read in part.

| # | Reference | Check |
|---|---|---|
| 1 | I. Buck, T. Foley, D. Horn, J. Sugerman, K. Fatahalian, M. Houston, P. Hanrahan. "Brook for GPUs: Stream Computing on Graphics Hardware." *ACM Trans. Graphics* 23(3):777–786, 2004. [doi:10.1145/1015706.1015800](https://doi.org/10.1145/1015706.1015800), [PDF](https://graphics.stanford.edu/papers/brookgpu/brookgpu.pdf) | Read |
| 2 | Stanford Graphics Lab. [Brook language](https://graphics.stanford.edu/projects/brookgpu/lang.html) | Read |
| 3 | Wikipedia. [Close to Metal](https://en.wikipedia.org/wiki/Close_to_Metal). *Secondary source* | Read |
| 4 | M. Peercy, M. Segal, D. Gerstmann. "A Performance-Oriented Data Parallel Virtual Machine for GPUs." *SIGGRAPH 2006 Sketches*, p. 184. [Abstract](https://history.siggraph.org/?p=142630) | Record |
| 5 | M. Doggett, J. Hensley. [Hardware and Compute Abstraction Layers for Accelerated Computing](https://archive.ll.mit.edu/HPEC/agendas/proc07/Day3/10_Hensley_Precis.pdf). HPEC, 20 Sept. 2007 | Record |
| 6 | AMD. [Stream Computing User Guide](https://www.ele.uri.edu/courses/ele408/StreamGPU.pdf), rev. 1.3.0, Dec. 2008 | Read in part |
| 7 | J. Nickolls, I. Buck, M. Garland, K. Skadron. "Scalable Parallel Programming with CUDA." *ACM Queue* 6(2), 2008. [doi:10.1145/1365490.1365500](https://doi.org/10.1145/1365490.1365500), [text](https://queue.acm.org/detail.cfm?id=1365500) | Read |
| 8 | J. Nickolls, H. Moreton, L. Nyland, I. Buck, R. Johnson, R. Glanville, J. Kolhe. "Virtual Architecture and Instruction Set for Parallel Thread Computing." [US 8,321,849 B2](https://patents.google.com/patent/US8321849), filed 26 Jan. 2007 | Read in part |
| 9 | NVIDIA. [Parallel Thread Execution ISA](https://docs.nvidia.com/cuda/parallel-thread-execution), goals in §1.2 | Read in part |
| 10 | J. Bentz, T. Scudiero. [NVIDIA Blackwell and CUDA 12.9 Introduce Family-Specific Architecture Features](https://developer.nvidia.com/blog/nvidia-blackwell-and-nvidia-cuda-12-9-introduce-family-specific-architecture-features/). 1 May 2025 | Read |
| 11 | B. Sander, T. Tye. "HSAIL – Virtual Parallel ISA." In *Heterogeneous System Architecture*. [Abstract](https://www.oreilly.com/library/view/heterogeneous-system-architecture/9780128008010/B978012800386200002X.xhtml) | Record |
| 12 | User "gstoner", writing for the ROCm team. [ROCm issue #132](https://github.com/ROCm/ROCm/issues/132), 4 July 2017 | Read |
| 13 | AMD. [HIP C++ language extensions](https://rocm.docs.amd.com/projects/HIP/en/docs-6.2.4/reference/kernel_language.html), `warpSize`, v6.2.4 | Record |
| 14 | H. Yang et al. [SPIR-V on ROCm: A Portable IR for AMD GPUs](https://rocm.blogs.amd.com/software-tools-optimization/spir-v-rocm/README.html). 20 July 2026. *Vendor measurements* | Read |
| 15 | AMD. [Code portability and compression](https://rocm.docs.amd.com/projects/llvm-project/en/docs-7.2.3/conceptual/code-portability.html), v7.2.3; LLVM, [User Guide for AMDGPU](https://llvm.org/docs/AMDGPUUsage.html) | Read in part |
| 16 | AMD. [ROCm support for SPIR-V](https://rocm.docs.amd.com/projects/llvm-project/en/docs-7.0.0/conceptual/spirv.html), v7.0.0 | Read |
| 17 | Khronos. [OpenCL SPIR-V Environment Specification](https://registry.khronos.org/OpenCL/specs/unified/html/OpenCL_Env.html), v3.1.3, §2.1 | Read in part |
| 18 | HPCwire. [Khronos Releases OpenCL 3.1](https://www.hpcwire.com/off-the-wire/khronos-releases-opencl-3-1-with-new-core-features-for-heterogeneous-compute-and-ai/), 5 May 2026 | Record; the page did not open on re-check |
| 19 | P. Du, R. Weber, P. Luszczek, S. Tomov, G. Peterson, J. Dongarra. "From CUDA to OpenCL: Towards a Performance-Portable Solution for Multi-Platform GPU Programming." *Parallel Computing* 38(8):391–407, 2012. [PDF](https://www.netlib.org/utk/people/JD/JackDongarra/PAPERS/parcocudaopencl.pdf) | Record |
| 20 | F. Petrovič, D. Střelák, J. Hozzová, J. Oľha, R. Trembecký, S. Benkner, J. Filipovič. "A Benchmark Set of Highly-Efficient CUDA and OpenCL Kernels and Its Dynamic Autotuning with Kernel Tuning Toolkit." *Future Generation Computer Systems* 108:161–177, 2020. [doi:10.1016/j.future.2020.02.069](https://doi.org/10.1016/j.future.2020.02.069), [arXiv:1910.08498](https://arxiv.org/abs/1910.08498) | Read |
| 21 | MPI Forum. *MPI 5.0*, [§9.1, Virtual Topologies](https://www.mpi-forum.org/docs/mpi-5.0/mpi50-report/node221.htm) | Read |
| 22 | Lawrence Livermore National Laboratory. [MPI tutorial: Virtual Topologies](https://hpc-tutorials.llnl.gov/mpi/virtual_topologies) | Record |
| 23 | R. van de Geijn, J. Watts. "SUMMA: Scalable Universal Matrix Multiplication Algorithm." *Concurrency: Practice and Experience* 9(4):255–274, 1997. [Tech. report](https://library.eecs.utk.edu/files/ut-cs-95-286.pdf) | Record |
| 24 | MPI Forum. [MPI: A Message-Passing Interface Standard, Version 5.0](https://www.mpi-forum.org/docs/mpi-5.0/mpi50-report/mpi50-report.htm), 5 June 2025 | Record |
| 25 | J. Hammond, L. Dalcin, E. Schnetter, et al. "MPI Application Binary Interface Standardization." *EuroMPI '23*. [doi:10.1145/3615318.3615319](https://doi.org/10.1145/3615318.3615319) | Record |
| 26 | K. Fatahalian et al. "Sequoia: Programming the Memory Hierarchy." *SC '06*. [doi:10.1145/1188455.1188543](https://doi.org/10.1145/1188455.1188543), [PDF](https://lph.ece.utexas.edu/merez/uploads/MattanErez/sc06_sequoia.pdf) | Record |
| 27 | S. J. Pennycook, J. D. Sewall, V. W. Lee. "A Metric for Performance Portability." *PMBS 2016*. [arXiv:1611.07409](https://arxiv.org/abs/1611.07409) | Record |
| 28 | J. Ragan-Kelley, A. Adams, S. Paris, M. Levoy, S. Amarasinghe, F. Durand. "Decoupling Algorithms from Schedules for Easy Optimization of Image Processing Pipelines." *ACM Trans. Graphics* 31(4):32, 2012. [PDF](https://people.csail.mit.edu/jrk/halide12/halide12.pdf) | Record |
| 29 | J. R. Nickolls. "The Design of the MasPar MP-1: A Cost Effective Massively Parallel Computer." *IEEE COMPCON Spring '90*, pp. 25–28. [doi:10.1109/CMPCON.1990.63649](https://doi.org/10.1109/CMPCON.1990.63649), [abstract](https://scilit.com/publications/b96b11242cbaff8bccca2c37a11e514f) | Abstract read |
| 30 | CPU Shack. [MasPar: Massively Parallel Computers](https://www.cpushack.com/2014/09/05/maspar-massively-parallel-computers-32-cores-on-a-chip/), 2014; [DEC MasPar](http://b67c.com/DECMASPAR.html). *Secondary sources* | Record |
| 31 | R. M. Karp, R. E. Miller, S. Winograd. "The Organization of Computations for Uniform Recurrence Equations." *J. ACM* 14(3):563–590, 1967. [doi:10.1145/321406.321418](https://doi.org/10.1145/321406.321418) | Record |
| 32 | F. Irigoin, R. Triolet. "Supernode Partitioning." *POPL '88*, pp. 319–329. [doi:10.1145/73560.73588](https://doi.org/10.1145/73560.73588). The condition as cited here: [netlib summary](https://netlib.org/utk/papers/tiling/node5.html) | Record |
| 33 | D. I. Moldovan, J. A. B. Fortes. "Partitioning and Mapping Algorithms into Fixed Size Systolic Arrays." *IEEE Trans. Computers* C-35(1):1–12, 1986. [doi:10.1109/TC.1986.1676652](https://doi.org/10.1109/TC.1986.1676652) | Record |
| 34 | A. Darte. "Regular Partitioning for Synthesizing Fixed-Size Systolic Arrays." *Integration* 12(3):293–304, 1991. [doi:10.1016/0167-9260(91)90026-H](https://doi.org/10.1016/0167-9260%2891%2990026-H) | Record |
| 35 | K.-H. Zimmermann. "A Unifying Lattice-Based Approach for the Partitioning of Systolic Arrays via LPGS and LSGP." *J. VLSI Signal Processing* 17:21–41, 1997. [doi:10.1023/A:1007944932429](https://doi.org/10.1023/A:1007944932429) | Abstract read |
| 36 | J. Teich, A.-P. Tanase, F. Hannig. "Symbolic Parallelization of Loop Programs for Massively Parallel Processor Arrays." *ASAP 2013*, pp. 1–9. [doi:10.1109/ASAP.2013.6567543](https://doi.org/10.1109/ASAP.2013.6567543) | Record |
| 37 | A.-P. Tanase, F. Hannig, J. Teich. *Symbolic Parallelization of Nested Loop Programs*, ch. 3. Springer, 2018. [doi:10.1007/978-3-319-73909-0_3](https://doi.org/10.1007/978-3-319-73909-0_3) | Abstract read |

**Domain Flow background:** E. T. L. Omtzigt, "Domain Flow and Streaming Architectures," *Application Specific Array
Processors*, 1990, and Ph.D. thesis, Yale University, 1993, both as cited on the
[Domain Flow site](https://stillwater-sc.github.io/domain-flow/ch2-moc/dfa/index.html); and
[US 8,688,956 B2](https://patents.google.com/patent/US8688956).

## Appendix A. Reproducing §2

Built with GCC 13.3 and CMake 4.5 (the project's `cmake_policy(CMP0194)` call fails on CMake 3.28), in Release, with tests,
Python bindings and the domain_flow integration off.

```bash
D=tests/program/deploy
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKPU_BUILD_TESTS=OFF -DKPU_BUILD_EXAMPLES=OFF \
      -DKPU_BUILD_PYTHON_BINDINGS=OFF -DKPU_BUILD_BENCHMARKS=OFF -DKPU_USE_DOMAIN_FLOW=OFF
ninja -C build run csp-gen

# §2.2 and §2.3: the sweep (add --size 128 for the second problem)
for deck in 1x1 1x1_s1 2x2 4x4; do for T in 8 16 32 64; do for buf in 1 2; do
  build/tools/csp-gen/kpu-csp-gen --algo matmul --size 64 --tile $T --dtype int8 --l2-buffers $buf \
      --target $D/kpu_dmm_$deck.json -o mm_${deck}_${T}_${buf}.csp &&
  build/tools/kpu-run/kpu-run --program mm_${deck}_${T}_${buf}.csp --deploy $D/kpu_dmm_$deck.json
done; done; done

# §2.1: run a program on a deck it was not bound for
build/tools/kpu-run/kpu-run --program mm_2x2_32_1.csp --deploy $D/kpu_dmm_4x4.json          # D0

# §2.4: the FIFO overflow (kpu-sim #1018), and the slot limit
build/tools/csp-gen/kpu-csp-gen --algo matmul --size 256 --tile 64 --dtype int8 --target $D/kpu_dmm_2x2.json -o o.csp
build/tools/kpu-run/kpu-run --program o.csp --deploy $D/kpu_dmm_2x2.json
build/tools/csp-gen/kpu-csp-gen --algo matmul --size 512 --tile 64 --tile-k 256 --dtype int8 \
      --target $D/kpu_dmm_1x1.json -o p.csp                                                 # 34 slots of 16
```

**Raw sweep, 64³** (clocks; L-T1 and L-T2 uncalibrated):

| Deck | T | L2 buffers | L-CA | L-T1 | L-T2 |
|---|---|---|---|---|---|
| 1x1 | 32 | 1 | 1927 | 604 | 4191 |
| 1x1 | 32 | 2 | 1836 | 768 | 4845 |
| 1x1 | 64 | 1 or 2 | 2388 | 1294 | 3942 |
| 1x1_s1 | 16 | 1 | 6924 | 593 | 6428 |
| 1x1_s1 | 16 | 2 | 6636 | 601 | 6052 |
| 1x1_s1 | 32 | 1 | 1654 | 598 | 2664 |
| 1x1_s1 | 32 | 2 | 1524 | 598 | 2753 |
| 1x1_s1 | 64 | 1 or 2 | not run | 1294 | 2785 |
| 2x2 | 16 | 1 | 2080 | 306 | 2871 |
| 2x2 | 32 | 1 | 1048 | 522 | 1819 |
| 2x2 | 32 | 2 | 984 | 498 | 1657 |
| 4x4 | 8 | 1 | 3027 | 176 | 2583 |
| 4x4 | 16 | 1 | 801 | 253 | 1569 |
| 4x4 | 16 | 2 | 661 | 235 | 961 |

**Raw sweep, 128³:**

| Deck | T | L2 buffers | L-CA | L-T1 | L-T2 |
|---|---|---|---|---|---|
| 1x1_s1 | 32 | 1 | 11274 | 1892 | 12900 |
| 1x1_s1 | 32 | 2 | 10754 | 1670 | 12193 |
| 1x1_s1 | 64 | 1 | not run | 2160 | 8174 |
| 1x1_s1 | 64 | 2 | not run | 2144 | 8064 |
| 2x2 | 32 | 1 | 4383 | 1018 | 7043 |
| 2x2 | 64 | 1 | 3483 | 1774 | 5357 |
| 2x2 | 64 | 2 | 3479 | 1742 | 5035 |
| 4x4 | 16 | 1 | 5346 | 491 | 5359 |
| 4x4 | 32 | 1 | 2858 | 794 | 3987 |
| 4x4 | 32 | 2 | 2687 | 722 | 2467 |
