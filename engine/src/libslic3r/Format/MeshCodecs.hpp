#pragma once

#include "AssimpImport.hpp"

struct indexed_triangle_set;

namespace Slic3r {

bool decode_drc(const char *path, indexed_triangle_set &mesh);
bool encode_drc(const char *path, const indexed_triangle_set &mesh, int bits, int speed);

struct MeshCodecs {
    decltype(&load_assimp_textured_model) load;
    decltype(&decode_drc) decode;
    decltype(&encode_drc) encode;
};

}
