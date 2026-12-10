#pragma once
// THE ENGINE's PLANAR TYPES - engine-neutral values, one subject (ENGINE-HEADERS-1: split from Types.h by
// declaration name). NOTHING here may reference Ogre, Qt or GL; a new subject is a new header, never an append here.
#include "jahshaka/engine/Math.h"

namespace jahshaka { namespace engine {

// ---- Planar reflections (scene-level, PLANAR_REFLECTIONS_SPEC.md) ----
/// Mirrors and glossy floors. A node marked a *reflector* (Scene::setNodePlanarReflector)
/// contributes a world-space reflection PLANE derived from its own flat geometry;
/// surfaces lying on such a plane, and within 20 degrees of its normal, sample a
/// re-render of the scene from the mirrored camera.
///
/// THE COST IS A WHOLE EXTRA SCENE RENDER PER ACTIVE PLANE, every frame — plus a
/// private shadow atlas render when `shadows` is on. A scene may hold any number of
/// reflectors; only `budget` of them (the ones on screen, nearest first) render.
/// budget == 0 disables the feature completely and costs nothing at all.
/// THE REFLECTION's HAND-OVER and its FEATHER, the only copies of them. The specular lobe has TWO estimators of ONE
/// quantity: the traced reflection and the gather's rough-specular lobe. `kRayReflectHandover` is the PERCEPTUAL
/// roughness where the first hands the lobe to the second: the trace's confidence runs from full at `handover -
/// kRayReflectFeather` to zero at `handover + kRayReflectFeather` (no ray above that: a COST bound), the gather's lobe
/// owns it whole from `handover - kRayReflectFeather` up. No on/off and no quality trade: a surface above it still
/// reflects, through the lobe. THE ENGINE's NUMBER, never the document's (a World row until SSR-CUTOFF-REMOVE: a dial
/// moving where the picture changes estimator is a switch on a material continuum); a tier column when the headset's
/// ray budget asks. A measurement moves it through the arm `reflect.handover` (kArms: its default is this constant).
/// ITS BITS ARE THE ONES EVERY SCENE WAS DRAWN WITH: 0.4 as the row's per cent reached the engine (40 x 0.01f, one ulp
/// under the literal 0.4f), so moving it into the engine moved no picture. The FEATHER says only that the hand-over is
/// SMOOTH: 0.1 is about two and a half times the +-0.04 a roughness map's 8-bit quantisation moves a neighbour by.
/// IN THE PUBLIC HEADER so that what reasons about the band reads the shipped numbers (document.material_defaults).
constexpr float kRayReflectHandover = 40 * 0.01f;
constexpr float kRayReflectFeather = 0.1f;

struct PlanarReflectionParams {
    /// Active reflection planes, 0..8 (0 = off). CHANGING THIS RECOMPILES SHADERS:
    /// the count is baked into the PBS shader as a property, not passed as a
    /// uniform. Pushing the same value again is free.
    int      budget = 0;
    /// Edge of each plane's square render target, 256..2048 (rounded to a power
    /// of two). Memory is budget x resolution^2 x 4 bytes x 4/3 (the mip chain),
    /// allocated whether or not the planes are visible.
    unsigned resolution = 512;
    /// Mip chain on the reflection targets. Mips ARE how glossiness works — the
    /// shader samples at roughness * numMips. Without them a rough floor
    /// reflects as sharply as a mirror. Free to leave on.
    bool     mipmaps = true;
    /// Shadows inside the reflections. Costs a private shadow atlas per plane,
    /// at HALF the scene's shadow resolution, allocated up front.
    bool     shadows = false;
    /// THE MIRROR'S TARGET IS THE CHAIN'S TARGET (DRAG-1, RENDER_AUDIT ON-3).
    /// A planar reflection is a SCENE RENDER with no tonemapper of its own, so
    /// its render target has to be able to hold what the scene emits: with the
    /// main chain at RGBA16F (`PostFxDesc::hdr`) and the mirror at 8-bit sRGB,
    /// every radiance above 1.0 inside a mirror was CLIPPED and every dark
    /// reflection carried 8-bit steps the same surface does not show outside
    /// the mirror — banding by construction, and the reason a bright window or
    /// a lamp reflected flat white. It follows the chain rather than being its
    /// own dial for the same reason the probe captures' HDR follows the quality
    /// row: two switches for one picture is one switch too many. Costs 2x the
    /// reflection RTT's memory (a 1024-square slot: 4 MB against 2).
    bool     hdr = false;
    /// Full lighting update for each reflection camera. Off is faster and rarely
    /// visibly different (Ogre's own words); on is what "maximum realness" means.
    bool     accurateLighting = true;
    /// World-space distance over which a surface's reflection fades out as it
    /// leaves the plane, and the radius within which a surface may be matched to
    /// a plane at all. Small values keep a floor's reflection on the floor.
    float    maxDistance = 2.0f;
    /// Clear colour of the reflection render (what shows where the scene has no
    /// geometry and no sky). Normally the view's background.
    Colour   background = Colour(0.0f, 0.0f, 0.0f, 1.0f);

    bool operator==(const PlanarReflectionParams &o) const {
        return budget == o.budget && resolution == o.resolution && mipmaps == o.mipmaps &&
               shadows == o.shadows && hdr == o.hdr && accurateLighting == o.accurateLighting &&
               maxDistance == o.maxDistance && background == o.background;
    }
    bool operator!=(const PlanarReflectionParams &o) const { return !(*this == o); }
};

}}  // namespace jahshaka::engine
