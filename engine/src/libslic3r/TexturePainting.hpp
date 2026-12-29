#pragma once

#include <array>
#include <cstddef>
#include <vector>

namespace Slic3r {

struct TextureImage {
    int width  = 0;
    int height = 0;
    int channels = 4;
    std::vector<unsigned char> data;
};

struct TexturedMesh {
    std::vector<std::array<float,3>>  vertices;
    std::vector<std::array<int,3>>    indices;
    std::vector<std::array<float,2>>  uvs;
    std::vector<TextureImage>         textures;
    std::vector<int>                  material_ids;
    std::vector<int>                  material_texture_map;
    std::vector<std::array<float,4>>  material_colors;

    std::vector<std::array<float,2>>  uv_coords;
    std::vector<std::array<int,3>>    uv_indices;

    bool has_face_uvs() const { return !uv_indices.empty() && !uv_coords.empty(); }

    std::vector<std::array<std::size_t,3>> precomputed_face_colors;

    std::vector<std::array<float,4>> precomputed_vertex_colors;
};

}
