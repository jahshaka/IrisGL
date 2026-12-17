// THE REFERENCE's FAMILY (PHOTON-REBUILD S0 a5; SPECS/team/architect/DESIGN-photon-S0.md § 2 THE VERBS): engine.reference.trace
// - a question to Scene::reference (the plain path tracer every Photon estimate is judged against) asked of a VIEW's camera,
// its answer as held radiance pictures, a term's mean and its SE each. A TEST AND TOOL verb, never a product path: it
// blocks on every batch (row source.reference_tool_only: Scene::reference's callers are this file, the lab, the selftest
// runner and tests/).
#include "script/commands.h"
#include "jahshaka/engine/Reference.h"

#include <cmath>
#include <cstdint>
#include <string>

namespace jahshaka { namespace engine { namespace script {

namespace {

/// The terms by their names (ReferenceTerm's order).
const char *const kTermNames[] = {"emit", "direct_d", "direct_s", "indirect_d", "indirect_s", "whole"};

}  // namespace

void registerReferenceCommands(Host &host, const Commands &k)
{
    Registry &r = host.registry();
    Param terms = arg("terms", Kind::Array, Value(Value::Array{Value("whole")})).upTo(6);
    terms.element = Kind::String;
    r.add({"engine.reference.trace",
           {Access::Changes,
            {target(handle("scene", kScene)),
             object("question", {handle("view", kView),
                                 arg("eyes", Kind::String, Value("left")).oneOf({"left", "right", "both"}),
                                 numbers("size", 2).range(1, 4096).in("px"), terms,
                                 arg("seTarget", Kind::Number, Value(0.5)).atLeast(0).in("codes"),
                                 arg("cap", Kind::Int, Value(1024)).range(32, 1 << 20).in("batches"),
                                 arg("samples", Kind::Int, Value(64)).range(1, 4096).in("paths"),
                                 arg("seed", Kind::Int, Value(1)).range(0, 4294967295.0),
                                 numbers("region", 4, Value()).range(0, 4096).in("px")})},
            Kind::Object},
           "THE REFERENCE (Scene::reference; jahshaka/engine/Reference.h): a plain progressive path tracer over the scene's "
           "own acceleration structure, materials and lights, asked through the VIEW's camera (View::referenceCamera: the "
           "pinhole its last frame drew with; its clear colour is what a camera ray that leaves shows; `eyes` \"left\" a "
           "mono view's one camera - \"right\" and \"both\", a stereo view's eyes, FAIL by name until S0 (e)) at `size` (the "
           "picture's, width and height) - or only its `region` [x0, y0, x1, y1) of it, the same pixels' rays. Batches of "
           "`samples` paths a pixel until 99 % of the pure pixels hold every channel's SE of the whole picture at or under "
           "`seTarget` x one display code (the 8-bit sRGB step at the pixel's linear mean; 0 = exactly `cap` batches), at "
           "most `cap`. Answers {refused: [the refusals' names], batches, samplesPerBatch, converged, convergedShare, width, "
           "height, pure: bytes (1 a pure pixel, row-major), terms: {<name>: {mean, se}}} - each term asked (emit, "
           "direct_d, direct_s, indirect_d, indirect_s, whole) as two held radiance pictures (linear radiance, rgb; alpha "
           "1), its mean and its SE. A refused scene answers its refusals and nothing else. Blocks; a tool, never a frame."},
          [k](Call &c) -> Value {
              Scene *s = k.scene(c, c[0]);
              if (!s) return Value();
              View *v = k.view(c, c[1]["view"]);
              if (!v) return Value();
              if (c[1]["eyes"].asString() != "left")
                  return c.fail("eyes: \"" + c[1]["eyes"].asString() + "\" - a stereo view's eyes are S0 (e)'s read; served: "
                                "\"left\" (a mono view's camera)");
              std::vector<int> want;
              for (const Value &t : c[1]["terms"].asArray()) {
                  int found = -1;
                  for (int i = 0; i < int(ReferenceTerm::Count); ++i)
                      if (t.asString() == kTermNames[i]) found = i;
                  if (found < 0) return c.fail("terms: '" + t.asString() + "' names no term (emit, direct_d, direct_s, "
                                               "indirect_d, indirect_s, whole)");
                  want.push_back(found);
              }
              const Value::Array &size = c[1]["size"].asArray();
              const unsigned w = unsigned(size[0].asNumber()), h = unsigned(size[1].asNumber());
              ReferenceQuestion q;
              q.width = w;
              q.height = h;
              if (!v->referenceCamera(q.camera[0])) return c.refuse(k.engine(c) ? k.engine(c)->lastError() : "no camera");
              const Value &region = c[1]["region"];
              if (!region.isNull()) {
                  const Value::Array &g = region.asArray();
                  const unsigned x0 = unsigned(g[0].asNumber()), y0 = unsigned(g[1].asNumber()),
                                 x1 = unsigned(g[2].asNumber()), y1 = unsigned(g[3].asNumber());
                  if (!(x0 < x1 && y0 < y1 && x1 <= w && y1 <= h))
                      return c.fail("region: [x0, y0, x1, y1) is empty or lies outside the picture");
                  q.camera[0] = referenceRegionCamera(q.camera[0], w, h, x0, y0, x1, y1);
                  q.width = x1 - x0;
                  q.height = y1 - y0;
              }
              const Colour bg = v->pushedBackground();
              q.background[0] = bg.r;
              q.background[1] = bg.g;
              q.background[2] = bg.b;
              q.batches = unsigned(c[1]["cap"].asInt());
              q.samplesPerBatch = unsigned(c[1]["samples"].asInt());
              q.seed = std::uint32_t(c[1]["seed"].asInt());
              q.seTargetCodes = c[1]["seTarget"].asNumber();
              const std::size_t pictureBytes = std::size_t(q.width) * q.height * 4u * sizeof(float);
              if (!k.roomForPicture(c, 2u * want.size() * pictureBytes)) return Value();   // before the trace
              ReferenceAnswer a;
              if (!s->reference(q, a)) return c.refuse(k.engine(c) ? k.engine(c)->lastError() : "the reference failed");
              Value::Array refused;
              for (const ReferenceRefused &x : a.refusals) refused.push_back(Value(referenceRefusalName(x.what)));
              Value::Object out{{"refused", Value(std::move(refused))}};
              if (!a.refusals.empty()) return Value(std::move(out));
              const std::size_t pixels = std::size_t(a.width) * a.height;
              Value::Bytes pure(a.pure.begin(), a.pure.begin() + std::ptrdiff_t(pixels));
              Value::Object termsOut;
              for (int t : want) {
                  const auto picture = [&](const std::vector<double> &src) {
                      ImageF img;
                      img.width = a.width;
                      img.height = a.height;
                      img.rgba.resize(pixels * 4u);
                      for (std::size_t i = 0; i < pixels; ++i) {
                          for (int ch = 0; ch < 3; ++ch) img.rgba[i * 4u + std::size_t(ch)] = float(src[i * 3u + std::size_t(ch)]);
                          img.rgba[i * 4u + 3u] = 1.0f;
                      }
                      return k.holdRadiance(c, std::move(img));
                  };
                  Value mean = picture(a.mean[t]), se = picture(a.se[t]);
                  if (mean.isNull() || se.isNull()) return Value();
                  termsOut.push_back({kTermNames[t], Value(Value::Object{{"mean", std::move(mean)}, {"se", std::move(se)}})});
              }
              out.push_back({"batches", Value(a.batches)});
              out.push_back({"samplesPerBatch", Value(a.samplesPerBatch)});
              out.push_back({"converged", Value(a.converged)});
              out.push_back({"convergedShare", Value(a.convergedShare)});
              out.push_back({"width", Value(a.width)});
              out.push_back({"height", Value(a.height)});
              out.push_back({"pure", Value::bytes(std::move(pure))});
              out.push_back({"terms", Value(std::move(termsOut))});
              return Value(std::move(out));
          });
}

}}}  // namespace jahshaka::engine::script
