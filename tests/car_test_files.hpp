#pragma once

// A locomotive of the tests' own (car_tree_test, car_view_test): a body
// with bogies, wheel sets, a pantograph, a door, a hose, lamps and couplers,
// and a cab turned round in it with a control or two; squares for models.

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace openrts::tests {

inline void write(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

struct ShapeNode {
    const char* name;
    int parent;
    float x, y, z;
};

// A shape of these nodes, each with one square of 1 m facing its -x and +x
// side (two triangles each way round), its corner at the node.
inline std::string shape(const std::vector<ShapeNode>& nodes) {
    const auto n = std::to_string(nodes.size());
    std::string matrices, hierarchy, states, prims, vertices, sets, primitives;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        const auto at = std::to_string(i);
        matrices += std::string("matrix ") + node.name + " ( 1 0 0 0 1 0 0 0 1 " + std::to_string(node.x) + " " + std::to_string(node.y) + " " + std::to_string(node.z) + " )\n";
        hierarchy += " " + std::to_string(node.parent);
        states += "vtx_state ( 00000000 " + at + " -5 0 00000002 )\n";
        prims += "prim_state P" + at + " ( 00000000 0 tex_idxs ( 0 ) 0 " + at + " 0 0 1 )\n";
        for (int k = 0; k < 4; ++k) vertices += "vertex ( 00000000 " + std::to_string(k) + " 0 ffffffff ff000000 vertex_uvs ( 0 ) )\n";
        const auto v = [&](const int k) { return " " + std::to_string(i * 4 + static_cast<std::size_t>(k)); };
        sets += "vertex_set ( " + at + " " + std::to_string(i * 4) + " 4 )\n";
        primitives += "prim_state_idx ( " + at + " ) indexed_trilist ( vertex_idxs ( 6" + v(0) + v(1) + v(2) + v(0) + v(2) + v(3)
                      + " ) normal_idxs ( 2 0 3 0 3 ) flags ( 2 00000000 00000000 ) )\n";
    }
    return "SIMISA@@@@@@@@@@JINX0s1t______\n\nshape (\nshape_header ( 00000000 00000000 )\nvolumes ( 1 vol_sphere ( vector ( 0 0 0 ) 20 ) )\n"
           "shader_names ( 1 named_shader ( TexDiff ) )\ntexture_filter_names ( 1 named_filter_mode ( MipLinear ) )\n"
           "points ( 4 point ( 0 0 0 ) point ( 0 0 1 ) point ( 0 1 1 ) point ( 0 1 0 ) )\nuv_points ( 1 uv_point ( 0 0 ) )\nnormals ( 1 vector ( 1 0 0 ) )\n"
           "sort_vectors ( 0 )\ncolours ( 0 )\nmatrices ( " + n + "\n" + matrices + ")\nimages ( 0 )\ntextures ( 0 )\nlight_materials ( 0 )\n"
           "light_model_cfgs ( 1 light_model_cfg ( 00000000 uv_ops ( 1 uv_op_copy ( 1 0 ) ) ) )\nvtx_states ( " + n + "\n" + states + ")\nprim_states ( " + n + "\n" + prims
           + ")\nlod_controls ( 1 lod_control ( distance_levels_header ( 100 ) distance_levels ( 1 distance_level (\n"
             "distance_level_header ( dlevel_selection ( 2000 ) hierarchy ( " + n + hierarchy + " ) )\nsub_objects ( 1 sub_object (\n"
             "sub_object_header ( 00000400 -1 -1 000001d2 000001c4 geometry_info ( 1 1 0 3 0 0 1 0 0 0 geometry_nodes ( 1 geometry_node ( 1 0 0 0 0 cullable_prims ( 1 1 3 ) ) ) geometry_node_map ( 1 0 ) )\n"
             "subobject_shaders ( 1 0 ) subobject_light_cfgs ( 1 0 ) 0 )\n"
             "vertices ( " + std::to_string(nodes.size() * 4) + "\n" + vertices + ")\nvertex_sets ( " + n + "\n" + sets + ")\nprimitives ( " + std::to_string(nodes.size() * 2) + "\n" + primitives
           + ")\n) ) ) ) ) )\n)\n";
}

inline const char* const loco = R"(Wagon ( loco Type ( Engine ) WagonShape ( loco.s ) Size ( 3m 4m 16m ) Mass ( 92t ) WheelRadius ( 0.625m ) NumWheels ( 4 ) TripleValveRatio ( 2.5 )
	MaxBrakeForce ( 200kN )
	Coupling ( Type ( Automatic ) Spring ( Break ( 2500kN 2500kN ) ) )
	Lights ( 2
		Light ( LightID ( 0 ) Type ( 0 ) Conditions ( Headlight ( 2 ) ) FadeIn ( 0.5 ) FadeOut ( 0.5 ) States ( 1 State ( 1 LightColour ( ffffeedd ) Position ( 0.7 1.5 8.1 ) Azimuth ( 0 0 0 ) Transition ( 0 ) Radius ( 0.2 ) ) ) )
		Light ( LightID ( 1 ) Type ( 1 ) Conditions ( Headlight ( 3 ) ) FadeIn ( 0.5 ) FadeOut ( 0.5 ) States ( 1 State ( 1 LightColour ( ffffffff ) Position ( 0 3.5 8 ) Azimuth ( 0 0 0 ) Transition ( 0 ) Radius ( 500 ) Angle ( 12 ) ) ) )
	)
)
Engine ( loco Name ( "Loco 1" ) Wagon ( loco ) Type ( Electric ) MaxPower ( 3200kW ) MaxForce ( 230kN ) MaxVelocity ( 110km/h ) )
)";

// Loco/loco.eng with its models and descriptions into the folder `set`.
inline void write_loco(const std::filesystem::path& set) {
    write(set / "loco.eng", loco);
    write(set / "loco.rtseng", "Wagon ( loco )\nEngine ( loco EngExtended ( Cabin ( \"CAB/cab.s\" 1 ) ) )\n");
    write(set / "loco.s", shape({{"MAIN", -1, 0, 0, 0}, {"BOGIE1", 0, 0, 0.5f, 4}, {"BOGIE2", 0, 0, 0.5f, -4}, {"WHEELS11", 1, 0, 0, 1}, {"WHEELS12", 1, 0, 0, -1},
                                 {"WHEELS21", 2, 0, 0, 1}, {"WHEELS22", 2, 0, 0, -1}, {"PANTOGRAPHBOTTOM1", 0, 0, 4, 5}, {"PANTOGRAPHTOP1A", 7, 0, 0.5f, 0}, {"DOOR_L", 0, -1.4f, 1.3f, 6},
                                 {"HOSE_A", 0, 0.3f, 1, 7.5f}, {"HOSE_A_ON", 10, 0, 0, 0.2f}}));
    write(set / "loco.sd", R"(shape ( loco.s ESD_Detail_Level ( 0 )
	ESD_Exterior_Details (
		ExteriorDoors ( 2
			ExteriorDoor ( Name ( DOOR_L ) Connects ( EXTERIOR INTERIOR ) Position ( -1.4 1.3 6 ) Radius ( 2 ) CanBeOpened ( 1 ) )
			ExteriorDoor ( Name ( DOOR_L_LEAF ) Position ( -1.4 1.3 6 ) ParentObject ( 0 ) )
		)
		WagonObjects ( 1 BRAKEPIPEA ( ChildNodes ( 1 HOSE_A ) NumStates ( 2 ) ) )
	)
)
)");
    write(set / "CAB" / "cab.s", shape({{"MAIN", -1, 0, 0, 0}, {"DESK", 0, 0, 1.2f, 1}, {"KM395", 1, 0.4f, 0.8f, 0}, {"LEVER", 1, -0.4f, 0.8f, 0}, {"ARROW_TM", 1, 0, 1, 0.2f}}));
    write(set / "CAB" / "cab.sd", R"(shape ( cab.s ESD_Detail_Level ( 0 )
	ESD_Interior (
		Switches ( 4
			Switch ( ID ( 3 ) Name ( "KM395" ) Hint ( "Brake valve: " ) StateHints ( 6 [Release] "[Running place]" 3 [Lap] "" "Emer [gency]" ) States ( 6 0 ) Position ( 0.4 2 1 ) Radius ( 0.1 ) )
			Switch ( ID ( 4 ) Name ( "LEVER" ) States ( 2 0 ) Position ( -0.4 2 1 ) Radius ( 0.1 ) )
			Switch ( ID ( 4 ) Name ( "LEVER" ) Hint ( "The same number" ) States ( 2 0 ) )
			Switch ( ID ( 5 ) Position ( 0 2 1 ) Radius ( 0.1 ) )
		)
		Displays ( 1 Display ( ID ( 7 ) Name ( "ARROW_TM" ) DisplayType ( ARROW ) Hint ( "Brake pipe" ) ValuesRange ( 0 10 0 1 ) ) )
		InteriorGeometryInfo ( InteriorChairs ( 1 Chair ( Position ( 0 1.2 0 ) Pos1 ( 0 1.6 0.4 ) Pos2 ( 0 1.2 -0.5 ) Radius ( 1 ) ) ) )
	)
)
)");
}

} // namespace openrts::tests
