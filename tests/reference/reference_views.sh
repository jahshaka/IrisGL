# reference_views.sh - THE VIEW A STORED TAKE IS OF, read off its name, the one home for the take (reference_takes.sh) and the
# row (reference_measure.sh): <env>[.edges|.floor|.floor.near|.corner|.close|.under][.eyes]. Sourced; sets the array VIEW (jahlab's flags) and EYE.
#   .edges   photon-room's corner and its two floor lines (the environment's stop sees one bare wall)
#   .floor   square to photon-room's -z wall, level: the floor line is one picture row, the boundary of rows 217 and 218 (the
#            lens 45 degrees: 309.02 px a unit of slope; the eye 2.1843 m up, 7.5 m from the wall: 90 px under the centre)
#   .corner  .edges' corner line at the product's pixel density (1080 rows under the same lens): the eye nearer by 1080 / 256 on the
#            line of sight, so its picture is 1.8 m of the two walls about the corner
#   .floor.near  .floor at the product's pixel density: the eye nearer by 1080 / 256 on the line of sight to the floor line, as level, so
#            the line is the same row, seen as steeply
#   .close   a bare piece of photon-room's -z wall from 1 m: a card's texel (1 / 64 m) covers 4.8 x 4.8 pixels (309.02 px a unit of slope)
#   .under   photon-area's plate from below at the product's pixel density: the eye nearer by 1080 / 256 on the line of sight to
#            the underside's middle (picture row 6 of the stop's), so it is seen as steeply, and its far edge is row 138
#   .eyes    both eyes of a stereo view, one take of two cameras
view_of() {
    VIEW=(--size 256x256)
    EYE='eye left'
    case ".$1." in *.edges.*) VIEW+=(--camera 2.6,2.2,2.6,-4,1.2,-4) ;; esac
    case ".$1." in *.floor.*) VIEW+=(--camera 0,2.1843,3.5,0,2.1843,-4) ;; esac
    case ".$1." in *.near.*) VIEW=(--size 256x256 --camera 0,0.51776,-2.22222,0,0.51776,-4) ;; esac
    case ".$1." in *.close.*) VIEW+=(--camera 1.5,1.5,-3,1.5,1.5,-4) ;; esac
    case ".$1." in *.corner.*) VIEW+=(--camera -2.4356,1.437,-2.4356,-4,1.2,-4) ;; esac
    case ".$1." in *.under.*) VIEW+=(--camera -0.1151,1.7052,-1.2248,-0.7722,1.8,-2.382) ;; esac
    case ".$1." in *.eyes.*) VIEW+=(--stereo); EYE='eye both' ;; esac
}
