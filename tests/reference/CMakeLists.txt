# THE REFEREE's ROWS (PHOTON-REBUILD S0: the lead repo's SPECS/REFEREE_SPEC.md):
# a picture of the engine judged against a converged reference of the same view.

# reference.law_arithmetic.<proof> (S0 a1) - the law's arithmetic (irisgl/referee/referencelaw.h: bias, outside, structure,
# the key) on SYNTHETIC pictures, ONE ROW PER PROOF (test_reference_law.cpp's head: which arms each runs; every arm and
# every seed kept): terms (each defect fails by its own term, pure noise and an exact engine by none), key (a stale or
# missing key and a reference with no two halves refuse), correlated / correlatedwide (correlated take noise: 0 false reds
# in 80 and 60 counted seeds), cards (STRUCTURE sees the cards' pattern under correlated and frozen error), frozen (a shared
# white error is OUTSIDE's and BIAS's, never STRUCTURE's), skew (OUTSIDE's like-neighbour pool holds a right tracer's SKEWED
# batch means, smooth and at sharp noise edges, and fails an engine whose noise is 3x its stated SE). CPU only; the
# derivations in the header and the row.
add_executable(test_reference_law test_reference_law.cpp)
set_target_properties(test_reference_law PROPERTIES CXX_STANDARD 17 AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_include_directories(test_reference_law PRIVATE ${JAH_IRISGL_DIR}/referee
                           ${JAH_IRISGL_DIR}/engine/include)   # displaycode.h's one home: Reference.h (std only)
# PHOTON-S0R: stripes (OUTSIDE at dense noise edges, 256^2: the median classifier and the halves' measured null), hits
# (THE HIT-COUNT FLOOR: the Poisson tail's closed form; the 1 cm lamp's 0.05 hits refused by name, red with the floor
# removed). The firefly law (a published SE's heavy tail) is S2's: no row here.
foreach(_proof terms key correlated correlatedwide cards frozen skew stripes hits)
  add_test(NAME reference.law_arithmetic.${_proof} COMMAND test_reference_law --row ${_proof})
  set_tests_properties(reference.law_arithmetic.${_proof} PROPERTIES TIMEOUT 60 LABELS "reference")
  jah_no_display(reference.law_arithmetic.${_proof})
endforeach()

# reference.material_parity.<light> (S0 a4; the design's § 6 "THE ONE MEASUREMENT") - THE RASTER's DIRECT LIGHT AGAINST
# THE REFERENCE: a plane filling the view wears each of a twelve-material ladder (dielectric and metal, roughness 0.1 /
# 0.5 / 0.9, albedo light and dark) under ONE light of the row's type (a directional, a point and a spot as their
# sized spheres, a rect area light); the raster's linear radiance (GI off, no reflection, a black sky, shadows on, no occluder) against the
# reference's emit + direct_d + direct_s by the one law: the bias over the ladder within 1 % + its own error, each
# channel; each material's numbers printed; a control (the reference without direct_s) outside the bar.
# test_reference_material_parity.cpp derives each part. One light type a row.
add_executable(test_reference_material_parity test_reference_material_parity.cpp)
set_target_properties(test_reference_material_parity PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH "${OGRE_NEXT_PREFIX}/lib" INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_reference_material_parity PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_reference_material_parity PRIVATE JahshakaEngine)
add_dependencies(test_reference_material_parity JahshakaEngineMedia)
foreach(_light directional point spot rect)
  jah_gpu_row(reference.material_parity.${_light} CLASS engine FRAMES 49 COMMAND test_reference_material_parity ${_light}
           WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
  set_tests_properties(reference.material_parity.${_light} PROPERTIES TIMEOUT 60 LABELS "reference")
endforeach()

# reference.photon.<env>.<term> - PHOTON AGAINST THE REFEREE (the lead repo's SPECS/REFEREE_SPEC.md § 5: the judge's rows
# and the piece each gates at): the environment at its stop, 256 x 256, at rest, the engine's own picture of the term
# (whole; indirect_d: the Diffuse view; indirect_s: the Reflections view) against the box's STORED take
# (reference_takes.sh, a `card` job; the store injected as JAH_REFERENCE_STORE) by the one law, bias / outside /
# structure a channel printed. Each but photon-room.indirect_d, .indirect_d_edges and .indirect_d_close is a MEASURE row (label `measure`: the full check and on demand): it is red when it
# cannot be judged (a refusal, by name), never by a law, until the piece that rebuilds its part drops the row's
# `measure` word here and it GATES. flat-mirror.indirect_d and the two `whole` never gate: the caustic a mirror throws on
# a matte floor, and a sum whose parts have rows of their own.
# THE REBUILT PHOTON (the arm photon.module at 1: reference_measure.sh) answers every row, all bounces; a
# ray's hit with no valid card is red. photon-room's four are taken IN BOTH EYES of a stereo view, each eye against its own camera's
# reference (the lines .left / .right), at the views of reference_views.sh:
#   indirect_d         the stop, a bare wall. GATES: the light's amount (red once with the cards' bounce off)
#   indirect_d_edges   a corner with its two floor lines. GATES: the interpolation at an edge (red once: gather.interpUnweighted)
#   indirect_d_close   a bare piece of wall from 1 m, a card's texel over 4.8 x 4.8 pixels, the left eye. GATES: the cards' bounce, its texels near (bias 0.05 %
#                      against 1.10, structure 0.23 % against 1; red once: cards.fixedDirections, bias 1.34 %, its structure unmoved: a pixel reads the
#                      cards through a probe's 64 rays, which average the pattern)
#   indirect_d_corner  that corner at the product's pixel density, on 16 px (a probe's cell) either side of its line: a print (bias 0.25 %, structure
#                      0.89 %, both inside; OUTSIDE 1.06 % against 0.49)
#   indirect_d_floor   a floor line seen at 16 degrees (a floor pixel spans 8 cm), on 8 rows either side of it: a print
#   indirect_d_floor_near  that line at the product's pixel density, the left eye, on the same rows: a print (bias 0.27 % against 1.18, inside; structure
#                      1.04 % against 1 in blue, 0.96 and 0.98 in red and green; OUTSIDE 11.6 % against 1.1: the rows at the line)
#   indirect_d_uncarded  the stop again (indirect_d's take) with NO CARD ANSWERING A HIT (the arm cards.refuse): every hit is shaded from its
#                      material, and every bounce after the first is the far cache's. A PRINT until its bias is inside its bar (+1.38 % against 1.29,
#                      the left eye; +1.29 against 1.17, the right); then it gates (red once: far.off, about -21 %)
# photon-area.indirect_d (one area light over a plate) is split by cause, each a print (the step law is over 1 on the strip: an area light
# met by the continued ray alone is a rarer, larger value than one asked at the floor, jah_photon_hit.glsl):
#   indirect_d                 the picture without the plate's underside (rows 16 and below). Inside both bars (bias +0.33 %
#                              against 2.18, structure 2.54 % against 3.02), its takes still too noisy to judge
#   indirect_d_underside       the plate's underside alone, seen at 4 to 5 degrees: its light falls 4 to 1 across a probe's cell
#   indirect_d_underside_near  that underside at the product's pixel density: STRUCTURE (its bias -0.9 %, inside)
# photon-pane.indirect_d.blend (LIGHT ON GLASS; the left eye): a Blend pane of coverage 0.5 before a black recess, on the pane alone
# (region: 1.05 m either side of its middle). The term is laid over the black behind it by the coverage, as the referee's path
# passes it by a chance. A PRINT until its bias is inside its bar (-3.4 % against 1.07; structure 1.01 % against 1): the far cache's
# irradiance map is read between its 6 x 6 directions, and about +z the four beside it stand 27 degrees off it, 2.2 % of the bias in
# this room (a CPU sum over the room); then it gates (red once: far.off, the pane's far light left out).
# THE SPECULAR ROWS (indirect_s), each a print until the rebuilt specular's own step makes it gate:
#   photon-room, photon-court  roughness 1: no reflection ray, the rough lobe alone. photon-room: bias -0.46 % against 1.10, structure 0.81 %
#                              against 1, both inside; OUTSIDE 1.27 % against 0.70 (the wall's middle reads 1.2 % low: a probe's map has 8 x 8
#                              directions), so a print until that is inside. photon-court: bias +1.56 % against 1.20, structure 2.0 to 2.7 %
#                              (the canopy's leaves are finer than a probe's cell). (Red once: lobe.mainDirection, bias -7.5 %, structure 38 %)
#   photon-rough               metal strips at 0.45 to 0.75: the ray's band into the lobe's. Its indirect_d never gates (it holds what
#                              the strips throw on the walls, a caustic)
#                              Its indirect_s: bias +0.98 % against 1.31, inside; STRUCTURE 2.7 % against 1.5: where a lobe passes the bright
#                              panel's edge the probes' share of it reads 5 % high at 0.65 (one direction of a probe's map is as wide as the
#                              lobe there); the ray's strip, 0.45, reads within 1.5 %. A print until that share is right
#   flat-mirror                BOTH EYES (the lines .left / .right), judged on the region without the polished torus; the torus's
#                              glint, the lamp's highlight in the mirror, is printed beside it: its energy and its centroid
#   mirror-hold                curved mirrors: a print, it never gates
# A torus has parts no card covers: the uncarded hits of flat-mirror and mirror-hold are printed (each is shaded from its material).
# photon-court.indirect_d (the open court: the sky, a cut-out canopy): a print, its uncarded hits too (the canopies' leaves have no
# card by nature), until a hit with no card is shaded.
# photon-seam.indirect_d (rooftops over hundreds of metres, sheets and leaves): a print, with its uncarded hits; the court judges that case.
if(TARGET jahlab)
  # the frames each draws: photon-room rests in 291, flat-mirror in 475, + 2 (the float readback) + 100 (the takes, 5 x
  # the gather's history 10 apart)
  set(_frames_photon-room 1494)
  set(_frames_flat-mirror 2124)
  set(_frames_photon-rough 2416)
  set(_frames_mirror-hold 1813)
  # (the new Photon's: 6 to take the arm, the cards' wait, 102)
  set(_frames_photon-room.indirect_d 688)
  set(_frames_photon-room.indirect_d_edges 1281)
  set(_frames_photon-room.indirect_d_corner 1281)
  set(_frames_photon-room.indirect_d_floor 688)
  set(_frames_photon-room.indirect_d_floor_near 1581)
  set(_frames_photon-room.indirect_d_close 1471)
  set(_frames_photon-room.indirect_d_uncarded 1650)
  set(_frames_photon-court 686)
  set(_frames_photon-seam 3815)
  set(_frames_photon-area 898)
  set(_frames_photon-area.indirect_d_underside_near 1281)
  set(_frames_photon-pane 2060)
  foreach(_env photon-room flat-mirror photon-rough mirror-hold photon-court photon-seam photon-area photon-pane)
    set(_terms whole indirect_d indirect_s)
    if(_env MATCHES "photon-(court|rough)")
      set(_terms indirect_d indirect_s)
    elseif(_env MATCHES "photon-(area|seam)")
      set(_terms indirect_d)
    elseif(_env STREQUAL mirror-hold)
      set(_terms indirect_s)
    endif()
    if(_env STREQUAL photon-pane)
      set(_terms indirect_d.blend)
    elseif(_env STREQUAL photon-area)
      list(APPEND _terms indirect_d_underside indirect_d_underside_near)
    elseif(_env STREQUAL photon-room)
      list(APPEND _terms indirect_d_edges indirect_d_corner indirect_d_floor indirect_d_floor_near indirect_d_close indirect_d_uncarded)
    endif()
    foreach(_term ${_terms})
      set(_take ${_env})
      set(_region)
      if(_env STREQUAL photon-room AND _term MATCHES "^indirect_d(_(edges|corner|floor))?$")
        string(REPLACE "indirect_d" "" _view ${_term})
        string(REPLACE "_" "." _view "${_view}")
        set(_take ${_env}${_view}.eyes)
      endif()
      if(_env STREQUAL flat-mirror)
        set(_take flat-mirror.eyes)
        if(_term STREQUAL indirect_s)
          set(_region region 4,20,156,208 glint 178,100,197,115)
        endif()
      elseif(_term STREQUAL indirect_d_floor_near)
        set(_take photon-room.floor.near)
        set(_region region 8,210,248,226)
      elseif(_term STREQUAL indirect_d_close)
        set(_take photon-room.close)
      elseif(_term STREQUAL indirect_d_uncarded)
        set(_take photon-room.eyes)
      elseif(_term STREQUAL indirect_d_floor)
        set(_region region 8,210,248,226)
      elseif(_term STREQUAL indirect_d_corner)
        set(_region region 112,8,144,248)
      elseif(_term STREQUAL indirect_d_underside)
        set(_region region 0,0,172,12)
      elseif(_term STREQUAL indirect_d_underside_near)
        set(_take photon-area.under)
        set(_region region 8,80,248,136)
      elseif(_env STREQUAL photon-area)
        set(_region region 0,16,256,256)
      elseif(_env STREQUAL photon-pane)
        set(_region region 56,56,200,200)
      endif()
      string(REGEX REPLACE "indirect_d.*" indirect_d _picture ${_term})
      set(_row reference.photon.${_env}.${_term})
      set(_frames ${_frames_${_env}})
      if(DEFINED _frames_${_env}.${_term})
        set(_frames ${_frames_${_env}.${_term}})
      endif()
      set(_mode measure)
      set(_labels measure reference)
      if(_env STREQUAL photon-room AND _term MATCHES "^indirect_d(_(edges|close))?$")
        set(_mode)
        set(_labels reference)
      elseif(_env STREQUAL photon-pane)
        set(_labels measure reference)
      elseif(_term STREQUAL indirect_d_uncarded)
        set(_mode refuse measure uncarded)
      elseif(_env MATCHES "^(photon-court|photon-seam|flat-mirror|mirror-hold)$")
        list(APPEND _mode uncarded)
      endif()
      jah_gpu_row(${_row} CLASS engine FRAMES ${_frames}
          COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/reference_measure.sh $<TARGET_FILE:jahlab>
                  ${CMAKE_CURRENT_BINARY_DIR}/work/${_env}.${_term} ${_env} ${_picture} ${_take} ${_region} ${_mode})
      set_tests_properties(${_row} PROPERTIES TIMEOUT 60 LABELS "${_labels}")
      jah_builds(none ROWS ${_row})   # (jahlab, its command's binary, alone)
    endforeach()
  endforeach()
endif()
