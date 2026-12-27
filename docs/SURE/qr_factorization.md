# QR factorization

`qr` factors a full-column-rank `A` (`M ≥ N`) as **`A = Q·R`**, with `Q` orthonormal and
`R` upper-triangular. The catalog has three executable forms. For the derivations, the
reduced dependency graphs, and the comparison between the three, see
[**QR Decomposition**](qr.md) under *Theory*.

## Modified Gram-Schmidt

Column `j` is orthogonalized against `q_0 .. q_{j-1}` and then normalized. `Q` is explicit.

```text
system ((i,j,k) | 0 <= i < M, 0 <= j < N, 0 <= k < N, k <= j) {
    v(i,j,k)     = v(i,j,k-1) - srp(M-1,j,k-1) * qhat(i,k-1,k-1);   // orthogonalize
    srp(i,j,k)   = srp(i-1,j,k) + qhat(i,k,k) * v(i,j,k);           // r_kj reduction
    snorm(i,j,k) = snorm(i-1,j,k) + v(i,j,k) * v(i,j,k);            // ||v_j||^2 reduction
    qhat(i,j,k)  = v(i,j,k) / sqrt(snorm(M-1,j,k));                 // normalize
}
```

Executable spec: `docs/SURE/qr.sure`. **Schedule:** free only; no linear τ exists.

<div class="schedule-anim" data-src="schedules/qr-free.json" data-height="440" data-fps="4"></div>

## Householder reflections

Reflector `k` zeros column `k` below the diagonal. `R` leaves on the `i = k` face and the
reflectors `V` on the `j = k` face, so `Q` stays in factored form.

```text
nrm(i,j,k | j = k) = nrm(i-1,j,k) + a(i,j,k-1)^2;                   // ||x||^2
v(i,k,k)           = a(i,k,k-1), plus sign(x_k) ||x|| at i = k;     // reflector, sign(0) = +1
s(i,j,k)           = s(i-1,j,k) + v(i,k,k) * a(i,j,k-1);            // v^T a_j
a(i,j,k)           = a(i,j,k-1) - beta(k) * v(i,k,k) * s(M-1,j,k);  // apply it
```

Executable spec: `docs/SURE/qr_householder.sure`. **Schedule:** free only.

<div class="schedule-anim" data-src="schedules/qr_householder-free.json" data-height="440" data-fps="4"></div>

## Givens rotations

Each row of `A` is merged into `R` by a sweep of plane rotations. There is no reduction,
so this is the form that tiles (see [Uniformization](../scaling/uniformization.md)).

```text
system ((i,p,q) | 0 <= i < M, 0 <= p < N, 0 <= q < N, p <= q) {
    r(i,p,q) = c * r(i-1,p,q) + s * a(i,p-1,q);     // c, s from r(i-1,p,p), a(i,p-1,p)
    a(i,p,q) = c * a(i,p-1,q) - s * r(i-1,p,q);
}
```

Executable spec: `docs/SURE/qr_givens.sure`. **Schedule:** the linear **τ = [1,1,1]** is
legal, as is the free schedule.

<div class="schedule-anim" data-src="schedules/qr_givens-free.json" data-height="440" data-fps="4"></div>
