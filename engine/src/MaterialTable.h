#pragma once
// THE MATERIAL TABLE (PHOTON-S1 c; SPECS/PHOTON_S1_DESIGN.md (c) and the lead's ruling of 2026-12-19): ONE row a PBS
// material word, for every ray reader. The ray reads THE SAME record the raster shades with - HlmsPbs's own 272-byte
// `Material` (the fork's 500.Structs_piece_vs_piece_ps.any; HlmsPbsDatablock::uploadToConstBuffer writes it), copied
// byte for byte at PBS's own upload (the datablock's change: no per-frame rebuild; OgreMaterialTable.cpp) - plus what
// the raster has from elsewhere: each map's LOGICAL array id (the scene texture table, TextureTable.h; the slice is in
// the record) and the PERMUTATION facts a reader needs to decode the record, which HlmsPbs keeps in the shader's
// properties, not the record (the lead's ruling: a ray has no permutation, so the row must decode ALONE).
//
// AN UNLIT MATERIAL HAS A ROW TOO (its word: kUnlitWordBit): the record of a surface that reflects nothing and emits its
// colour (unlitMaterialRow), so a reader decodes it like any other and gets that colour as emitted light alone.
//
// THE ROW, 352 bytes (22 vec4), indexed by materialRowOf(the word GpuInstance::raster.x, the pool's slots):
//   words  0-67  the PBS record's slot, 272 bytes: the 270 bytes PBS uploads (HlmsPbsDatablock::MaterialSizeInGpu:
//                60 floats and the 15 maps' uint16 slices) as it uploaded them, then 2 bytes of zero (the shader's
//                struct reads 16 slices; the 16th is the slot's alignment);
//   words 68-83  per PBS map (PbsTextureTypes order, 15 maps) its pool's logical array id, kMaterialNoArray none;
//                word 83 (a 16th map) is always none;
//   word  84     the permutation flags (kPerm* below);
//   words 85-86  the uv set of each of the 14 uv-sourced maps (NUM_PBSM_SOURCES), 4 bits each, map i at
//                word 85 + i / 8, bits 4 (i % 8);
//   word  87     each map's address mode (PbrParams::AddressMode's values: wrap, clamp, mirror, border), 2 bits, map i at bits 2 i.
// WHAT A READER OF THE RECORD MUST KNOW (HlmsPbsDatablock::uploadToConstBuffer, the fork):
//   - kD (words 4-6) is the diffuse colour / pi (setDiffuse), and IN THE Transparent AND Refractive MODES IT IS
//     PRE-MULTIPLIED BY alpha^2 at upload (alpha = word 15, the transparency); F0 (words 12-14) is pre-multiplied by
//     alpha in those modes unless the workflow is Metallic. decodeMaterialRow undoes both.
//   - word 7 is the alpha test's THRESHOLD at every mode; the test is on only when the compare (kPermAlphaCmp*) is not
//     always-pass (applyPbr: Cutout = CMPF_GREATER, alpha < threshold discarded).
//   - F0.x is the METALNESS in the Metallic workflow (setMetalness; F0 = mix(0.04, albedo, metalness) in the shader)
//     and the F0 itself otherwise - a scalar (.x for all three) unless kPermSeparateF0.
//   - kS (words 8-10) is the specular colour as authored; word 11 the roughness (applyPbr's floor: max(r, 1e-4)).
//     (kD's 1 / pi and kS's none are THE ONE BRDF's, PbsBrdf::Default: applyPbr sets it on every datablock and
//     source.one_lighting_model holds that call the only one - the legacy BRDFs scale them otherwise.)
//   - words 48-51 = (scale.x, scale.y, bias.x, bias.y), words 52-55 = the row-major R (cos, -sin, sin, cos): applyPbr's
//     uv' = R (uv x scale) + bias. Words 60-67: the maps' uint16 slices (TextureGpu::getInternalSliceStart), map i in
//     the low half of word 60 + i / 2 when i is even.
// Pure: std and the engine's neutral types (the row engine.material_table_parity reads it through
// Scene::materialTableParity).

#include "jahshaka/engine/Materials.h"

#include <cstdint>
#include <cstring>

namespace jahshaka::engine::detail {

constexpr uint32_t kMaterialRecordWords = 68u;   ///< 272 bytes: HlmsPbsDatablock::MaterialSizeInGpuAligned
constexpr uint32_t kMaterialMaps = 15u;          ///< NUM_PBSM_TEXTURE_TYPES
constexpr uint32_t kMaterialIdWords = 16u;       ///< the ids' words (the 16th always none: four whole vec4)
constexpr uint32_t kMaterialUvMaps = 14u;        ///< NUM_PBSM_SOURCES: the maps with a uv set
constexpr uint32_t kMaterialNoArray = 0xFFFFFFFFu;   ///< (TextureTable.h kNoTextureArray)

/// The record's words (the fork's struct Material; HlmsPbsDatablock's members from mBgDiffuse on).
namespace record {
constexpr uint32_t kD = 4u, kAlphaThreshold = 7u, kS = 8u, kRoughness = 11u, kF0 = 12u, kTransparency = 15u;
constexpr uint32_t kEmissive = 40u, kNormalWeight = 43u, kUvScaleBias = 48u, kUvRotation = 52u, kSlices = 60u;
}   // namespace record

/// Word 84: the workflow (HlmsPbsDatablock::Workflows' values), F0's three channels, the alpha test's compare
/// (Ogre::CompareFunction's values), the transparency mode (TransparencyModes' values), alpha from the textures,
/// the diffuse map as grayscale, the emissive map as a lightmap. OgreMaterialTable.cpp asserts each value against
/// Ogre's enum.
constexpr uint32_t kPermWorkflowMask = 3u;   ///< bits 0-1
constexpr uint32_t kWorkflowSpecular = 0u, kWorkflowSpecularAsFresnel = 1u, kWorkflowMetallic = 2u;
constexpr uint32_t kPermSeparateF0 = 1u << 2;
constexpr uint32_t kPermAlphaCmpShift = 3u, kPermAlphaCmpMask = 15u;   ///< bits 3-6
constexpr uint32_t kCmpAlwaysPass = 1u, kCmpGreater = 7u;
constexpr uint32_t kPermTransparencyShift = 7u, kPermTransparencyMask = 3u;   ///< bits 7-8
constexpr uint32_t kTransparencyNone = 0u, kTransparencyTransparent = 1u, kTransparencyFade = 2u,
                   kTransparencyRefractive = 3u;
constexpr uint32_t kPermAlphaFromTextures = 1u << 9;
constexpr uint32_t kPermDiffuseGrayscale = 1u << 10;
/// The emissive map is a LIGHTMAP: the raster reads it at its uv set UNTRANSFORMED (JahFog_piece_vs_piece_ps.any's
/// UV_EMISSIVE: the uv transform applies only when it is off), so a ray reader does the same.
constexpr uint32_t kPermEmissiveAsLightmap = 1u << 11;
/// How the raster reads two maps by their FORMAT (HlmsPbs's properties normal_rg_snorm, normal_bc3_unorm, emissive_map_grayscale):
/// the normal map's x and y signed in red and green, or BC3's in green and alpha (neither: red and green, each x 2 - 1);
/// an emissive map of one component read as grey.
constexpr uint32_t kPermNormalSigned = 1u << 12;
constexpr uint32_t kPermNormalBc3 = 1u << 13;
constexpr uint32_t kPermEmissiveGrey = 1u << 14;

struct MaterialTableRow {
    uint32_t record[kMaterialRecordWords] = {};
    uint32_t arrayIds[kMaterialIdWords] = {kMaterialNoArray, kMaterialNoArray, kMaterialNoArray, kMaterialNoArray,
                                        kMaterialNoArray, kMaterialNoArray, kMaterialNoArray, kMaterialNoArray,
                                        kMaterialNoArray, kMaterialNoArray, kMaterialNoArray, kMaterialNoArray,
                                        kMaterialNoArray, kMaterialNoArray, kMaterialNoArray, kMaterialNoArray};
    uint32_t permutation[4] = {};
};
static_assert(sizeof(MaterialTableRow) == 352u, "22 vec4: the record, the 16 ids, the permutation block");

/// The bit of a word that names an UNLIT material's row: {1 : 1 | block : 15 | slot : 16}, handed out by the table
/// (OgreMaterialTable.h unlitWord). A PBS word's pool is far below it, so no reader of the PBS slots takes one for its own.
constexpr uint32_t kUnlitWordBit = 1u << 31;

/// The row of a material word: a PBS one {pool : 16 | slot : 16} (HlmsAtom::materialWordOf) or an Unlit one, each kind in
/// blocks of `slotsPerPool` rows (ConstBufferPool's), the two kinds' blocks in turn - either grows and no row moves.
inline uint32_t materialRowOf(uint32_t word, uint32_t slotsPerPool) {
    const uint32_t block = ((word & ~kUnlitWordBit) >> 16u) * 2u + (word >> 31u);
    return block * slotsPerPool + (word & 0xFFFFu);
}

/// Map `map`'s uv set (map < kMaterialUvMaps).
inline uint32_t materialUvSourceOf(const MaterialTableRow &r, uint32_t map) {
    return (r.permutation[1u + map / 8u] >> (4u * (map % 8u))) & 15u;
}

/// The base maps in MaterialRowFields' order (albedo, emissive, roughness, metalness, normal) as PBS maps
/// (PBSM_DIFFUSE, PBSM_EMISSIVE, PBSM_ROUGHNESS, PBSM_SPECULAR = PBSM_METALLIC, PBSM_NORMAL; OgreMaterialTable.cpp
/// asserts them).
constexpr uint32_t kMaterialBaseMaps[5] = {0u, 13u, 3u, 2u, 1u};

/// AN UNLIT MATERIAL's ROW: nothing reflected (kD, kS and F0 0), its colour emitted, times the map of `arrayId` / `slice`
/// at the mesh's own uv (HlmsUnlit reads it untransformed) in the address mode `address`; no map under a black colour, whose emissive map would stand
/// alone (the raster's emissive_constant rule). Its alpha test's compare and threshold are kept.
inline MaterialTableRow unlitMaterialRow(const float colour[3], uint32_t arrayId, uint32_t slice, uint32_t address,
                                         bool cutout, float alphaCutoff) {
    MaterialTableRow r;
    const auto set = [&r](uint32_t w, float v) { std::memcpy(&r.record[w], &v, sizeof v); };
    for (uint32_t c = 0; c < 3u; ++c) set(record::kEmissive + c, colour[c]);
    set(record::kRoughness, 1.0f);
    set(record::kTransparency, 1.0f);
    set(record::kNormalWeight, 1.0f);
    set(record::kAlphaThreshold, alphaCutoff);
    set(record::kUvScaleBias + 0u, 1.0f);
    set(record::kUvScaleBias + 1u, 1.0f);
    set(record::kUvRotation + 0u, 1.0f);
    set(record::kUvRotation + 3u, 1.0f);
    const uint32_t map = kMaterialBaseMaps[1];
    if (colour[0] != 0.0f || colour[1] != 0.0f || colour[2] != 0.0f) {
        r.arrayIds[map] = arrayId;
        if (arrayId != kMaterialNoArray) r.record[record::kSlices + map / 2u] = (slice & 0xFFFFu) << (16u * (map & 1u));
    }
    r.permutation[3] = address << (2u * map);
    r.permutation[0] = kWorkflowSpecular | ((cutout ? kCmpGreater : kCmpAlwaysPass) << kPermAlphaCmpShift);
    return r;
}

/// THE ROW DECODED to the authored surface (MaterialRowFields): what a ray reader computes from the row alone.
/// baseMapsInSet is the caller's (the texture table's).
inline MaterialRowFields decodeMaterialRow(const MaterialTableRow &r) {
    const auto f = [&r](uint32_t w) { float v; std::memcpy(&v, &r.record[w], sizeof v); return v; };
    constexpr float kPi = 3.14159265358979f;
    const uint32_t perm = r.permutation[0];
    const uint32_t workflow = perm & kPermWorkflowMask;
    const uint32_t mode = (perm >> kPermTransparencyShift) & kPermTransparencyMask;
    const bool premultiplied = mode == kTransparencyTransparent || mode == kTransparencyRefractive;
    const float alpha = f(record::kTransparency);
    const float alpha2 = alpha * alpha;   // (the upload's own product, in float)
    MaterialRowFields o;
    for (uint32_t c = 0; c < 3u; ++c) {
        // kD = albedo / pi [x alpha^2]: alpha 0 leaves no albedo to recover (the record holds 0)
        const float kd = premultiplied ? (alpha2 > 0.0f ? f(record::kD + c) / alpha2 : 0.0f) : f(record::kD + c);
        o.albedo[c] = kd * kPi;
        o.specular[c] = f(record::kS + c);
        o.emissive[c] = f(record::kEmissive + c);
    }
    if (workflow == kWorkflowMetallic) {
        o.metalness = f(record::kF0);
        o.f0[0] = o.f0[1] = o.f0[2] = 0.04f;   // the shader's dielectric constant (800.PixelShader_piece_ps.any)
    } else {
        const bool separate = (perm & kPermSeparateF0) != 0u;
        for (uint32_t c = 0; c < 3u; ++c) {
            const float x = f(record::kF0 + (separate ? c : 0u));
            o.f0[c] = premultiplied ? (alpha > 0.0f ? x / alpha : 0.0f) : x;
        }
    }
    o.roughness = f(record::kRoughness);
    o.normalMapWeight = f(record::kNormalWeight);
    o.alphaCutoff = f(record::kAlphaThreshold);
    o.cutout = ((perm >> kPermAlphaCmpShift) & kPermAlphaCmpMask) != kCmpAlwaysPass;
    o.emissiveAsLightmap = (perm & kPermEmissiveAsLightmap) != 0u;
    o.uvScale[0] = f(record::kUvScaleBias + 0u);
    o.uvScale[1] = f(record::kUvScaleBias + 1u);
    o.uvBias[0] = f(record::kUvScaleBias + 2u);
    o.uvBias[1] = f(record::kUvScaleBias + 3u);
    o.uvCos = f(record::kUvRotation + 0u);
    o.uvSin = f(record::kUvRotation + 2u);
    for (uint32_t k = 0; k < 5u; ++k)
        if (r.arrayIds[kMaterialBaseMaps[k]] != kMaterialNoArray) o.baseMaps |= 1u << k;
    return o;
}

}   // namespace jahshaka::engine::detail
