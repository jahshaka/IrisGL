// THE MATERIAL's CODEC (materialcodec.h says the law; ported from scenewriter.cpp:815-914, scenereader.cpp:1726-1786,
// materialreader.cpp:105-166).
#include "document/format/materialcodec.h"

#include "document/assets/livetextures.h"
#include "document/materials/material.h"
#include "document/materials/pbrmaterial.h"
#include "document/properties/property.h"
#include "document/properties/valueshapes.h"

namespace iris { namespace format {

Value encodeMaterial(const MaterialPtr &mat)
{
    Value::Object out;
    const PbrMaterialPtr pbr = std::dynamic_pointer_cast<PbrMaterial>(mat);
    out.emplace_back("materialType", Value(pbr ? "pbr" : "unknown"));
    out.emplace_back("name", Value(mat ? mat->getName() : std::string()));
    Value::Object values;
    if (mat) {
        for (const Property *prop : mat->properties()) {
            switch (prop->type) {
            case PropertyType::Bool:
            case PropertyType::Float:
            case PropertyType::Int:
            case PropertyType::List:
            case PropertyType::Vec3:
                values.emplace_back(prop->name, prop->getValue());
                break;
            case PropertyType::Color:
                values.emplace_back(prop->name, colourRowValue(static_cast<const ColorProperty *>(prop)->value));
                break;
            case PropertyType::Texture: {
                const bool live = LiveTextures::isLiveRef(static_cast<const TextureProperty *>(prop)->value);
                values.emplace_back(prop->name, Value(live ? std::string() : mat->textureGuid(prop->name)));
                break;
            }
            default:
                break;
            }
        }
    }
    values.emplace_back("textureVelocity", Value(Value::Array{Value(pbr ? double(pbr->textureVelocityU) : 0.0),
                                                              Value(pbr ? double(pbr->textureVelocityV) : 0.0)}));
    values.emplace_back("customPieceGraph", Value(pbr ? pbr->getGuid() : std::string()));
    out.emplace_back("values", Value(std::move(values)));
    return Value(std::move(out));
}

PbrMaterialPtr decodeMaterial(const Value &object)
{
    const PbrMaterialPtr mat = PbrMaterial::create();
    if (stringOr(object, "materialType") != "pbr") return mat;
    mat->setName(stringOr(object, "name"));
    const Value &values = object["values"];
    for (const Property *prop : mat->properties()) {
        const Value *v = values.find(prop->name);
        if (!v) continue;
        switch (prop->type) {
        case PropertyType::Float: {
            double d = 0.0;
            if (numberOf(*v, d)) mat->setValue(prop->name, Value(double(float(d))));
            break;
        }
        case PropertyType::Int:
        case PropertyType::List: {
            const int unset = -2147483647 - 1;
            const int i = intOr(values, prop->name.c_str(), unset);
            if (i != unset) mat->setValue(prop->name, Value(i));
            break;
        }
        case PropertyType::Bool:
            if (v->kind() == Kind::Bool) mat->setValue(prop->name, *v);
            break;
        case PropertyType::Color: {
            SrgbColor c;
            if (colourOfRowValue(*v, c)) mat->setValue(prop->name, colourRowValue(c));
            break;
        }
        case PropertyType::Vec3: {
            Vec3 x;
            if (vec3FromValue(*v, x)) mat->setValue(prop->name, vec3ToValue(x));
            break;
        }
        case PropertyType::Texture:
            if (v->kind() == Kind::String) mat->setValue(prop->name, Material::textureRef(std::string(), v->asString()));
            break;
        default:
            break;
        }
    }
    const Value &velocity = values["textureVelocity"];
    if (velocity.kind() == Kind::Array && velocity.asArray().size() == 2) {
        double u = 0.0, w = 0.0;
        if (numberOf(velocity.asArray()[0], u)) mat->setValue("textureVelocityU", Value(u));
        if (numberOf(velocity.asArray()[1], w)) mat->setValue("textureVelocityV", Value(w));
    }
    const std::string graph = stringOr(values, "customPieceGraph");
    if (!graph.empty()) mat->setGuid(graph);
    return mat;
}

}}  // namespace iris::format
