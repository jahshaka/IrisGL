#pragma once
// THE TRACED REFLECTION's HAND-OVER - engine-neutral values, one subject (ENGINE-HEADERS-1: split from Types.h by
// declaration name). NOTHING here may reference Ogre, Qt or GL; a new subject is a new header, never an append here.

namespace jahshaka { namespace engine {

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

}}  // namespace jahshaka::engine
