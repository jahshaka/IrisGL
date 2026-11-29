# zstd, vendored (SHADER-SYSTEM-1 stage 7.10, the shader cache's stored layers)

- Upstream: https://github.com/facebook/zstd (Meta Platforms, Inc. and affiliates). Dual-licensed BSD 3-Clause or
  GPLv2; we take it under the BSD 3-Clause licence (`LICENSE` at the submodule's root; `COPYING` is the GPLv2 text of
  the other option, not ours).
- Release: v1.5.7, the pinned submodule `thirdparty/zstd` (a plain public clone; nothing of ours sent).
  - tag object  ac66b19e6bd6b83238bf008eecc1298105298532 (annotated)
  - commit      f8745da6ff1ad1e7bab384bd1f9d742439278e99 (2025-02-18, "Merge pull request #4298 from facebook/dev")
  - LICENSE     sha256 7055266497633c9025b777c78eb7235af13922117480ed5c674677adc381c9d8
- Fetched 2026-11-29 (`git submodule add`, then the tag checked out); nothing of the tree was run but its CMake.
- Built from upstream's own `build/cmake` (irisgl/CMakeLists.txt): the static library `libzstd_static` only
  (programs, tests and the shared library OFF; ZSTD_LEGACY_SUPPORT OFF; ZSTD_MULTITHREAD_SUPPORT OFF), linked
  PRIVATE by ONE product library, JahshakaEngine (engine/src/OgreShaderCache.cpp: the hlms, microcode and compute
  layers stored as one zstd frame each, level 3, the frame checksum on). Its bundled xxHash is namespaced by upstream's
  CMake (`XXH_NAMESPACE=ZSTD_`): no clash with thirdparty/xxhash.
- A vendored tree is never edited (CODING_RULES § 2): a needed change rides a patch stack applied at configure, as
  quickjs-ng's does; a new release is a pin move recorded here.
