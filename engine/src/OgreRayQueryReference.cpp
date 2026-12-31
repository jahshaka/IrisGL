// THE REFERENCE (PHOTON-REBUILD S0 a3; SPECS/REFEREE_SPEC.md): Scene::reference - the scene's own
// materials and lights walked into the reference's tables (ReferenceTables.cpp), the batches dispatched (rq_reference.comp
// through OgreRayQuery.cpp's rayReferenceBatch: the ray tier's class lives in that file) and folded in double: each term's
// mean over every sample and its SE from the spread of the batches' means, the even batches' mean beside it (the two
// halves), until the question's target or its cap; and THE KEY's parts, the content the answer depends on (S0 a5). A
// TEST AND TOOL path (its callers: tests/, the lab's verbs and engine.reference.trace - row source.reference_tool_only),
// never a frame's: it blocks on every batch and every download.
#include "Atmosphere.h"
#include "EnginePrivate.h"
#include "GpuScene.h"
#include "ReferenceTables.h"
#include "jahshaka/engine/Reference.h"

#include <OgreAsyncTextureTicket.h>
#include <OgreItem.h>
#include <OgreLight.h>
#include <OgreMesh2.h>
#include <OgrePixelFormatGpuUtils.h>
#include <OgreRenderSystem.h>
#include <OgreRoot.h>
#include <OgreSceneNode.h>
#include <OgreSubMesh2.h>
#include <OgreTextureGpu.h>
#include <OgreTextureGpuManager.h>
#include <Vao/OgreAsyncTicket.h>
#include <Vao/OgreIndexBufferPacked.h>
#include <Vao/OgreVertexArrayObject.h>
#include <Vao/OgreVertexBufferPacked.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace jahshaka {
namespace engine {
namespace detail {

namespace {

constexpr unsigned kTerms = 5u;   // the five a batch carries; Whole is their sum, folded per batch

}   // namespace

bool OgreScene::reference(const ReferenceQuestion &q, ReferenceAnswer &a) {
    // U3 stage 4a: a read on the host's side is a REQUEST, answered on the engine's side.
    if (hostPosts()) { bool r = false; requestOnEngine([&] { r = reference(q, a); }); return r; }
    JAH_HOST_CALL("Scene::reference");
    a = ReferenceAnswer();
    if (q.width < 1u || q.width > 4096u || q.height < 1u || q.height > 4096u || q.cameras < 1u || q.cameras > 2u ||
        q.batches < 32u || q.samplesPerBatch < 1u || q.samplesPerBatch > 4096u || q.bounces > 62u ||
        uint64_t(q.batches) * q.samplesPerBatch > (uint64_t(1) << 32)) {
        // the last: a path's index (batch x samples + sample) is one word of its random key (jah_ref_random.glsl)
        mError = "Scene::reference: a picture of 1..4096 a side, 1 or 2 cameras, 32 batches or more, 1..4096 samples a "
                 "batch, at most 2^32 paths a pixel, at most 62 bounces";
        return false;
    }
    if (!mEngine || !mEngine->mRayTier) { mError = "Scene::reference: the ray tier is not open"; return false; }

    // ---- THE SCENE, WALKED: what the raster shades with ------------------------------------------------------------
    ReferenceSceneIn in;
    std::vector<const Node *> instanceNodes;   // in.instances' nodes, in order (THE KEY's instances)
    std::map<MaterialId, uint32_t> materialIndex;
    for (Node *n : mItemNodes) {
        if (!n || !n->item || n->itemSlot == size_t(-1)) continue;
        // what a judged view draws: shown items; a helper is furniture (never traced, closed in a judged view) unless
        // it is a backdrop, which every view draws (ReferenceTables.h's list)
        if (!n->shown || (n->helper && !n->backdrop)) continue;
        const auto mit = mMaterials.find(n->materialRef);
        if (mit == mMaterials.end()) continue;
        auto at = materialIndex.find(n->materialRef);
        if (at == materialIndex.end()) {
            ReferenceMaterialIn m;
            m.params = mit->second.params;
            // the FAMILY the material renders through, read from its record (setPbrMaterial ignores
            // params.shadingModel): an unlit overlay or an Unlit / Distortion shading model is refused as what it is
            if (mit->second.distortion) m.params.shadingModel = ShadingModel::Distortion;
            else if (mit->second.unlit) m.params.shadingModel = ShadingModel::Unlit;
            m.customPiece = !mit->second.customPiece[0].empty() || !mit->second.customPiece[1].empty();
            for (size_t s = 0; s < kPbrTextureSlotCount; ++s) m.texture[s] = mit->second.boundTextures[s];
            at = materialIndex.emplace(n->materialRef, uint32_t(in.materials.size())).first;
            in.materials.push_back(m);
        }
        ReferenceInstanceIn inst;
        inst.slot = uint32_t(n->itemSlot);
        inst.material = at->second;
        const auto meshIt = mMeshes.find(n->meshRef);
        inst.meshHasTangents = meshIt != mMeshes.end() && meshIt->second.hasTangents;
        inst.castShadows = n->castShadow;
        inst.lightMask = n->lightMask;
        inst.cull = n->faceCull;
        inst.traced = (gpuFlagsFor(*n) & kGpuRayTraced) != 0u;
        inst.alphaTested = (gpuFlagsFor(*n) & kGpuAlphaTested) != 0u;
        // the tangent's offset the raster's own decode reads (composeGpuInstance: submesh 0's float4 VES_TANGENT)
        if (mGpuScene.live()) inst.tangentOffset = mGpuScene.entry(uint32_t(n->itemSlot)).raster[1];
        in.instances.push_back(inst);
        instanceNodes.push_back(n);
    }
    for (const NodeId id : mLightNodes) {
        const auto it = mNodes.find(id);
        if (it == mNodes.end() || !it->second.light) continue;
        Ogre::Light *L = it->second.light;
        if (!L->getVisible()) continue;   // a hidden light lights nothing
        ReferenceLightIn l;
        switch (L->getType()) {
        case Ogre::Light::LT_DIRECTIONAL: l.type = LightType::Directional; break;
        case Ogre::Light::LT_SPOTLIGHT:   l.type = LightType::Spot; break;
        case Ogre::Light::LT_POINT:       l.type = LightType::Point; break;
        default:                          l.type = LightType::Area; break;
        }
        // the pose as the graph holds it now (the Updated forms: a light set since the last frame's update included)
        const Ogre::Vector3 p = L->getParentNode()->_getDerivedPositionUpdated();
        const Ogre::Vector3 d = L->getDerivedDirectionUpdated();
        l.position[0] = p.x; l.position[1] = p.y; l.position[2] = p.z;
        l.direction[0] = d.x; l.direction[1] = d.y; l.direction[2] = d.z;
        const Ogre::ColourValue cd = L->getDiffuseColour(), cs = L->getSpecularColour();
        l.diffuse = Colour(cd.r, cd.g, cd.b);
        l.specular = Colour(cs.r, cs.g, cs.b);
        l.powerScale = L->getPowerScale();
        // OgreScene::setLight's packing: setAttenuation(range, 1, source radius, 0)
        l.range = L->getAttenuationRange();
        l.sourceRadius = L->getAttenuationLinear();
        l.spotInner = L->getSpotlightInnerAngle().valueRadians();
        l.spotOuter = L->getSpotlightOuterAngle().valueRadians();
        l.spotFalloff = L->getSpotlightFalloff();
        if (l.type == LightType::Area) {
            // the rectangle as HlmsPbs places it (OgreHlmsPbs.cpp fillBuffers: the node's x and y axes x the derived
            // rect size / 2, Light::getDerivedRectSize's scale), at the graph-updated pose
            Ogre::Node *pn = L->getParentNode();
            const Ogre::Quaternion o = pn->_getDerivedOrientationUpdated();
            const Ogre::Vector3 sc = pn->_getDerivedScaleUpdated();
            const Ogre::Vector3 hx = o.xAxis() * (0.5f * L->getRectSize().x * sc.x);
            const Ogre::Vector3 hy = o.yAxis() * (0.5f * L->getRectSize().y * sc.y);
            for (int k = 0; k < 3; ++k) { l.rectHalfX[k] = hx[k]; l.rectHalfY[k] = hy[k]; }
            l.doubleSided = L->getDoubleSided();
        }
        l.castShadows = L->getCastShadows();
        l.profile = !it->second.lightProfilePath.empty();
        l.lightMask = L->getLightMask();
        in.lights.push_back(l);
    }
    in.fog = (mFogDescKnown && mLastFogDesc.enabled) || mHeightFogOn;
    in.decals = mDecalCount > 0u;
    for (const auto &kv : mNodes) {
        if (!kv.second.shown || (kv.second.helper && !kv.second.backdrop)) continue;
        if (kv.second.particleSystem) in.particles = true;
        if (kv.second.billboards) in.billboards = true;
    }
    // the ambient the raster applies (the live SH; zeros = none given) and the sky it draws
    if (mAmbientShKnown) std::memcpy(in.ambientSh, mLastAmbientSh, sizeof in.ambientSh);
    in.skyDrawn = mSkyDesc.mode != SkyMode::NoSky || mEnvDesc.source == EnvironmentSource::Cubemap ||
                  mSkyDesc.clouds.enabled;
    // THE ATMOSPHERE, READ (S0 a4): the planet's air is the sky, no cloud layer over it, no environment cube in its
    // place, and its sky-view table made (a frame has run its jobs)
    in.skyAtmosphere = mSkyDesc.mode == SkyMode::Atmosphere && mAtmoSkyOn && mAtmosphere && mAtmosphere->skyViewLut() &&
                       !mSkyDesc.clouds.enabled && mEnvDesc.source != EnvironmentSource::Cubemap;

    const ReferenceTables tables = buildReferenceTables(in);
    a.refusals = tables.refusals;
    if (!a.refusals.empty()) return true;   // refused: answered, by name

    a.width = q.width; a.height = q.height; a.cameras = q.cameras;
    ReferenceBatch rb;
    rb.tables = &tables;
    rb.width = q.width; rb.height = q.height; rb.cameras = q.cameras; rb.samples = q.samplesPerBatch;
    rb.seed = q.seed;
    rb.bounces = q.bounces;
    for (int c = 0; c < 3; ++c) rb.background[c] = q.background[c];
    // THE SUN DISC a camera ray can see (SkyDesc::sun: drawn over whatever sky is bound, a colour's included; never in
    // the environment an escaping bounce reads - the sun's light is its directional light's): read, JahSunDisc_ps.glsl
    if (mSkyDesc.sun.enabled) {
        const float *s = mSkyDesc.sun.dir;
        const float len = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
        if (len > 0.0f) {
            for (int c = 0; c < 3; ++c) rb.sunDisc[c] = s[c] / len;
            rb.sunDisc[3] = std::cos(0.5f * mSkyDesc.sun.angularDiameterDeg * 3.14159265f / 180.0f);
        }
    }
    if (mSkyDesc.sun.enabled) {
        rb.sunColour[0] = mSkyDesc.sun.colour.r;
        rb.sunColour[1] = mSkyDesc.sun.colour.g;
        rb.sunColour[2] = mSkyDesc.sun.colour.b;
    }
    // THE TEXTURES: each binding's TextureGpu (the raster's own, every mip; level 0 read) and its slice of its pool, its
    // data waited for (a test and tool path: it blocks)
    for (const uint32_t id : tables.textures) {
        const auto it = mTextures.find(TextureId(id));
        if (it == mTextures.end() || !it->second.texture) {
            mError = "Scene::reference: a material names a texture the scene does not hold";
            return false;
        }
        it->second.texture->waitForData();
        rb.textures.push_back(it->second.texture);
        rb.slices.push_back(uint32_t(it->second.texture->getInternalSliceStart()));
    }
    // THE ATMOSPHERE as its sky pass reads it (JahAtmosphere::pushQuadConstants, JahAtmosphereSky_ps.glsl)
    if (tables.skyAtmosphere) {
        const AtmosphereModel &m = mAtmosphere->model();
        rb.skyLut = mAtmosphere->skyViewLut();
        rb.atmoPlanet[0] = m.planetRadiusKm;
        rb.atmoPlanet[1] = m.planetRadiusKm + m.atmosphereHeightKm;
        rb.atmoPlanet[2] = m.planetRadiusKm + mAtmosphere->observerKm();
        rb.atmoPlanet[3] = JahAtmosphere::kApMaxKm;
        const Ogre::Vector3 toSun = mAtmosphere->sunDir(), e = mAtmosphere->skyRadianceScale();
        for (int c = 0; c < 3; ++c) { rb.atmoSunDir[c] = toSun[c]; rb.atmoSkyE[c] = e[c]; }
        rb.atmoLutSize[0] = float(JahAtmosphere::kSkyW);
        rb.atmoLutSize[1] = float(JahAtmosphere::kSkyH);
    }
    rb.camera[0] = q.camera[0];
    rb.camera[1] = q.camera[1];

    // ---- THE KEY's PARTS (S0 a5; irisgl/referee/referencelaw.h THE KEY: every part its CONTENT, in the law's order) ---
    if (q.key || q.keyOnly) {
        const auto put = [](std::string &s, const void *p, size_t n) { s.append(static_cast<const char *>(p), n); };
        // a texture's level 0, each row's texels (a block format: its rows of blocks) alone, never the ticket's row padding
        const auto putLevel0 = [&](std::string &s, Ogre::TextureGpu *t) {
            using Pf = Ogre::PixelFormatGpuUtils;
            const Ogre::PixelFormatGpu format = t->getPixelFormat();
            const uint32_t rowHeight = Pf::isCompressed(format) ? Pf::getCompressedBlockHeight(format, false) : 1u;
            Ogre::TextureGpuManager *tm = mRoot->getRenderSystem()->getTextureGpuManager();
            Ogre::AsyncTextureTicket *ticket =
                tm->createAsyncTextureTicket(t->getWidth(), t->getHeight(), 1u, Ogre::TextureTypes::Type2D, format);
            ticket->download(t, 0u, true);
            const Ogre::TextureBox box = ticket->map(0);
            const size_t rowBytes = Pf::getSizeBytes(box.width, 1u, 1u, 1u, format);
            for (uint32_t y = 0; y < box.height; y += rowHeight) put(s, box.at(0, y, 0), rowBytes);
            ticket->unmap();
            tm->destroyAsyncTextureTicket(ticket);
        };
        std::string materials, lights, sky, instances, cameras, size, seed;
        put(materials, tables.materials.data(), tables.materials.size() * sizeof(ReferenceMaterialRow));
        // ...and each bound texture's content, in binding order (the rows name a binding, never a texture): its size, its
        // format and level 0, the one level the kernel reads. A scene that binds none adds nothing here.
        for (Ogre::TextureGpu *t : rb.textures) {
            const uint32_t head[3] = {t->getWidth(), t->getHeight(), uint32_t(t->getPixelFormat())};
            put(materials, head, sizeof head);
            putLevel0(materials, t);
        }
        put(lights, tables.lights.data(), tables.lights.size() * sizeof(ReferenceLightRow));
        const uint32_t skyFlags =
            (tables.skyConstant ? 1u : 0u) | (tables.skyDrawn ? 2u : 0u) | (tables.skyAtmosphere ? 4u : 0u);
        put(sky, tables.sky, sizeof tables.sky);
        put(sky, &skyFlags, sizeof skyFlags);
        put(sky, q.background, sizeof q.background);
        // the sun disc: its cone and its radiance (rb.sunColour, what a camera ray inside the cone reads)
        put(sky, rb.sunDisc, sizeof rb.sunDisc);
        put(sky, rb.sunColour, sizeof rb.sunColour);
        // THE ATMOSPHERE the kernel reads (tables.skyAtmosphere): the sky pass's constants here, its sky-view table's
        // texels downloaded below with the meshes (every byte refSky can read)
        if (tables.skyAtmosphere) {
            put(sky, rb.atmoPlanet, sizeof rb.atmoPlanet);
            put(sky, rb.atmoSunDir, sizeof rb.atmoSunDir);
            put(sky, rb.atmoSkyE, sizeof rb.atmoSkyE);
            put(sky, rb.atmoLutSize, sizeof rb.atmoLutSize);
        }
        // instances: each traced one's slot, its slot word (material row and cull), its world transform's three rows
        // and the index of its mesh in the list that follows; then each mesh's level-0 geometry - every submesh's
        // vertex buffers and index buffer, read back from the device (the bytes the TLAS and the hit rows are built on)
        std::vector<const Ogre::Mesh *> meshes;
        for (size_t k = 0; k < in.instances.size(); ++k) {
            const Node *n = instanceNodes[k];
            if (n->counted.rigged && a.keyWhy.empty()) a.keyWhy = "the key does not hash a rigged instance's posed vertices";
            const uint32_t slot = in.instances[k].slot;
            const uint32_t word = slot < tables.slots.size() ? tables.slots[slot] : kReferenceNoRow;
            const Ogre::Matrix4 &m = n->node->_getFullTransformUpdated();
            float rows[12];
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 4; ++c) rows[r * 4 + c] = float(m[size_t(r)][size_t(c)]);
            const Ogre::Mesh *mesh = n->item->getMesh().get();
            const auto at = std::find(meshes.begin(), meshes.end(), mesh);
            const uint32_t meshIndex = uint32_t(at - meshes.begin());
            if (at == meshes.end()) meshes.push_back(mesh);
            put(instances, &slot, sizeof slot);
            put(instances, &word, sizeof word);
            put(instances, rows, sizeof rows);
            put(instances, &meshIndex, sizeof meshIndex);
        }
        if (Ogre::RenderSystem *rs = mRoot ? mRoot->getRenderSystem() : nullptr) rs->flushCommands();
        const auto download = [&](Ogre::BufferPacked *b) {
            const uint32_t bytes = uint32_t(b->getNumElements() * b->getBytesPerElement());
            put(instances, &bytes, sizeof bytes);
            if (!bytes) return;
            Ogre::AsyncTicketPtr ticket = b->readRequest(0, b->getNumElements());
            put(instances, ticket->map(), bytes);
            ticket->unmap();
        };
        for (const Ogre::Mesh *mesh : meshes)
            for (unsigned s = 0, e = unsigned(mesh->getNumSubMeshes()); s < e; ++s) {
                const Ogre::SubMesh *sub = mesh->getSubMesh(s);
                if (!sub || sub->mVao[Ogre::VpNormal].empty() || !sub->mVao[Ogre::VpNormal][0]) continue;
                Ogre::VertexArrayObject *vao = sub->mVao[Ogre::VpNormal][0];
                const uint32_t range[2] = {uint32_t(vao->getPrimitiveStart()), uint32_t(vao->getPrimitiveCount())};
                put(instances, range, sizeof range);
                for (Ogre::VertexBufferPacked *vb : vao->getVertexBuffers()) download(vb);
                if (Ogre::IndexBufferPacked *ib = vao->getIndexBuffer()) download(ib);
            }
        // ...the atmosphere's sky-view table, level 0
        if (tables.skyAtmosphere && rb.skyLut) putLevel0(sky, rb.skyLut);
        put(cameras, &q.cameras, sizeof q.cameras);
        for (unsigned c = 0; c < q.cameras; ++c) put(cameras, &q.camera[c], sizeof(ReferenceCamera));
        const uint32_t wh[2] = {q.width, q.height};
        put(size, wh, sizeof wh);
        put(seed, &q.seed, sizeof q.seed);
        std::string kernel = referenceKernelBytes();   // the tracer, and the length it cuts a path at
        put(kernel, &q.bounces, sizeof q.bounces);
        a.keyParts = {{"materials", materials}, {"lights", lights},   {"sky", sky},
                      {"instances", instances}, {"cameras", cameras}, {"size", size},
                      {"kernel", kernel}, {"seed", seed}};
    }
    if (q.keyOnly) return true;

    // ---- THE BATCHES, folded in double --------------------------------------------------------------------------
    a.samplesPerBatch = q.samplesPerBatch;
    // a target's cap is even: the halves are equal (the STRUCTURE law's RA and RB)
    const unsigned cap = q.seTargetCodes > 0.0 ? (q.batches & ~1u) : q.batches;
    const size_t pixels = size_t(q.width) * q.height * q.cameras;
    // THE FOLD IN PLACE: each term's mean holds the sum of its batch means and its SE their sum of squares until the
    // last batch (one pair of doubles a channel a term: 288 bytes a pixel), evenMean the even batches' sum
    std::vector<double> *sum = a.mean, *sum2 = a.se, *sumEven = a.evenMean;
    for (unsigned t = 0; t < unsigned(ReferenceTerm::Count); ++t) {
        sum[t].assign(pixels * 3u, 0.0);
        sum2[t].assign(pixels * 3u, 0.0);
        sumEven[t].assign(pixels * 3u, 0.0);
    }
    std::vector<uint32_t> firstSlot(pixels, 0xFFFFFFFFu);
    std::vector<uint8_t> impure(pixels, 0u);
    a.lampHits.assign(pixels, 0.0);
    std::vector<uint32_t> words;
    unsigned long long insideLamps = 0;   // path vertices inside a lamp's sphere (above 0 refuses: InsideLamp)
    const double invS = 1.0 / double(q.samplesPerBatch);
    unsigned done = 0, look = 32u;
    for (unsigned b = 0; b < cap; ++b) {
        rb.batch = b;
        std::string err;
        if (!rayReferenceBatch(mEngine->mRayTier, this, rb, words, err) ||
            words.size() != pixels * kReferenceWordsPerPixel) {
            mError = "Scene::reference: " + (err.empty() ? std::string("the batch answered short") : err);
            return false;
        }
        for (size_t i = 0; i < pixels; ++i) {
            const uint32_t *w = &words[i * kReferenceWordsPerPixel];
            double whole[3] = {0.0, 0.0, 0.0};
            for (unsigned t = 0; t < kTerms; ++t)
                for (unsigned c = 0; c < 3u; ++c) {
                    float f;
                    std::memcpy(&f, &w[t * 4u + c], sizeof f);
                    const double m = double(f) * invS;
                    sum[t][i * 3u + c] += m;
                    sum2[t][i * 3u + c] += m * m;
                    if (!(b & 1u)) sumEven[t][i * 3u + c] += m;
                    whole[c] += m;
                }
            for (unsigned c = 0; c < 3u; ++c) {
                sum[kTerms][i * 3u + c] += whole[c];
                sum2[kTerms][i * 3u + c] += whole[c] * whole[c];
                if (!(b & 1u)) sumEven[kTerms][i * 3u + c] += whole[c];
            }
            // (first slot, impure, cut, non-finite), (strays, sky escapes, vertices inside a lamp, the lamp hits' chance)
            const uint32_t *info = &w[kTerms * 4u];
            float hitChance;
            std::memcpy(&hitChance, &info[7], sizeof hitChance);
            a.lampHits[i] += double(hitChance);
            if (b == 0u) firstSlot[i] = info[0];
            if (info[1] != 0u || info[0] != firstSlot[i]) impure[i] = 1u;
            a.cutPaths += info[2];
            a.nonFinite += info[3];
            a.strays += info[4];
            a.skyEscapes += info[5];
            insideLamps += info[6];
        }
        done = b + 1u;
        // THE TARGET's LOOK (ReferenceQuestion: at 32, 64, 128, ... batches and the cap): the share of the pure pixels
        // whose whole picture holds every channel's SE at or under the target x one display code at its mean
        if (q.seTargetCodes > 0.0 && (done == look || done == cap)) {
            const double n = double(done);
            size_t judged = 0, at = 0;
            for (size_t i = 0; i < pixels; ++i) {
                if (impure[i] || firstSlot[i] == 0xFFFFFFFFu) continue;
                ++judged;
                bool ok = true;
                for (unsigned c = 0; c < 3u && ok; ++c) {
                    const double m = sum[kTerms][i * 3u + c] / n;
                    const double var = std::max(0.0, (sum2[kTerms][i * 3u + c] - n * m * m) / (n - 1.0));
                    ok = std::sqrt(var / n) <= q.seTargetCodes * referenceOneCode(m);
                }
                if (ok) ++at;
            }
            a.convergedShare = judged ? double(at) / double(judged) : 0.0;
            a.converged = a.convergedShare >= kReferenceConvergedShare;
            if (a.converged) break;
            look = look < (1u << 30) ? 2u * look : cap;
        }
    }
    a.batches = done;
    if (a.skyEscapes) a.refusals.push_back(ReferenceRefused{ReferenceRefusal::SkyNotRead, 0u});
    if (insideLamps) a.refusals.push_back(ReferenceRefused{ReferenceRefusal::InsideLamp, 0u});
    if (a.cutPaths) a.refusals.push_back(ReferenceRefused{ReferenceRefusal::PathsCut, 0u});
    if (a.nonFinite) a.refusals.push_back(ReferenceRefused{ReferenceRefusal::NonFiniteSample, 0u});
    if (a.strays) a.refusals.push_back(ReferenceRefused{ReferenceRefusal::StrayHit, 0u});
    const double B = double(done), even = double((done + 1u) / 2u);
    for (unsigned t = 0; t < unsigned(ReferenceTerm::Count); ++t)
        for (size_t k = 0; k < pixels * 3u; ++k) {
            const double m = sum[t][k] / B;
            const double var = std::max(0.0, (sum2[t][k] - B * m * m) / (B - 1.0));   // the batch means' variance
            a.mean[t][k] = m;
            a.se[t][k] = std::sqrt(var / B);
            a.evenMean[t][k] = sumEven[t][k] / even;
        }
    a.pure.resize(pixels);
    for (size_t i = 0; i < pixels; ++i) a.pure[i] = (!impure[i] && firstSlot[i] != 0xFFFFFFFFu) ? 1u : 0u;
    return true;
}

}   // namespace detail
}   // namespace engine
}   // namespace jahshaka
