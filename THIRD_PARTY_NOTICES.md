# GoldenNote: what it is made of

GoldenNote is free software: you may use it, change it and pass it on under the GNU General
Public License, version 3 or (at your option) any later version. The text is in `LICENSE`.
It comes **without any warranty**.

- Copyright (C) 2026 GoldenNote contributors
- Copyright (C) 2026 BlackBearReloaded, for the many files taken over from the projects below

**Source code.** Whoever gives you this program must also give you its complete source code:
GoldenNote's own, and that of the libraries below in the versions named here. It should lie
beside the place you got the program from; if it doesn't, ask there.

GoldenNote is a fork of **ytps5** (youtube-tv), which is built on **ps5-homebrew-ui** and the
**PS5 Native App Boilerplate**. Its renderers come from **EVO-PLAYER-PS5** and **ps5-opengl**.

This software is based in part on the work of the Independent JPEG Group.

PlayStation and PS5 are trademarks of Sony Interactive Entertainment Inc. This project is
independent of Sony, YouTube and other karaoke games. No Sony code, key or module is included.

## Components

Every part by others that is in the PS5 package or built into the Windows program, and where
its licence text is: in the folder `licences/` or beside the fonts. The libraries that lie
beside the Windows program as `.dll` files are listed in `licences/LIBRARIES.txt` there.

<!-- components: written by tools/licences.py write, do not edit -->

### ytps5 (youtube-tv)

- Version: commit baf47d4 (branch prune-ui-kit). In: PS5 and PS4 and Windows. The YouTube app this game was forked from: YouTube engine, player, console layer, UI kit.
- Copyright (C) 2026 BlackBearReloaded (its file headers); (C) 2026 haasele (its commits)
- Licence: GPL-3.0-or-later. Text: `LICENSE`
- Source: https://github.com/haasele/ytps5

### PS5 Native App Boilerplate, ps5-homebrew-ui, ProsperoRadio, ProsperoLichess, ProsperoPuzzles

- Version: as taken over by ytps5. In: PS5 and PS4 and Windows. Start-up code, build tools, self-update and network layer (boilerplate, ProsperoRadio, ProsperoLichess); drawing, UI kit and sound mixer (ps5-homebrew-ui, ProsperoPuzzles).
- Copyright (C) 2026 BlackBearReloaded
- Licence: GPL-3.0-or-later. Text: `LICENSE`
- Source: https://github.com/blackbearreloaded (gone since late 2026); kept at https://github.com/BlackBearRevived

### Signed-distance functions by Inigo Quilez

- Version: adapted. In: PS5 and PS4 and Windows. Shapes in the fragment shader of src/gfx/gl_batch.cpp and ps4/gles2_renderer.cpp.
- Copyright (c) Inigo Quilez
- Licence: MIT. Text: `licences/iquilez.txt`
- Source: https://iquilezles.org/articles/distfunctions2d/

### EVO-PLAYER-PS5

- Version: commit 00c00bab67e07c71647c7714e4849901facbe7da. In: PS5. The AGC renderer in third_party/evo_agc (one include path changed), and src/platform/ps5/agc/ui_batch, a changed copy. Parts are ported from ps5-xash3d-halflife (GPL-3.0). The shaders' sources (.pipe) and generators are in EVO's repository.
- Copyright (C) 2026 EVO Player contributors (sainsaji); (C) 2025-2026 ProsperoPlayer contributors; (C) 1997-2018 Sam Lantinga (SDL_ps5tilemap.inc)
- Licence: GPL-3.0-or-later; its SDL_ps5tilemap.inc: Zlib. Text: `LICENSE`, `licences/evo-player.txt`
- Source: https://github.com/sainsaji/EVO-PLAYER-PS5/archive/00c00bab67e07c71647c7714e4849901facbe7da.tar.gz, SHA-256 `2bf48f2555b0eec24dba4a5ba6eae6ef47fbcf0608ec321df1a4e16c7d8de9fa`

### Anime4K

- Version: 3.2 (in EVO-PLAYER-PS5's shaders). In: PS5. Networks compiled into EVO's upscaling shaders, which the program holds.
- Copyright (c) 2019 bloc97
- Licence: MIT. Text: `licences/anime4k.txt`
- Source: https://github.com/bloc97/Anime4K (the files used: third_party/anime4k in EVO-PLAYER-PS5)

### AMD FidelityFX Super Resolution

- Version: 1.0 (in EVO-PLAYER-PS5's shaders). In: PS5. Ported into EVO's shaders upscale_easu and upscale_rcas.
- Copyright (c) 2021 Advanced Micro Devices, Inc.
- Licence: MIT. Text: `licences/fidelityfx-fsr.txt`
- Source: https://github.com/GPUOpen-Effects/FidelityFX-FSR

### libplacebo

- Version: unknown (mathematics taken over by EVO-PLAYER-PS5). In: PS5. Dolby Vision colour conversion in EVO's shaders video_yuv_p010_dovi*.
- Copyright The libplacebo authors (its files name none)
- Licence: LGPL-2.1-or-later. Text: `licences/lgpl-2.1.txt`
- Source: https://code.videolan.org/videolan/libplacebo

### ps5-opengl

- Version: 1.0.0 (commit dce74910af7f4274c48d05e0ae001b3038462588). In: PS5. OpenGL on the console.
- Copyright (C) 2026 BlackBearReloaded
- Licence: GPL-3.0-or-later. Text: `LICENSE`
- Source: https://github.com/JVK3R/ps5-opengl/releases/download/v1.0.0/ps5-opengl-sdk-1.0.0.tar.gz, SHA-256 `f93643c04c843d56143b00951df1f8042ea7706ae9f19e4e9abf158e1ead77c5`
- Linked from `libps5_opengl_core33.a`

### Mesa

- Version: 26.2.0. In: PS5. The part of ps5-opengl that does OpenGL; changed by ps5-opengl's patch. With BLAKE3 1.8.2, Berkeley SoftFloat 3e and xxHash.
- Copyright The authors listed in the licence text
- Licence: MIT; single files BSD-3-Clause, BSD-2-Clause, BSL-1.0, Apache-2.0. Text: `licences/mesa.txt`, `licences/apache-2.0.txt`
- Source: https://archive.mesa3d.org/mesa-26.2.0.tar.xz, SHA-256 `efd4bb08cdb7c365a812cd4e6c9202ab55b2f22cdcd13c7d6c4f9647b799a4ef`
- Linked from `libgallium.a`, `libglapi.a`, `libglapi_bridge.a`, `libglcpp.a`, `libglsl.a`, `libmesa.a`, `libmesa_sse41.a`, `libmesa_util.a`, `libmesa_util_clflush.a`, `libmesa_util_clflushopt.a`

### OpenGNM PSBC and OpenGNM

- Version: commits a92a1228ea3a64e4be9f0e61c2a65a5aa7ffed92 and 4b295ca54c82c83acf308d1c646a2dfa9ae57350. In: PS5. The shader compiler inside ps5-opengl: a part of Mesa 26.2.0 with changes by OpenGNM and ps5-opengl.
- Copyright (c) 2026 OpenGNM contributors; (c) 2015-2024 Mesa contributors
- Licence: MIT. Text: `licences/opengnm.txt`, `licences/mesa.txt`
- Source: https://github.com/PS4-OpenGNM/opengnm-psbc
- Source: https://github.com/PS4-OpenGNM/opengnm
- Linked from `libpsbc.ps5.a`

### SPIRV-Headers

- Version: commit 0d25db97cb9b8f725e4c95e4553001710e7fc39d. In: PS5. Tables compiled into the shader compiler.
- Copyright (c) 2015-2024 The Khronos Group Inc.
- Licence: MIT-like Khronos licence. Text: `licences/spirv-headers.txt`
- Source: https://github.com/KhronosGroup/SPIRV-Headers

### LLVM libc++, libc++abi, libunwind, compiler-rt

- Version: 18.1.8. In: PS5. C++ runtime, from the PS5 Payload SDK; compiler-rt from the clang-18 of the PC that builds (there 18.1.8, Ubuntu's 1:18.1.8-20ubuntu8).
- Copyright (c) 2009-2019 the contributors listed in CREDITS.TXT
- Licence: Apache-2.0 WITH LLVM-exception; older parts also NCSA or MIT. Text: `licences/llvm.txt`
- Source: https://github.com/llvm/llvm-project/releases/download/llvmorg-18.1.8/llvm-project-18.1.8.src.tar.xz, SHA-256 `0b58557a6d32ceee97c8d533a59b9212d87e0fc4d2833924eb6c611247db2f2a`
- Linked from `libc++.a`, `libc++abi.a`, `libunwind.a`, `libclang_rt.builtins-x86_64.a`

### PS5 Payload SDK

- Version: 0.42. In: PS5. Start-up code and two libc functions of the update helper self-updater.elf. The game itself takes only the names of the console's functions from it.
- Copyright (C) 2024-2026 John Törnblom; (c) 1992, 1993 The Regents of the University of California (assert.c)
- Licence: GPL-3.0-or-later; single files BSD-3-Clause. Text: `LICENSE`, `licences/ps5-payload-sdk.txt`
- Source: https://github.com/ps5-payload-dev/sdk/archive/refs/tags/v0.42.tar.gz, SHA-256 `83bd06b5ca578b1d8bdeb1f4e9dcfe798a19a6f9fd31abc24801ea8859e113e0`
- Linked from `libc.a`

### FFmpeg

- Version: 7.0.1. In: PS5. Opens and decodes the videos, resamples, changes the speed. Built by PacBrew v0.40.2 with one patch to ffplay.
- Copyright (c) 2000-2024 the FFmpeg developers
- Licence: GPL-3.0-or-later as built (--enable-gpl --enable-version3); most files LGPL-2.1-or-later, some MIT, BSD, ISC, IJG. Text: `LICENSE`, `licences/ffmpeg.txt`, `licences/lgpl-2.1.txt`
- Source: https://ffmpeg.org/releases/ffmpeg-7.0.1.tar.xz, SHA-256 `bce9eeb0f17ef8982390b1f37711a61b4290dc8c2a0c1a37b5857e85bfb0e4ff`
- Source: https://github.com/ps5-payload-dev/pacbrew-repo/archive/refs/tags/v0.40.2.tar.gz (PacBrew's recipes and patches, for all its libraries), SHA-256 `27e4dfdc32bc97199c3a0990a023c1cf2495197b962711b3c2c25160e8b7a857`
- Linked from `libavcodec.a`, `libavfilter.a`, `libavformat.a`, `libavutil.a`, `libswresample.a`, `libswscale.a`

### x264

- Version: 0.165.3222 (commit b35605ace3ddf7c1a5d67a2eb553f034aef41d55). In: PS5. None: an encoder that PacBrew's FFmpeg brings along.
- Copyright (C) 2003-2025 x264 project
- Licence: GPL-2.0-or-later; x86inc.asm: ISC. Text: `LICENSE`, `licences/x264.txt`
- Source: https://code.videolan.org/videolan/x264/-/archive/b35605ace3ddf7c1a5d67a2eb553f034aef41d55/x264-b35605ace3ddf7c1a5d67a2eb553f034aef41d55.tar.gz, SHA-256 `cd71a7515b0e9a012e1ac9b1f8415bebcaf6fc97d4db32286642ac4c0fbe24f9`
- Linked from `libx264.a`

### dav1d

- Version: 1.5.1. In: PS5 and PS4. Decodes AV1.
- Copyright (c) 2018-2019, VideoLAN and dav1d authors
- Licence: BSD-2-Clause. Text: `licences/dav1d.txt`
- Source: https://github.com/videolan/dav1d/archive/refs/tags/1.5.1.tar.gz, SHA-256 `fa635e2bdb25147b1384007c83e15de44c589582bb3b9a53fc1579cb9d74b695`
- Linked from `libdav1d.a`

### libcurl

- Version: 8.18.0. In: PS5. HTTPS.
- Copyright (c) 1996-2025 Daniel Stenberg and many contributors
- Licence: curl (MIT-like). Text: `licences/curl.txt`
- Source: https://curl.se/download/curl-8.18.0.tar.xz, SHA-256 `40df79166e74aa20149365e11ee4c798a46ad57c34e4f68fd13100e2c9a91946`
- Linked from `libcurl.a`

### OpenSSL

- Version: 3.5.2. In: PS5. Encryption for HTTPS and for the phones' page.
- Copyright (c) 1998-2025 The OpenSSL Project Authors; (c) 1995-1998 Eric A. Young, Tim J. Hudson
- Licence: Apache-2.0. Text: `licences/apache-2.0.txt`
- Source: https://github.com/openssl/openssl/releases/download/openssl-3.5.2/openssl-3.5.2.tar.gz, SHA-256 `c53a47e5e441c930c3928cf7bf6fb00e5d129b630e0aa873b08258656e7345ec`
- Linked from `libcrypto.a`, `libssl.a`

### libpsl, with the Public Suffix List

- Version: 0.21.5. In: PS5. Comes with libcurl: which domains cookies may belong to.
- Copyright (C) 2014-2024 Tim Rühsen; 2015 The Chromium Authors; Mozilla Foundation and contributors (the list)
- Licence: MIT; one file BSD-3-Clause; the list MPL-2.0. Text: `licences/libpsl.txt`, `licences/mpl-2.0.txt`
- Source: https://github.com/rockdaboot/libpsl/releases/download/0.21.5/libpsl-0.21.5.tar.gz, SHA-256 `1dcc9ceae8b128f3c0b3f654decd0e1e891afc6ff81098f227ef260449dae208`
- Linked from `libpsl.a`

### Zstandard

- Version: 1.5.6. In: PS5. Comes with libcurl: unpacks answers.
- Copyright (c) Meta Platforms, Inc. and affiliates
- Licence: BSD-3-Clause (chosen; GPL-2.0-only is the alternative). Text: `licences/zstd.txt`
- Source: https://github.com/facebook/zstd/releases/download/v1.5.6/zstd-1.5.6.tar.gz, SHA-256 `8c29e06cf42aacc1eafc4077ae2ec6c6fcb96a626157e0593d5e82a34fd403c1`
- Linked from `libzstd.a`

### zlib

- Version: 1.3.2. In: PS5. Unpacking, for libcurl and FFmpeg.
- Copyright (C) 1995-2026 Jean-loup Gailly and Mark Adler
- Licence: Zlib. Text: `licences/zlib.txt`
- Source: https://github.com/madler/zlib/releases/download/v1.3.2/zlib-1.3.2.tar.gz, SHA-256 `bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16`
- Linked from `libz.a`

### bzip2

- Version: 1.0.8. In: PS5. Comes with FFmpeg.
- Copyright (C) 1996-2019 Julian R Seward
- Licence: bzip2-1.0.6 (BSD-like). Text: `licences/bzip2.txt`
- Source: https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz, SHA-256 `ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269`
- Linked from `libbz2.a`

### liblzma (XZ Utils)

- Version: 5.4.6. In: PS5. Comes with FFmpeg.
- Copyright None claimed; Lasse Collin, Igor Pavlov and others
- Licence: Public domain. Text: `licences/xz.txt`
- Source: https://github.com/tukaani-project/xz/releases/download/v5.4.6/xz-5.4.6.tar.xz, SHA-256 `b92d4e3a438affcf13362a1305cd9d94ed47ddda22e456a42791e630a5644f5c`
- Linked from `liblzma.a`

### GNU libiconv

- Version: 1.17. In: PS5. Comes with FFmpeg: text encodings.
- Copyright (C) 1999-2008, 2011, 2016, 2018, 2020, 2022 Free Software Foundation, Inc.
- Licence: LGPL-2.1-or-later. Text: `licences/lgpl-2.1.txt`
- Source: https://ftp.gnu.org/pub/gnu/libiconv/libiconv-1.17.tar.gz, SHA-256 `8f74213b56238c85a50a5329f77e06198771e70dd9a739779f4c02f65d971313`
- Linked from `libiconv.a`

### OpenLibm

- Version: 0.8.6. In: PS5. Mathematical functions.
- Copyright (c) 2011-2014 The Julia Project; 1992-2011 The FreeBSD Project; (C) 1993, 2004 Sun Microsystems, Inc.
- Licence: MIT, BSD-2-Clause, BSD-3-Clause, ISC, SunPro, public domain. Text: `licences/openlibm.txt`
- Source: https://github.com/JuliaMath/openlibm/archive/refs/tags/v0.8.6.tar.gz, SHA-256 `347998968cfeb2f9b91de6a8e85d2ba92dec0915d53500a4bc483e056f85b94c`
- Linked from `libm.a`

### yyjson

- Version: commit 1c7293bbba9822e8438bb0fb203821c82b7d2dff (after 0.13.0). In: PS5 and PS4 and Windows. Reads JSON.
- Copyright (c) 2020 YaoYuan
- Licence: MIT. Text: `licences/yyjson.txt`
- Source: https://github.com/ibireme/yyjson

### QR Code generator library

- Version: commit 8329a7108fc22be3e1eec0a9f9318978579e3621. In: PS5 and PS4 and Windows. QR codes for the sign-in and the phones.
- Copyright (c) Project Nayuki
- Licence: MIT. Text: `licences/qrcodegen.txt`
- Source: https://github.com/nayuki/QR-Code-generator

### stb_vorbis, stb_image, stb_image_write

- Version: commit 2c980bb59875b0d32144a71867fbdebb2f77cd20. In: PS5 and PS4 and Windows. Music, thumbnails, pictures. On the PC also: stb_truetype, bakes the fonts.
- Copyright (c) 2017 Sean Barrett
- Licence: MIT (chosen; public domain is the alternative). Text: `licences/stb.txt`
- Source: https://github.com/nothings/stb

### miniz

- Version: 3.0.2. In: PS5. Unpacks updates, in self-updater.elf.
- Copyright 2013-2014 RAD Game Tools and Valve Software; 2010-2014 Rich Geldreich and Tenacious Software LLC
- Licence: MIT. Text: `licences/miniz.txt`
- Source: https://github.com/richgel999/miniz

### Google Sans Flex

- Version: 4.005. In: PS5 and PS4 and Windows. Typeface: Regular, Medium, Bold, baked into pictures of their letters by tools/bake-fonts.sh.
- Copyright 2015 The Google Sans Flex Authors
- Licence: OFL-1.1. Text: `assets/fonts/GoogleSansFlex-LICENSE.txt`
- Source: https://github.com/googlefonts/googlesans-flex

### Noto Sans

- Version: 2.015. In: PS5 and PS4 and Windows. Greek and Cyrillic letters, baked the same way.
- Copyright 2022 The Noto Project Authors
- Licence: OFL-1.1. Text: `assets/fonts/NotoSans-LICENSE.txt`
- Source: https://github.com/notofonts/latin-greek-cyrillic/releases/download/NotoSans-v2.015/NotoSans-v2.015.zip, SHA-256 `0c34df072a3fa7efbb7cbf34950e1f971a4447cffe365d3a359e2d4089b958f5`

### DejaVu Sans Mono

- Version: 2.37. In: PS5 and PS4 and Windows. Typeface for numbers and codes, baked the same way.
- Copyright (c) 2003 Bitstream, Inc.
- Licence: Bitstream Vera licence; changes public domain. Text: `assets/fonts/DejaVu-LICENSE.txt`
- Source: https://github.com/dejavu-fonts/dejavu-fonts/releases/tag/version_2_37

### OpenOrbis PS4 Toolchain (crt1 and dummy modules)

- Version: 0.5.2 (PacBrew ps4-openorbis-headers 0.5.2-4). In: PS4. PS4 start-up object (crt1.o) and open-source dummy PRX/SPRX shims (right.sprx, libc.prx, libSceFios2.prx) required by the PS4 loader; never Sony's modules.
- Copyright (C) OpenOrbis contributors
- Licence: GPL-3.0-or-later. Text: `LICENSE`
- Source: https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain, SHA-256 `056c7fe8b1874f144d3d67464e96a779ff82a230b3179ba4ec43cd5b392c38d7`

### musl libc (OpenOrbis PS4)

- Version: 1.5-2 (PacBrew ps4-openorbis-musl). In: PS4. Standard C library linked statically into the PS4 program.
- Copyright (c) 2005-2020 Rich Felker, et al.
- Licence: MIT. Text: `licences/musl.txt`
- Source: https://github.com/OpenOrbis/musl, SHA-256 `9efb4e1c02b2004a79438b106e36bf0d311669cfcfdaa669d46caea462087f3f`
- Linked from `libc.a`

### LLVM libc++ and compiler-rt (OpenOrbis PS4)

- Version: 12.0.1-1 (PacBrew ps4-openorbis-libcxx). In: PS4. C++ runtime and compiler builtins linked statically into the PS4 program.
- Copyright (c) 2009-2021 LLVM Project contributors
- Licence: Apache-2.0 WITH LLVM-exception. Text: `licences/llvm.txt`
- Source: https://github.com/llvm/llvm-project/releases/tag/llvmorg-12.0.1, SHA-256 `26a230e2d53d1ed11732242e7c131d87719d187f5a6f3632c3c4786bf14d3416`
- Linked from `libc++.a`, `libclang_rt.builtins-x86_64.a`

### FFmpeg (PS4 minimal decoder build)

- Version: 7.1.1. In: PS4. Minimal static decoder/demuxer/filter build for PS4 YouTube playback.
- Copyright (c) 2000-2025 the FFmpeg developers
- Licence: LGPL-2.1-or-later (built without --enable-gpl or x264). Text: `licences/ffmpeg.txt`, `licences/lgpl-2.1.txt`
- Source: https://ffmpeg.org/releases/ffmpeg-7.1.1.tar.xz, SHA-256 `733984395e0dbbe5c046abda2dc49a5544e7e0e1e2366bba849222ae9e3a03b1`
- Linked from `libavcodec.a`, `libavfilter.a`, `libavformat.a`, `libavutil.a`, `libswresample.a`, `libswscale.a`

### OpenSSL (PS4)

- Version: 3.3.2. In: PS4. TLS for the PS4 phone server and FFmpeg HTTPS playback.
- Copyright (c) 1998-2024 The OpenSSL Project Authors; (c) 1995-1998 Eric A. Young, Tim J. Hudson
- Licence: Apache-2.0. Text: `licences/apache-2.0.txt`
- Source: https://github.com/openssl/openssl/releases/download/openssl-3.3.2/openssl-3.3.2.tar.gz, SHA-256 `2e8a40b01979afe8be0bbfb3de5dc1c6709fedb46d6c89c10da114ab5fc3d281`
- Linked from `libcrypto.a`, `libssl.a`

### libcurl (PS4)

- Version: 7.80.0 (PacBrew ps4-openorbis-libcurl 7.80.0-3). In: PS4. HTTPS requests on PS4.
- Copyright (c) 1996-2021 Daniel Stenberg and many contributors
- Licence: curl (MIT-like). Text: `licences/curl.txt`
- Source: https://curl.se/download/curl-7.80.0.tar.xz, SHA-256 `249c987a8e41e1b7d320cd3129aa1752416dc19e830714d5a38be6c977f5db98`
- Linked from `libcurl.a`

### Mbed TLS (PS4)

- Version: 2.16.6 (PacBrew ps4-openorbis-mbedtls 2.16.6-3). In: PS4. TLS backend for PacBrew PS4 libcurl.
- Copyright (c) The Mbed TLS Contributors
- Licence: Apache-2.0. Text: `licences/apache-2.0.txt`
- Source: https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-2.16.6, SHA-256 `7fe7ad512c2ccf7b53865433753b9ddcaf6385eed36b8160d93134fa64f0dc58`
- Linked from `libmbedcrypto.a`, `libmbedtls.a`, `libmbedx509.a`

### zlib (PS4)

- Version: 1.3.1 (PacBrew ps4-openorbis-zlib 1.3.1-2). In: PS4. Compression for libcurl and FFmpeg on PS4.
- Copyright (C) 1995-2024 Jean-loup Gailly and Mark Adler
- Licence: Zlib. Text: `licences/zlib.txt`
- Source: https://github.com/madler/zlib/releases/tag/v1.3.1, SHA-256 `2b082d25f34d923e2fd35e0b5f29b19e142e263da4380665bb0e80f0a6378700`
- Linked from `libz.a`

### Mozilla CA Certificate Bundle (curl.se extract)

- Version: 2026-12-03. In: PS4. Root CA certificates for strict TLS verification on PS4 when the console CA store is unreadable from the sandbox.
- Copyright Mozilla Foundation and contributors
- Licence: MPL-2.0. Text: `licences/mpl-2.0.txt`
- Source: https://curl.se/ca/cacert.pem, SHA-256 `e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12`

### libultraship, PS4 branch (port of Ship of Harkinian)

- Version: commit 48acf5708fb8287e4b2ee0de6da78075951b44e2. In: PS4. How Piglet is started: the order of the steps, the configurations and the modules' folder (src/ship/port/ps4/Ps4Platform.cpp), adapted in ps4/display_piglet.cpp and ps4/graphics_plan.cpp.
- Copyright (c) 2022 kenix3; (c) 2026 Ship of Harkinian PS4 port contributors
- Licence: MIT. Text: `licences/shipofharkinian-ps4.txt`
- Source: https://github.com/alechurri/libultraship/tree/ps4

### bc7enc

- Version: commit f66c2e489b07138f2673a2fb3d27c1aa1d565c48. In: in no package. Packs the two background pictures on the PC; not in any package.
- Copyright (c) 2020 Richard Geldreich, Jr.
- Licence: MIT (chosen; public domain is the alternative)
- Source: https://github.com/richgel999/bc7enc

<!-- end of components -->

## About some of them

- **Fonts.** `assets/fonts/*.huifont` are pictures of the typefaces' letters, made by
  `tools/bake-fonts.sh`. They stay under the typefaces' licences.
- **Sounds.** The menu's sounds are GoldenNote's own: `tools/make-sfx.py` computes them from
  sine waves. The game has no music.
- **The phones' page** (`assets/phone/`), the icon and the pictures in `sce_sys/` are
  GoldenNote's own; the lettering in them uses Google Sans Flex Bold.
- **`sce_module/libc.prx`** is no Sony file. `tooling/native/libc_builder.cpp` makes it from
  the lists in `tooling/native/runtime/`: names, start-up code and placeholders.

## Only in the source code or used for building

Nothing of this is in a package:

- **SharpProspero** (<https://github.com/SvenGDK/SharpProspero>), Copyright (C) 2026 SvenGDK,
  GPL-3.0-or-later: the tool that makes the console's file formats (`tooling/native/`) is partly
  derived from it, translated to C++ and modified by BlackBearReloaded.
- **GoogleTest** 1.17.0 (BSD-3-Clause), fetched for the unit tests.
- **Test music** in `tests/fixtures/music/`: part of ProsperoPuzzles' soundtrack, Copyright (C)
  2026 BlackBearReloaded, under that project's GPL-3.0-or-later.
- LLVM/Clang, Python, Ninja, Meson and zlib are used as tools.
