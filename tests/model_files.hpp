#pragma once

// Models of other programs made by the tests themselves, no outside files:
// an FBX as binary and as text, a GLB, small images.

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

#include <openrts/formats/png_file.hpp>

namespace model_files {

using namespace openrts;

inline std::string png(const std::uint32_t width, const std::uint32_t height, const std::function<std::array<std::uint8_t, 4>(std::uint32_t, std::uint32_t)>& texel) {
    std::vector<std::uint8_t> pixels;
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x)
            for (const auto c : texel(x, y)) pixels.push_back(c);
    return formats::encode_png(width, height, pixels);
}

inline std::string plain_png() {
    return png(4, 4, [](auto, auto) { return std::array<std::uint8_t, 4>{200, 30, 40, 255}; });
}

struct Named {
    std::string name, type;
};
struct Raw {
    std::string bytes;
};
using FbxValue = std::variant<std::int32_t, std::int64_t, double, std::string, Named, Raw, std::vector<std::int32_t>, std::vector<std::int64_t>, std::vector<double>,
                              std::vector<float>>;
struct FbxNode {
    std::string name;
    std::vector<FbxValue> values;
    std::vector<FbxNode> children;
    bool body = false; // braces though it has no children
};

template <class T> void put(std::string& out, const T value) {
    out.append(reinterpret_cast<const char*>(&value), sizeof(T));
}

template <class T> void put_array(std::string& out, const char type, const std::vector<T>& values) {
    out.push_back(type);
    put(out, static_cast<std::uint32_t>(values.size()));
    put(out, std::uint32_t{0});
    put(out, static_cast<std::uint32_t>(values.size() * sizeof(T)));
    out.append(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(T));
}

inline void write_binary(std::string& out, const FbxNode& node) {
    const auto start = out.size();
    out.append(12, '\0');
    out.push_back(static_cast<char>(node.name.size()));
    out += node.name;
    const auto properties = out.size();
    for (const auto& value : node.values) {
        if (const auto* v = std::get_if<std::int32_t>(&value)) {
            out.push_back('I');
            put(out, *v);
        } else if (const auto* l = std::get_if<std::int64_t>(&value)) {
            out.push_back('L');
            put(out, *l);
        } else if (const auto* d = std::get_if<double>(&value)) {
            out.push_back('D');
            put(out, *d);
        } else if (const auto* s = std::get_if<std::string>(&value)) {
            out.push_back('S');
            put(out, static_cast<std::uint32_t>(s->size()));
            out += *s;
        } else if (const auto* n = std::get_if<Named>(&value)) {
            const auto text = n->name + std::string("\0\x01", 2) + n->type;
            out.push_back('S');
            put(out, static_cast<std::uint32_t>(text.size()));
            out += text;
        } else if (const auto* r = std::get_if<Raw>(&value)) {
            out.push_back('R');
            put(out, static_cast<std::uint32_t>(r->bytes.size()));
            out += r->bytes;
        } else if (const auto* i = std::get_if<std::vector<std::int32_t>>(&value)) {
            put_array(out, 'i', *i);
        } else if (const auto* w = std::get_if<std::vector<std::int64_t>>(&value)) {
            put_array(out, 'l', *w);
        } else if (const auto* a = std::get_if<std::vector<double>>(&value)) {
            put_array(out, 'd', *a);
        } else if (const auto* f = std::get_if<std::vector<float>>(&value)) {
            put_array(out, 'f', *f);
        }
    }
    const auto properties_size = static_cast<std::uint32_t>(out.size() - properties);
    if (!node.children.empty() || node.body) {
        for (const auto& child : node.children) write_binary(out, child);
        out.append(13, '\0');
    }
    const std::uint32_t head[3]{static_cast<std::uint32_t>(out.size()), static_cast<std::uint32_t>(node.values.size()), properties_size};
    std::memcpy(out.data() + start, head, sizeof(head));
}

inline std::string binary_fbx(const std::vector<FbxNode>& nodes) {
    std::string out("Kaydara FBX Binary  \0\x1a\0", 23);
    put(out, std::uint32_t{7400});
    for (const auto& node : nodes) write_binary(out, node);
    out.append(13, '\0');
    out.append(160, '\0'); // its footer
    return out;
}

inline std::string base64(const std::string& bytes) {
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        std::uint32_t v = 0;
        for (std::size_t k = 0; k < 3; ++k) v = v << 8 | (i + k < bytes.size() ? static_cast<unsigned char>(bytes[i + k]) : 0u);
        for (std::size_t k = 0; k < 4; ++k) out += i + k <= bytes.size() ? table[v >> (18 - 6 * k) & 63] : '=';
    }
    return out;
}

inline void write_text(std::ostringstream& out, const FbxNode& node, const std::string& indent) {
    out << indent << node.name << ": ";
    bool first = true;
    for (const auto& value : node.values) {
        if (!first) out << ", ";
        first = false;
        const auto array = [&](const auto& values) {
            out << "*" << values.size() << " {\n" << indent << "\ta: ";
            for (std::size_t i = 0; i < values.size(); ++i) out << (i ? "," : "") << values[i];
            out << "\n" << indent << "}";
        };
        if (const auto* v = std::get_if<std::int32_t>(&value)) out << *v;
        else if (const auto* l = std::get_if<std::int64_t>(&value)) out << *l;
        else if (const auto* d = std::get_if<double>(&value)) out << *d;
        else if (const auto* s = std::get_if<std::string>(&value)) out << "\"" << *s << "\"";
        else if (const auto* n = std::get_if<Named>(&value)) out << "\"" << n->type << "::" << n->name << "\"";
        else if (const auto* r = std::get_if<Raw>(&value)) out << "\"" << base64(r->bytes) << "\"";
        else if (const auto* i = std::get_if<std::vector<std::int32_t>>(&value)) array(*i);
        else if (const auto* w = std::get_if<std::vector<std::int64_t>>(&value)) array(*w);
        else if (const auto* a = std::get_if<std::vector<double>>(&value)) array(*a);
        else if (const auto* f = std::get_if<std::vector<float>>(&value)) array(*f);
    }
    if (!node.children.empty() || node.body) {
        out << " {\n";
        for (const auto& child : node.children) write_text(out, child, indent + "\t");
        out << indent << "}";
    }
    out << "\n";
}

inline std::string text_fbx(const std::vector<FbxNode>& nodes) {
    std::ostringstream out;
    out.precision(12);
    out << "; FBX 7.4.0 project file\n; made by the test\n\n";
    for (const auto& node : nodes) write_text(out, node, "");
    return out.str();
}

inline FbxNode property(const std::string& name, const std::string& type, const std::string& label, std::vector<FbxValue> values) {
    FbxNode p{.name = "P", .values = {name, type, label, std::string("A")}};
    p.values.insert(p.values.end(), values.begin(), values.end());
    return p;
}

// A wall more, 2 m wide and 1 m high, metres.
struct FbxPart {
    std::string name;
    std::array<double, 3> at{0.0, 0.0, 0.0}, size{1.0, 1.0, 1.0}; // across, up, to the front; across, deep, high
    bool seen = true;
    bool in_group = false; // under the group of distances, else under MAIN
};
struct FbxOptions {
    double unit = 1.0;     // centimetres to its unit
    bool z_up = false;
    bool root_wheel = false; // the wheel without a parent
    bool carried = true;     // the image in the file
    std::string lod = "Body_LOD1";
    double opacity = 1.0;
    bool every_action = false; // each of two objects' actions written for both, as Blender does
    std::string image = "paint.png", image_bytes; // the image; no bytes: the plain one
    std::vector<FbxPart> more;                    // y up only
    std::optional<std::vector<double>> group;     // a group of distances with these, cm
};

// As Blender writes it: a node of the empty MAIN, turned a quarter back
// about x and a hundred times as big, its mesh in metres with z up; a wall
// 2 m wide and 1 m high facing the program's front, its foot 0.5 m up and
// 3 m ahead; it turns a quarter about x in a second.
inline std::vector<FbxNode> make_fbx(const FbxOptions& o = {}) {
    using Children = std::vector<FbxNode>;
    const auto integer = [](const std::string& name, const int value) { return property(name, "int", "Integer", {std::int32_t{value}}); };
    const Children settings{integer("UpAxis", o.z_up ? 2 : 1),       integer("UpAxisSign", 1),
                            integer("FrontAxis", o.z_up ? 1 : 2),    integer("FrontAxisSign", o.z_up ? -1 : 1),
                            integer("CoordAxis", 0),                 integer("CoordAxisSign", 1),
                            property("UnitScaleFactor", "double", "Number", {o.unit})};
    const auto vector = [](const std::string& name, const double x, const double y, const double z) { return property(name, name, "", {x, y, z}); };
    const auto geometry = [&](const std::int64_t id, const std::string& name) {
        return FbxNode{.name = "Geometry",
                       .values = {id, Named{name, "Geometry"}, std::string("Mesh")},
                       .children = {{.name = "GeometryVersion", .values = {std::int32_t{124}}},
                                    {.name = "Vertices", .values = {std::vector<double>{0, 0, 0, 2, 0, 0, 2, 0, 1, 0, 0, 1}}},
                                    {.name = "PolygonVertexIndex", .values = {std::vector<std::int32_t>{0, 1, 2, -4}}},
                                    {.name = "LayerElementNormal",
                                     .values = {std::int32_t{0}},
                                     .children = {{.name = "Version", .values = {std::int32_t{101}}},
                                                  {.name = "Name", .values = {std::string()}},
                                                  {.name = "MappingInformationType", .values = {std::string("ByPolygonVertex")}},
                                                  {.name = "ReferenceInformationType", .values = {std::string("Direct")}},
                                                  {.name = "Normals", .values = {std::vector<double>{0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0}}}}},
                                    {.name = "LayerElementUV",
                                     .values = {std::int32_t{0}},
                                     .children = {{.name = "Version", .values = {std::int32_t{101}}},
                                                  {.name = "Name", .values = {std::string("UVMap")}},
                                                  {.name = "MappingInformationType", .values = {std::string("ByPolygonVertex")}},
                                                  {.name = "ReferenceInformationType", .values = {std::string("IndexToDirect")}},
                                                  {.name = "UV", .values = {std::vector<double>{0, 0, 1, 0, 1, 1, 0, 1}}},
                                                  {.name = "UVIndex", .values = {std::vector<std::int32_t>{0, 1, 2, 3}}}}},
                                    {.name = "LayerElementMaterial",
                                     .values = {std::int32_t{0}},
                                     .children = {{.name = "Version", .values = {std::int32_t{101}}},
                                                  {.name = "Name", .values = {std::string()}},
                                                  {.name = "MappingInformationType", .values = {std::string("AllSame")}},
                                                  {.name = "ReferenceInformationType", .values = {std::string("IndexToDirect")}},
                                                  {.name = "Materials", .values = {std::vector<std::int32_t>{0}}}}},
                                    {.name = "Layer",
                                     .values = {std::int32_t{0}},
                                     .children = {{.name = "Version", .values = {std::int32_t{100}}},
                                                  {.name = "LayerElement", .children = {{.name = "Type", .values = {std::string("LayerElementNormal")}}, {.name = "TypedIndex", .values = {std::int32_t{0}}}}},
                                                  {.name = "LayerElement", .children = {{.name = "Type", .values = {std::string("LayerElementMaterial")}}, {.name = "TypedIndex", .values = {std::int32_t{0}}}}},
                                                  {.name = "LayerElement", .children = {{.name = "Type", .values = {std::string("LayerElementUV")}}, {.name = "TypedIndex", .values = {std::int32_t{0}}}}}}}}};
    };
    const auto model = [&](const std::int64_t id, const std::string& name, const std::string& kind, Children properties) {
        return FbxNode{.name = "Model",
                       .values = {id, Named{name, "Model"}, kind},
                       .children = {{.name = "Version", .values = {std::int32_t{232}}}, {.name = "Properties70", .children = std::move(properties), .body = true}}};
    };
    constexpr std::int64_t second = 46186158000;
    // The file's own world: centimetres unless its unit says otherwise.
    const double c = 100.0 / (o.unit * 1.0) / 100.0; // what is written for a centimetre
    Children objects{
        geometry(100, "Wall"),
        geometry(101, "Far"),
        model(199, "MAIN", "Null", {}),
        model(200, "WHEELS11", "Mesh",
              o.z_up ? Children{vector("Lcl Translation", 0, 300 * c, 50 * c), vector("Lcl Scaling", 100 * c, 100 * c, 100 * c)}
                     : Children{vector("Lcl Translation", 0, 50 * c, -300 * c), vector("Lcl Rotation", -90, 0, 0), vector("Lcl Scaling", 100 * c, 100 * c, 100 * c)}),
        model(201, o.lod, "Mesh",
              o.z_up ? Children{vector("Lcl Scaling", 100 * c, 100 * c, 100 * c)} : Children{vector("Lcl Rotation", -90, 0, 0), vector("Lcl Scaling", 100 * c, 100 * c, 100 * c)}),
        {.name = "Material",
         .values = {std::int64_t{300}, Named{"Paint", "Material"}, std::string()},
         .children = {{.name = "Version", .values = {std::int32_t{102}}},
                      {.name = "ShadingModel", .values = {std::string("Phong")}},
                      {.name = "Properties70",
                       .children = {property("DiffuseColor", "Color", "", {0.5, 0.25, 1.0}), property("TransparentColor", "Color", "", {1.0, 1.0, 1.0}),
                                    property("TransparencyFactor", "Number", "", {1.0 - o.opacity}), property("Shininess", "double", "Number", {25.0})}}}},
        {.name = "Material",
         .values = {std::int64_t{301}, Named{"Plain", "Material"}, std::string()},
         .children = {{.name = "Version", .values = {std::int32_t{102}}},
                      {.name = "ShadingModel", .values = {std::string("Lambert")}},
                      {.name = "Properties70", .children = {property("DiffuseColor", "Color", "", {0.5, 0.25, 1.0})}}}},
        {.name = "Texture",
         .values = {std::int64_t{400}, Named{"Paint", "Texture"}, std::string()},
         .children = {{.name = "Type", .values = {std::string("TextureVideoClip")}},
                      {.name = "Version", .values = {std::int32_t{202}}},
                      {.name = "TextureName", .values = {Named{"Paint", "Texture"}}},
                      {.name = "Media", .values = {Named{"Paint", "Video"}}},
                      {.name = "FileName", .values = {"C:/work/maps/" + o.image}},
                      {.name = "RelativeFilename", .values = {"maps/" + o.image}}}},
    };
    if (o.carried)
        objects.push_back({.name = "Video",
                           .values = {std::int64_t{500}, Named{"Paint", "Video"}, std::string("Clip")},
                           .children = {{.name = "Type", .values = {std::string("Clip")}},
                                        {.name = "FileName", .values = {"C:/work/maps/" + o.image}},
                                        {.name = "RelativeFilename", .values = {"maps/" + o.image}},
                                        {.name = "Content", .values = {Raw{o.image_bytes.empty() ? plain_png() : o.image_bytes}}}}});
    const auto link = [](const std::int64_t child, const std::int64_t parent) { return FbxNode{.name = "C", .values = {std::string("OO"), child, parent}}; };
    const auto to = [](const std::int64_t child, const std::int64_t parent, const std::string& what) {
        return FbxNode{.name = "C", .values = {std::string("OP"), child, parent, what}};
    };
    Children links{link(199, 0), link(200, o.root_wheel ? 0 : 199), link(201, 199), link(100, 200), link(101, 201), link(300, 200), link(301, 201),
                   to(400, 300, "DiffuseColor")};
    if (o.carried) links.push_back(link(500, 400));
    if (o.group) {
        Children thresholds;
        for (std::size_t i = 0; i < o.group->size(); ++i) thresholds.push_back(property("Thresholds|Level" + std::to_string(i), "Distance", "", {(*o.group)[i]}));
        objects.push_back({.name = "NodeAttribute",
                           .values = {std::int64_t{197}, Named{"Group", "NodeAttribute"}, std::string("LodGroup")},
                           .children = {{.name = "Properties70", .children = std::move(thresholds), .body = true}}});
        objects.push_back(model(198, "Group", "LodGroup", {}));
        links.push_back(link(198, 199));
        links.push_back(link(197, 198));
    }
    for (std::size_t i = 0; i < o.more.size(); ++i) {
        const auto& part = o.more[i];
        const auto id = static_cast<std::int64_t>(800 + i);
        Children properties{vector("Lcl Translation", part.at[0] * 100 * c, part.at[1] * 100 * c, part.at[2] * 100 * c), vector("Lcl Rotation", -90, 0, 0),
                            vector("Lcl Scaling", part.size[0] * 100 * c, part.size[1] * 100 * c, part.size[2] * 100 * c)};
        if (!part.seen) properties.push_back(property("Visibility", "Visibility", "", {0.0}));
        objects.push_back(model(id, part.name, "Mesh", std::move(properties)));
        for (auto& made : {link(id, part.in_group ? 198 : 199), link(101, id), link(301, id)}) links.push_back(made);
    }
    // An animation that turns a node about an axis in a second, straight
    // between its two keys.
    const double rest = o.z_up ? 0.0 : -90.0; // about x
    const auto turning = [&](const std::int64_t id, const std::string& name, const std::int64_t node, const std::string& axis, const float from, const float by) {
        objects.push_back({.name = "AnimationStack", .values = {id, Named{name, "AnimStack"}, std::string()},
                           .children = {{.name = "Properties70", .children = {property("LocalStop", "KTime", "Time", {second}), property("ReferenceStop", "KTime", "Time", {second})}}}});
        objects.push_back({.name = "AnimationLayer", .values = {id + 1, Named{"Base", "AnimLayer"}, std::string()}, .body = true});
        objects.push_back({.name = "AnimationCurveNode", .values = {id + 2, Named{"R", "AnimCurveNode"}, std::string()},
                           .children = {{.name = "Properties70", .children = {property("d|X", "Number", "", {rest}), property("d|Y", "Number", "", {0.0}), property("d|Z", "Number", "", {0.0})}}}});
        objects.push_back({.name = "AnimationCurve", .values = {id + 3, Named{"", "AnimCurve"}, std::string()},
                           .children = {{.name = "Default", .values = {double{from}}},
                                        {.name = "KeyVer", .values = {std::int32_t{4008}}},
                                        {.name = "KeyTime", .values = {std::vector<std::int64_t>{0, second}}},
                                        {.name = "KeyValueFloat", .values = {std::vector<float>{from, from + by}}},
                                        {.name = "KeyAttrFlags", .values = {std::vector<std::int32_t>{4}}},
                                        {.name = "KeyAttrDataFloat", .values = {std::vector<float>{0, 0, 0, 0}}},
                                        {.name = "KeyAttrRefCount", .values = {std::vector<std::int32_t>{2}}}}});
        for (auto& made : {link(id + 1, id), link(id + 2, id + 1), to(id + 2, node, "Lcl Rotation"), to(id + 3, id + 2, axis)}) links.push_back(made);
    };
    const auto x = static_cast<float>(rest);
    if (o.every_action) {
        turning(610, o.lod + "|WHEELS11Action", 201, "d|X", x, -90.0f);
        turning(620, o.lod + "|" + o.lod + "Action", 201, "d|Z", 0.0f, 60.0f);
        turning(630, "WHEELS11|" + o.lod + "Action", 200, "d|Z", 0.0f, 60.0f);
        turning(640, "WHEELS11|WHEELS11Action", 200, "d|X", x, -90.0f);
    } else {
        turning(600, "Take 001", 200, "d|X", x, -90.0f);
    }
    return {{.name = "FBXHeaderExtension", .children = {{.name = "FBXHeaderVersion", .values = {std::int32_t{1003}}}, {.name = "FBXVersion", .values = {std::int32_t{7400}}}, {.name = "Creator", .values = {std::string("openRTS's test")}}}},
            {.name = "GlobalSettings", .children = {{.name = "Version", .values = {std::int32_t{1000}}}, {.name = "Properties70", .children = settings}}},
            {.name = "Objects", .children = std::move(objects)},
            {.name = "Connections", .children = std::move(links)}};
}

inline std::string make_glb(const std::string& json, const std::string& bin) {
    auto text = json;
    while (text.size() % 4) text += ' ';
    auto data = bin;
    while (data.size() % 4) data.push_back('\0');
    std::string out = "glTF";
    put(out, std::uint32_t{2});
    put(out, static_cast<std::uint32_t>(12 + 8 + text.size() + 8 + data.size()));
    put(out, static_cast<std::uint32_t>(text.size()));
    out += "JSON";
    out += text;
    put(out, static_cast<std::uint32_t>(data.size()));
    out += std::string("BIN\0", 4);
    out += data;
    return out;
}

// A turning triangle with an image it carries, its JSON and its buffer.
struct GltfParts {
    std::string json, bin;
};
inline GltfParts gltf_parts() {
    std::string bin;
    for (const float v : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.70710678f, 0.f, 0.70710678f}) put(bin, v);
    for (const int i : {0, 1, 2, 0}) put(bin, static_cast<std::uint16_t>(i));
    const auto image = plain_png();
    const auto image_at = bin.size();
    bin += image;
    const std::string json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"name":"Root","children":[1]},{"name":"Part","mesh":0,"scale":[1,2,1]}],)"
                             R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":4,"material":0}]}],)"
                             R"("materials":[{"name":"Paint","pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],"textures":[{"source":0}],"images":[{"bufferView":5,"mimeType":"image/png"}],)"
                             R"("animations":[{"channels":[{"sampler":0,"target":{"node":1,"path":"rotation"}}],"samplers":[{"input":2,"output":3}]}],)"
                             R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},{"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"},)"
                             R"({"bufferView":2,"componentType":5126,"count":2,"type":"SCALAR"},{"bufferView":3,"componentType":5126,"count":2,"type":"VEC4"},{"bufferView":4,"componentType":5123,"count":3,"type":"SCALAR"}],)"
                             R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":24},{"buffer":0,"byteOffset":60,"byteLength":8},{"buffer":0,"byteOffset":68,"byteLength":32},)"
                             R"({"buffer":0,"byteOffset":100,"byteLength":8},{"buffer":0,"byteOffset":)" + std::to_string(image_at) + R"(,"byteLength":)" + std::to_string(image.size()) + R"(}],)"
                             R"("buffers":[{"byteLength":)" + std::to_string(bin.size()) + "}]}";
    return {json, bin};
}
inline std::string make_glb() {
    const auto parts = gltf_parts();
    return make_glb(parts.json, parts.bin);
}
inline std::string replaced(std::string text, const std::string& what, const std::string& with) {
    text.replace(text.find(what), what.size(), with);
    return text;
}
// The same as a .gltf with its buffer in the file `bin`.
inline std::string make_gltf(const std::string& bin = "part.bin") {
    return replaced(gltf_parts().json, R"("buffers":[{)", R"("buffers":[{"uri":")" + bin + "\",");
}

} // namespace model_files
