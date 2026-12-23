# reference_views.sh - THE VIEW A STORED TAKE IS OF, read off its name, the one home for the take (reference_takes.sh) and the
# row (reference_measure.sh): <env>[.edges][.bounce<n>][.eyes]. Sourced; sets the array VIEW (jahlab's flags) and EYE.
#   .edges   photon-room's corner and its two floor lines (the environment's stop sees one bare wall)
#   .eyes    both eyes of a stereo view, one take of two cameras
view_of() {
    VIEW=(--size 256x256)
    EYE='eye left'
    case ".$1." in *.edges.*) VIEW+=(--camera 2.6,2.2,2.6,-4,1.2,-4) ;; esac
    case ".$1." in *.eyes.*) VIEW+=(--stereo); EYE='eye both' ;; esac
}
