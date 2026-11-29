// THE ENGINE FAMILY's FIELD TABLES (SCRIPT-IN-ENGINE-1 stage 2): one per record records_engine.h declares, every field
// named once in declaration order (records.h). Answers only (no command takes them): their members carry no domain.
#include "script/records_engine.h"

namespace jahshaka { namespace engine { namespace script {

const Table<TextureMemoryEntry> &Record<TextureMemoryEntry>::table()
{
    using T = TextureMemoryEntry;
    static const Table<T> t({JAH_FIELD(T, name), JAH_FIELD(T, resource), JAH_FIELD(T, width).in("px"),
                             JAH_FIELD(T, height).in("px"), JAH_FIELD(T, depth), JAH_FIELD(T, slices),
                             JAH_FIELD(T, mipmaps), JAH_FIELD(T, msaa), JAH_FIELD(T, format),
                             JAH_FIELD(T, bytes).in("bytes"), JAH_FIELD(T, renderTarget), JAH_FIELD(T, uav),
                             JAH_FIELD(T, manual), JAH_FIELD(T, pooled), JAH_FIELD(T, residency)});
    return t;
}

const Table<CompileEntry> &Record<CompileEntry>::table()
{
    using T = CompileEntry;
    static const Table<T> t({JAH_FIELD(T, name), JAH_FIELD(T, kind), JAH_FIELD(T, outcome), JAH_FIELD(T, layer),
                             JAH_FIELD(T, reason), JAH_FIELD(T, thread), JAH_FIELD(T, inFrame), JAH_FIELD(T, ms).in("ms"),
                             JAH_FIELD(T, hostMs).in("ms"), JAH_FIELD(T, startMs).in("ms"), JAH_FIELD(T, aheadId),
                             JAH_FIELD(T, vsKey), JAH_FIELD(T, psKey)});
    return t;
}

const Table<CompileLayerRead> &Record<CompileLayerRead>::table()
{
    using T = CompileLayerRead;
    static const Table<T> t({JAH_FIELD(T, layer), JAH_FIELD(T, bytes).in("bytes"), JAH_FIELD(T, readMs).in("ms"),
                             JAH_FIELD(T, loadMs).in("ms"), JAH_FIELD(T, loaded)});
    return t;
}

const Table<CompileTotal> &Record<CompileTotal>::table()
{
    using T = CompileTotal;
    static const Table<T> t({JAH_FIELD(T, kind), JAH_FIELD(T, outcome), JAH_FIELD(T, count), JAH_FIELD(T, ms).in("ms"),
                             JAH_FIELD(T, hostMs).in("ms")});
    return t;
}

const Table<CompileReport> &Record<CompileReport>::table()
{
    using T = CompileReport;
    static const Table<T> t({JAH_FIELD(T, feedback), JAH_FIELD(T, cap), JAH_FIELD(T, dropped),
                             JAH_FIELD(T, entries).upTo(4096), JAH_FIELD(T, totals).upTo(64),
                             JAH_FIELD(T, layers).upTo(8)});
    return t;
}

const Table<ValidationStatus> &Record<ValidationStatus>::table()
{
    using V = ValidationStatus;
    static const Table<V> t({JAH_FIELD(V, requested), JAH_FIELD(V, active),
                             JAH_FIELD(V, layers).upTo(64), JAH_FIELD(V, drawEntry)});
    return t;
}

}}}  // namespace jahshaka::engine::script
