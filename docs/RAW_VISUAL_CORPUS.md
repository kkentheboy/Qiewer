# Qiewer RAW Visual Corpus Contract (4.5.200)

This corpus is the manual/reference oracle for RAW correctness. `RAW_VISUAL` and
`RAW_METADATA` are diagnostic evidence only; they can never prove color/content
correctness by themselves.

## Required CR2 coverage

A final real-machine PASS requires all of the following:

1. **Embedded-preview CR2** — a real CR2 whose diagnostic provenance records
   `source=embedded-preview`, visually compared against Camera Raw or a trusted
   LibRaw reference.
2. **Full-developed CR2** — a real CR2 whose diagnostic provenance records
   `source=full-developed` or `source=isolated-preview`, visually compared with
   the same class of trusted reference.
3. **Second camera model** — the accepted CR2 set must contain at least two
   distinct camera models, recorded in the manual result.
4. **Abnormal metadata / truncated CR2** — one intentionally abnormal sample
   must be exercised and its graceful/defined behavior recorded. A crash,
   stuck worker, or plausible-looking corrupted image is a FAIL.

Record decode provenance, dimensions, `RAW_VISUAL`, `RAW_METADATA`, content /
orientation correctness and the reference used.

## Required DNG coverage

A final real-machine PASS requires all of the following:

1. **Bayer DNG** — confirmed as Bayer by metadata/reference; compare color,
   neutral regions, skin/sky where present, orientation and detail.
2. **Linear DNG** — confirmed Linear DNG; perform the same visual/reference
   comparison.
3. **Adobe DNG Converter output** — at least one sample explicitly produced by
   Adobe DNG Converter, with converter provenance recorded.
4. **Matrix/profile variety** — the accepted DNG evidence must include samples
   with meaningfully different ColorMatrix / ForwardMatrix / profile evidence;
   record the matrix/profile identifier used for the comparison.

A non-black ratio or non-zero chroma ratio is only a triage signal. It cannot
replace a visual/reference color oracle.

## Required RAF provenance coverage

Open a real RAF in the normal Qiewer canvas and confirm that no Explorer/Qiewer
format badge is baked into the main-view pixels at normal zooms. Explorer and
F-mode thumbnails may independently contain the configured badge.

## Required ARW colour / orientation coverage

ARW remains on LibRaw production until this corpus proves the custom RawCore
route safe for representative Sony bodies. A final real-machine PASS requires:

1. At least two real ARW files from different Sony camera models when available.
2. For each sample, compare the full-developed result against the embedded JPEG
   and a trusted Camera Raw/LibRaw reference, with special attention to sky,
   highlights, neutral areas and skin/foliage where present.
3. Confirm the full-developed frame does not change orientation when replacing
   the embedded preview. Record portrait and landscape evidence when available.
4. Record `RAW_VISUAL`, `RAW_METADATA`, dimensions, decode provenance and the
   reference used. A plausible histogram is not sufficient evidence.

Until this section passes, ARW must not be routed back to RawCore production
merely because structural/unit tests pass.

## Result identity

The handoff controller generates `RAW_VISUAL_ORACLE_REQUEST.json` after the
installed automated runtime gates. The manual result must be written to
`RAW_VISUAL_ORACLE_RESULT.json` and must match the exact TASK id, Candidate
fingerprint and version in the request.

The controller must not report `MACHINE_PASS` while any required corpus coverage
is missing or while the result file is absent, identity-mismatched, or contains
a non-PASS verdict.
