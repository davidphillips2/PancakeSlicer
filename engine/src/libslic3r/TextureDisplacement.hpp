#ifndef slic3r_TextureDisplacement_hpp_
#define slic3r_TextureDisplacement_hpp_

#include <cmath>
#include <cstddef>
#include <Eigen/Core>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cereal/cereal.hpp>
#include <cereal/types/array.hpp>
#include <cereal/types/string.hpp>
#include <cereal/types/vector.hpp>

#include <array>

#include "Point.hpp"
#include "TriangleSelector.hpp"

namespace Slic3r {

static constexpr uint8_t REFINE_PAINTED = 1;
static constexpr uint8_t REFINE_BORDER  = 2;

static constexpr size_t TEXTURE_DISPLACEMENT_MAX_LAYERS = 8;

enum class TextureTileMethod : int
{
    Repeat = 0,
    MirroredRepeat = 1,
};

enum class TextureProjectionMethod : int
{
    Triplanar   = 0,
    Cylindrical = 1,
    Spherical   = 2,
    LSCM        = 3,
    ViewProjected = 4,
};

static constexpr float LSCM_DEFAULT_SEAM_ANGLE_DEG = 30.f;

static constexpr float TRIPLANAR_BLEND_SHARPNESS = 4.f;

enum class TextureBlendMode : int
{
    Add      = 0,
    Subtract = 1,
    Multiply = 2,
    Divide   = 3,
};

struct TextureIsland
{
    Vec2f offset       = Vec2f::Zero();
    float rotation_deg = 0.f;
    float scale = 1.f;

    template<class Archive> void serialize(Archive &ar) { ar(offset, rotation_deg, scale); }
};

struct TextureDisplacementLayer
{
    int slot = -1;

    std::string name;
    std::string path;
    std::string path_in_3mf;
    std::shared_ptr<std::vector<unsigned char>> image_data;

    float depth_mm     = 0.4f;
    float tiling_scale = 12.5f;
    float rotation_deg = 0.f;
    Vec2f offset       = Vec2f::Zero();
    bool  invert       = false;

    float midlevel = 0.f;

    float smoothing = 0.f;

    bool  edge_smoothing        = false;
    float edge_smoothing_amount = 0.5f;

    bool  auto_connect_islands  = true;

    bool              tile_enabled = true;
    TextureTileMethod tile_method  = TextureTileMethod::Repeat;

    TextureProjectionMethod projection_method = TextureProjectionMethod::Triplanar;
    float                   lscm_seam_angle_deg = LSCM_DEFAULT_SEAM_ANGLE_DEG;
    float                   island_padding_mm = -1.f;
    std::vector<std::pair<int, int>> lscm_seam_edges;

    Vec3f view_project_right = Vec3f::UnitX();
    Vec3f view_project_up    = Vec3f::UnitY();

    bool                  view_project_projective = false;
    std::array<float, 12> view_project_matrix{};
    std::vector<TextureIsland> islands;

    std::vector<int> island_groups;

    std::vector<std::pair<int, Vec2f>> lscm_uv_overrides;

    TextureBlendMode blend_mode = TextureBlendMode::Add;

    bool color_enabled = false;

    bool empty() const { return !image_data || image_data->empty(); }

    template<class Archive> void save(Archive &ar) const
    {
        std::string blob = image_data ? std::string(image_data->begin(), image_data->end()) : std::string();
        ar(slot, name, path, path_in_3mf, blob, depth_mm, tiling_scale, rotation_deg, offset, invert, tile_enabled,
           static_cast<int>(tile_method), static_cast<int>(projection_method), lscm_seam_angle_deg, islands,
           static_cast<int>(blend_mode), midlevel, island_padding_mm, lscm_seam_edges, view_project_right,
           view_project_up, smoothing, edge_smoothing, edge_smoothing_amount, auto_connect_islands, island_groups,
           lscm_uv_overrides, view_project_projective, view_project_matrix, color_enabled);
    }
    template<class Archive> void load(Archive &ar)
    {
        std::string blob;
        int         tile_method_int       = 0;
        int         projection_method_int = 0;
        int         blend_mode_int        = 0;
        ar(slot, name, path, path_in_3mf, blob, depth_mm, tiling_scale, rotation_deg, offset, invert, tile_enabled,
           tile_method_int, projection_method_int, lscm_seam_angle_deg, islands, blend_mode_int, midlevel,
           island_padding_mm, lscm_seam_edges, view_project_right, view_project_up, smoothing, edge_smoothing,
           edge_smoothing_amount, auto_connect_islands, island_groups, lscm_uv_overrides, view_project_projective,
           view_project_matrix, color_enabled);
        image_data        = blob.empty() ? nullptr : std::make_shared<std::vector<unsigned char>>(blob.begin(), blob.end());
        tile_method       = static_cast<TextureTileMethod>(tile_method_int);
        projection_method = static_cast<TextureProjectionMethod>(projection_method_int);
        blend_mode        = static_cast<TextureBlendMode>(blend_mode_int);
    }
};


struct TextureDisplacementOptions
{
    bool displace_border = true;

    bool  smooth_enabled    = false;
    float smooth_strength   = 0.3f;
    int   smooth_iterations = 2;

    bool  smooth_skip_border = true;

    bool  pipeline_v2        = true;
    float v2_refine_mm       = 0.f;
    bool  v2_regularize      = false;
    int   v2_max_triangles_k = -1;
    bool  v2_relocate          = false;
    bool  v2_flip_edges        = true;

    bool         color_mix_enabled = true;
    int          color_mix_count   = 8;
    int          color_despeckle   = 2;

    template<class Archive> void serialize(Archive &ar)
    {
        ar(displace_border, smooth_enabled, smooth_strength, smooth_iterations, smooth_skip_border,
           pipeline_v2, v2_refine_mm, v2_regularize, v2_max_triangles_k,
           v2_relocate, color_mix_enabled, color_despeckle, color_mix_count);
    }
};

}

#endif
