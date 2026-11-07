# P005 target selection

**Status: BLOCKED on the reference-Intel-Mac launch.** The binary, candidate-comparison, channel/OS/architecture and provisional-ARM criteria are evidenced. The fourth pass gate — a cold launch and project-open on an owner-controlled Intel Mac — has not been performed, so P005 is not accepted.

No proprietary bundle is committed. The manifest contains paths, sizes, hashes and Mach-O metadata only.

## Selected target

| Field | Value |
|---|---|
| Product | Logic Pro for Mac |
| Bundle | `Logic Pro.app` |
| Bundle identifier | `com.apple.logic10` |
| Version | **11.2.2** |
| Build (`CFBundleVersion`) | **6387** |
| Minimum macOS (`Info.plist`) | **14.4** |
| Main executable minimum OS | **14.4.0** for both slices |
| Architectures | **x86_64 + arm64** |
| Code items inspected | **75 Mach-O**, all universal |
| Files / bytes inspected | **69,088 / 2,485,269,768** |
| DMG | `Logic Pro .dmg`, 1,731,643,233 bytes |
| DMG SHA-256 | `43346497170e233d2f0d3f62b81e05caa608c32c3dddc0f5004ac7d0026ef1b2` |
| APFS partition SHA-256 | `ba1842e3dde7699e215ab7388d755fe8656bac4ec65c318fb4e45fd00a5af02c` |
| Tree SHA-256 | `c1df84cd41738576086bdbc90c96862eb09213632bd15a82ed2f5a7492f8be5a` |
| Manifest | [`evidence/P005/macho-inventory.json`](evidence/P005/macho-inventory.json) |
| Manifest SHA-256 | `8c1cd928bc4cbc5e35af9ce8cdcf720a948f0b2684209163b7490dc47c7b56b7` |

Every SHA-256 above is computed over the committed LF blob, never a CRLF working tree. [`.gitattributes`](../../../.gitattributes) forces `eol=lf` for the bound files, and `tools/compat/logic-pro/p005_pin.py --check` re-derives each digest from `git cat-file blob HEAD:<path>` in the P005 workflow, so a Windows checkout cannot silently pin a different digest.

The main executable is `Logic Pro.app/Contents/MacOS/Logic Pro`:

| Slice | Minimum OS | SDK | Code-directory SHA-256 |
|---|---|---|---|
| `x86_64` | 14.4.0 | 15.2.0 | `441416332591015f1e51143f7af00b950265f94ef15ae0623a5e43b1153213f4` |
| `arm64` | 14.4.0 | 15.2.0 | `96d19b3be3ffcd6edef7605610c4f82b3f65151973b7a2c91b447643596cabe9` |

The main executable file SHA-256 is `6b0db2c59f5783b389732f8cc15deb4fcb24ace6806153df9189c7723e17a900`. The signature Team ID is `F3LWYJ7GM7` (Apple). No arm64e slice was found.

## Candidate comparison

| Candidate | Released | Vendor requirement | Binary inspected | Verdict |
|---|---|---|---|---|
| Logic 13.0 | 2026-11-05 | macOS 26.1+ and Apple silicon | No | **Excluded from the Intel track by vendor requirement** |
| Logic 12.4 | 2026-09-29 | No architecture statement located | No | **Unverified; cannot be claimed or excluded** |
| Logic 11.2.2 (6387) | not established from artifact | macOS 14.4+ | **Yes, full bundle** | **Selected, verified x86_64 + arm64** |

Apple states that Logic Pro for Mac 13.0 requires macOS 26.1 or later and a Mac with Apple silicon ([Apple Creator Studio support](https://support.apple.com/en-us/125029)). macOS 26 is the last release to support Intel Macs ([macOS 26 release notes](https://developer.apple.com/documentation/macos-release-notes/macos-26_4-release-notes)), so 13.0 cannot be an Intel target even if its binary happened to carry an unused x86_64 slice. No 13.0 binary was acquired; the exclusion is a requirement finding, not a Mach-O finding.

Logic 12.4 is newer than the selected target. No licensed 12.4 bundle was supplied or acquired, so its architectures are unknown. The decision correctly records **11.2.2 as the newest inspected candidate**, not as the proven newest Intel-capable release. A later acquisition of 12.4 would reopen the comparison; it would not retroactively change this manifest.

## What was inspected

The inspector detects Mach-O by magic rather than by filename or execute bit, so a code item cannot hide behind a resource extension. It reads every regular file, hashes it, and parses every fat slice's:

- CPU type and subtype (`x86_64`, `arm64`, `arm64e`), file type and flags;
- `LC_BUILD_VERSION` or `LC_VERSION_MIN_MACOSX` platform, minimum OS, SDK and tool versions;
- `LC_LOAD_DYLIB`, `LC_ID_DYLIB`, weak/reexport/upward linkage, `LC_RPATH` and `LC_UUID`;
- `LC_CODE_SIGNATURE` SuperBlob, code directories, Team ID, hardened-runtime flags and entitlements.

The result is a closed-world inventory: 75 Mach-O files, all with both `x86_64` and `arm64`; zero non-universal code items. Two slices in `EmbeddedRemoteConfiguration.framework` declare the `macCatalyst` platform. They remain universal and are recorded separately from native macOS. Every other slice declares macOS.

The inventory deliberately includes the unsigned content around the code: every file's SHA-256 contributes to the tree hash, and all 148 symlinks are recorded by target. That makes a resource or symlink substitution visible even when the Mach-O headers are unchanged.

## Channel, OS and architecture reconciliation

- **Channel:** the app is Apple-signed (Team `F3LWYJ7GM7`) and carries a 23,587,292-byte `_CodeSignature/CodeResources`, but `Contents/_MASReceipt/receipt` is **zero bytes**. The project owner supplied the DMG and represents the copy as licensed. The gate records the receipt limitation; it does not claim independent Mac App Store purchase verification.
- **OS:** the bundle floor is 14.4, and every `x86_64` slice declares 14.4.0. macOS 26 is the last Intel macOS, so any future candidate whose x86_64 slice declares a floor above 26 is ineligible regardless of its marketing page.
- **Architecture:** marketing pages and the App Store listing do not establish Mach-O slices. Here all 75 code items were parsed; the universal result is not inferred from the main executable.
- **Features:** Apple documents Stem Splitter, ChromaGlow and most Mastering Assistant presets as unavailable on Intel Macs or under Rosetta ([Apple feature restrictions](https://support.apple.com/en-us/120406)). Their absence on Intel is a platform limitation, not an Intel-runtime failure, and belongs in the P069 ARM feature inventory.

## Reference Mac: the blocking criterion

P005's third pass gate requires the selected x86 target to complete a **cold launch and project-open on a reference Intel Mac**. That has not happened.

The project owns no Apple-branded Intel Mac. A GitHub-hosted macOS Intel runner is not an Apple computer owned or controlled by the project, and the licensed DMG has not been uploaded to hosted storage. Running the app there would not satisfy the reference-Mac requirement and would add licence and custody problems rather than evidence. The honest verdict is therefore:

> **Binary eligibility: PASS. Reference Intel Mac execution: BLOCKED. P005: NOT PASSED.**

The unblocking path is a single owner-controlled Intel Mac run with the exact pinned bundle:

1. Record the hardware model, board ID, macOS build and `uname -m`.
2. Verify the app SHA-256 and the main-executable cdhash before launch.
3. Cold-launch the app, open a project whose bytes are hashed, and capture a crash-free log window.
4. Re-verify the app hashes after the run.
5. Return the evidence bundle to the P005 gate.

The gate must continue to report `BLOCKED` until that evidence exists. It must never turn a missing run into a PASS.

## Provisional ARM manifest

[`evidence/P005/arm-provisional.json`](evidence/P005/arm-provisional.json) is owned by **P069**, marked `provisional`, and makes no ARM verification claim. It names the unknowns explicitly: the 13.0 binary has not been inspected, its arm64/arm64e slices are unknown, and no Apple silicon reference machine or project corpus exists yet. P005 does not read this manifest to infer Intel behavior.

## Upgrade review triggers

- A new Logic release or changed App Store build number.
- A changed DMG, APFS partition, tree or manifest hash.
- Any Mach-O without an `x86_64` slice, or an x86_64 minimum OS above the last Intel macOS.
- A changed bundle identifier, Team ID or receipt state.
- A changed Apple Intel/Rosetta support statement.
- A newer candidate that could displace 11.2.2.

## Official sources

- [Logic Pro release notes](https://support.apple.com/en-us/109503)
- [Apple Creator Studio requirements](https://support.apple.com/en-us/125029)
- [Logic Pro App Store listing](https://apps.apple.com/us/app/logic-pro/id634148309)
- [Apple universal binaries](https://developer.apple.com/documentation/apple-silicon/building-a-universal-macos-binary)
- [Apple Rosetta support](https://support.apple.com/en-us/102527)
- [macOS 26 release notes](https://developer.apple.com/documentation/macos-release-notes/macos-26_4-release-notes)
- [Logic Pro feature restrictions](https://support.apple.com/en-us/120406)
