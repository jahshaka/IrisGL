#!/usr/bin/env bash
# Builds Ogre-Next (IrisGL's engine backend) from the pinned submodule — which is
# OUR FORK, github.com/jahshaka/ogre-next, branch `jahshaka`: our changes to the
# engine are commits on it, so there is nothing to apply here. Run ONCE per tree
# (and again after a submodule bump); the normal IrisGL/Jahshaka build links the
# installed result and never recompiles Ogre.
#
#   ./scripts/build-ogre.sh              # build + install with defaults
#   OGRE_PREFIX=/opt/ogre ./scripts/build-ogre.sh
#
# Dependencies (Ubuntu — install ALL before first configure; CMake caches
# not-found results, see docs/OGRE_BUILD.md for the story and other platforms):
#   sudo apt-get install -y libxrandr-dev libxaw7-dev rapidjson-dev libzzip-dev \
#        libsdl2-dev glslang-tools spirv-tools vulkan-tools libshaderc-dev \
#        libfreeimage-dev libxcb-randr0-dev libx11-xcb-dev libxcb1-dev \
#        libxcb-keysyms1-dev libx11-dev libxt-dev libgl1-mesa-dev \
#        libglu1-mesa-dev libfreetype-dev zlib1g-dev libvulkan-dev
set -euo pipefail

# THE TREE's ONE SPELLING (CODING_RULES §4; URGENT #208, a RECURRENCE): every path below comes from where this script
# sits, and `pwd` keeps the spelling it was CALLED by - run from /mnt/work/... (the target of the ~/Developer link) it
# configured the Ogre build and its install prefix under that spelling (SHADER-SYSTEM-1, ATOM-TESTS-BACK-1). So it
# re-spells a path under the link's target to the link's own spelling and says so - the same link as Studio's
# cmake/OneSpelling.cmake and new-lane-worktree.sh: JAH_ONE_SPELLING_LINK, else $HOME/Developer; `none` = no check; a box
# where the link is a real directory has one spelling and nothing changes. It CANONICALISES rather than refuses (the
# configure refuses: cmake cannot re-spell its own source dir; this script chooses its paths, so a refusal would only
# make the caller type the command again). Row: tooling.build_ogre_spelling (Studio tests/hygiene).
one_spelling() {   # <path>: its spelling through the link when it lies under the link's target, else itself
    local p=$1 link="${JAH_ONE_SPELLING_LINK:-$HOME/Developer}" tgt
    if [ "$link" != none ] && [ -L "$link" ]; then
        tgt=$(readlink -f "$link")
        case "$p/" in "$link"/*) ;; "$tgt"/*) p="$link${p#"$tgt"}" ;; esac
    fi
    printf '%s\n' "$p"
}
_called="$(cd "$(dirname "$0")/.." && pwd)"
REPO_ROOT="$(one_spelling "$_called")"
[ "$REPO_ROOT" = "$_called" ] || echo "build-ogre.sh: called as $_called - building under the tree's one spelling $REPO_ROOT (CODING_RULES §4)"
SRC="$(one_spelling "${OGRE_SOURCE:-$REPO_ROOT/thirdparty/ogre-next}")"
# PER-TREE INSTALL (owner decree 2026-09-06: "we should not have a shared
# engine"). The install lives beside its source inside THIS tree, so every
# checkout and every worktree is self-contained: no cross-lane mutation of a
# shared artifact, no stale-install ambiguity, and a worktree that moves its
# submodule pin gets exactly the engine that pin names. The engine builds in ~2-3 min
# on this class of machine — the old shared install's rationale (expensive
# builds) is dead. OGRE_PREFIX still overrides for special layouts (the macOS
# workspace keeps its own convention until its docs migrate).
PREFIX="$(one_spelling "${OGRE_PREFIX:-$REPO_ROOT/thirdparty/ogre-next-install}")"
if [ "$(uname -s)" = "Darwin" ]; then
    # macOS: Vulkan via MoltenVK (LunarG SDK — source its setup-env.sh first).
    # No X11 exists: OGRE_CONFIG_UNIX_NO_X11 drops XCB windowing (which would
    # otherwise default ON — CMake counts APPLE as UNIX) and forces the null
    # window on.
    # LIBS_AS_FRAMEWORKS defaults ON for APPLE but its header-copy steps emit
    # Xcode-generator $(VARS) that break Ninja — plain dylibs, like Linux .so.
    # No FreeImage on macOS (no package manager): bundled STBI codec instead.
    PLATFORM_FLAGS="-DOGRE_CONFIG_UNIX_NO_X11=TRUE -DOGRE_BUILD_LIBS_AS_FRAMEWORKS=OFF -DOGRE_CONFIG_ENABLE_FREEIMAGE=OFF -DOGRE_CONFIG_ENABLE_STBI=ON"
    # rapidjson (header-only; apt's rapidjson-dev on Linux): FindRapidjson
    # honours Rapidjson_HOME. Look beside the (now per-tree) install prefix
    # first, then the legacy shared-workspace location the Mac vendored it to
    # before the per-tree move; RAPIDJSON_HOME overrides both.
    DEFAULT_RJ="$(dirname "$PREFIX")/deps/rapidjson"
    LEGACY_RJ="$HOME/Desktop/JahshakaDev/jahshakaclaude/engines/deps/rapidjson"
    [ -d "$DEFAULT_RJ" ] || { [ -d "$LEGACY_RJ" ] && DEFAULT_RJ="$LEGACY_RJ"; }
    if [ -n "${RAPIDJSON_HOME:-}" ] || [ -d "$DEFAULT_RJ" ]; then
        export Rapidjson_HOME="${RAPIDJSON_HOME:-$DEFAULT_RJ}"
    fi
    # Bake rpaths so the installed dylibs resolve @rpath/libvulkan (LunarG SDK)
    # and each other WITHOUT DYLD_LIBRARY_PATH — macOS SIP strips DYLD_* across
    # /bin/bash and friends, which silently broke plugin dlopen under ctest.
    [ -n "${VULKAN_SDK:-}" ] || { echo "VULKAN_SDK not set — source the LunarG setup-env.sh first" >&2; exit 1; }
    PLATFORM_FLAGS="$PLATFORM_FLAGS -DCMAKE_MACOSX_RPATH=ON -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON -DCMAKE_INSTALL_RPATH=$VULKAN_SDK/lib;@loader_path"
    # Deployment floor. Unset, CMake stamps the dylibs with the SDK's own
    # version (minos 26.0 on an Xcode 17 box) and the redistributable bundle
    # refuses to launch on anything older. 13.0 is Qt's own floor (the Qt
    # 6.11.2 kit is built minos 13.0; MoltenVK ships 12.0), so it costs
    # nothing and is the lowest we can honestly claim.
    PLATFORM_FLAGS="$PLATFORM_FLAGS -DCMAKE_OSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET:-13.0}"
else
    # $ORIGIN so the INSTALLED Ogre libraries find their siblings beside
    # themselves, with no LD_LIBRARY_PATH and no help from the consumer.
    #
    # WHY THIS IS NOT OPTIONAL (found 2026-09-03): DT_RUNPATH is NOT transitive.
    # A consumer's RUNPATH resolves the libraries the CONSUMER names, not the
    # ones those libraries name in turn. libOgreNextHlmsPbs has always NEEDED
    # libOgreNextMain and could never resolve it on its own — it only ever
    # worked because Jahshaka links Main directly too, so it was already in the
    # loaded set by SONAME. That accident broke the moment HlmsPbs gained a
    # NEEDED on libOgreNextPlanarReflections (the component pin below): every
    # already-built binary that did not also link the new library failed at
    # startup with "cannot open shared object file". $ORIGIN removes the whole
    # class of problem instead of the one instance of it.
    #
    # $ORIGIN/.. is for lib/OGRE-Next/*.so (RenderSystem_Vulkan and friends),
    # which are dlopen'd from a subdirectory and need to reach lib/ above them.
    # $ORIGIN/../lib is for the build tree's own bin/ (OGRE_SAMPLES=1: build/bin
    # beside build/lib). Single quotes: $ORIGIN must reach the linker literally,
    # not be expanded by this shell. The build tree takes the same RPATH at LINK
    # time (CMAKE_BUILD_WITH_INSTALL_RPATH, below: URGENT #175) - never an
    # absolute build dir that the install then NUL-pads over in place.
    PLATFORM_FLAGS="-DCMAKE_INSTALL_RPATH=\$ORIGIN;\$ORIGIN/..;\$ORIGIN/../lib -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON"
fi

[ -f "$SRC/CMakeLists.txt" ] || {
    echo "Ogre source not found at $SRC — run: git submodule update --init thirdparty/ogre-next" >&2
    exit 1
}

# --- The source must be OUR fork, not upstream -------------------------------
# There is no patch stack any more (2026-09-22): the 88 numbered patches became 26
# file-family commits on the fork's `jahshaka` branch, proven byte-identical to the
# applied stack (SPECS/OGRE_FORK_DESIGN.md; docs/OGRE_BUILD.md carries the
# NUMBER -> commit index for the comments across the tree that still cite numbers).
# An engine change is now a commit on `jahshaka` plus a pin bump here; an upstream
# bump is `git fetch upstream && git merge upstream/master` ON `jahshaka`, where git
# resolves the conflicts a patch replay used to fail at.
#
# THE ONE MISTAKE THIS SCRIPT STILL HAS TO REFUSE: building a commit that does NOT
# carry our work — upstream's `master`, or a submodule left detached at the old pin
# after a bad merge. It compiles, links, installs, runs, and renders a different
# picture, with no other symptom (the ABI cookie cannot see it: same Ogre version,
# same options). So HEAD must be a DESCENDANT of the conversion tag.
ANCHOR_TAG=jahshaka-stack-v1
ANCHOR_SHA=c290052ded9ca202f333239a0cb263c1c04cb71e   # what $ANCHOR_TAG points at
anchor="$(git -C "$SRC" rev-parse -q --verify "refs/tags/$ANCHOR_TAG^{commit}" || true)"
[ -n "$anchor" ] || anchor="$(git -C "$SRC" rev-parse -q --verify "$ANCHOR_SHA^{commit}" || true)"
[ -n "$anchor" ] || {
    echo "This ogre-next checkout has neither the tag $ANCHOR_TAG nor the commit it names," >&2
    echo "so it cannot be our fork. Fetch it:" >&2
    echo "  git -C $SRC fetch --tags https://github.com/jahshaka/ogre-next.git jahshaka" >&2
    exit 1
}
if ! git -C "$SRC" merge-base --is-ancestor "$anchor" HEAD 2>/dev/null; then
    echo "REFUSING TO BUILD: $SRC is at $(git -C "$SRC" rev-parse --short HEAD), which is NOT a" >&2
    echo "descendant of $ANCHOR_TAG ($(echo "$ANCHOR_SHA" | cut -c1-9)) — i.e. it does not carry Jahshaka's" >&2
    echo "engine work. That is almost always a submodule checked out on upstream's master, or" >&2
    echo "one left behind by a merge. Put it on the pin the superproject records:" >&2
    echo "  git -C $REPO_ROOT submodule update --init thirdparty/ogre-next" >&2
    exit 1
fi
echo "Ogre source: $(git -C "$SRC" rev-parse --short HEAD) (fork jahshaka, descendant of $ANCHOR_TAG)"

# --- Configure + build + install --------------------------------------------
# The component set is pinned EXPLICITLY (every OGRE_BUILD_COMPONENT_* that the
# pin defines) so the install is reproducible on every box. It used to name only
# three, and the rest rode upstream defaults -- two of which are machine
# dependent: OVERLAY is a cmake_dependent_option on FREETYPE_FOUND and DEAR_IMGUI
# on DearImgui_FOUND, so a box without libfreetype-dev silently produced a
# different install. OVERLAY is ON by decision (STATS_OVERLAY_SPEC.md D1,
# 2026-09-05): the stats overlay + engine-drawn loading cover use it. That makes
# freetype a HARD dependency of this build -- the guard below fails loudly on a
# box without it, because cmake_dependent_option would otherwise silently force
# the component OFF and produce a different install (the exact machine-dependence
# this explicit pin exists to prevent). Runtime: libOgreNextOverlay NEEDS
# libfreetype.so.6 (DebugFont is type=truetype, rasterised at load).
# PLANAR_REFLECTIONS is ours (mirrors / glossy floors); note it is #ifdef-ed
# INSIDE OgreHlmsPbs.h, so it changes HlmsPbs's member layout -- consumers MUST
# recompile after a flip. generateAbiCookie() does not hash component defines,
# so nothing catches a stale consumer at runtime; we rely on CMake's -MD depfiles
# tracking the installed OgreBuildSettings.h (do not make those includes SYSTEM).
#
# OGRE_SHADER_COMPILATION_THREADING_MODE=2 (SPECS/THREADING_ADOPTION_SPEC.md P1)
# turns Ogre's MULTITHREADED SHADER/PSO COMPILATION on. It is not a performance
# knob with a default we happen to disagree with -- upstream's mode 1 (the
# default) enables the threaded path only via compiler TLS, and only when
# OGRE_STATIC is true (ogre-next/CMakeLists.txt:446-449). We build SHARED, so
# mode 1 means "off", for ever, on every platform: VulkanRenderSystem::
# supportsMultithreadedShaderCompilation() returns false, the parallel Hlms
# compile queue never starts, and HlmsDiskCache::applyTo runs single-threaded.
# Mode 2 drops the backwards-compatible tid-less overloads instead of using TLS
# -- API we use nowhere (our two Hlms subclasses, ScenePbs and HlmsAtom, are
# written against mode 2's tid-carrying virtuals, and our one HlmsListener
# overrides only hooks both modes declare), which is what makes the flip free.
#
# PLATFORM-NEUTRAL ON PURPOSE: it belongs in this shared arg list, not in
# PLATFORM_FLAGS. macOS runs the same VulkanRenderSystem through MoltenVK and
# is in exactly the same shared-build situation, and so is MSVC.
#
# MEASURED RESIDUAL, recorded here because this flag is what creates it.
# ThreadSanitizer over an INSTRUMENTED Ogre (built once for this purpose, 2026-09-06)
# reports exactly one race in the parallel compile path: two
# ParallelHlmsCompileQueue threads inside Hlms::compileShaderCode -> gp->load()
# -> ResourceManager::_notifyResourceLoaded, both doing `mMemoryUsage += size`.
# `mMemoryUsage` is an Ogre::AtomicScalar whose operator+= is guarded by
# OGRE_AUTO_MUTEX -- a NO-OP at OGRE_THREAD_SUPPORT 0, which is what upstream's
# default (and our install) uses. So it is a genuine unsynchronised counter, by
# design: compileShaderCode holds msGlobalMutex only around createProgram, and
# the compile itself runs outside it, which is the entire point.
# CONSEQUENCE, bounded: mMemoryUsage feeds only ResourceManager::checkUsage(),
# whose branch is gated on mMemoryBudget -- SIZE_MAX by default, and Jahshaka
# never calls setMemoryBudget. Nothing reads the counter for a decision, so the
# cost is bookkeeping drift, not a crash or a leak. If a memory budget is ever
# set, this becomes real and the fix is upstream's (a std::atomic counter, or
# OGRE_THREAD_SUPPORT).
#
# THE FLIP CHANGES THE ABI. generateAbiCookie() hashes both threading macros
# (OgreAbiUtils.h:72-81), so a Studio compiled against the old
# OgreBuildSettings.h and linked against a mode-2 engine ABORTS at Root
# construction -- loud, not silent. On Linux and macOS the -MD depfiles track
# the installed header (Studio's cmake/IncludeOgre.cmake adds Ogre's include
# dirs deliberately NOT as SYSTEM), so `cmake --build` after this script picks
# the rebuild up by itself. EVERY TREE MUST RE-RUN THIS SCRIPT after pulling the
# commit that added the flag.
#
# OGRE_CONFIG_ENABLE_FINE_LIGHT_MASK_GRANULARITY=ON (LIGHT MASKS / lighting
# channels: "this light only affects these objects"). Upstream's option
# (ogre-next/CMakeLists.txt:573) defaults FALSE, which sets
# OGRE_NO_FINE_LIGHT_MASK_GRANULARITY=1 in OgreBuildSettings.h and COMPILES THE
# WHOLE FEATURE OUT: Light::setLightMask and MovableObject::setLightMask still
# exist and still store, but nothing ever reads them -- HlmsPbs never writes the
# mask into the light buffers (OgreHlmsPbs.cpp:2566/2644/2723/2832) nor the
# object's mask into the per-draw const buffer (:3685), ForwardPlusBase never
# writes it into the global light list (OgreForwardPlusBase.cpp:207), and the
# hlms_fine_light_mask / hlms_forwardplus_fine_light_mask shader properties are
# never set, so the generated shaders contain no test at all. The API is a
# silent no-op. ON makes it real, for BOTH light paths: forward (directional +
# shadow-casting + area approx + area LTC, HlmsPbs::setFineLightMaskGranularity)
# and Forward+ clustered (ForwardPlusBase::setFineLightMaskGranularity) -- both
# default to true once compiled in.
#
# COST, measured at the pin and bounded by construction: the light-buffer layout
# does NOT change (the mask rides the unused .w of each light's view-space
# position, and the ++ that skips it is compiled either way, see the #if blocks
# above), so no buffer grows and no upload gets bigger. The per-draw const
# buffer word at OgreHlmsPbs.cpp:3685 is likewise already reserved. What the
# flag adds is one uint AND-test per light per pixel inside the lighting loops,
# and only in the shader VARIANTS that get the property -- which is all of them
# while granularity is on. Upstream's own option text says the impact "may vary
# (may be slower, may be faster if you filter a lot of lights)".
#
# DEFAULTS ARE ALL-ON, so enabling changes no pixels: MovableObject's light mask
# is born 0xFFFFFFFF (OgreMovableObject.cpp:60 msDefaultLightMask, actually
# consulted at OgreObjectDataArrayMemoryManager.cpp:138 -- unlike query flags,
# whose msDefaultQueryFlags is dead code at this pin) and so is every Light's.
# `0xFFFFFFFF & 0xFFFFFFFF != 0` for every pair, so every light keeps affecting
# every object until somebody masks something. There are NO reserved bits in the
# light mask -- all 32 are ours.
#
# THIS FLIP IS NOT IN THE ABI COOKIE. generateAbiCookie() (OgreAbiUtils.h:58-98)
# hashes the two threading macros but NOT OGRE_NO_FINE_LIGHT_MASK_GRANULARITY --
# exactly like the component defines noted above. And the macro DOES change
# member layout: it adds `bool mFineLightMaskGranularity` to both HlmsPbs
# (OgreHlmsPbs.h:228) and ForwardPlusBase (OgreForwardPlusBase.h:154). So a
# consumer compiled against the old OgreBuildSettings.h and linked against a
# flag-ON engine is SILENTLY mismatched, not loudly aborted. What saves us is
# the same thing that saves the component pins: Studio's cmake/IncludeOgre.cmake
# adds Ogre's include dirs deliberately NOT as SYSTEM, so the -MD depfiles track
# the installed OgreBuildSettings.h and `cmake --build` rebuilds every Ogre-
# including TU by itself after this script re-runs. EVERY TREE MUST RE-RUN THIS
# SCRIPT after pulling the commit that added this flag -- and unlike the
# threading flag, forgetting is not self-announcing.
# Ogre's own 2.0 samples (Sample_PbsMaterials, Sample_LocalCubemaps, ...) are
# OFF by default, FOREVER: nothing in Studio links them, and they cost ~40 s and
# a few hundred MB in EVERY tree and EVERY worktree (the engine build is
# per-tree, owner decree 2026-09-06). Opt in with OGRE_SAMPLES=1 in the ONE tree
# doing side-by-side comparison work -- see SPECS/OGRE_SAMPLES_TAB_SPEC.md §7.
#   OGRE_SAMPLES=1 ./irisgl/scripts/build-ogre.sh
# Binaries land in $SRC/build/bin beside the generated resources2.cfg/plugins.cfg,
# whose paths point at the SOURCE tree -- so they must be run with that directory
# as the cwd, and they are NOT installed: OGRE_INSTALL_SAMPLES defaults TRUE
# upstream and would copy binaries + media into the prefix this script prunes.
# Missing SDL2 does not fail the build (Samples/2.0/CMakeLists.txt:15-18 prints
# "Could not find dependency for samples: SDL2" and skips), which is what makes
# the flag safe on the no-Homebrew macOS toolchain.
SAMPLE_FLAGS="-DOGRE_BUILD_SAMPLES2=OFF"
if [ "${OGRE_SAMPLES:-0}" = "1" ]; then
    echo "OGRE_SAMPLES=1: building Ogre's 2.0 samples into $SRC/build/bin (not installed)."
    SAMPLE_FLAGS="-DOGRE_BUILD_SAMPLES2=ON -DOGRE_INSTALL_SAMPLES=OFF -DOGRE_INSTALL_SAMPLES_SOURCE=OFF"
fi

# VULKAN, NULL AND NOTHING ELSE, ON EVERY PLATFORM (D6-FORK-TOOLING, audit V2-D F17).
# Vulkan is the engine's only renderer and NULL is the headless one; the GL3Plus
# render system used to be built and installed on Linux although nothing could
# select it (the engine's Backend enum is gone), and OGRE_BUILD_TOOLS installed
# OgreMeshTool and OgreCmgenToCubemap, which nothing runs (assets are baked by
# irisgl's own importer). Both OFF: a smaller build dir and install per tree,
# and the fewer upstream files compiled, the fewer an upstream merge can break.
RENDERER_FLAGS="-DOGRE_BUILD_RENDERSYSTEM_GL3PLUS=OFF -DOGRE_BUILD_RENDERSYSTEM_VULKAN=ON -DOGRE_BUILD_TOOLS=OFF"

# Compiler cache when installed (2026-09-11): each tree builds its own Ogre, so a shared
# ccache turns every tree's build after the first into cache hits - ONLY IF NO COMPILE
# LINE NAMES THE TREE (URGENT #175, measured 2026-11-23: a fresh tree's fork build hit
# 1 of 478, spikes/audit-fixes/B11-ccache-175.txt). ccache's base_dir (~/Developer)
# rewrites a path relative to the compiler's cwd, and ninja's cwd is the PHYSICAL
# spelling (/mnt/work/...), so every path became ../(x11)/home/.../worktrees/<tree>/...
# The launcher runs ccache with PWD = the build dir in its ~/Developer spelling (the
# Studio build's own launcher, CMakeLists.txt "env PWD"), and -ffile-prefix-map takes
# the source dir out of __FILE__ and the debug info (comp_dir too).
CCACHE_FLAGS=""
if command -v ccache >/dev/null 2>&1 && [ "${JAH_NO_CCACHE:-0}" != "1" ]; then
    CCACHE_FLAGS="-DCMAKE_C_COMPILER_LAUNCHER=/usr/bin/env;PWD=$SRC/build;ccache -DCMAKE_CXX_COMPILER_LAUNCHER=/usr/bin/env;PWD=$SRC/build;ccache"
fi
PREFIX_MAP_FLAGS="-DCMAKE_C_FLAGS=-ffile-prefix-map=$SRC/= -DCMAKE_CXX_FLAGS=-ffile-prefix-map=$SRC/="

# GPU TIMESTAMPS (was fork 1a81f866a+1bccc3f93 (was 0027), now the fork's M03 commit) — DEV BUILDS
# ONLY, the first of the two
# off-switches the owner asked for (RENDER_LOOP_MONITOR_SPEC D3, 2026-09-12).
# Without it the Vulkan render system's initGPUProfiling /
# beginGPUSampleProfile / endGPUSampleProfile compile to upstream's empty stubs
# byte for byte: no query pool type, no extra members, nothing to switch off at
# runtime because nothing is there. A production or packaging build sets
# JAH_PRODUCTION=1 and gets exactly upstream's behaviour. (The SECOND
# off-switch is at runtime: even in a dev build no query pool is created until
# a Ctrl+F4 capture starts, and it is destroyed when the capture stops.)
GPU_TIMESTAMP_FLAGS="-DJAH_GPU_TIMESTAMPS=ON"
if [ "${JAH_PRODUCTION:-0}" = "1" ]; then
    echo "JAH_PRODUCTION=1: building Ogre WITHOUT GPU timestamp sampling (upstream stubs)."
    GPU_TIMESTAMP_FLAGS="-DJAH_GPU_TIMESTAMPS=OFF"
fi

cmake -S "$SRC" -B "$SRC/build" -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo $CCACHE_FLAGS $PREFIX_MAP_FLAGS $GPU_TIMESTAMP_FLAGS \
  -DCMAKE_INSTALL_PREFIX="$PREFIX" \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DOGRE_SHADER_COMPILATION_THREADING_MODE=2 \
  -DOGRE_CONFIG_ENABLE_FINE_LIGHT_MASK_GRANULARITY=ON \
  $PLATFORM_FLAGS $RENDERER_FLAGS \
  -DOGRE_VULKAN_WINDOW_NULL=ON \
  -DOGRE_BUILD_COMPONENT_HLMS_PBS=ON -DOGRE_BUILD_COMPONENT_HLMS_UNLIT=ON \
  -DOGRE_BUILD_COMPONENT_SCENE_FORMAT=ON \
  -DOGRE_BUILD_COMPONENT_PLANAR_REFLECTIONS=ON \
  -DOGRE_BUILD_COMPONENT_ATMOSPHERE=ON -DOGRE_BUILD_COMPONENT_MESHLODGENERATOR=ON \
  -DOGRE_BUILD_COMPONENT_PROPERTY=ON -DOGRE_BUILD_COMPONENT_OVERLAY=ON \
  -DOGRE_BUILD_COMPONENT_PAGING=OFF -DOGRE_BUILD_COMPONENT_VOLUME=OFF \
  -DOGRE_BUILD_COMPONENT_DEAR_IMGUI=OFF \
  $SAMPLE_FLAGS -DOGRE_BUILD_TESTS=OFF

# libshaderc gotcha: a missing dep silently drops the Vulkan RenderSystem while
# configure still exits 0. Fail loudly instead.
grep -q "RenderSystem_Vulkan" "$SRC/build/build.ninja" || {
    echo "Vulkan RenderSystem was NOT configured — check dependencies (libshaderc-dev?)." >&2
    exit 1
}

# And the reverse: a STALE CMake cache in $SRC/build keeps a render system this
# script no longer asks for (a -D that is not passed is not unset). Fail loudly.
if grep -q "RenderSystem_GL3Plus" "$SRC/build/build.ninja"; then
    echo "GL3Plus is still configured in $SRC/build — a stale cache from before it was switched" >&2
    echo "off. Delete $SRC/build and re-run this script." >&2
    exit 1
fi

# Same class of silent-drop guard for the PlanarReflections component: it is
# OFF by default upstream, and without it HlmsPbs compiles a different layout
# and OgrePlanarReflections.cpp will not build.
grep -q "OgreNextPlanarReflections" "$SRC/build/build.ninja" || {
    echo "PlanarReflections component was NOT configured — the explicit component pin above did not take." >&2
    exit 1
}

# Overlay is a cmake_dependent_option on FREETYPE_FOUND: -DOVERLAY=ON on a box
# without freetype dev headers is SILENTLY forced OFF at configure. Fail loudly
# (STATS_OVERLAY_SPEC.md D1 makes the component load-bearing).
grep -q "OgreNextOverlay" "$SRC/build/build.ninja" || {
    echo "Overlay component was NOT configured — freetype missing? (libfreetype-dev / vendored freetype required)." >&2
    exit 1
}

# THE BUILD's PLACE AND WIDTH (BUILD-PLACE-1; URGENT #66: two ninjas in one build dir lose its .ninja_deps; the lead's
# ruling 25): the build runs under the box's build-slot.sh --run - its place held for the build's life only (at most two
# builds on the box, one ninja a build dir), the box's measured width and ninja's load throttle appended to `cmake --build`.
# The lead repo's tool, found as Studio's rig.sh finds the box root: JAH_LEAD_ROOT, else the user's own ~/Developer.
# Outputs of targets the configure no longer has (a component switched off: GL3Plus,
# the tools) stay in the build dir for ever otherwise — 63 MB of them per tree when
# GL3Plus went (D6-FORK-TOOLING). Ninja knows exactly which they are: its cleandead
# runs under the same place (it rewrites the build dir's .ninja_log).
SLOT="${JAH_LEAD_ROOT:-$(getent passwd "$(id -u)" | cut -d: -f6)/Developer}/scripts/lead/build-slot.sh"
[ -f "$SLOT" ] || { echo "no build-slot.sh at $SLOT - the box's lead tools place every build (JAH_LEAD_ROOT)" >&2; exit 2; }
TREE="$(git -C "$REPO_ROOT" rev-parse --show-superproject-working-tree)"   # (the Studio tree whose lane builds: git's answer)
TREE="$(one_spelling "${TREE:-$REPO_ROOT}")"
bash "$SLOT" "$TREE" --build "$SRC/build" --run \
    bash -c 'cmake --build "$0" "$@" && ninja -C "$0" -t cleandead > /dev/null' "$SRC/build"
# `cmake --install` overwrites, it never REMOVES: a component switched off (or
# a rename upstream) leaves its old .so behind for ever, and an orphan that no
# longer has its dependencies installed beside it fails the gate below with a
# problem nobody has. The build has succeeded by this point, so the shared
# prefix is safe to prune — this script owns it.
rm -f "$PREFIX"/lib/libOgreNext*.so* "$PREFIX"/lib/OGRE-Next/*.so*
cmake --install "$SRC/build" > /dev/null
# ...and the same for every other file: a header the fork deleted (IrradianceFieldRaster.h),
# a tool no longer built, a GL3Plus library stays behind unless something removes it. The
# manifest is the list of what this install IS; anything else under include/, lib/ and bin/
# is an orphan. (Deleting include/ wholesale before installing would do it too, but would
# touch every header's mtime and make every consumer recompile every Ogre TU.)
# The prefix as CMake spells it in the manifest (from the cache; a trailing slash in
# OGRE_PREFIX would otherwise make every path read as an orphan - prune-ogre-install.sh).
_ip="$(sed -n 's/^CMAKE_INSTALL_PREFIX:[A-Z]*=//p' "$SRC/build/CMakeCache.txt")"
"$REPO_ROOT/scripts/prune-ogre-install.sh" "${_ip:-$PREFIX}" "$SRC/build/install_manifest.txt"
unset _ip

# MULTITHREADED SHADER COMPILATION, on the INSTALL side (THREADING_ADOPTION_SPEC
# P1, gate G1-a). Same class of guard as the three above, and it needs to be at
# least as loud: a STALE CMake CACHE keeps mode 1 while everything still
# configures, builds, installs and RUNS. Nothing goes red — the editor simply
# compiles its shaders on one core for ever, and the whole phase evaporates
# silently. The installed header is the only honest witness (the CMake option is
# translated into these two macros at ogre-next/CMakeLists.txt:445-453), so read
# it rather than the cache.
_bs="$PREFIX/include/OGRE-Next/OgreBuildSettings.h"
[ -f "$_bs" ] || { echo "OgreBuildSettings.h missing from $PREFIX/include/OGRE-Next — the install did not land." >&2; exit 1; }
if grep -qE '^[[:space:]]*#define[[:space:]]+OGRE_SHADER_THREADING_BACKWARDS_COMPATIBLE_API' "$_bs"; then
    echo "OGRE_SHADER_THREADING_BACKWARDS_COMPATIBLE_API is STILL defined in $_bs —" >&2
    echo "the -DOGRE_SHADER_COMPILATION_THREADING_MODE=2 argument above did not take." >&2
    echo "Almost always a stale CMake cache in $SRC/build: delete it and re-run this" >&2
    echo "script. Do NOT ignore this — the build would otherwise succeed and run with" >&2
    echo "single-threaded shader compilation (SPECS/THREADING_ADOPTION_SPEC.md P1)." >&2
    exit 1
fi

# FINE LIGHT MASK GRANULARITY, on the INSTALL side (light masks / lighting
# channels). Strictly louder than the threading guard above, because this flag
# is NOT in the ABI cookie (see the long note beside the configure line): a
# stale cache, or a tree that simply never re-ran this script, produces an
# engine where Light::setLightMask and MovableObject::setLightMask compile,
# link, run, and store — and are read by nothing. Every light keeps lighting
# every object, the editor's channel checkboxes do nothing at all, and the only
# symptom is a feature that quietly is not there. The installed header is the
# only honest witness (ogre-next/CMake/ConfigureBuild.cmake:156-157 is what
# translates the option into this macro).
if ! grep -qE '^[[:space:]]*#define[[:space:]]+OGRE_NO_FINE_LIGHT_MASK_GRANULARITY[[:space:]]+0' "$_bs"; then
    echo "OGRE_NO_FINE_LIGHT_MASK_GRANULARITY is not 0 in $_bs —" >&2
    echo "the -DOGRE_CONFIG_ENABLE_FINE_LIGHT_MASK_GRANULARITY=ON argument above did not" >&2
    echo "take. Almost always a stale CMake cache in $SRC/build: delete it and re-run" >&2
    echo "this script. Do NOT ignore this — the build would otherwise succeed and run" >&2
    echo "with light masks silently compiled out (setLightMask becomes a no-op, and" >&2
    echo "every per-object lighting channel in the editor stops filtering anything)." >&2
    grep -n "FINE_LIGHT_MASK" "$_bs" >&2 || true
    exit 1
fi
unset _bs

# The Overlay component again, on the INSTALL side. The configure-time grep
# above cannot see an install-side prune or a rename, and the whole point of the
# guard is that a missing libOgreNextOverlay is otherwise indistinguishable from
# a working install until the editor silently stops drawing its loading cover.
# (Studio's cmake/IncludeOgre.cmake refuses to configure without it too; this is
# the half that fires on the machine that BUILT the engine.)
ls "$PREFIX"/lib/libOgreNextOverlay.so* > /dev/null 2>&1 ||
ls "$PREFIX"/lib/libOgreNextOverlay*.dylib > /dev/null 2>&1 || {
    echo "libOgreNextOverlay was configured and built but is NOT in $PREFIX/lib —" >&2
    echo "the install step dropped it. The stats overlay and the engine-drawn" >&2
    echo "loading cover (SPECS/STATS_OVERLAY_SPEC.md) cannot work without it." >&2
    exit 1
}

# Self-containment gate. Every installed Ogre library must resolve its OWN
# dependencies in a clean environment (see the $ORIGIN note above): if this
# fails, binaries built against the install start failing at load time in ways
# that look like anything but a linker problem.
if [ "$(uname -s)" != "Darwin" ] && command -v ldd > /dev/null 2>&1; then
    missing=0
    for so in "$PREFIX"/lib/libOgreNext*.so.* "$PREFIX"/lib/OGRE-Next/*.so.*; do
        [ -f "$so" ] || continue
        n=$(env -u LD_LIBRARY_PATH ldd "$so" 2>/dev/null | grep -c "not found" || true)
        [ "$n" = "0" ] || { echo "UNRESOLVED deps in $(basename "$so"):" >&2
                            env -u LD_LIBRARY_PATH ldd "$so" | grep "not found" >&2
                            missing=$((missing + n)); }
    done
    [ "$missing" = "0" ] || {
        echo "Installed Ogre libraries do not resolve without LD_LIBRARY_PATH — the \$ORIGIN" >&2
        echo "install RPATH did not take. Do NOT paper over this with LD_LIBRARY_PATH." >&2
        exit 1
    }
fi

# THE INSTALL NAMES ITS SOURCE (TESTING-DEBTS-1 T12; D6-FORK-TOOLING): the fork commit this
# install was built from, then `dirty` when the checkout had uncommitted edits, then
# `buildsettings <sha256 of the installed OgreBuildSettings.h>` — the build options Ogre's own
# ABI cookie does not hash (it covers the two threading macros only; the component switches
# and the fine-light-mask flag change member layouts silently, see above). Written LAST (a
# build that failed above leaves the previous record, or none). Two readers refuse a mismatch:
# Studio's CONFIGURE (cmake/OgreInstallStamp.cmake: the install must be the ogre-next checkout
# and its header the one recorded) and Studio's gate (scripts/gate_runlog.py fork_pin_problem:
# the checkout and the install must be the PIN) — a stale install compiled media the pin's
# shaders no longer match (REFLECT-MOVERS-1: 76 reds).
{ git -C "$SRC" rev-parse HEAD
  [ -z "$(git -C "$SRC" status --porcelain --untracked-files=no)" ] || echo "dirty"
  if command -v sha256sum > /dev/null 2>&1; then _bs_sum=$(sha256sum "$PREFIX/include/OGRE-Next/OgreBuildSettings.h")
  else _bs_sum=$(shasum -a 256 "$PREFIX/include/OGRE-Next/OgreBuildSettings.h"); fi
  echo "buildsettings ${_bs_sum%% *}"; } > "$PREFIX/BUILT_FROM"

echo "Ogre-Next installed to $PREFIX (built from $(head -1 "$PREFIX/BUILT_FROM" | cut -c1-9))"
