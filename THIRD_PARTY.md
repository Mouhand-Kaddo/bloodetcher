# Third-party software in BloodEtcher

BloodEtcher itself is under the MIT licence, see [LICENSE](LICENSE). These works are inside the released files. All of their licences allow that, also together with MIT.

| Work | Where it is | Licence | Text |
|---|---|---|---|
| Blood 0.0.28: runtime, standard library and the packages `ui`, `ui.app`, `motion`, `xz` and what they need | compiled into `bloodetcher` | MIT, with parts under other permissive licences | `blood-*` files next to this one, from the Blood release |
| wgpu-native 29.0.1.1 and 80 Rust crates in it | `libwgpu_native.so`, on Linux only | MIT or Apache-2.0; single crates also under Zlib, BSD-3-Clause, ISC, CC0-1.0 and Unicode-3.0 | [wgpu-native.txt](packaging/third-party/wgpu-native.txt) |
| Time zone names from Unicode CLDR 48 | compiled into `bloodetcher` | Unicode-3.0 | `blood-UNICODE-LICENSE.txt`, the same licence |
| Start-up and memory functions of the Microsoft Visual C++ runtime | compiled into `bloodetcher.exe`, on Windows only | Microsoft lets programs built with its tools include them | [Visual Studio licence terms](https://visualstudio.microsoft.com/license-terms/) |
| AppImage type 2 runtime 20251108, with libfuse and others | only in front of the AppImage, as a program of its own | MIT; libfuse under LGPL-2.1 | [appimage-runtime.txt](packaging/third-party/appimage-runtime.txt) |

The Linux packages use these libraries from the system and do not contain them: glibc, libgcc, Wayland, XCB, xkbcommon, FreeType, HarfBuzz and Fontconfig. No fonts are included. The start code for old BIOS computers in `winstick/boot` is written for this project. No Windows files are included; they come from the ISO you choose.

`packaging/third-party/wgpu-native.txt` is made with cargo-about from the tag of wgpu-native that `tools/setup` downloads. Make it again when that version changes.
