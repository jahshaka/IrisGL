# reference_views.sh - THE VIEW A STORED TAKE IS OF, read off its name, the one home for the take (reference_takes.sh) and the
# row (reference_measure.sh): <env>[.edges|.floor][.bounce<n>][.eyes]. Sourced; sets the array VIEW (jahlab's flags) and EYE.
#   .edges   photon-room's corner and its two floor lines (the environment's stop sees one bare wall)
#   .floor   square to photon-room's -z wall, level: the floor line is one picture row, the boundary of rows 217 and 218 (the
#            lens 45 degrees: 309.02 px a unit of slope; the eye 2.1843 m up, 7.5 m from the wall: 90 px under the centre)
#   .eyes    both eyes of a stereo view, one take of two cameras
view_of() {
    VIEW=(--size 256x256)
    EYE='eye left'
    case ".$1." in *.edges.*) VIEW+=(--camera 2.6,2.2,2.6,-4,1.2,-4) ;; esac
    case ".$1." in *.floor.*) VIEW+=(--camera 0,2.1843,3.5,0,2.1843,-4) ;; esac
    case ".$1." in *.eyes.*) VIEW+=(--stereo); EYE='eye both' ;; esac
}
