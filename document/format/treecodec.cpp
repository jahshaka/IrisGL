// THE TREE's CODEC (treecodec.h says the law). Ported from scenewriter.cpp:362-813, :955-1082 (the node and its type
// blocks) and scenereader.cpp:822-1684 (their read): the keys, the order, the fallbacks and the clamps are today's, on
// iris::Value; the old files are read, not edited (the arm's until stage 5).
#include "document/format/treecodec.h"

#include "core/guid.h"
#include "core/json.h"
#include "document/animation/animation.h"
#include "document/animation/keyframeanimation.h"
#include "document/animation/locomotion.h"
#include "document/animation/propertyanim.h"
#include "document/animation/skeletalanimation.h"
#include "document/format/materialcodec.h"
#include "document/format/names.h"
#include "document/format/shapes.h"
#include "document/materials/pbrmaterial.h"
#include "document/physics/avatarmovement.h"
#include "document/physics/physicsproperties.h"
#include "document/properties/valueshapes.h"
#include "document/scenegraph/cameranode.h"
#include "document/scenegraph/decalnode.h"
#include "document/scenegraph/lightnode.h"
#include "document/scenegraph/meshnode.h"
#include "document/scenegraph/particlesystemnode.h"
#include "document/scenegraph/scenenode.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <unordered_map>

namespace iris { namespace format {

namespace {

using O = Value::Object;

// ---- the small enums a node stores by name (today's spellings) -----------------------------------------------------
const Name kNodeTypes[] = {{"empty", int(SceneNodeType::Empty)}, {"camera", int(SceneNodeType::Camera)},
                           {"light", int(SceneNodeType::Light)}, {"mesh", int(SceneNodeType::Mesh)},
                           {"particle system", int(SceneNodeType::ParticleSystem)},
                           {"decal", int(SceneNodeType::Decal)}};
const Name kLightTypes[] = {{"point", int(LightType::Point)}, {"directional", int(LightType::Directional)},
                            {"spot", int(LightType::Spot)}, {"area", int(LightType::Area)},
                            {"sky", int(LightType::Sky)}};
const Name kShadowTypes[] = {{"hard", int(ShadowMapType::Hard)}, {"soft", int(ShadowMapType::Soft)},
                             {"verysoft", int(ShadowMapType::VerySoft)}};
const Name kSkySources[] = {{"sky", int(SkyLightSource::Sky)}, {"cubemap", int(SkyLightSource::Cubemap)}};
const Name kCulling[] = {{"back", int(FaceCullingMode::Back)}, {"front", int(FaceCullingMode::Front)},
                         {"material", int(FaceCullingMode::DefinedInMaterial)}, {"none", int(FaceCullingMode::None)}};
const Name kTangents[] = {{"free", int(TangentType::Free)}, {"linear", int(TangentType::Linear)},
                          {"constant", int(TangentType::Constant)}};
const Name kHandles[] = {{"joined", int(HandleMode::Joined)}, {"broken", int(HandleMode::Broken)}};
const Name kProjections[] = {{"perspective", int(CameraProjection::Perspective)},
                             {"orthogonal", int(CameraProjection::Orthogonal)}};
const Name kAuthorModes[] = {{"degrees", int(CameraAuthorMode::Degrees)}, {"mm", int(CameraAuthorMode::Millimeters)}};
const Name kSensorFits[] = {{"vertical", int(CameraSensorFit::Vertical)}, {"horizontal", int(CameraSensorFit::Horizontal)},
                            {"auto", int(CameraSensorFit::Auto)}};
const Name kFocusModes[] = {{"manual", int(CameraFocusMode::Manual)}, {"track", int(CameraFocusMode::Track)},
                            {"off", int(CameraFocusMode::Off)}};
const Name kExposureModes[] = {{"inherit", int(CameraExposureMode::Inherit)}, {"auto", int(CameraExposureMode::Auto)},
                               {"manual", int(CameraExposureMode::Manual)}};

template <int N>
Value nameOf(const Name (&t)[N], int v) { return Value(NameTable{t, N}.nameOf(v)); }

/// The member `key` of `o` named in `t` into `out`; out unchanged when absent, not a string or not in the table.
template <int N, class E>
void enumIn(const Value &o, const char *key, const Name (&t)[N], E &out)
{
    const Value &v = o[key];
    int i = 0;
    if (v.kind() == Kind::String && NameTable{t, N}.valueOf(v.asString(), i)) out = E(i);
}

template <class E>
void enumIn(const Value &o, const char *key, const NameTable &t, E &out)
{
    const Value &v = o[key];
    int i = 0;
    if (v.kind() == Kind::String && t.valueOf(v.asString(), i)) out = E(i);
}

Value f(double v) { return Value(v); }
float num(const Value &o, const char *key, float d) { return float(numberOr(o, key, d)); }

/// A vector member into `out`, out unchanged when absent or not [x,y,z].
void vecIn(const Value &o, const char *key, Vec3 &out) { vec3FromValue(o[key], out); }

/// A colour member: absent keeps `out`; null is THE invalid colour; an object its colour.
void colourIn(const Value &o, const char *key, SrgbColor &out)
{
    if (const Value *v = o.find(key)) colourOfRowValue(*v, out);
}

// ---- the animations (scenewriter.cpp:590-677; scenereader.cpp:1061-1158) ---------------------------------------
void encodeAnimations(O &n, SceneNode &node)
{
    const AnimationPtr active = node.getAnimation();
    const std::vector<AnimationPtr> anims = node.getAnimations();
    const auto at = std::find(anims.begin(), anims.end(), active);
    n.emplace_back("activeAnimation", Value((!active || at == anims.end()) ? -1 : int(at - anims.begin())));
    Value::Array list;
    for (const AnimationPtr &anim : anims) {
        O a;
        a.emplace_back("name", Value(anim->getName()));
        a.emplace_back("length", f(anim->getLength()));
        a.emplace_back("loop", Value(anim->getLooping()));
        Value::Array props;
        for (const auto &[propKey, prop] : anim->properties) {   // the map's (byte) order
            O p;
            p.emplace_back("name", Value(propKey));
            const std::vector<PropertyAnimInfo> frames = prop->getKeyFrames();
            p.emplace_back("type", Value(frames.size() == 1 ? "float" : frames.size() == 3 ? "vector3" : "color"));
            Value::Array frameList;
            for (const PropertyAnimInfo &info : frames) {
                O kf;
                kf.emplace_back("name", Value(info.name));
                Value::Array keys;
                for (const auto *key : info.keyFrame->keys) {
                    O k;
                    k.emplace_back("time", f(key->time));
                    k.emplace_back("value", f(key->value));
                    k.emplace_back("leftSlope", f(key->leftSlope));
                    k.emplace_back("rightSlope", f(key->rightSlope));
                    k.emplace_back("leftTangentType", nameOf(kTangents, int(key->leftTangent)));
                    k.emplace_back("rightTangentType", nameOf(kTangents, int(key->rightTangent)));
                    k.emplace_back("handleMode", nameOf(kHandles, int(key->handleMode)));
                    keys.emplace_back(std::move(k));
                }
                kf.emplace_back("keys", Value(std::move(keys)));
                frameList.emplace_back(std::move(kf));
            }
            p.emplace_back("keyFrames", Value(std::move(frameList)));
            props.emplace_back(std::move(p));
        }
        a.emplace_back("properties", Value(std::move(props)));
        if (anim->hasSkeletalAnimation()) {
            const SkeletalAnimationPtr skel = anim->getSkeletalAnimation();
            a.emplace_back("skeletalAnimation", Value(O{{"guid", Value(skel->assetGuid)}, {"name", Value(skel->name)}}));
        }
        list.emplace_back(std::move(a));
    }
    n.emplace_back("animations", Value(std::move(list)));
}

void decodeAnimations(const Value &n, const SceneNodePtr &node)
{
    const Value &list = n["animations"];
    if (list.kind() != Kind::Array) return;
    for (const Value &a : list.asArray()) {
        const AnimationPtr anim = Animation::create(stringOr(a, "name"));
        anim->setLooping(boolOr(a, "loop", anim->getLooping()));
        const Value &props = a["properties"];
        if (props.kind() == Kind::Array) {
            for (const Value &p : props.asArray()) {
                const Value &frames = p["keyFrames"];
                const std::size_t count = frames.kind() == Kind::Array ? frames.asArray().size() : 0;
                // `type` is derived from the track's channel count; absent, it is derived again
                const std::string type = stringOr(p, "type", count == 1 ? "float" : count == 3 ? "vector3" : "color");
                PropertyAnim *track = type == "float"     ? static_cast<PropertyAnim *>(new FloatPropertyAnim())
                                    : type == "vector3"   ? static_cast<PropertyAnim *>(new Vector3DPropertyAnim())
                                                          : static_cast<PropertyAnim *>(new ColorPropertyAnim());
                track->setName(stringOr(p, "name"));
                for (std::size_t i = 0; i < count; ++i) {
                    FloatKeyFrame *frame = track->getKeyFrame(int(i));
                    if (!frame) continue;   // more channels than the track has (bounds-checked, as today)
                    const Value &keys = frames.asArray()[i]["keys"];
                    if (keys.kind() != Kind::Array) continue;
                    for (const Value &k : keys.asArray()) {
                        auto *key = frame->addKey(float(numberOr(k, "value", 0.0)), numberOr(k, "time", 0.0));
                        key->leftSlope = num(k, "leftSlope", key->leftSlope);
                        key->rightSlope = num(k, "rightSlope", key->rightSlope);
                        enumIn(k, "leftTangentType", kTangents, key->leftTangent);
                        enumIn(k, "rightTangentType", kTangents, key->rightTangent);
                        enumIn(k, "handleMode", kHandles, key->handleMode);
                    }
                }
                anim->addPropertyAnim(track);
            }
        }
        // THE CLIP's REFERENCE, whatever resolves: the placeholder a pending bake gets (empty source, {assetGuid,
        // name}); the binder binds the real clip in its place
        if (const Value *skel = a.find("skeletalAnimation")) {
            const SkeletalAnimationPtr clip = SkeletalAnimation::create();
            clip->name = stringOr(*skel, "name");
            clip->assetGuid = stringOr(*skel, "guid");
            anim->setSkeletalAnimation(clip);
        }
        // LAST: addPropertyAnim and setSkeletalAnimation each recompute the length
        anim->setLength(num(a, "length", anim->getLength()));
        node->addAnimation(anim);
    }
    const int active = intOr(n, "activeAnimation", -1);
    const std::vector<AnimationPtr> anims = node->getAnimations();
    if (active >= 0 && active < int(anims.size())) node->setAnimation(anims[std::size_t(active)]);
}

// ---- the type blocks ------------------------------------------------------------------------------------------------
void encodeMesh(O &n, MeshNode &m, int material)
{
    n.emplace_back("mesh", Value(m.meshPath));
    n.emplace_back("meshIndex", Value(m.meshIndex));
    n.emplace_back("faceCullingMode", nameOf(kCulling, int(m.getFaceCullingMode())));
    n.emplace_back("defaultFloor", Value(m.defaultFloor));
    Value::Array sockets;
    for (const Socket &s : m.getSockets()) {
        sockets.emplace_back(O{{"name", Value(s.name)}, {"bone", Value(s.boneName)},
                               {"position", vec3ToValue(s.position)}, {"rotation", quatToValue(s.rotation)},
                               {"scale", vec3ToValue(s.scale)}, {"builtIn", Value(s.builtIn)}});
    }
    n.emplace_back("sockets", Value(std::move(sockets)));
    n.emplace_back("material", Value(material));
}

void decodeMesh(const Value &n, MeshNode &m, const Value::Array &materials)
{
    m.meshPath = stringOr(n, "mesh");
    m.isBuiltIn = !m.meshPath.empty() && m.meshPath[0] == ':';   // a ':'-prefixed source IS a built-in seed key
    m.meshIndex = intOr(n, "meshIndex", m.meshIndex);
    FaceCullingMode cull = m.getFaceCullingMode();
    enumIn(n, "faceCullingMode", kCulling, cull);
    m.setFaceCullingMode(cull);
    m.defaultFloor = boolOr(n, "defaultFloor", m.defaultFloor);
    const Value &list = n["sockets"];
    if (list.kind() == Kind::Array && !list.asArray().empty()) {
        std::vector<Socket> sockets;
        for (const Value &s : list.asArray()) {
            Socket socket;
            socket.name = stringOr(s, "name");
            socket.boneName = stringOr(s, "bone");
            if (socket.name.empty()) continue;
            vecIn(s, "position", socket.position);
            quatFromValue(s["rotation"], socket.rotation);
            vecIn(s, "scale", socket.scale);
            socket.builtIn = boolOr(s, "builtIn", socket.builtIn);
            sockets.push_back(socket);
        }
        m.setSockets(sockets);
    }
    const int index = intOr(n, "material", -1);
    if (index >= 0) m.setMaterial(decodeMaterial(materials[std::size_t(index)]));
}

void encodeLight(O &n, LightNode &l)
{
    n.emplace_back("lightType", nameOf(kLightTypes, int(l.lightType)));
    n.emplace_back("intensity", f(l.intensity));
    n.emplace_back("distance", f(l.distance));
    n.emplace_back("sourceRadius", f(l.sourceRadius));
    n.emplace_back("spotCutOff", f(l.spotCutOff));
    n.emplace_back("spotCutOffSoftness", f(l.spotCutOffSoftness));
    n.emplace_back("spotFalloff", f(l.spotFalloff));
    n.emplace_back("rectWidth", f(l.rectWidth));
    n.emplace_back("rectHeight", f(l.rectHeight));
    n.emplace_back("doubleSided", Value(l.doubleSided));
    n.emplace_back("forwardShadingPriority", Value(l.forwardShadingPriority));
    n.emplace_back("followsAtmosphere", Value(l.followsAtmosphere));
    n.emplace_back("iesProfile", Value(l.iesProfileGuid));
    n.emplace_back("skySource", nameOf(kSkySources, int(l.skySource)));
    n.emplace_back("skyCubeFaces", l.skyCubeFaces.kind() == Kind::Object ? l.skyCubeFaces : Value(O{}));
    n.emplace_back("color", colourRowValue(l.color));
    n.emplace_back("shadowType", nameOf(kShadowTypes, int(l.shadowMap.shadowType)));
    n.emplace_back("shadowSize", Value(l.shadowMap.resolution));
}

void decodeLight(const Value &n, LightNode &l)
{
    LightType type = l.lightType;
    enumIn(n, "lightType", kLightTypes, type);
    l.setLightType(type);
    l.intensity = num(n, "intensity", l.intensity);
    l.distance = num(n, "distance", l.distance);
    l.sourceRadius = std::max(0.001f, num(n, "sourceRadius", l.sourceRadius));
    l.spotCutOff = num(n, "spotCutOff", l.spotCutOff);
    l.spotCutOffSoftness = num(n, "spotCutOffSoftness", l.spotCutOffSoftness);
    l.spotFalloff = num(n, "spotFalloff", l.spotFalloff);
    l.rectWidth = num(n, "rectWidth", l.rectWidth);
    l.rectHeight = num(n, "rectHeight", l.rectHeight);
    l.doubleSided = boolOr(n, "doubleSided", l.doubleSided);
    l.forwardShadingPriority = std::max(0, intOr(n, "forwardShadingPriority", l.forwardShadingPriority));
    l.followsAtmosphere = boolOr(n, "followsAtmosphere", l.followsAtmosphere);
    l.iesProfileGuid = stringOr(n, "iesProfile", l.iesProfileGuid);
    enumIn(n, "skySource", kSkySources, l.skySource);
    if (n["skyCubeFaces"].kind() == Kind::Object) l.skyCubeFaces = n["skyCubeFaces"];
    colourIn(n, "color", l.color);
    enumIn(n, "shadowType", kShadowTypes, l.shadowMap.shadowType);
    l.shadowMap.setResolution(iris::bound(512, intOr(n, "shadowSize", l.shadowMap.resolution), 4096));
}

void encodeDecal(O &n, DecalNode &d)
{
    n.emplace_back("decalTexture", Value(d.textureGuid));
    n.emplace_back("decalNormal", Value(d.normalGuid));
    n.emplace_back("decalEmissive", Value(d.emissiveGuid));
    n.emplace_back("width", f(d.width));
    n.emplace_back("height", f(d.height));
    n.emplace_back("depth", f(d.depth));
    n.emplace_back("metalness", f(d.metalness));
    n.emplace_back("roughness", f(d.roughness));
    n.emplace_back("ignoreAlphaDiffuse", Value(d.ignoreAlphaDiffuse));
}

void decodeDecal(const Value &n, DecalNode &d)
{
    d.textureGuid = stringOr(n, "decalTexture", d.textureGuid);
    d.normalGuid = stringOr(n, "decalNormal", d.normalGuid);
    d.emissiveGuid = stringOr(n, "decalEmissive", d.emissiveGuid);
    d.width = num(n, "width", d.width);
    d.height = num(n, "height", d.height);
    d.depth = num(n, "depth", d.depth);
    d.metalness = num(n, "metalness", d.metalness);
    d.roughness = num(n, "roughness", d.roughness);
    d.ignoreAlphaDiffuse = boolOr(n, "ignoreAlphaDiffuse", d.ignoreAlphaDiffuse);
}

void encodeCamera(O &n, CameraNode &c)
{
    n.emplace_back("angle", f(c.angle));
    n.emplace_back("nearClip", f(c.nearClip));
    n.emplace_back("farClip", f(c.farClip));
    n.emplace_back("aspectRatio", f(c.aspectRatio));
    n.emplace_back("orthogonalSize", f(c.orthoSize));
    n.emplace_back("projectionMode", nameOf(kProjections, int(c.projMode)));
    n.emplace_back("sensorWidth", f(c.sensorWidth));
    n.emplace_back("sensorHeight", f(c.sensorHeight));
    n.emplace_back("authorMode", nameOf(kAuthorModes, int(c.authorMode)));
    n.emplace_back("sensorFit", nameOf(kSensorFits, int(c.sensorFit)));
    n.emplace_back("anamorphicSqueeze", f(c.anamorphicSqueeze));
    n.emplace_back("lensShiftX", f(c.lensShiftX));
    n.emplace_back("lensShiftY", f(c.lensShiftY));
    n.emplace_back("constrainAspect", Value(c.constrainAspect));
    n.emplace_back("dofEnabled", Value(c.dofEnabled));
    n.emplace_back("focusMode", nameOf(kFocusModes, int(c.focusMode)));
    n.emplace_back("focusDistance", f(c.focusDistance));
    n.emplace_back("focusTarget", Value(c.focusTarget));
    n.emplace_back("fStop", f(c.fStop));
    n.emplace_back("focusOffset", f(c.focusOffset));
    n.emplace_back("smoothFocus", Value(c.smoothFocus));
    n.emplace_back("focusSmoothingSpeed", f(c.focusSmoothingSpeed));
    n.emplace_back("minFocusDistance", f(c.minFocusDistance));
    n.emplace_back("bladeCount", Value(c.bladeCount));
    n.emplace_back("focusPlaneVisible", Value(c.focusPlaneVisible));
    n.emplace_back("outputHeight", Value(c.outputHeight));
    n.emplace_back("bodyVisible", Value(c.bodyVisible));
    n.emplace_back("exposureMode", nameOf(kExposureModes, int(c.exposureMode)));
    n.emplace_back("exposure", f(c.exposure));
    n.emplace_back("exposureMin", f(c.exposureMin));
    n.emplace_back("exposureMax", f(c.exposureMax));
    n.emplace_back("postOverrides", c.postOverrides.kind() == Kind::Object ? c.postOverrides : Value(O{}));
}

void decodeCamera(const Value &n, CameraNode &c)
{
    c.angle = num(n, "angle", c.angle);
    c.nearClip = num(n, "nearClip", c.nearClip);
    c.farClip = num(n, "farClip", c.farClip);
    c.aspectRatio = num(n, "aspectRatio", c.aspectRatio);
    c.setOrthagonalZoom(num(n, "orthogonalSize", c.orthoSize));
    CameraProjection projection = c.projMode;
    enumIn(n, "projectionMode", kProjections, projection);
    c.setProjection(projection);
    // the raw fields, never setSensorSize: `angle` is the authored truth (scenereader.cpp:1478-1484)
    const float sw = num(n, "sensorWidth", c.sensorWidth), sh = num(n, "sensorHeight", c.sensorHeight);
    if (sw > 0.0f) c.sensorWidth = sw;
    if (sh > 0.0f) c.sensorHeight = sh;
    enumIn(n, "authorMode", kAuthorModes, c.authorMode);
    enumIn(n, "sensorFit", kSensorFits, c.sensorFit);
    const float squeeze = num(n, "anamorphicSqueeze", c.anamorphicSqueeze);
    if (squeeze > 0.0f) c.anamorphicSqueeze = squeeze;
    c.lensShiftX = iris::bound(-1.0f, num(n, "lensShiftX", c.lensShiftX), 1.0f);
    c.lensShiftY = iris::bound(-1.0f, num(n, "lensShiftY", c.lensShiftY), 1.0f);
    c.constrainAspect = boolOr(n, "constrainAspect", c.constrainAspect);
    c.dofEnabled = boolOr(n, "dofEnabled", c.dofEnabled);
    enumIn(n, "focusMode", kFocusModes, c.focusMode);
    c.focusDistance = std::max(0.0f, num(n, "focusDistance", c.focusDistance));
    c.focusTarget = stringOr(n, "focusTarget", c.focusTarget);
    c.fStop = std::max(0.0f, num(n, "fStop", c.fStop));
    c.focusOffset = num(n, "focusOffset", c.focusOffset);
    c.smoothFocus = boolOr(n, "smoothFocus", c.smoothFocus);
    c.focusSmoothingSpeed = std::max(0.0f, num(n, "focusSmoothingSpeed", c.focusSmoothingSpeed));
    c.minFocusDistance = std::max(0.0f, num(n, "minFocusDistance", c.minFocusDistance));
    c.bladeCount = iris::bound(3, intOr(n, "bladeCount", c.bladeCount), 16);
    c.focusPlaneVisible = boolOr(n, "focusPlaneVisible", c.focusPlaneVisible);
    c.outputHeight = iris::bound(1, intOr(n, "outputHeight", c.outputHeight), 16384);
    c.bodyVisible = boolOr(n, "bodyVisible", c.bodyVisible);
    enumIn(n, "exposureMode", kExposureModes, c.exposureMode);
    c.exposure = num(n, "exposure", c.exposure);
    c.exposureMin = num(n, "exposureMin", c.exposureMin);
    c.exposureMax = num(n, "exposureMax", c.exposureMax);
    if (c.exposureMax < c.exposureMin) std::swap(c.exposureMin, c.exposureMax);
    // SANITISED through the one door the verbs and the panel use: a key or a value the build cannot hold is dropped
    const Value &overrides = n["postOverrides"];
    if (overrides.kind() == Kind::Object)
        for (const Value::Member &m : overrides.asObject()) c.setPostOverride(m.first, m.second);
}

void encodeParticles(O &n, ParticleSystemNode &p)
{
    n.emplace_back("particlesPerSecond", f(p.particlesPerSecond));
    n.emplace_back("particleScale", f(p.particleScale));
    n.emplace_back("dissipate", Value(p.dissipate));
    n.emplace_back("dissipateInv", Value(p.dissipateInv));
    n.emplace_back("gravityComplement", f(p.gravityComplement));
    n.emplace_back("randomRotation", Value(p.randomRotation));
    n.emplace_back("additive", Value(p.useAdditive));
    n.emplace_back("lifeLength", f(p.lifeLength));
    n.emplace_back("speed", f(p.speed));
    n.emplace_back("texture", Value(p.textureGuid));
    n.emplace_back("speedError", f(p.speedError));
    n.emplace_back("lifeError", f(p.lifeError));
    n.emplace_back("scaleError", f(p.scaleError));
    n.emplace_back("maxParticles", Value(p.maxParticles));
    n.emplace_back("shape", Value(ParticleSystemNode::shapeName(p.shape)));
    n.emplace_back("orientation", Value(ParticleSystemNode::orientationName(p.orientation)));
    n.emplace_back("preset", Value(ParticleSystemNode::presetName(p.preset)));
    n.emplace_back("coneAngle", f(p.coneAngle));
    n.emplace_back("turbulence", f(p.turbulence));
    n.emplace_back("rotationSpeedMin", f(p.rotationSpeedMin));
    n.emplace_back("rotationSpeedMax", f(p.rotationSpeedMax));
    n.emplace_back("burstDuration", f(p.burstDuration));
    n.emplace_back("burstRepeatDelay", f(p.burstRepeatDelay));
    n.emplace_back("startDelay", f(p.startDelay));
    n.emplace_back("alphaHash", Value(p.alphaHash));
    n.emplace_back("distortion", Value(p.distortion));
    n.emplace_back("extents", vec3ToValue(p.extents));
    n.emplace_back("innerExtents", vec3ToValue(p.innerExtents));
    n.emplace_back("wind", vec3ToValue(p.wind));
    n.emplace_back("emitColourStart", colourRowValue(p.emitColourStart));
    n.emplace_back("emitColourEnd", colourRowValue(p.emitColourEnd));
    n.emplace_back("colourFade1", colourRowValue(p.colourFade1));
    n.emplace_back("colourFade2", colourRowValue(p.colourFade2));
    n.emplace_back("colourFadeSwitch", f(p.colourFadeSwitch));
    n.emplace_back("colourRampGuid", Value(p.colourRampGuid));
    n.emplace_back("scaleRate", f(p.scaleRate));
    n.emplace_back("scaleRateMultiply", Value(p.scaleRateMultiply));
    Value::Array colourKeys;
    for (const ParticleColourKey &k : p.colourKeys)
        colourKeys.emplace_back(O{{"time", f(k.time)}, {"r", f(k.r)}, {"g", f(k.g)}, {"b", f(k.b)}, {"a", f(k.a)}});
    n.emplace_back("colourKeys", Value(std::move(colourKeys)));
    Value::Array scaleKeys;
    for (const ParticleScaleKey &k : p.scaleKeys) scaleKeys.emplace_back(O{{"time", f(k.time)}, {"scale", f(k.scale)}});
    n.emplace_back("scaleKeys", Value(std::move(scaleKeys)));
}

void decodeParticles(const Value &n, ParticleSystemNode &p)
{
    p.setPPS(num(n, "particlesPerSecond", p.particlesPerSecond));
    p.setParticleScale(num(n, "particleScale", p.particleScale));
    p.setDissipation(boolOr(n, "dissipate", p.dissipate));
    p.setDissipationInv(boolOr(n, "dissipateInv", p.dissipateInv));
    p.setRandomRotation(boolOr(n, "randomRotation", p.randomRotation));
    p.setGravity(num(n, "gravityComplement", p.gravityComplement));
    p.setBlendMode(boolOr(n, "additive", p.useAdditive));
    p.setLife(num(n, "lifeLength", p.lifeLength));
    p.setSpeed(num(n, "speed", p.speed));
    p.speedError = num(n, "speedError", p.speedError);
    p.lifeError = num(n, "lifeError", p.lifeError);
    p.scaleError = num(n, "scaleError", p.scaleError);
    p.maxParticles = intOr(n, "maxParticles", p.maxParticles);
    if (n["shape"].kind() == Kind::String) p.shape = ParticleSystemNode::shapeFromName(n["shape"].asString());
    if (n["orientation"].kind() == Kind::String)
        p.orientation = ParticleSystemNode::orientationFromName(n["orientation"].asString());
    if (n["preset"].kind() == Kind::String) p.preset = ParticleSystemNode::presetFromName(n["preset"].asString());
    p.coneAngle = num(n, "coneAngle", p.coneAngle);
    p.turbulence = num(n, "turbulence", p.turbulence);
    p.rotationSpeedMin = num(n, "rotationSpeedMin", p.rotationSpeedMin);
    p.rotationSpeedMax = num(n, "rotationSpeedMax", p.rotationSpeedMax);
    p.burstDuration = num(n, "burstDuration", p.burstDuration);
    p.burstRepeatDelay = num(n, "burstRepeatDelay", p.burstRepeatDelay);
    p.startDelay = num(n, "startDelay", p.startDelay);
    p.alphaHash = boolOr(n, "alphaHash", p.alphaHash);
    p.distortion = boolOr(n, "distortion", p.distortion);
    vecIn(n, "extents", p.extents);
    vecIn(n, "innerExtents", p.innerExtents);
    vecIn(n, "wind", p.wind);
    colourIn(n, "emitColourStart", p.emitColourStart);
    colourIn(n, "emitColourEnd", p.emitColourEnd);
    colourIn(n, "colourFade1", p.colourFade1);
    colourIn(n, "colourFade2", p.colourFade2);
    p.colourFadeSwitch = num(n, "colourFadeSwitch", p.colourFadeSwitch);
    p.colourRampGuid = stringOr(n, "colourRampGuid", p.colourRampGuid);
    p.scaleRate = num(n, "scaleRate", p.scaleRate);
    p.scaleRateMultiply = boolOr(n, "scaleRateMultiply", p.scaleRateMultiply);
    if (n["colourKeys"].kind() == Kind::Array) {
        p.colourKeys.clear();
        for (const Value &o : n["colourKeys"].asArray()) {
            ParticleColourKey k;
            k.time = num(o, "time", k.time);
            k.r = num(o, "r", k.r); k.g = num(o, "g", k.g); k.b = num(o, "b", k.b); k.a = num(o, "a", k.a);
            p.colourKeys.push_back(k);
        }
    }
    if (n["scaleKeys"].kind() == Kind::Array) {
        p.scaleKeys.clear();
        for (const Value &o : n["scaleKeys"].asArray()) {
            ParticleScaleKey k;
            k.time = num(o, "time", k.time);
            k.scale = num(o, "scale", k.scale);
            p.scaleKeys.push_back(k);
        }
    }
    // THE IMAGE BY ITS ASSET: the guid bound with no pixels; the binder loads them
    p.setTexture(Texture2DPtr(), stringOr(n, "texture", p.textureGuid));
}

// ---- the node (scenewriter.cpp:362-588; scenereader.cpp:822-1058) --------------------------------------------------
Value encodeNode(SceneNode &node, int parent, int material)
{
    O n;
    n.emplace_back("parent", Value(parent));
    n.emplace_back("guid", Value(node.getGUID()));
    n.emplace_back("name", Value(node.getName()));
    n.emplace_back("attached", Value(node.isAttached()));
    n.emplace_back("type", nameOf(kNodeTypes, int(node.sceneNodeType)));
    n.emplace_back("pickable", Value(node.isPickable()));
    n.emplace_back("scaleLock", Value(node.getScaleLock()));
    n.emplace_back("pos", vec3ToValue(node.getLocalPos()));
    n.emplace_back("rot", quatToValue(node.getLocalRot()));
    n.emplace_back("scale", vec3ToValue(node.getLocalScale()));
    n.emplace_back("visible", Value(node.isVisible()));
    n.emplace_back("mobility", Value(mobilityName(node.mobility())));
    n.emplace_back("planarReflector", Value(node.getPlanarReflector()));
    n.emplace_back("probeGridExcluded", Value(node.getProbeGridExcluded()));
    n.emplace_back("castShadow", Value(node.getShadowCastingEnabled()));
    n.emplace_back("lightMask", Value(std::int64_t(node.getLightMask())));
    n.emplace_back("socketAttachment",
                   Value(O{{"owner", Value(node.socketOwnerGuid)}, {"socket", Value(node.socketName)}}));
    n.emplace_back("collision", Value(node.isCollisionEnabled()));
    if (AvatarMovement *movement = node.avatar()) {
        const AvatarMovementParams &p = movement->params();
        n.emplace_back("avatar", Value(O{
            {"walkSpeed", f(p.walkSpeed)}, {"runSpeed", f(p.runSpeed)}, {"maxAcceleration", f(p.maxAcceleration)},
            {"brakingDeceleration", f(p.brakingDeceleration)}, {"groundFriction", f(p.groundFriction)},
            {"jumpVelocity", f(p.jumpVelocity)}, {"jumpCount", Value(p.jumpCount)}, {"coyoteTime", f(p.coyoteTime)},
            {"jumpReArm", f(p.jumpReArm)}, {"airControl", f(p.airControl)}, {"gravityScale", f(p.gravityScale)},
            {"maxStepHeight", f(p.maxStepHeight)}, {"walkableFloorAngle", f(p.walkableFloorAngle)},
            {"orientRotationToMovement", Value(p.orientRotationToMovement)}, {"rotationRate", f(p.rotationRate)},
            {"capsuleAuto", Value(p.capsuleAuto)}, {"capsuleRadius", f(p.capsuleRadius)},
            {"capsuleHeight", f(p.capsuleHeight)}, {"asset", Value(node.avatarLink.asset)},
            {"version", Value(node.avatarLink.version)}, {"name", Value(node.avatarLink.name)}}));
    }
    if (AvatarLocomotion *loco = node.locomotion()) {
        O l;
        l.emplace_back("default", Value(loco->usesDefaultAsset()));
        O roles;   // every role; "" is an unset one (ClipRoles::has is a non-empty name)
        for (int i = 0; i < kClipRoleCount; ++i) roles.emplace_back(clipRoleName(ClipRole(i)), Value(loco->roles().get(ClipRole(i))));
        l.emplace_back("roles", Value(std::move(roles)));
        if (!loco->asset().isEmpty()) l.emplace_back("asset", locomotionAssetToJson(loco->asset()));
        n.emplace_back("locomotion", Value(std::move(l)));
    }
    switch (node.sceneNodeType) {
    case SceneNodeType::Mesh: encodeMesh(n, static_cast<MeshNode &>(node), material); break;
    case SceneNodeType::Light: encodeLight(n, static_cast<LightNode &>(node)); break;
    case SceneNodeType::ParticleSystem: encodeParticles(n, static_cast<ParticleSystemNode &>(node)); break;
    case SceneNodeType::Decal: encodeDecal(n, static_cast<DecalNode &>(node)); break;
    case SceneNodeType::Camera: encodeCamera(n, static_cast<CameraNode &>(node)); break;
    default: break;
    }
    encodeAnimations(n, node);
    if (node.isPhysicsBody) {
        const PhysicsProperty &phys = node.physicsProperty;
        Value::Array constraints;
        for (const ConstraintProperty &c : phys.constraints)
            constraints.emplace_back(O{{"constraintFrom", Value(c.constraintFrom)}, {"constraintTo", Value(c.constraintTo)},
                                       {"constraintType", Value(constraintTypes().nameOf(int(c.constraintType)))}});
        n.emplace_back("physics", Value(O{
            {"centerOfMass", vec3ToValue(phys.centerOfMass)}, {"pivot", vec3ToValue(phys.pivotPoint)},
            {"static", Value(phys.isStatic)}, {"collisionMargin", f(phys.objectCollisionMargin)},
            {"damping", f(phys.objectDamping)}, {"mass", f(phys.objectMass)}, {"friction", f(phys.objectFriction)},
            {"bounciness", f(phys.objectRestitution)}, {"shape", Value(physicsShapes().nameOf(int(phys.shape)))},
            {"type", Value(physicsTypes().nameOf(int(phys.type)))}, {"constraints", Value(std::move(constraints))}}));
    }
    return Value(std::move(n));
}

SceneNodePtr createNode(const Value &n)
{
    const std::string type = stringOr(n, "type", "empty");
    if (type == "mesh") return MeshNode::create();
    if (type == "light") return LightNode::create();
    if (type == "particle system") return ParticleSystemNode::create();
    if (type == "decal") return DecalNode::create();
    if (type == "camera") return CameraNode::create();
    return SceneNode::create();
}

void decodeNode(const Value &n, const SceneNodePtr &node, const Value::Array &materials)
{
    switch (node->sceneNodeType) {
    case SceneNodeType::Mesh: decodeMesh(n, static_cast<MeshNode &>(*node), materials); break;
    case SceneNodeType::Light: decodeLight(n, static_cast<LightNode &>(*node)); break;
    case SceneNodeType::ParticleSystem: decodeParticles(n, static_cast<ParticleSystemNode &>(*node)); break;
    case SceneNodeType::Decal: decodeDecal(n, static_cast<DecalNode &>(*node)); break;
    case SceneNodeType::Camera: decodeCamera(n, static_cast<CameraNode &>(*node)); break;
    default: break;
    }
    Vec3 pos = node->getLocalPos(), scale = node->getLocalScale();
    if (vec3FromValue(n["pos"], pos)) node->setLocalPos(pos);
    Quat rot;
    if (quatFromValue(n["rot"], rot)) node->setLocalRot(rot);
    if (vec3FromValue(n["scale"], scale)) node->setLocalScale(scale);
    decodeAnimations(n, node);
    node->setName(stringOr(n, "name", node->getName()));
    const std::string guid = stringOr(n, "guid");
    node->setGUID(guid.empty() ? newGuid() : guid);
    node->setAttached(boolOr(n, "attached", node->isAttached()));
    node->setPickable(boolOr(n, "pickable", node->isPickable()));
    node->setScaleLock(boolOr(n, "scaleLock", node->getScaleLock()));
    node->setVisible(boolOr(n, "visible", node->isVisible()));
    node->setPlanarReflector(boolOr(n, "planarReflector", node->getPlanarReflector()));
    node->setProbeGridExcluded(boolOr(n, "probeGridExcluded", node->getProbeGridExcluded()));
    node->setShadowCastingEnabled(boolOr(n, "castShadow", node->getShadowCastingEnabled()));
    node->setLightMask(std::uint32_t(std::int64_t(numberOr(n, "lightMask", double(node->getLightMask()))) & 0xFFFFFFFFll));
    // the RAW setter: the parent chain is not built yet; applyStaticDefaults (the caller's tail) acts on it
    Mobility mobility = Mobility::Auto;
    if (n["mobility"].kind() == Kind::String && mobilityFromName(n["mobility"].asString(), mobility) &&
        mobility != Mobility::Auto)
        node->_setMobility(mobility);
    {
        const Value &a = n["socketAttachment"];
        const std::string owner = stringOr(a, "owner"), socket = stringOr(a, "socket");
        if (!owner.empty() && !socket.empty()) node->setSocketAttachment(owner, socket);
    }
    node->collisionEnabled = boolOr(n, "collision", node->collisionEnabled);
    if (const Value *a = n.find("avatar")) {
        auto movement = AvatarMovementPtr(new AvatarMovement());
        AvatarMovementParams p;
        p.walkSpeed = num(*a, "walkSpeed", p.walkSpeed);
        p.runSpeed = num(*a, "runSpeed", p.runSpeed);
        p.maxAcceleration = num(*a, "maxAcceleration", p.maxAcceleration);
        p.brakingDeceleration = num(*a, "brakingDeceleration", p.brakingDeceleration);
        p.groundFriction = num(*a, "groundFriction", p.groundFriction);
        p.jumpVelocity = num(*a, "jumpVelocity", p.jumpVelocity);
        p.jumpCount = intOr(*a, "jumpCount", p.jumpCount);
        p.coyoteTime = num(*a, "coyoteTime", p.coyoteTime);
        p.jumpReArm = num(*a, "jumpReArm", p.jumpReArm);
        p.airControl = num(*a, "airControl", p.airControl);
        p.gravityScale = num(*a, "gravityScale", p.gravityScale);
        p.maxStepHeight = num(*a, "maxStepHeight", p.maxStepHeight);
        p.walkableFloorAngle = num(*a, "walkableFloorAngle", p.walkableFloorAngle);
        p.orientRotationToMovement = boolOr(*a, "orientRotationToMovement", p.orientRotationToMovement);
        p.rotationRate = num(*a, "rotationRate", p.rotationRate);
        p.capsuleAuto = boolOr(*a, "capsuleAuto", p.capsuleAuto);
        p.capsuleRadius = num(*a, "capsuleRadius", p.capsuleRadius);
        p.capsuleHeight = num(*a, "capsuleHeight", p.capsuleHeight);
        movement->setParams(p);
        node->setAvatarComponent(movement);
        node->avatarLink.asset = stringOr(*a, "asset");
        node->avatarLink.version = stringOr(*a, "version");
        node->avatarLink.name = stringOr(*a, "name");
    }
    if (const Value *l = n.find("locomotion")) {
        const AvatarMovementParams mp = node->avatar() ? node->avatar()->params() : AvatarMovementParams();
        auto loco = AvatarLocomotionPtr(new AvatarLocomotion());
        ClipRoles roles;
        const Value &r = (*l)["roles"];
        for (int i = 0; i < kClipRoleCount; ++i)
            if (const Value *name = r.find(clipRoleName(ClipRole(i))))
                if (name->kind() == Kind::String) roles.set(ClipRole(i), name->asString());
        loco->markRolesFromFile(roles, boolOr(*l, "default", true));
        LocomotionAsset asset;
        std::string err;
        // a refused asset (a hand edit outside the closed vocabulary) falls back to the generated default, as today
        if (!(l->find("asset") && locomotionAssetFromJson((*l)["asset"], asset, &err) &&
              loco->setAssetPreservingDefaultFlag(asset, &err)))
            loco->setDefaultAsset(roles, mp.walkSpeed, mp.runSpeed);
        node->setLocomotionComponent(loco);
    }
    node->isPhysicsBody = n.find("physics") != nullptr;
    if (const Value *ph = n.find("physics")) {
        PhysicsProperty &phys = node->physicsProperty;
        vecIn(*ph, "centerOfMass", phys.centerOfMass);
        vecIn(*ph, "pivot", phys.pivotPoint);
        phys.isStatic = boolOr(*ph, "static", phys.isStatic);
        phys.objectCollisionMargin = num(*ph, "collisionMargin", phys.objectCollisionMargin);
        phys.objectDamping = num(*ph, "damping", phys.objectDamping);
        phys.objectMass = num(*ph, "mass", phys.objectMass);
        phys.objectFriction = num(*ph, "friction", phys.objectFriction);
        phys.objectRestitution = num(*ph, "bounciness", phys.objectRestitution);
        enumIn(*ph, "shape", physicsShapes(), phys.shape);
        enumIn(*ph, "type", physicsTypes(), phys.type);
        const Value &constraints = (*ph)["constraints"];
        if (constraints.kind() == Kind::Array) {
            for (const Value &c : constraints.asArray()) {
                ConstraintProperty prop;
                prop.constraintFrom = stringOr(c, "constraintFrom");
                prop.constraintTo = stringOr(c, "constraintTo");
                enumIn(c, "constraintType", constraintTypes(), prop.constraintType);
                phys.constraints.push_back(prop);
            }
        }
    }
}

struct Walk {
    const std::unordered_set<std::string> *omitted = nullptr;
    EncodeReport &report;
    Value::Array nodes, materials;
    std::unordered_map<std::string, int> table;   // a material's compact text -> its index
    double internMs = 0.0;

    int intern(const MaterialPtr &mat)
    {
        if (!mat) return -1;
        const auto t0 = std::chrono::steady_clock::now();
        Value m = encodeMaterial(mat);
        EncodeReport scratch;
        guardNonFinite(m, std::string(), scratch);
        std::string text, why;
        json::write(m, text, why);
        auto it = table.find(text);
        int index = 0;
        if (it != table.end()) {
            index = it->second;
        } else {
            index = int(materials.size());
            table.emplace(std::move(text), index);
            const std::string at = "tree.materials[" + std::to_string(index) + "]";
            if (scratch.nonFinite && report.firstNonFinite.empty()) report.firstNonFinite = at + scratch.firstNonFinite;
            report.nonFinite += scratch.nonFinite;
            materials.emplace_back(std::move(m));
        }
        internMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return index;
    }

    void visit(SceneNode &node, int parent)
    {
        const int self = int(nodes.size());
        const int material = node.sceneNodeType == SceneNodeType::Mesh
                                 ? intern(static_cast<MeshNode &>(node).getMaterial()) : -1;
        Value n = encodeNode(node, parent, material);
        guardNonFinite(n, "tree.nodes[" + std::to_string(self) + "]", report);
        nodes.emplace_back(std::move(n));
        for (int i = 0; i < node.childCount(); ++i) {
            SceneNode *child = node.childAt(i);
            if (!child || (omitted && omitted->count(child->getGUID()))) continue;   // spawned during Play
            visit(*child, self);
        }
    }
};

}   // namespace

void guardNonFinite(Value &value, const std::string &path, EncodeReport &report)
{
    switch (value.kind()) {
    case Kind::Number:
        if (!std::isfinite(value.asNumber())) {
            if (report.firstNonFinite.empty()) report.firstNonFinite = path;
            ++report.nonFinite;
            value = Value();
        }
        break;
    case Kind::Array: {
        Value::Array &a = value.asArray();
        for (std::size_t i = 0; i < a.size(); ++i) guardNonFinite(a[i], path + "[" + std::to_string(i) + "]", report);
        break;
    }
    case Kind::Object:
        for (Value::Member &m : value.asObject()) guardNonFinite(m.second, path + "." + m.first, report);
        break;
    default:
        break;
    }
}

Value encodeTree(const std::vector<SceneNodePtr> &roots, const std::unordered_set<std::string> *omitted,
                 EncodeReport &report)
{
    Walk walk{omitted, report, {}, {}, {}, 0.0};
    for (const SceneNodePtr &root : roots)
        if (root) walk.visit(*root, -1);
    report.nodes = int(walk.nodes.size());
    report.materials = int(walk.materials.size());
    report.internMs = walk.internMs;
    O tree;
    tree.emplace_back("materials", Value(std::move(walk.materials)));
    tree.emplace_back("nodes", Value(std::move(walk.nodes)));
    return Value(std::move(tree));
}

std::vector<SceneNodePtr> decodeTree(const Value &tree, std::string &why, const SceneNodePtr &into)
{
    // STRUCTURE FIRST, the whole tree: nothing is half-read
    const Value &nodes = tree["nodes"], &materials = tree["materials"];
    if (nodes.kind() != Kind::Array) { why = "the tree's nodes are not an array"; return {}; }
    if (materials.kind() != Kind::Array) { why = "the tree's materials are not an array"; return {}; }
    const Value::Array &list = nodes.asArray();
    const int tableSize = int(materials.asArray().size());
    int rootCount = 0;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const std::string at = "node " + std::to_string(i);
        if (list[i].kind() != Kind::Object) { why = at + " is not an object"; return {}; }
        const Value &parent = list[i]["parent"];
        if (parent.kind() != Kind::Int || parent.asInt() < -1 || parent.asInt() >= std::int64_t(i)) {
            why = at + ": its parent is not an earlier node";
            return {};
        }
        rootCount += parent.asInt() == -1;
        if (const Value *m = list[i].find("material")) {
            if (m->kind() != Kind::Int || m->asInt() < -1 || m->asInt() >= tableSize) {
                why = at + ": its material is outside the table";
                return {};
            }
        }
    }
    if (into && (rootCount != 1 || list.empty())) { why = "the tree does not hold exactly one root"; return {}; }

    std::vector<SceneNodePtr> built(list.size()), roots;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const Value &n = list[i];
        const int parent = int(n["parent"].asInt());
        if (into && parent == -1) {   // the one root IS `into`: everything it carries but its transform
            const Vec3 pos = into->getLocalPos(), scale = into->getLocalScale();
            const Quat rot = into->getLocalRot();
            const std::string guid = into->getGUID();
            decodeNode(n, into, materials.asArray());
            if (stringOr(n, "guid").empty()) into->setGUID(guid);   // keeps its own, never a minted one
            into->setLocalPos(pos);
            into->setLocalRot(rot);
            into->setLocalScale(scale);
            built[i] = into;
            roots.push_back(into);
            continue;
        }
        const SceneNodePtr node = createNode(n);
        decodeNode(n, node, materials.asArray());
        built[i] = node;
        if (parent == -1) roots.push_back(node);
        else built[std::size_t(parent)]->addChild(node, false);   // the local TRS just read IS the local transform
    }
    return roots;
}

}}  // namespace iris::format
