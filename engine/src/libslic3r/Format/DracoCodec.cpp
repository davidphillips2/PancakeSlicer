#include "MeshCodecs.hpp"

#include <admesh/stl.h>
#include <boost/filesystem/path.hpp>
#include <draco/core/decoder_buffer.h>
#include <draco/compression/config/compression_shared.h>
#include <draco/core/status.h>
#include <draco/attributes/point_attribute.h>
#include <draco/attributes/geometry_attribute.h>
#include <boost/log/trivial.hpp>
#include <draco/attributes/geometry_indices.h>
#include <cstdint>
#include <exception>
#include <draco/core/draco_types.h>
#include <draco/core/encoder_buffer.h>
#include <cstdio>
#include <string>
#include <utility>
#include <cstring>

#include <boost/iostreams/device/mapped_file.hpp>
#include <boost/nowide/cstdio.hpp>

#include <draco/compression/encode.h>
#include <draco/compression/decode.h>
#include <draco/mesh/mesh.h>
#include <vector>
using namespace draco;

namespace Slic3r {

bool decode_drc(const char *path, indexed_triangle_set &its)
{
    try {
        boost::iostreams::mapped_file_source file{boost::filesystem::path{path}};

        DecoderBuffer buffer;
        buffer.Init(file.data(), file.size());

        auto geotype = Decoder::GetEncodedGeometryType(&buffer);
        if ((!geotype.ok()) || geotype.value() != TRIANGULAR_MESH) {
            return false;
        }

        Decoder decoder;
        Mesh dracoMesh;
        Status status = decoder.DecodeBufferToGeometry(&buffer, &dracoMesh);
        if (!status.ok()) {
            return false;
        }
        file.close();

        const PointAttribute *const positions = dracoMesh.GetNamedAttribute(GeometryAttribute::POSITION);
        if (positions == nullptr) {
            BOOST_LOG_TRIVIAL(error) << "load_drc: the mesh has no POSITION attribute";
            return false;
        }
        size_t num_vertices = positions->size();
        its.vertices.reserve(num_vertices);
        for (AttributeValueIndex i(0); i < num_vertices; ++ i) {
            float pos[3];
            if (!positions->ConvertValue<float>(i, 3, pos)) {
                BOOST_LOG_TRIVIAL(error) << "load_drc: invalid vertex position";
                return false;
            }
            its.vertices.emplace_back(pos[0], pos[1], pos[2]);
        }

        const uint32_t num_points = dracoMesh.num_points();
        size_t num_faces = dracoMesh.num_faces();
        its.indices.reserve(num_faces);
        for (FaceIndex i(0); i < num_faces; ++ i) {
            const Mesh::Face &face = dracoMesh.face(i);
            stl_triangle_vertex_indices facet;
            for (int k = 0; k < 3; ++ k) {
                const size_t vertex_idx = face[k].value() < num_points ? positions->mapped_index(face[k]).value() : num_vertices;
                if (vertex_idx >= num_vertices) {
                    BOOST_LOG_TRIVIAL(error) << "load_drc: invalid vertex index";
                    return false;
                }
                facet[k] = static_cast<int>(vertex_idx);
            }
            its.indices.emplace_back(facet);
        }
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "load_drc: " << e.what();
        return false;
    }
    return true;
}

bool encode_drc(const char *path, const indexed_triangle_set &mesh, int bits, int speed)
{
    try {
        const auto &indices = mesh.indices;
        const auto &vertices = mesh.vertices;

        Mesh dracoMesh;

        dracoMesh.set_num_points(vertices.size());

        GeometryAttribute gaPos;
        gaPos.Init(GeometryAttribute::POSITION, nullptr, 3, DT_FLOAT32, false, sizeof(float)*3, 0);
        int32_t idPos = dracoMesh.AddAttribute(gaPos, true, indices.size() * 3);

        dracoMesh.attribute(idPos)->Resize(vertices.size());

        for (size_t i = 0; i < vertices.size(); ++ i) {
            float vertex[3];
            vertex[0] = vertices.at(i)(0);
            vertex[1] = vertices.at(i)(1);
            vertex[2] = vertices.at(i)(2);
            dracoMesh.attribute(idPos)->SetAttributeValue(AttributeValueIndex(i), vertex);
        }

        dracoMesh.SetNumFaces(indices.size());
        for (size_t i = 0; i < indices.size(); ++ i) {
            Mesh::Face face;
            face[0] = PointIndex(indices.at(i)[0]);
            face[1] = PointIndex(indices.at(i)[1]);
            face[2] = PointIndex(indices.at(i)[2]);
            dracoMesh.SetFace(FaceIndex(i), face);
        }

        Encoder encoder;
        encoder.SetSpeedOptions(speed, speed);
        encoder.SetAttributeQuantization(GeometryAttribute::POSITION, bits);

        EncoderBuffer buffer;
        if (!encoder.EncodeMeshToBuffer(dracoMesh, &buffer).ok())
            return false;

        FILE* fp = boost::nowide::fopen(path, "wb");
        if (!fp) return false;
        size_t written = fwrite(buffer.data(), 1, buffer.size(), fp);
        fclose(fp);

        if (written != buffer.size()) return false;
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "store_drc: " << e.what();
        return false;
    }
    return true;
}

}
