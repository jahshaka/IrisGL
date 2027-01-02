// engine.indirect_draw_gpu_written (ATOM_REWRITE G1) - THE ATOM ID PASS's DRAW, THROUGH OGRE's LAYER ALONE: a compute job
// writes cluster records and two draw commands; RenderSystem::_drawIndirect draws them (384 vertices an instance, the
// unused ones collapsed, no vertex buffer and no index buffer) into a two-layer RG32_UINT target in ONE multiview pass.
// THE PICTURE (64 x 32, cells of 4 x 4 px, 16 x 8 cells a layer): range r's record i fills cell 64 r + (5 i + round) % 64
// (5 is odd: no two records share a cell), the right eye's cell mirrored with its neighbour (cell ^ 1), so the two layers
// differ. Every cell edge is a multiple of 4 px = a dyadic NDC value: the raster is exact and the law is equality.
// THE LAWS, two rounds of different counts (the second overwrites what the first drew from):
//   (1) every texel of both layers holds its record's words {id, instance index, eye}, or the clear's {0xFFFFFFFF, 0};
//   (2) the command and the image come home by tickets that only record (no fence, no flush): not done in the frame that
//       asked, done within the frames in flight + 1, never mapped before;
//   (3) the validation layer, synchronization validation on, says nothing while the rounds are recorded;
//   (4) a barrier asked for inside the open pass is refused (an exception), never recorded;
//   (5) NEGATIVE CONTROL: the same draw with issueBarrier = false is reported SYNC-HAZARD-READ-AFTER-WRITE - so (3) reads
//       the barrier, not a deaf layer.
#include "jahshaka/engine/Engine.h"
#include "../support/enginetesthelpers.h"
#include "../support/validationproof.h"

#include <OgreAsyncTextureTicket.h>
#include <OgreHighLevelGpuProgram.h>
#include <OgreHighLevelGpuProgramManager.h>
#include <OgreHlmsCompute.h>
#include <OgreHlmsComputeJob.h>
#include <OgreHlmsManager.h>
#include <OgrePsoCacheHelper.h>
#include <OgreRenderPassDescriptor.h>
#include <OgreRenderSystem.h>
#include <OgreRoot.h>
#include <OgreRootLayout.h>
#include <OgreTextureGpuManager.h>
#include <Vao/OgreAsyncTicket.h>
#include <Vao/OgreReadOnlyBufferPacked.h>
#include <Vao/OgreUavBufferPacked.h>
#include <Vao/OgreVaoManager.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace jahshaka::engine;

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("ok:   "); std::printf(__VA_ARGS__); std::printf("\n"); } \
    else { std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); ++failures; } std::fflush(stdout); } while (0)

namespace {

constexpr unsigned kW = 64u, kH = 32u, kCell = 4u, kCols = kW / kCell, kRecords = 128u, kCommandWords = 8u;
constexpr uint32_t kEmpty = 0xFFFFFFFFu;   // the id image's clear word (HlmsAtom.h AtomId::kEmpty)

const char *kVertex = R"(#version ogre_glsl_ver_330
#extension GL_EXT_multiview : require
layout( std430, ogre_R0 ) readonly restrict buffer recordLayout { uvec2 records[]; };
out gl_PerVertex { vec4 gl_Position; };
vulkan_layout( location = 0 ) flat out uvec2 ids;
void main()
{
	uvec2 rec = records[gl_InstanceIndex];
	ids = uvec2( rec.y, uint( gl_InstanceIndex ) * 2u + uint( gl_ViewIndex ) );
	if( gl_VertexIndex >= 6 ) { gl_Position = vec4( 2.0, 2.0, 2.0, 1.0 ); return; }
	uint cell = rec.x ^ uint( gl_ViewIndex );
	const uint corner = uint[6]( 0u, 1u, 2u, 2u, 1u, 3u )[gl_VertexIndex];
	vec2 px = vec2( cell % 16u + ( corner & 1u ), cell / 16u + ( corner >> 1u ) ) * 4.0;
	gl_Position = vec4( px / vec2( 32.0, 16.0 ) - 1.0, 0.5, 1.0 );
}
)";
const char *kPixel = R"(#version ogre_glsl_ver_330
vulkan_layout( location = 0 ) flat in uvec2 ids;
vulkan_layout( location = 0 ) out uvec2 outIds;
void main() { outIds = ids; }
)";

/// THE LAYER's OWN LOG: a settings file written before the device exists asks for synchronization validation, the shaders'
/// own buffer writes included (the command's writer is a compute shader; off by default), and names the log read here.
/// (Ogre hears the layer only in a debug-high build: OgreVulkanDevice.cpp initDebugFeatures.)
const char *kSettings = "indirect-draw-layer-settings.txt", *kLayerLog = "indirect-draw-layer.log";
void askTheLayer()
{
    std::remove(kLayerLog);
    std::ofstream(kSettings) << "khronos_validation.validate_sync = true\n"
                                "khronos_validation.syncval_shader_accesses_heuristic = true\n"
                                "khronos_validation.enable_message_limit = false\n"
                                "khronos_validation.debug_action = VK_DBG_LAYER_ACTION_LOG_MSG\n"
                                "khronos_validation.report_flags = error,warn\n"
                                "khronos_validation.log_filename = " << kLayerLog << "\n";
    setenv("VK_LAYER_SETTINGS_PATH", kSettings, 1);
}
/// What the layer wrote since the last call.
std::string layerSaid()
{
    static std::streamoff read = 0;
    std::ifstream f(kLayerLog);
    f.seekg(read);
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    read += std::streamoff(text.size());
    return text;
}

Ogre::GpuProgramPtr program(const char *name, Ogre::GpuProgramType type, const char *source)
{
    Ogre::HighLevelGpuProgramPtr p = Ogre::HighLevelGpuProgramManager::getSingleton().createProgram(
        name, Ogre::ResourceGroupManager::INTERNAL_RESOURCE_GROUP_NAME, "glslvk", type);
    p->setSource(source);
    Ogre::RootLayout layout;
    layout.mDescBindingRanges[0][Ogre::DescBindingTypes::ReadOnlyBuffer].end = 1u;
    p->setRootLayout(type, layout);
    p->setReplaceVersionMacro(true);
    p->load();
    CHECK(p->isLoaded() && !p->hasCompileError(), "%s compiled", name);
    return p;
}

Ogre::DescriptorSetUav::BufferSlot slotOf(Ogre::UavBufferPacked *b, Ogre::ResourceAccess::ResourceAccess a)
{
    Ogre::DescriptorSetUav::BufferSlot s = Ogre::DescriptorSetUav::BufferSlot::makeEmpty();
    s.buffer = b;
    s.access = a;
    return s;
}

struct Rig
{
    Ogre::RenderSystem *rs = nullptr;
    Ogre::VaoManager *vao = nullptr;
    Ogre::HlmsCompute *hc = nullptr;
    Ogre::HlmsComputeJob *job = nullptr;
    Ogre::UavBufferPacked *records = nullptr, *commands = nullptr;
    Ogre::TextureGpu *target = nullptr;
    Ogre::RenderPassDescriptor *pass = nullptr;
    const Ogre::HlmsPso *pso = nullptr;
};

/// One round: the job writes the records and the commands, the pass draws its two ranges.
void record(Rig &r, const uint32_t ask[4], bool barrier, bool askAgain)
{
    Ogre::UavBufferPacked *in = r.vao->createUavBuffer(1u, 16u, 0, const_cast<uint32_t *>(ask), false);
    r.job->_setUavBuffer(0u, slotOf(in, Ogre::ResourceAccess::Read));
    r.job->_setUavBuffer(1u, slotOf(r.records, Ogre::ResourceAccess::Write));
    r.job->_setUavBuffer(2u, slotOf(r.commands, Ogre::ResourceAccess::Write));
    Ogre::BarrierSolver &solver = r.rs->getBarrierSolver();
    Ogre::ResourceTransitionArray &toJob = solver.getNewResourceTransitionsArrayTmp();
    r.job->analyzeBarriers(toJob);
    r.rs->executeResourceTransition(toJob);
    r.hc->dispatch(r.job, 0, 0);

    const Ogre::uint8 vs = Ogre::uint8(1u << Ogre::VertexShader);
    Ogre::ResourceTransitionArray &toDraw = solver.getNewResourceTransitionsArrayTmp();
    solver.resolveTransition(toDraw, r.records, Ogre::ResourceAccess::Read, vs);
    solver.resolveTransition(toDraw, r.commands, Ogre::ResourceAccess::Read, vs);
    solver.resolveTransition(toDraw, r.target, Ogre::ResourceLayout::RenderTarget, Ogre::ResourceAccess::Write, 0u);
    r.rs->executeResourceTransition(toDraw);

    const Ogre::Vector4 full(0.0f, 0.0f, 1.0f, 1.0f);
    r.rs->beginRenderPassDescriptor(r.pass, r.target, 0u, &full, &full, 1u, false, false);
    r.records->getAsReadOnlyBufferView()->bindBufferVS(0u, 0u, 0u);
    r.rs->_drawIndirect(r.pso, r.commands, 0u, barrier);
    if (askAgain) {
        bool refused = false;
        try { r.rs->_drawIndirect(r.pso, r.commands, 16u, true); } catch (const Ogre::Exception &) { refused = true; }
        CHECK(refused, "(4) a barrier asked for inside the open pass is refused");
    }
    r.rs->_drawIndirect(r.pso, r.commands, 16u, false);
    r.rs->endRenderPassDescriptor();

    const Ogre::DescriptorSetUav::BufferSlot none = Ogre::DescriptorSetUav::BufferSlot::makeEmpty();
    for (Ogre::uint8 i = 0; i < 3u; ++i) r.job->_setUavBuffer(i, none);
    r.vao->destroyUavBuffer(in);
}

/// The law's own image, from the record's closed form.
std::vector<uint32_t> expected(const uint32_t ask[4])
{
    std::vector<uint32_t> w(size_t(kW) * kH * 2u * 2u);
    for (size_t i = 0; i < w.size(); i += 2) { w[i] = kEmpty; w[i + 1] = 0u; }
    for (uint32_t range = 0; range < 2u; ++range)
        for (uint32_t i = 0; i < ask[range]; ++i)
            for (uint32_t eye = 0; eye < 2u; ++eye) {
                const uint32_t instance = range * 64u + i;
                const uint32_t cell = (range * 64u + (i * 5u + ask[2]) % 64u) ^ eye;
                for (uint32_t p = 0; p < kCell * kCell; ++p) {
                    const size_t x = (cell % kCols) * kCell + p % kCell, y = (cell / kCols) * kCell + p / kCell;
                    const size_t at = ((size_t(eye) * kH + y) * kW + x) * 2u;
                    w[at] = ask[2] * 65536u + instance + 1u;
                    w[at + 1] = instance * 2u + eye;
                }
            }
    return w;
}

}  // namespace

static int run()
{
    std::string err;
    askTheLayer();
    auto engine = Engine::create(enginetest::testEngineConfig("test-engine-indirect-draw-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return ++failures; }
    Engine *e = engine.get();
    View *view = e->createOffscreenView("indirect", 64u, 64u, Colour(0, 0, 0), OffscreenContract::Live);
    CHECK(view != nullptr, "an offscreen view makes the device (%s)", e->lastError().c_str());
    if (!view) return failures;
    view->setScene(e->createScene("indirect"));
    enginetest::frames(e, 1);
    CHECK(enginetest::validationProof(*e), "the validation layer is live on the device");

    Ogre::Root &root = Ogre::Root::getSingleton();
    Rig r;
    r.rs = root.getRenderSystem();
    r.vao = r.rs->getVaoManager();
    r.hc = root.getHlmsManager()->getComputeHlms();
    Ogre::ResourceGroupManager::getSingleton().addResourceLocation(
        INDIRECT_DRAW_MEDIA_DIR, "FileSystem", Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
    r.job = r.hc->createComputeJob("Test/IndirectDrawLaw", "Test/IndirectDrawLaw", "JahIndirectDrawLaw_cs",
                                   { "CrossPlatformSettings_piece_all" });
    r.job->setThreadsPerGroup(64u, 1u, 1u);
    r.job->setNumThreadGroups(kRecords / 64u, 1u, 1u);
    r.job->setNumUavUnits(3u);
    std::vector<uint32_t> zeros(kRecords * 2u, 0u);
    r.records = r.vao->createUavBuffer(kRecords, 8u, 0, zeros.data(), false);
    r.commands = r.vao->createUavBuffer(kCommandWords, 4u, 0, zeros.data(), false);

    Ogre::TextureGpuManager *tm = r.rs->getTextureGpuManager();
    r.target = tm->createTexture("indirect-draw-ids", Ogre::GpuPageOutStrategy::Discard,
                                 Ogre::TextureFlags::RenderToTexture | Ogre::TextureFlags::ManualTexture,
                                 Ogre::TextureTypes::Type2DArray);
    r.target->setResolution(kW, kH, 2u);
    r.target->setPixelFormat(Ogre::PFG_RG32_UINT);
    r.target->_transitionTo(Ogre::GpuResidency::Resident, nullptr);

    r.pass = r.rs->createRenderPassDescriptor();
    r.pass->mColour[0].texture = r.target;
    r.pass->mColour[0].loadAction = Ogre::LoadAction::Clear;
    r.pass->mColour[0].storeAction = Ogre::StoreAction::Store;
    r.pass->mColour[0].clearColour = Ogre::ColourValue(float(kEmpty), 0.0f, 0.0f, 0.0f);
    r.pass->mNumViews = 2u;
    r.pass->entriesModified(Ogre::RenderPassDescriptor::All);

    Ogre::GpuProgramPtr vertex = program("indirect-draw-vs", Ogre::GPT_VERTEX_PROGRAM, kVertex);
    Ogre::GpuProgramPtr pixel = program("indirect-draw-ps", Ogre::GPT_FRAGMENT_PROGRAM, kPixel);
    if (failures) return failures;
    Ogre::HlmsMacroblock macro;
    macro.mCullMode = Ogre::CULL_NONE;
    macro.mDepthCheck = false;
    macro.mDepthWrite = false;
    const Ogre::HlmsMacroblock *macroblock = root.getHlmsManager()->getMacroblock(macro);
    const Ogre::HlmsBlendblock *blendblock = root.getHlmsManager()->getBlendblock(Ogre::HlmsBlendblock());
    Ogre::PsoCacheHelper psos(r.rs);
    psos.clearState();
    psos.setRenderTarget(r.pass);
    psos.setMacroblock(macroblock);
    psos.setBlendblock(blendblock);
    psos.setVertexShader(vertex);
    psos.setPixelShader(pixel);
    psos.setVertexFormat(Ogre::VertexElement2VecVec(), Ogre::OT_TRIANGLE_LIST, false);
    r.pso = psos.getPso();
    CHECK(r.pso && r.pso->rsData, "a pipeline with no vertex buffer, multiview, on a uint target");

    const unsigned inFlight = r.vao->getDynamicBufferMultiplier();
    const uint32_t rounds[2][4] = { { 20u, 7u, 1u, 0u }, { 5u, 31u, 2u, 0u } };
    for (const auto &ask : rounds) {
        layerSaid();
        record(r, ask, true, ask[2] == 1u);
        Ogre::AsyncTextureTicket *image =
            tm->createAsyncTextureTicket(kW, kH, 2u, Ogre::TextureTypes::Type2DArray, Ogre::PFG_RG32_UINT);
        image->download(r.target, 0u, false);
        Ogre::AsyncTicketPtr words = r.commands->readRequest(0u, kCommandWords, false);
        const std::string said = layerSaid();
        CHECK(said.empty(), "(3) round %u: the layer said nothing of the round %s", ask[2], said.substr(0, 600).c_str());
        const bool early = image->queryIsTransferDone() || words->queryIsTransferDone();
        bool imageHome = false, wordsHome = false;
        unsigned waited = 0;
        while (!(imageHome && wordsHome) && waited < inFlight + 1u) {
            enginetest::frames(e, 1);
            ++waited;
            imageHome = imageHome || image->queryIsTransferDone();
            wordsHome = wordsHome || words->queryIsTransferDone();
        }
        CHECK(!early && imageHome && wordsHome,
              "(2) round %u: both readbacks home after %u frame(s), none in the frame that asked (%u in flight)", ask[2], waited,
              inFlight);
        if (!imageHome || !wordsHome) return failures;

        const uint32_t *c = static_cast<const uint32_t *>(words->map());
        std::printf("  round %u: commands {%u %u %u %u} {%u %u %u %u}\n", ask[2], c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7]);
        CHECK(c[1] == ask[0] && c[5] == ask[1] && c[7] == 64u, "round %u: the commands are the job's", ask[2]);
        words->unmap();
        const std::vector<uint32_t> want = expected(ask);
        size_t wrong = 0, wrongClear = 0;
        uint32_t clearRead[2] = { kEmpty, 0u };
        for (uint32_t layerIdx = 0; layerIdx < 2u; ++layerIdx) {
            const Ogre::TextureBox box = image->map(layerIdx);
            for (uint32_t y = 0; y < kH; ++y) {
                const uint32_t *row = static_cast<const uint32_t *>(box.at(0, y, 0));
                for (uint32_t x = 0; x < kW; ++x) {
                    const uint32_t *w = &want[((size_t(layerIdx) * kH + y) * kW + x) * 2u];
                    if (row[x * 2u] == w[0] && row[x * 2u + 1u] == w[1]) continue;
                    ++wrong;
                    if (w[0] == kEmpty) { ++wrongClear; std::memcpy(clearRead, row + x * 2u, 8u); }
                }
            }
            image->unmap();
        }
        CHECK(wrongClear == 0, "(1) round %u: an undrawn texel holds the clear {%08x, 0}: %zu wrong (the last read %08x %08x)",
              ask[2], kEmpty, wrongClear, clearRead[0], clearRead[1]);
        CHECK(wrong == wrongClear, "(1) round %u: a drawn texel holds its record's words, in its eye's layer: %zu wrong of %u", ask[2],
              wrong - wrongClear, kW * kH * 2u);
        tm->destroyAsyncTextureTicket(image);
    }

    layerSaid();
    record(r, rounds[0], false, false);
    const std::string said = layerSaid();
    CHECK(said.find("SYNC-HAZARD-READ-AFTER-WRITE") != std::string::npos &&
              said.find("vkCmdDrawIndirect reads indirect") != std::string::npos,
          "(5) NEGATIVE CONTROL: with no barrier the layer names the draw's hazard: %s", said.substr(0, 200).c_str());
    enginetest::frames(e, 1);

    root.getHlmsManager()->destroyMacroblock(macroblock);
    root.getHlmsManager()->destroyBlendblock(blendblock);
    r.rs->destroyRenderPassDescriptor(r.pass);
    tm->destroyTexture(r.target);
    r.records->destroyReadOnlyBufferView();
    r.vao->destroyUavBuffer(r.records);
    r.vao->destroyUavBuffer(r.commands);
    return failures;
}

int main()
{
    try {
        run();
    } catch (const std::exception &e) {
        std::printf("FAIL: an exception ended the row: %s\n", e.what());
        ++failures;
    }
    if (failures) std::printf("engine.indirect_draw_gpu_written: FAILED (%d)\n", failures);
    else std::printf("engine.indirect_draw_gpu_written: PASSED\n");
    std::fflush(stdout);
    return failures ? 1 : 0;
}
