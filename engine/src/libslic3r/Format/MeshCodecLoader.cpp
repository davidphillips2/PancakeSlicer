#include "MeshCodecs.hpp"

#include <boost/log/trivial.hpp>
#include <dlfcn.h>
#include <filesystem>

namespace Slic3r {

static const MeshCodecs *mesh_codecs()
{
    static const MeshCodecs *codecs = []() -> const MeshCodecs * {
        std::error_code error;
        auto executable = std::filesystem::read_symlink("/proc/self/exe", error);
        if (error || !executable.is_absolute()) {
            BOOST_LOG_TRIVIAL(error) << "Cannot locate mesh codecs: " << error.message();
            return nullptr;
        }
        auto path = executable.parent_path() / "libpancake_assimp.so";
        void *module = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!module) {
            BOOST_LOG_TRIVIAL(error) << dlerror();
            return nullptr;
        }
        auto get = reinterpret_cast<const MeshCodecs *(*)()>(dlsym(module, "pancake_mesh_codecs_v1"));
        if (!get) {
            BOOST_LOG_TRIVIAL(error) << dlerror();
            dlclose(module);
            return nullptr;
        }
        return get();
    }();
    return codecs;
}

bool load_assimp_textured_model(const std::string &path, TexturedMesh &out, std::string *error_message)
{
    const auto *codecs = mesh_codecs();
    if (codecs)
        return codecs->load(path, out, error_message);
    if (error_message)
        *error_message = "Cannot load libpancake_assimp.so";
    return false;
}

bool decode_drc(const char *path, indexed_triangle_set &mesh)
{
    const auto *codecs = mesh_codecs();
    return codecs && codecs->decode(path, mesh);
}

bool encode_drc(const char *path, const indexed_triangle_set &mesh, int bits, int speed)
{
    const auto *codecs = mesh_codecs();
    return codecs && codecs->encode(path, mesh, bits, speed);
}

}
