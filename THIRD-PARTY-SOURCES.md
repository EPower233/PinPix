# PinPix for Windows x64 — third-party source downloads

The links below point to MSYS2 source archives for the listed libraries in the Windows x64 preview. Each version includes the MSYS2 packaging revision. The binary packages use the CLANG64 prefix `mingw-w64-clang-x86_64-`. The source archives use the shared package base name.

| Library and bundled files | Binary package suffix | Version | MSYS2 source archive | Detached signature |
| --- | --- | --- | --- | --- |
| Qt Base — Qt modules and plugins listed below | `qt6-base` | 6.11.2-2 | [mingw-w64-qt6-base-6.11.2-2.src.tar.zst](https://repo.msys2.org/mingw/sources/mingw-w64-qt6-base-6.11.2-2.src.tar.zst) | [Qt Base .sig](https://repo.msys2.org/mingw/sources/mingw-w64-qt6-base-6.11.2-2.src.tar.zst.sig) |
| GLib — `libglib-2.0-0.dll` | `glib2` | 2.90.0-1 | [mingw-w64-glib2-2.90.0-1.src.tar.zst](https://repo.msys2.org/mingw/sources/mingw-w64-glib2-2.90.0-1.src.tar.zst) | [GLib .sig](https://repo.msys2.org/mingw/sources/mingw-w64-glib2-2.90.0-1.src.tar.zst.sig) |
| GNU gettext — `libintl-8.dll` | `gettext-runtime` | 1.0-1 | [mingw-w64-gettext-1.0-1.src.tar.zst](https://repo.msys2.org/mingw/sources/mingw-w64-gettext-1.0-1.src.tar.zst) | [gettext .sig](https://repo.msys2.org/mingw/sources/mingw-w64-gettext-1.0-1.src.tar.zst.sig) |
| GNU libiconv — `libiconv-2.dll` | `libiconv` | 1.19-1 | [mingw-w64-libiconv-1.19-1.src.tar.zst](https://repo.msys2.org/mingw/sources/mingw-w64-libiconv-1.19-1.src.tar.zst) | [libiconv .sig](https://repo.msys2.org/mingw/sources/mingw-w64-libiconv-1.19-1.src.tar.zst.sig) |

## Qt Base files

- Modules include `Qt6Core.dll`, `Qt6Gui.dll`, `Qt6Network.dll`, `Qt6PrintSupport.dll` and `Qt6Widgets.dll`.
- Image plugins include `imageformats/qgif.dll`, `imageformats/qico.dll` and `imageformats/qjpeg.dll`.
- Platform plugins include `platforms/qoffscreen.dll` and `platforms/qwindows.dll`.
- Style and TLS plugins include `styles/qmodernwindowsstyle.dll` and `tls/qschannelbackend.dll`.

## License texts in the Windows package

See `licenses/THIRD-PARTY-NOTICES.txt` for the full list of bundled libraries. Qt module and plugin notices are in `licenses/qt6-base/ATTRIBUTIONS.txt`, alongside `LGPL-3.0-only.txt` and `GPL-3.0-only.txt`. The LGPL 2.1 texts for GLib, libintl and libiconv are in `licenses/glib2/COPYING`, `licenses/gettext-runtime/intl/COPYING.LIB` and `licenses/libiconv/COPYING.LIB`, respectively.
