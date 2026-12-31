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
# structure a channel printed. Each but one (below) is a MEASURE row (label `measure`: the full check and on demand): it is red when it
# cannot be judged (a refusal, by name), never by a law, until the piece that rebuilds its part drops the row's
# `measure` word here and it GATES. flat-mirror.indirect_d and the two `whole` never gate: the caustic a mirror throws on
# a matte floor, and a sum whose parts have rows of their own.
# photon-room.indirect_d1_corner: the edge view again, judged on 8 px either side of the corner line alone (the walls' rows
# above the floor): a pixel beside an edge must read its own surface, and over the whole picture so narrow a line is lost.
# The same laws and the same bars, taken of that region.
# photon-room.indirect_d1_floor: the same fault at the floor line, seen at 16 degrees (a floor pixel there spans 8 cm of floor):
# a camera square to one wall, so the line is one picture row, judged on the 8 rows either side of it.
# photon-room.indirect_d1 and .indirect_d1_edges: the same picture IN BOTH EYES of a stereo view (each eye against its own
# camera's reference, the lines .left / .right), at the stop and at a corner with its floor lines
# (reference_views.sh), against the ONE-BOUNCE take (bounces 1): the rebuilt Photon's judge
# without its cards' bounce, so the indirect_d1 rows run with the arms photon.module and cards.bounceOff at 1 (a picture of every
# bounce reads 1 / 0.776 = +29 % against it). They print the rays' hits with no valid card, and one such hit is red.
# photon-court.indirect_d (the open court: the sky, a cut-out canopy) and photon-area.indirect_d (one area light and the sky):
# bounced light against the all-bounce take. photon-area runs with the arm at 1. photon-court runs OLD Photon while the arm's
# own picture there has rays that hit no valid card (383 of 11938), which is red: the arm comes when that count is 0.
# photon-room.indirect_d1_edges GATES: its laws judge the interpolation at an edge, and the arm gather.interpUnweighted
# (every plane and normal weight off) turns it red. The arm does not move the bare wall and the two bands are over their bar: they print.
if(TARGET jahlab)
  # the frames each draws: photon-room rests in 291, flat-mirror in 475, + 2 (the float readback) + 100 (the takes, 5 x
  # the gather's history 10 apart)
  set(_frames_photon-room 393)
  set(_frames_flat-mirror 577)
  set(_frames_photon-room.indirect_d1 196)   # (6 to take the arm, a rest of 88, 102)
  set(_frames_photon-room.indirect_d1_edges 196)
  set(_frames_photon-room.indirect_d1_corner 196)
  set(_frames_photon-room.indirect_d1_floor 196)
  set(_frames_photon-court 387)
  set(_frames_photon-area 918)               # (6 to take the arm, a rest of 810, 102)
  foreach(_env photon-room flat-mirror photon-court photon-area)
    set(_terms whole indirect_d indirect_s)
    if(_env MATCHES "photon-(court|area)")
      set(_terms indirect_d)
    endif()
    if(_env STREQUAL photon-room)
      list(APPEND _terms indirect_d1 indirect_d1_edges indirect_d1_corner indirect_d1_floor)
    endif()
    foreach(_term ${_terms})
      set(_take ${_env})
      set(_region)
      if(_term STREQUAL indirect_d1)
        set(_take ${_env}.bounce1.eyes)
      elseif(_term STREQUAL indirect_d1_floor)
        set(_take ${_env}.floor.bounce1.eyes)
        set(_region region 8,210,248,226)
      elseif(_term MATCHES "indirect_d1_(edges|corner)")
        set(_take ${_env}.edges.bounce1.eyes)
        if(_term STREQUAL indirect_d1_corner)
          set(_region region 120,8,136,176)
        endif()
      endif()
      string(REGEX REPLACE "indirect_d1.*" indirect_d _picture ${_term})
      set(_row reference.photon.${_env}.${_term})
      set(_frames ${_frames_${_env}})
      if(DEFINED _frames_${_env}.${_term})
        set(_frames ${_frames_${_env}.${_term}})
      endif()
      set(_mode measure)
      set(_labels measure reference)
      if(_term STREQUAL indirect_d1_edges)
        set(_mode)
        set(_labels reference)
      endif()
      jah_gpu_row(${_row} CLASS engine FRAMES ${_frames}
          COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/reference_measure.sh $<TARGET_FILE:jahlab> $<TARGET_FILE:card_follow>
                  ${CMAKE_CURRENT_BINARY_DIR}/work/${_env}.${_term} ${_env} ${_picture} ${_take} ${_region} ${_mode})
      set_tests_properties(${_row} PROPERTIES TIMEOUT 60 LABELS "${_labels}")
      jah_builds(none ROWS ${_row})   # (jahlab and card_follow, its command's binaries, alone)
    endforeach()
  endforeach()
endif()
