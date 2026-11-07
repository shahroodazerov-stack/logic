# P006 evidence — reference-Mac baseline and canonical workloads

**Status: BLOCKED, not passed.** Two criteria are complete and two require a real reference Mac.

| Criterion | State | Evidence |
| --- | --- | --- |
| Every workload has fixed inputs, exact steps, expected outputs, feature applicability and reset instructions | **PASS** | [`contract.json`](../../../../tests/compat/logic-pro/workloads/contract.json), [`specs/`](../../../../tests/compat/logic-pro/workloads/specs/), [`fixtures/`](../../../../tests/compat/logic-pro/workloads/fixtures/) |
| The Intel baseline completes three repeat runs with matching semantic results and measured ranges | **BLOCKED** | [`reference-status.json`](reference-status.json); no Intel Mac is available |
| Every mandatory Intel feature category maps to at least one workload | **PASS** | the gate's per-criterion report, generated from the contract |
| A second operator or clean lab session reproduces the baseline | **BLOCKED** | [`reference-status.json`](reference-status.json); no reproduction exists |

The first machine-readable verdict is produced by [`check_p006.py`](../../../../tools/compat/logic-pro/check_p006.py) and is uploaded by the `compat.yml` job. Official [`compat.yml` run 42387449899](https://github.com/shahroodazerov-stack/logic/actions/runs/42387449899) at head `9d1a7377e` produced job `128447749967` and artifact `13579479497`: 2 PASS, 2 BLOCKED, 0 failures, 12/12 negative controls. An artifact showing `BLOCKED` is the honest result; a green job would require a fabricated baseline and is refused by design. The job exits 3 by contract, so the workflow is red on the two blocked criteria, not on a P004 regression.

## Why P006 starts while P005 is BLOCKED

P005 remains BLOCKED on `reference-intel-launch`: no owner-controlled Intel Mac has cold-launched Logic 11.2.2 (6387) or opened a project. The P006 plan entry depends on P005 passing. The project owner explicitly directed this pass to begin P006 without treating that hardware blocker as satisfied. This is recorded as a dated scope exception in the top-level [README](../../../../README.md), not as a reordering of the phase plan. P006 cannot pass either hardware-dependent criterion until the same missing Mac is provided; the static corpus can and does pass now.

## What is frozen

- 19 workloads, W01–W19, covering all 19 mandatory Intel categories plus `project-integrity` and `real-time operation`.
- Four redistributable fixtures with pinned SHA-256 values: a 1 kHz tone, a 120 BPM click bed, a four-note MIDI file, and a two-second 25 fps movie.
- Three spec files pinned by hash in the contract. The workflow pins the contract and checker bytes, so a change to any workload, fixture, tolerance or category requires a reviewed contract update.
- Per-metric spread limits, audio tolerances, and a sample-size rationale in the contract and [`tolerance-justification.md`](tolerance-justification.md).

The Apple-silicon-only features (`Stem Splitter`, `ChromaGlow`, and the Apple-silicon Mastering Assistant presets) are recorded as P069 obligations. They are not Intel pass criteria and are never reported as PASS here.

## What the gate computes

The gate never trusts a claimed status.

1. **Static criteria.** It parses the contract and specs with duplicate-key and non-finite-number rejection, verifies every fixture path, size and SHA-256, checks the exact step, output, reset and category requirements, and recomputes the mandatory coverage map.
2. **Baseline.** When `reference-report.json` exists, it requires three distinct run IDs, non-overlapping timestamps inside the baseline interval, identical semantic digests, distinct transcript hashes whose bytes it re-hashes, an Intel `x86_64` lab that is not Rosetta-translated and not ARM-capable, macOS 14.4 or later, Logic 11.2.2 build 6387, and per-metric sample arrays whose min, max, median and relative spread it recomputes from the samples. A metric outside its frozen spread fails.
3. **Reproduction.** It requires a different operator for `second_operator` or a different clean session for `clean_lab_session`, a start time after the baseline, a matching semantic digest, hashed transcripts, and metric medians inside the frozen limits.
4. **Self-tests.** `--self-test` proves that altered fixture bytes, empty steps, placeholder outputs, an unmapped category, a two-run baseline, differing semantic digests, an ARM baseline, an unstable metric, a same-operator reproduction and a mismatched reproduction all fail, while the honest blocked state stays blocked with the two static criteria PASS.

## Collecting real evidence

Do not edit `reference-status.json` to claim success. On an authorized Intel Mac:

1. Fill `docs/compat/logic-pro/lab.json` from the real machine. Do not record serial numbers, hardware UUIDs, Apple Account data, hostnames, user names or network addresses.
2. Run W01–W19 three times each, executing the reset and its verification between runs.
3. Write `reference-report.json` and `reproduction-report.json` in this directory with the fields the gate requires; hash every transcript, export and screenshot.
4. Reproduce with a second operator or a clean lab session.
5. Run `python3 -B tools/compat/logic-pro/check_p006.py` and inspect the per-criterion report. Only a `PASS` from this command, backed by the real files, may change the P006 status.

The gate's hashes prove integrity, not that a human actually watched the machine. A second operator, clean-session evidence, and review of the raw transcripts remain the trust boundary; that limitation is stated rather than hidden.

## Files

- `reference-status.json` — the honest BLOCKED record for both reference criteria.
- `official-run-20261107.json` — the official run, artifact and same-head phase results.
- `tolerance-justification.md` — why each tolerance was chosen before Linux results.
- `workload-hashes.json` — contract, spec and fixture hashes at the frozen state.
- `README.md` — this procedure and evidence map.
