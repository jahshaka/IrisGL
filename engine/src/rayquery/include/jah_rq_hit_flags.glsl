// JAH_NOT_ESTIMATE( not an estimator of light: the instance flags word )
// THE GPU SCENE's INSTANCE FLAGS - an instance slot's flags word (GpuScene.h GpuInstanceFlag), the one text: the hit
// record's (jah_rq_hit_record.glsl) and every ray job that binds only the instance table (rq_card_movers.comp: rule W's
// two-sided sheet, jah_ray_origin.glsl jahRayOriginInside).
//
// HOW A CALLER BINDS IT: JAH_HIT_INSTANCE( slot, k ) (uvec4: lane k of the slot's ten) and JAH_HIT_INSTANCES (uint, the
// table's entries).
//
// No Hlms directive mark anywhere in this file.

#ifndef JAH_RQ_HIT_FLAGS_GLSL
#define JAH_RQ_HIT_FLAGS_GLSL

/// GpuScene.h GpuInstanceFlag: kGpuSkinned.
const uint kJahHitGpuSkinned = 1u << 5u;
/// GpuScene.h kGpuTwoSided (a CULL_NONE macroblock: both faces are the surface) - a cache ray's back-face rule
/// (rq_card_gather.comp) and rule W's sheet that bounds no solid (jah_rq_alpha.glsl JAH_RQ_PROCEED_CROSSINGS).
const uint kJahHitGpuTwoSided = 1u << 11u;

uint jahHitFlags( uint slot )
{
	if( slot >= JAH_HIT_INSTANCES )
		return 0u;
	return JAH_HIT_INSTANCE( slot, 7u ).w;   // boundsMax.w: the flags word
}

#endif   // JAH_RQ_HIT_FLAGS_GLSL
