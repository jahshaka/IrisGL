#pragma once
// THE PROJECT's VR SETTINGS AS DOCUMENT ROWS (SAVED-SCENE-FORMAT-1 stage 2): each row's id, its file key, its kind, its
// options, its clamp and its get / set on the Scene - ported from Studio's services/vrworld.cpp table so the saved
// family's codec reads and writes them below the editor. Studio's table keeps what is the editor's (the labels, the
// units, the docs, the session's override) and takes these from here at stage 3 (call B: no Studio file at stage 2).
//
// THE FILE's SHAPE: an Enum row rides as its option id, a Flag as a JSON bool, a Number as a number. THE READ: an absent
// key, a Flag that is not a bool, a Number that is not a finite number and an option id this build does not know each
// leave the CONSTRUCTOR's value standing (the reader-defaults law); a number is clamped to the row's range.

#include "core/value.h"
#include "document/export.h"
#include "irisglfwd.h"

#include <functional>
#include <string>
#include <vector>

namespace vrworldrows {

enum class Kind { Number, Enum, Flag };

/// One choice of an Enum row: its stable id and the field's value.
struct Option {
    std::string id;
    int value = 0;
};

struct Row {
    std::string id;        ///< the verb key ("flySpeed")
    std::string key;       ///< the document's file key ("vrFlySpeed")
    Kind kind = Kind::Number;
    std::vector<Option> options;   ///< Enum rows only
    double minValue = 0.0, maxValue = 0.0;   ///< Number rows only
    std::function<double(const iris::ScenePtr &)> get;
    std::function<void(const iris::ScenePtr &, double)> set;
};

IRIS_DOCUMENT_API const std::vector<Row> &rows();
IRIS_DOCUMENT_API const Row *row(const std::string &id);
/// The row's value as its file shape: an Enum's option id (the number's text when no option holds it), a Flag's bool,
/// a Number's number.
IRIS_DOCUMENT_API iris::Value fileValue(const Row &r, double value);
/// Every row's key and file value appended to `out`, in the table's order.
IRIS_DOCUMENT_API void write(const iris::ScenePtr &scene, iris::Value::Object &out);
/// Every row's key read from the object `in` (the law above).
IRIS_DOCUMENT_API void read(const iris::ScenePtr &scene, const iris::Value &in);

}   // namespace vrworldrows
