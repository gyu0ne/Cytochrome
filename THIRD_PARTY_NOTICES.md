# Third-party notices

Cytochrome's original code uses the MIT license. This distribution also includes components under their own terms.

| Component | Version and source | Notices |
| --- | --- | --- |
| CEF | [154.0.34, revision 14c5a08](https://github.com/chromiumembedded/cef/tree/14c5a089e8452874cb1a556dc3fde26ed2d87723) | `CEF-LICENSE.txt` |
| Chromium and bundled libraries | [154.0.8037.98, revision b859317](https://chromium.googlesource.com/chromium/src/+/b859317bf11f6be47f9b7799ec690a0a42a1fb33) | `CEF-CREDITS.html` |
| Chromium UI excerpts | Source attributions are in the files that use them. | [BSD notice](docs/governance/licenses/CHROMIUM-UI-LICENSE.txt) in the source tree, or `CHROMIUM-UI-LICENSE.txt` beside the installed executable. |
| SQLite | [3.54.0, public domain](https://sqlite.org/copyright.html) | See `sqlite.lock` in the source tree. |
| Velopack | [1.2.161](https://github.com/velopack/velopack/tree/1.2.161) | `VELOPACK-LICENSE.txt` |

CEF contains FFmpeg code under LGPL 2.1 or later. The corresponding [Chromium FFmpeg source](https://chromium.googlesource.com/chromium/third_party/ffmpeg/+/a06d51a20a28f980b2ddc6b7d73d69b2d29bf323) is pinned by the Chromium 154.0.8037.98 `DEPS` file. The release supplies an archive of that source alongside the installer. The release uses the official standard CEF build without rebuilding its Chromium or FFmpeg components. See `CEF-CREDITS.html` for the full notices.
