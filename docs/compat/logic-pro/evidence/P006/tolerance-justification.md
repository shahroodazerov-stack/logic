# P006 tolerance justification

These tolerances are frozen in [`tests/compat/logic-pro/workloads/contract.json`](../../../../tests/compat/logic-pro/workloads/contract.json) on 2026-11-07, before any Linux compatibility result is observed. No threshold may be widened after a Linux failure without a dated scope-change entry; the P006 gate refuses a contract whose fixture hashes or deadline metrics no longer match the committed bytes.

## Audio

| Quantity | Tolerance | Why |
| --- | --- | --- |
| Gain delta | 0.2 dB | The fixtures are 16-bit PCM; 0.2 dB is above one least-significant-bit step at -18 dBFS and below a musically meaningful gain error. |
| Frequency | 1.0 Hz | The 1 kHz and 100 Hz measurements are read from an offline FFT with a 2-second window (0.5 Hz bin spacing); one bin of allowance prevents a bin-centre dispute. |
| Null residual | -90 dBFS or lower | A 16-bit source has roughly 96 dB of quantization headroom; -90 dBFS leaves 6 dB for legitimate sample-rate and summing differences while rejecting an audible mismatch. |
| Duration | 0.04 s | One frame at 25 fps is 0.04 s; the video-scoring workload compares audio and picture durations on that frame boundary. |

The 2-second fixtures keep the 0.5 Hz FFT resolution and 0.04 s frame tolerance internally consistent. Longer renders would tighten frequency resolution but change the committed fixture hashes, so they are not used here.

## Seed and repeat policy

Every timing workload runs three times. The gate reports the minimum, maximum and median of each sample set and requires the relative spread to stay inside the per-metric limit in the contract. Three samples are a spread check, not a confidence interval; no p-value or population claim is made. The run order is fixed (cold, warm, warm) and the reset is executed between runs. The contract deliberately does not demand identical timings, because a real machine's scheduler and storage cache vary; it demands semantic identity and a measured spread.

## Resource and real-time limits

The 80 percent processing-thread ceiling in W19 is a predeclared pass condition for the 16-track, 128-sample workload, not a report of an observed run. Zero overloads is the hard condition. Peak resident memory is reported from three samples and must remain inside the 10 percent spread limit; it is not compared with a guessed absolute ceiling because no Intel Mac has been measured.

## What remains provisional

The metric limits above are engineering limits chosen from the fixture format and the repository's stated P006 criteria. They are not derived from a native Logic run. When the Intel lab is available, the first three-repeat baseline establishes the actual measured ranges; if a limit proves impossible or too loose, the change must be recorded as an amendment with its date and reason, and the original limit preserved in this document's history.
