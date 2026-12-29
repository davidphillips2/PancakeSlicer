#include "MeshCodecs.hpp"

#include <boost/log/expressions.hpp>
#include <boost/log/trivial.hpp>

namespace Slic3r {

extern "C" __attribute__((visibility("default"))) const MeshCodecs *pancake_mesh_codecs_v1()
{
    boost::log::core::get()->set_filter(boost::log::trivial::severity >= boost::log::trivial::error);
    static const MeshCodecs codecs{load_assimp_textured_model, decode_drc, encode_drc};
    return &codecs;
}

}
