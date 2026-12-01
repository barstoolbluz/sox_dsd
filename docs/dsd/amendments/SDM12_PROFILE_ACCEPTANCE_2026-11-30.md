# Amendment: SDM-12 profile selection and owner decisions (2026-11-30)

This amendment supersedes the encoder-selector portions of revision 1.0 of `DSD_DESIGN.md` and `DSD_HANDOFF.md`. The dated specifications and historical qualification records remain unchanged.

- `--encode default` and `--encode mastering` (also the default if omitted) select the existing rate-specific mastering profile. `--encode sdm8` selects 2.0.0 v3 at DSD64/128 only. `--encode sdm12` selects R16 at DSD64 only. `pcmdsd -p` accepts the same names and exact IDs. The accepted IDs are `encode.mastering.v3.dsd64`, `encode.mastering.v3.dsd128`, `encode.mastering.v1.dsd256`, `encode.mastering.v2.dsd512`, `encode.mastering.v2.dsd1024` and `encode.sdm12.v1.dsd64`. The latter is explicitly selectable for development with `qualified: false` and pending release qualification. Unsupported shaper/rate combinations are errors, never substitutions. Bare `--encode` is rejected with the generated choices. The former high-level keywords `legacy` and `experimental` are rejected. The low-level `sdm -f sdm-8` and `dither -p 1` remain unchanged; decoder and other independent uses of `legacy` are unaffected.
- D1: use frozen controller `dfeb6e98b0c3` (index 1).
- D2: short name `sdm12`; immutable profile ID `encode.sdm12.v1.dsd64`.
- D3: unity SACD gain, PCM full scale maps to native 0.5, with a clip ceiling of ±0.5. On the original development base, existing v3 stayed at 0.9 and ±0.45. On the binary64 line, Phase 08 supersedes that v3 policy: DSD64/128 retain unity gain and ±0.5. See `USING_SOX_DSD.md` and the effect manual for reference and headroom semantics.
- D4: request three speculative workers per channel by default; `--sdm12-workers 0|1|2|3` overrides the request. For the full request, serial channel mode needs four physical cores in total; concurrent channel mode needs four per channel (eight for stereo, 24 for six channels).
- D5: if a channel's minimum effective worker count over calls committing at least 4,096 native samples is below the request, warn once at default verbosity with both counts and the cause when known. Continue encoding without changing its bits. Short calls alone do not trigger a warning. Report the requested and effective counts.

## libsox partial-start failure cleanup

`sox_add_effect` now unwinds flows that successfully started before a later channel's start failed. Their `stop` callbacks run and the effect's `kill` callback runs once before returning failure. This fixes a resource leak. External libsox callers may now observe stop/kill side effects (for example a pcmdsd report line) even when the add operation fails. A failed add still does not insert the effect in the chain; callers must not treat those side effects as a successful add.

See `SDM12_R16_INTEGRATION.md` for the full native spectrum, build and qualification instructions. The existing default profile certificates and all other modulator implementations are unchanged.
