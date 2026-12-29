#include "MeshBoolean.hpp"
#include "format.hpp"

#include <boost/log/trivial.hpp>
#include <mcut/include/mcut/mcut.h>
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>

namespace Slic3r::MeshBoolean::mcut {

struct McutMesh
{
    std::vector<uint32_t> faceSizesArray;
    std::vector<uint32_t> faceIndicesArray;
    std::vector<double>   vertexCoordsArray;
};
void McutMeshDeleter::operator()(McutMesh *ptr) { delete ptr; }

bool empty(const McutMesh &mesh) { return mesh.vertexCoordsArray.empty() || mesh.faceIndicesArray.empty(); }
void triangle_mesh_to_mcut(const TriangleMesh &src_mesh, McutMesh &srcMesh, const Transform3d &src_nm = Transform3d::Identity())
{
    srcMesh.vertexCoordsArray.reserve(src_mesh.its.vertices.size() * 3);
    for (int i = 0; i < src_mesh.its.vertices.size(); ++i) {
        const Vec3d v = src_nm * src_mesh.its.vertices[i].cast<double>();
        srcMesh.vertexCoordsArray.push_back(v[0]);
        srcMesh.vertexCoordsArray.push_back(v[1]);
        srcMesh.vertexCoordsArray.push_back(v[2]);
    }

    srcMesh.faceIndicesArray.reserve(src_mesh.its.indices.size() * 3);
    srcMesh.faceSizesArray.reserve(src_mesh.its.indices.size());
    for (int i = 0; i < src_mesh.its.indices.size(); ++i) {
        const int &f0 = src_mesh.its.indices[i][0];
        const int &f1 = src_mesh.its.indices[i][1];
        const int &f2 = src_mesh.its.indices[i][2];
        srcMesh.faceIndicesArray.push_back(f0);
        srcMesh.faceIndicesArray.push_back(f1);
        srcMesh.faceIndicesArray.push_back(f2);

        srcMesh.faceSizesArray.push_back((uint32_t) 3);
    }
}

static void its_to_mcut(const indexed_triangle_set &its, McutMesh &out)
{
    out.vertexCoordsArray.resize(its.vertices.size() * 3);
    for (size_t i = 0; i < its.vertices.size(); ++i) {
        const Vec3f &v = its.vertices[i];
        out.vertexCoordsArray[i * 3 + 0] = double(v[0]);
        out.vertexCoordsArray[i * 3 + 1] = double(v[1]);
        out.vertexCoordsArray[i * 3 + 2] = double(v[2]);
    }
    out.faceIndicesArray.resize(its.indices.size() * 3);
    out.faceSizesArray.assign(its.indices.size(), 3u);
    for (size_t i = 0; i < its.indices.size(); ++i) {
        const Vec3i32 &f = its.indices[i];
        out.faceIndicesArray[i * 3 + 0] = uint32_t(f[0]);
        out.faceIndicesArray[i * 3 + 1] = uint32_t(f[1]);
        out.faceIndicesArray[i * 3 + 2] = uint32_t(f[2]);
    }
}

static indexed_triangle_set mcut_to_its(const McutMesh &mcutmesh)
{
    const size_t ccVertexCount = mcutmesh.vertexCoordsArray.size() / 3;
    const auto  &ccVertices    = mcutmesh.vertexCoordsArray;
    const auto  &ccFaceIndices = mcutmesh.faceIndicesArray;
    const auto  &faceSizes     = mcutmesh.faceSizesArray;
    const size_t ccFaceCount   = faceSizes.size();
    indexed_triangle_set its;
    its.vertices.resize(ccVertexCount);
    for (size_t i = 0; i < ccVertexCount; ++i)
        its.vertices[i] = Vec3f(float(ccVertices[i * 3 + 0]), float(ccVertices[i * 3 + 1]), float(ccVertices[i * 3 + 2]));
    its.indices.resize(ccFaceCount);
    size_t offset = 0;
    for (size_t f = 0; f < ccFaceCount; ++f) {
        const uint32_t fs = faceSizes[f];
        its.indices[f] = Vec3i32(int(ccFaceIndices[offset]), int(ccFaceIndices[offset + 1]), int(ccFaceIndices[offset + 2]));
        offset += fs;
    }
    return its;
}

static BoundingBoxf3 its_bbox(const indexed_triangle_set &its)
{
    BoundingBoxf3 bb;
    for (const Vec3f &v : its.vertices)
        bb.merge(v.cast<double>());
    return bb;
}

McutMeshPtr triangle_mesh_to_mcut(const indexed_triangle_set &M)
{
    std::unique_ptr<McutMesh, McutMeshDeleter> out(new McutMesh{});
    its_to_mcut(M, *out);
    return out;
}

TriangleMesh mcut_to_triangle_mesh(const McutMesh &mcutmesh)
{
    return TriangleMesh(mcut_to_its(mcutmesh));
}

void merge_mcut_meshes(McutMesh& src, const McutMesh& cut) {
    indexed_triangle_set all_its;
    TriangleMesh tri_src = mcut_to_triangle_mesh(src);
    TriangleMesh tri_cut = mcut_to_triangle_mesh(cut);
    its_merge(all_its, tri_src.its);
    its_merge(all_its, tri_cut.its);
    src = *triangle_mesh_to_mcut(all_its);
    }

MCAPI_ATTR void MCAPI_CALL mcDebugOutput(McDebugSource source,
    McDebugType type,
    unsigned int id,
    McDebugSeverity severity,
    size_t length,
    const char* message,
    const void* userParam)
{
    BOOST_LOG_TRIVIAL(debug)<<Slic3r::format("mcut mcDebugOutput message ( %d ): %s ", id, message);

    switch (source) {
        case MC_DEBUG_SOURCE_API:
            BOOST_LOG_TRIVIAL(debug)<<("Source: API");
            break;
        case MC_DEBUG_SOURCE_KERNEL:
            BOOST_LOG_TRIVIAL(debug)<<("Source: Kernel");
            break;
        }

    switch (type) {
        case MC_DEBUG_TYPE_ERROR:
            BOOST_LOG_TRIVIAL(debug)<<("Type: Error");
            break;
        case MC_DEBUG_TYPE_DEPRECATED_BEHAVIOR:
            BOOST_LOG_TRIVIAL(debug)<<("Type: Deprecated Behaviour");
            break;
        case MC_DEBUG_TYPE_OTHER:
            BOOST_LOG_TRIVIAL(debug)<<("Type: Other");
            break;
        }

    switch (severity) {
        case MC_DEBUG_SEVERITY_HIGH:
            BOOST_LOG_TRIVIAL(debug)<<("Severity: high");
            break;
        case MC_DEBUG_SEVERITY_MEDIUM:
            BOOST_LOG_TRIVIAL(debug)<<("Severity: medium");
            break;
        case MC_DEBUG_SEVERITY_LOW:
            BOOST_LOG_TRIVIAL(debug)<<("Severity: low");
            break;
        case MC_DEBUG_SEVERITY_NOTIFICATION:
            BOOST_LOG_TRIVIAL(debug)<<("Severity: notification");
            break;
        }
}


bool do_boolean_single(McutMesh &srcMesh, const McutMesh &cutMesh, const std::string &boolean_opts)
{
    McContext context = MC_NULL_HANDLE;
    McResult  err     = mcCreateContext(&context, 0);
    mcDebugMessageCallback(context, mcDebugOutput, nullptr);
    mcDebugMessageControl(
        context,
        MC_DEBUG_SOURCE_ALL,
        MC_DEBUG_TYPE_ERROR,
        MC_DEBUG_SEVERITY_MEDIUM,
        true);
    const std::map<std::string, McFlags> booleanOpts = {
        {"A_NOT_B", MC_DISPATCH_FILTER_FRAGMENT_SEALING_INSIDE | MC_DISPATCH_FILTER_FRAGMENT_LOCATION_ABOVE},
        {"B_NOT_A", MC_DISPATCH_FILTER_FRAGMENT_SEALING_OUTSIDE | MC_DISPATCH_FILTER_FRAGMENT_LOCATION_BELOW},
        {"UNION", MC_DISPATCH_FILTER_FRAGMENT_SEALING_OUTSIDE | MC_DISPATCH_FILTER_FRAGMENT_LOCATION_ABOVE},
        {"INTERSECTION", MC_DISPATCH_FILTER_FRAGMENT_SEALING_INSIDE | MC_DISPATCH_FILTER_FRAGMENT_LOCATION_BELOW},
    };

    std::map<std::string, McFlags>::const_iterator it          = booleanOpts.find(boolean_opts);
    McFlags                                        boolOpFlags = it->second;

    if (srcMesh.vertexCoordsArray.empty() && (boolean_opts == "UNION" || boolean_opts == "B_NOT_A")) {
        srcMesh = cutMesh;
        mcReleaseContext(context);
        return true;
    }

    err = mcDispatch(context,
                     MC_DISPATCH_VERTEX_ARRAY_DOUBLE |
                         MC_DISPATCH_ENFORCE_GENERAL_POSITION |
                         boolOpFlags,
                     reinterpret_cast<const void *>(srcMesh.vertexCoordsArray.data()), reinterpret_cast<const uint32_t *>(srcMesh.faceIndicesArray.data()),
                     srcMesh.faceSizesArray.data(), static_cast<uint32_t>(srcMesh.vertexCoordsArray.size() / 3), static_cast<uint32_t>(srcMesh.faceSizesArray.size()),
                     reinterpret_cast<const void *>(cutMesh.vertexCoordsArray.data()), cutMesh.faceIndicesArray.data(), cutMesh.faceSizesArray.data(),
                     static_cast<uint32_t>(cutMesh.vertexCoordsArray.size() / 3), static_cast<uint32_t>(cutMesh.faceSizesArray.size()));
    if (err != MC_NO_ERROR) {
        BOOST_LOG_TRIVIAL(debug) << "MCUT mcDispatch fails! err=" << err;
        mcReleaseContext(context);
        if (boolean_opts == "UNION") {
            merge_mcut_meshes(srcMesh, cutMesh);
            return true;
        }
        return false;
    }

    uint32_t numConnComps;
    err = mcGetConnectedComponents(context, MC_CONNECTED_COMPONENT_TYPE_FRAGMENT, 0, NULL, &numConnComps);
    if (err != MC_NO_ERROR || numConnComps==0) {
        BOOST_LOG_TRIVIAL(debug) << "MCUT mcGetConnectedComponents fails! err=" << err << ", numConnComps" << numConnComps;
        mcReleaseContext(context);
        if (numConnComps == 0 && boolean_opts == "UNION") {
            merge_mcut_meshes(srcMesh, cutMesh);
            return true;
        }
        return false;
    }

    std::vector<McConnectedComponent> connectedComponents(numConnComps, MC_NULL_HANDLE);
    err = mcGetConnectedComponents(context, MC_CONNECTED_COMPONENT_TYPE_FRAGMENT, (uint32_t) connectedComponents.size(), connectedComponents.data(), NULL);

    McutMesh outMesh;
    int N_vertices = 0;
    for (int n = 0; n < numConnComps; ++n) {
        McConnectedComponent connComp = connectedComponents[n];

        McSize numBytes                  = 0;
        err                               = mcGetConnectedComponentData(context, connComp, MC_CONNECTED_COMPONENT_DATA_VERTEX_DOUBLE, 0, NULL, &numBytes);
        uint32_t            ccVertexCount = (uint32_t) (numBytes / (sizeof(double) * 3));
        std::vector<double> ccVertices((uint64_t) ccVertexCount * 3u, 0);
        err = mcGetConnectedComponentData(context, connComp, MC_CONNECTED_COMPONENT_DATA_VERTEX_DOUBLE, numBytes, (void *) ccVertices.data(), NULL);

        numBytes = 0;
        err      = mcGetConnectedComponentData(context, connComp, MC_CONNECTED_COMPONENT_DATA_FACE_TRIANGULATION, 0, NULL, &numBytes);
        std::vector<uint32_t> ccFaceIndices(numBytes / sizeof(uint32_t), 0);
        err = mcGetConnectedComponentData(context, connComp, MC_CONNECTED_COMPONENT_DATA_FACE_TRIANGULATION, numBytes, ccFaceIndices.data(), NULL);
        std::vector<uint32_t> faceSizes(ccFaceIndices.size() / 3, 3);

        const uint32_t ccFaceCount = static_cast<uint32_t>(faceSizes.size());

        McPatchLocation patchLocation = (McPatchLocation) 0;
        err                           = mcGetConnectedComponentData(context, connComp, MC_CONNECTED_COMPONENT_DATA_PATCH_LOCATION, sizeof(McPatchLocation), &patchLocation, NULL);

        McFragmentLocation fragmentLocation = (McFragmentLocation) 0;
        err = mcGetConnectedComponentData(context, connComp, MC_CONNECTED_COMPONENT_DATA_FRAGMENT_LOCATION, sizeof(McFragmentLocation), &fragmentLocation, NULL);

        outMesh.vertexCoordsArray.insert(outMesh.vertexCoordsArray.end(), ccVertices.begin(), ccVertices.end());

        for (size_t i = 0; i < ccFaceIndices.size(); i++) {
            ccFaceIndices[i] += N_vertices;
        }

        const bool reverseWindingOrder = (fragmentLocation == MC_FRAGMENT_LOCATION_BELOW) && (patchLocation == MC_PATCH_LOCATION_OUTSIDE);
        if (reverseWindingOrder) {
            size_t faceVertexOffsetBase = 0;
            for (uint32_t f = 0; f < ccFaceCount; ++f) {
                uint32_t faceSize = faceSizes[f];
                std::reverse(ccFaceIndices.begin() + faceVertexOffsetBase, ccFaceIndices.begin() + faceVertexOffsetBase + faceSize);
                faceVertexOffsetBase += faceSize;
            }
        }

        outMesh.faceIndicesArray.insert(outMesh.faceIndicesArray.end(), ccFaceIndices.begin(), ccFaceIndices.end());
        outMesh.faceSizesArray.insert(outMesh.faceSizesArray.end(), faceSizes.begin(), faceSizes.end());

        N_vertices += ccVertexCount;
    }

    err = mcReleaseConnectedComponents(context, 0, NULL);
    err = mcReleaseContext(context);

    srcMesh = std::move(outMesh);

    return true;
}

static indexed_triangle_set do_boolean_its(const indexed_triangle_set &src_its, const indexed_triangle_set &cut_its, const std::string &boolean_opts)
{
    std::vector<indexed_triangle_set> src_parts = its_split(src_its);
    std::vector<indexed_triangle_set> cut_parts = its_split(cut_its);

    if (src_parts.empty() && boolean_opts == "UNION")
        return cut_its;
    if (cut_parts.empty())
        return src_its;

    indexed_triangle_set all_its;
    if (boolean_opts == "A_NOT_B") {
        std::vector<indexed_triangle_set> parts = std::move(src_parts);
        for (size_t j = 0; j < cut_parts.size(); ++j) {
            const BoundingBoxf3 cut_bb = its_bbox(cut_parts[j]);
            McutMesh cut_mcut;
            its_to_mcut(cut_parts[j], cut_mcut);
            std::vector<indexed_triangle_set> next_parts;
            for (indexed_triangle_set &part : parts) {
                if (!its_bbox(part).intersects(cut_bb)) {
                    next_parts.emplace_back(std::move(part));
                    continue;
                }
                McutMesh src_mcut;
                its_to_mcut(part, src_mcut);
                if (do_boolean_single(src_mcut, cut_mcut, boolean_opts)) {
                    indexed_triangle_set res_its = mcut_to_its(src_mcut);
                    if (j + 1 < cut_parts.size()) {
                        std::vector<indexed_triangle_set> pieces = its_split(res_its);
                        std::move(pieces.begin(), pieces.end(), std::back_inserter(next_parts));
                    } else {
                        next_parts.emplace_back(std::move(res_its));
                    }
                } else {
                    next_parts.emplace_back(std::move(part));
                }
            }
            parts = std::move(next_parts);
        }
        if (parts.size() == 1)
            return std::move(parts.front());
        for (const indexed_triangle_set &part : parts)
            its_merge(all_its, part);
    }
    else if (boolean_opts == "UNION") {
        std::vector<McutMesh> cut_mcuts(cut_parts.size());
        for (size_t j = 0; j < cut_parts.size(); ++j)
            its_to_mcut(cut_parts[j], cut_mcuts[j]);
        for (size_t i = 0; i < src_parts.size(); ++i) {
            McutMesh src_mcut;
            its_to_mcut(src_parts[i], src_mcut);
            for (size_t j = 0; j < cut_mcuts.size(); ++j)
                do_boolean_single(src_mcut, cut_mcuts[j], boolean_opts);
            indexed_triangle_set res_its = mcut_to_its(src_mcut);
            if (src_parts.size() == 1)
                return res_its;
            its_merge(all_its, res_its);
        }
    }
    else if (boolean_opts == "INTERSECTION") {
        std::vector<McutMesh> cut_mcuts(cut_parts.size());
        std::vector<BoundingBoxf3> cut_bbs(cut_parts.size());
        for (size_t j = 0; j < cut_parts.size(); ++j) {
            its_to_mcut(cut_parts[j], cut_mcuts[j]);
            cut_bbs[j] = its_bbox(cut_parts[j]);
        }
        for (size_t i = 0; i < src_parts.size(); ++i) {
            const BoundingBoxf3 src_bb = its_bbox(src_parts[i]);
            for (size_t j = 0; j < cut_mcuts.size(); ++j) {
                if (!src_bb.intersects(cut_bbs[j]))
                    continue;
                McutMesh src_mcut;
                its_to_mcut(src_parts[i], src_mcut);
                if (do_boolean_single(src_mcut, cut_mcuts[j], boolean_opts))
                    its_merge(all_its, mcut_to_its(src_mcut));
            }
        }
    }
    return all_its;
}

void do_boolean(McutMesh& srcMesh, const McutMesh& cutMesh, const std::string& boolean_opts)
{
    indexed_triangle_set res = do_boolean_its(mcut_to_its(srcMesh), mcut_to_its(cutMesh), boolean_opts);
    its_to_mcut(res, srcMesh);
}

void make_boolean(const TriangleMesh &src_mesh, const TriangleMesh &cut_mesh, std::vector<TriangleMesh> &dst_mesh, const std::string &boolean_opts)
{
    indexed_triangle_set res = do_boolean_its(src_mesh.its, cut_mesh.its, boolean_opts);
    if (!res.indices.empty())
        dst_mesh.emplace_back(std::move(res));
}

}
