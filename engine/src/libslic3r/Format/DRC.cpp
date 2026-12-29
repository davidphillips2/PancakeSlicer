#include "MeshCodecs.hpp"
#include <boost/log/trivial.hpp>
#include <cstring>
#include <exception>
#include <utility>

#include "libslic3r/Model.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "DRC.hpp"

#ifdef _WIN32
#define DIR_SEPARATOR '\\'
#else
#define DIR_SEPARATOR '/'
#endif

namespace Slic3r {

bool load_drc(const char *path, TriangleMesh *meshptr)
{
    try {
        indexed_triangle_set its;
        if (!decode_drc(path, its))
            return false;
        *meshptr = TriangleMesh(std::move(its));
        if (meshptr->volume() < 0)
            meshptr->flip_triangles();
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "load_drc: " << e.what();
        return false;
    }
    return true;
}

bool load_drc(const char *path, Model *model, const char *object_name_in)
{
    TriangleMesh mesh;

    bool ret = load_drc(path, &mesh);

    if (ret) {
        std::string  object_name;
        if (object_name_in == nullptr) {
            const char *last_slash = strrchr(path, DIR_SEPARATOR);
            object_name.assign((last_slash == nullptr) ? path : last_slash + 1);
        } else
           object_name.assign(object_name_in);

        model->add_object(object_name.c_str(), path, std::move(mesh));
    }

    return ret;
}

bool store_drc(const char *path, TriangleMesh *mesh, int bits, int speed)
{
    return encode_drc(path, mesh->its, bits, speed);
}

bool store_drc(const char *path, ModelObject *model_object, int bits, int speed)
{
    TriangleMesh mesh = model_object->mesh();
    return store_drc(path, &mesh, bits, speed);
}

bool store_drc(const char *path, Model *model, int bits, int speed)
{
    TriangleMesh mesh = model->mesh();
    return store_drc(path, &mesh, bits, speed);
}

};
