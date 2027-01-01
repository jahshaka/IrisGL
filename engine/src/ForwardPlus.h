// ForwardPlus.h - THE RASTER's CLUSTERED LIGHTS: the grid's arguments, written once, and what a scene keeps of its depth range.
#pragma once

#include <Math/Simple/OgreAabb.h>
#include <OgrePrerequisites.h>

namespace jahshaka {
namespace engine {
namespace detail {

/// A cell's light budget. 96 and no less: below it the lights a cell drops are seen (OgreEngine.cpp createScene).
constexpr unsigned kForwardPlusLightsPerCell = 96u;
/// The cell's cubemap-probe slots. No probe grid is built, so nothing fills them; the count stays Ogre's sample's 8 because
/// changing it moves the Forward+ Hlms property offsets (a recompile of those shaders).
constexpr Ogre::uint32 kCubemapProbeSlotsDefault = 8u;

/// The depth range in force, and what a scene keeps to derive the next one (OgreScene::updateForwardPlusRanges).
struct ForwardPlusRange {
    float nearEnd = 2.0f, farEnd = 50.0f;      ///< createScene's
    unsigned tick = 0u;                        ///< the frames since it was last considered
    Ogre::Aabb bounds;                         ///< the drawn items' extent, kept while nothing has moved
    bool boundsValid = false;
    unsigned long long boundsEpoch = 0ull;
};

/// THE ONE CALL of setForwardClustered. It destroys and makes again Ogre's ForwardClustered object: anything set ON that
/// object is set again after it.
void setForwardClusters(Ogre::SceneManager *sm, float nearEnd, float farEnd);

}  // namespace detail
}  // namespace engine
}  // namespace jahshaka
