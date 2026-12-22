# Netlib BLAS, CBLAS and LAPACK

Third-party numerical code used to implement vecLib's `libBLAS` and `libLAPACK`.

| Directory | Origin | License |
| --- | --- | --- |
| `blas/`, `lapack/`, `include/f2c.h`, `include/clapack.h` | CLAPACK 3.2.1, <https://www.netlib.org/clapack/clapack.tgz> (SHA-256 `6dc4c382164beec8aaed8fd2acc36ad24232c406eda6db462bd4c41d5e455fac`) | Modified BSD, [`LICENSE.clapack`](LICENSE.clapack) |
| `cblas/`, `include/cblas.h` | Reference-LAPACK `CBLAS/`, <https://github.com/Reference-LAPACK/lapack> commit `5337c64e638212e4277ce2a7be83104e82d22e9c` | Modified BSD, [`LICENSE.cblas`](LICENSE.cblas) |
| `f2c_runtime.c`, `cblas_runtime.c`, `include/blaswrap.h` | Written for this project | GPLv3 |

Local changes to the imported files:

- `f2c.h`: `integer` and `logical` are 32-bit, matching vecLib's LP64 `__CLPK_integer`.
- `cblas_f77.h`, `cblas.h`: no hidden string-length arguments, template values filled in,
  replaceable error-callback API removed, vecLib's `catlas_*`, `appleblas_*` and
  `SetBLASParamErrorProc` declarations added.
- Routines needing the separate XBLAS library (`*rfsx`, `*svxx`, `*_extended`) and wrappers vecLib does not
  export are left out.

These are the portable reference algorithms: results are correct, but `gemm` is not
tuned like a vendor BLAS.
