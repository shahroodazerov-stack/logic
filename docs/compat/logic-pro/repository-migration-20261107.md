# P002 lock repository migration (2026-11-07)

The P004 qualification tree lives in `shahroodazerov-stack/logic`. The workflow
checks out that repository, so `actions/checkout` configures
`origin = https://github.com/shahroodazerov-stack/logic` (no `.git` suffix; Git
comparison strips the optional suffix). The old lock named the canonical
predecessor `boop-bip80/LINUX-LOGIC-PRO`, so every hosted build failed closed at
`root origin differs from lock` before compiling.

## What changed

- `docs/compat/logic-pro/submodules.lock.json`
  - `root_origin` now names the repository under test in the exact form
    Actions checks out: `https://github.com/shahroodazerov-stack/logic`
  - `upstream_root_origin` preserves the canonical predecessor:
    `https://github.com/boop-bip80/LINUX-LOGIC-PRO.git`
- `tools/compat/logic-pro/make_submodule_lock.py` derives the current root
  origin from the checkout instead of hard-coding the predecessor.
- `tools/compat/logic-pro/check_submodules.py` still requires an exact root
  origin match and now also rejects an unsafe `upstream_root_origin` value.

## Citation-anchor publication

The P001 classification manifest cites canonical commit
`b25035fce2cd1c038c567d34ea0797371947d95d`, and the P002 re-audit cites
`c7ef7fe4dc7801fd083b12a22bdbe43d13a8ab0a`. Neither was reachable from the
mission branch, so the hosted build could not resolve the citation anchors and
reported `0 citations verified`. The original commits are now published as the
annotated tag `provenance/p002-current-source-anchor` at `c7ef7fe4`; `b25035f`
is its ancestor. The citations, blobs, and excerpts were not rewritten.

## What did not change

- 149 direct and 160 recursive exact gitlink pins.
- 44 LFS objects and every resolved submodule URL. All 149 root `.gitmodules`
  URLs are absolute HTTPS URLs, so the root origin does not affect resolution.
- The root `.gitmodules` blob pin.
- The P001/P002/P003 historical acceptance records. They remain canonical
  source evidence and are not reused as acceptances for this tree.

## Why this is not a count or pin relaxation

The lock still fails closed if the checkout origin is any third repository, and
the generator reproduces the committed lock from the reviewed current-source
graph. The dependency content was not changed to make a build green; only the
repository identity was migrated, with the canonical origin retained.

This tree differs from the canonical source (the P004 work changed roughly
3,672 files), so the canonical P001-P003 acceptance records cannot validate it.
P004 must still obtain exact-source predecessor reviews; the gate is expected to
BLOCK until those exist.
