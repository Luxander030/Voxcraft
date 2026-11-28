# Third-party code

All vendored, permissively licensed, compiled from source. No runtime downloads.

| Library | Version | Licence | Use |
|---|---|---|---|
| sokol (app, gfx, glue, audio, time, log) | git 93aa187 | zlib | window, input, Metal/D3D11 abstraction, audio stream |
| LZ4 | 1.10 | BSD-2-Clause | chunk record and asset compression |

The licence texts are in each `third_party/*/` directory.

Every vendored file is pinned by SHA-256 in `third_party/MANIFEST.sha256`. `tools/audit_deps.py`
(run in CI) fails on modified, unexpected or missing files, on a library without licence text,
and on a library that nothing includes. After an intentional upgrade, run
`tools/audit_deps.py --update` and review the manifest diff.

stb_image was removed on 2026-11-27: nothing included it (the asset pipeline writes and reads PNGs
in Python, and the runtime loads the packed atlas).
