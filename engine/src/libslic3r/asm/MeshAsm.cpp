#include "MeshAsm.hpp"
#include "../Polygon.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>
#include <tbb/parallel_reduce.h>
#include <tbb/task_arena.h>

namespace Slic3r::mesh_asm {

namespace {

struct alignas(16) WeldSlot
{
    float    xyz[3];
    uint32_t id;
};

struct WeldTable
{
    WeldSlot *slots;
    uint64_t  mask;
    uint32_t *owners;
};

struct alignas(16) Corner
{
    uint32_t vertex, corner, next, prev;
};

struct Ring
{
    const void     *unused;
    const uint32_t *start;
    const uint32_t *corners;
    int32_t        *neighbors;
    int32_t        *scratch;
    uint64_t        stride;
    int32_t        *edge_ids;
    char           *coplanar;
    const float    *vertices;
    double          tolerance;
    double          trafo[12];
};

struct Slice
{
    const float   *vertices;
    const int32_t *indices;
    const int32_t *edge_ids;
    int64_t        vertex_count;
    int64_t        face_count;
    const float   *zs;
    int64_t        layer_count;
    float          z_base;
    float          z_scale;
    float          last_cell;
    float          z_min;
    float          z_max;
    int32_t        identity;
    const int32_t *cells;
    int32_t       *codes;
    uint16_t      *face_codes;
    uint16_t      *face_masks;
    int32_t       *histogram;
    char         **cursors;
};

struct Loop
{
    uint64_t key;
    uint32_t start;
    uint32_t count;
};

struct Chain
{
    const char *lines;
    uint64_t    count;
    uint64_t   *slots;
    uint64_t    mask;
    uint32_t   *next;
    const char *coplanar;
    Point      *points;
    Loop       *loops;
};

constexpr int      RingBail = 4;
constexpr size_t   RecordSize = 56, WeldFaces = 2048, WeldPad = 16, MaxSortedFan = 16384;
constexpr uint32_t MaxFaces = 200000000;

}

extern "C" {
int64_t  am_weld_block(const char *records, int64_t faces, uint16_t *corners, float *keys, uint16_t *slots);
void     am_weld_shard(const float *keys, const uint16_t *order, int64_t count, uint32_t first, const WeldTable *table);
void     am_weld_apply(const uint16_t *corners, int64_t count, const uint32_t *map, int32_t *out);
void     am_bounds(const float *vertices, int64_t groups, float *out);
void     am_corner_histogram(const int32_t *indices, int64_t faces, uint32_t *counts, uint32_t shift);
void     am_corner_scatter(const int32_t *indices, int64_t begin, int64_t end, uint32_t *cursors, Corner *out, uint32_t shift);
uint32_t am_ring_build(const Corner *corners, int64_t count, int64_t first_vertex, uint32_t *start, int64_t vertices, uint32_t *ring);
int      am_ring_neighbors(const Ring *ring, int64_t begin, int64_t end);
int64_t  am_ring_edges(const Ring *ring, int64_t begin, int64_t end);
void     am_edge_offsets(const int32_t *indices, int32_t *edge_ids, int64_t groups, const int32_t *offsets, uint32_t shift);
void     am_union_init(const int32_t *neighbors, uint32_t *parents, uint32_t first, int64_t groups);
void     am_union_faces(const int32_t *neighbors, uint32_t *parents, int64_t begin, int64_t end);
void     am_union_corners(const int32_t *indices, uint32_t *parents, int64_t begin, int64_t end);
void     am_volume(const int32_t *indices, const float *vertices, int64_t groups, const float *origin, float *mesh_parts, float *stl_parts);
void     am_transform(const float *in, float *out, int64_t groups, const float *trafo);
void     am_heights(const float *vertices, double *out, int64_t groups, const double *row);
void     am_transformed_bounds(const float *vertices, int64_t groups, const double *trafo, double *out);
void     am_face_bounds(const int32_t *indices, const float *vertices, int64_t groups, const float *trafo, float *out);
void     am_layer_codes(Slice *slice);
void     am_slice_count(Slice *slice);
void     am_slice_emit(Slice *slice);
int64_t  am_chain(Chain *chain);
}

namespace {

size_t power_of_two(size_t least)
{
    size_t out = 1;
    while (out < least)
        out *= 2;
    return out;
}

template<class T> std::unique_ptr<T[]> buffer(size_t count) { return std::unique_ptr<T[]>(new T[count]); }

std::atomic<bool> &state()
{
    static std::atomic<bool> on{ __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512dq") && __builtin_cpu_supports("avx512vl") &&
                                 __builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("bmi") && __builtin_cpu_supports("bmi2") &&
                                 __builtin_cpu_supports("popcnt") && __builtin_cpu_supports("sse4.2") && !std::getenv("PANCAKE_DISABLE_MESH_ASM") };
    return on;
}

template<class Body> void each(size_t count, size_t grain, const Body &body)
{
    if (count <= grain)
        body(size_t(0), count);
    else
        tbb::parallel_for(tbb::blocked_range<size_t>(0, count, grain), [&body](const tbb::blocked_range<size_t> &range) { body(range.begin(), range.end()); });
}

bool tail_readable(const std::vector<stl_vertex> &vertices)
{
    return (reinterpret_cast<uintptr_t>(vertices.data() + vertices.size()) & 4095) != 0;
}

bool finite(const std::vector<stl_vertex> &vertices)
{
    std::atomic<bool> good{true};
    each(vertices.size(), 16384, [&](size_t begin, size_t end) {
        uint32_t bad = 0;
        for (size_t i = begin; i < end; ++i) {
            uint32_t bits[3];
            std::memcpy(bits, vertices[i].data(), sizeof(bits));
            for (uint32_t b : bits)
                bad |= uint32_t((b & 0x7f800000u) == 0x7f800000u);
        }
        if (bad)
            good = false;
    });
    return good;
}

template<class T> std::array<T, 12> rows(const Eigen::Transform<T, 3, Eigen::Affine, Eigen::DontAlign> &trafo)
{
    std::array<T, 12> out;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            out[r * 4 + c] = trafo.matrix()(r, c);
    return out;
}

template<class T, size_t N, class Body> std::array<T, 2 * N> widest(size_t groups, size_t grain, const Body &body)
{
    std::array<T, 2 * N> none;
    std::fill_n(none.begin(), N, std::numeric_limits<T>::infinity());
    std::fill_n(none.begin() + N, N, -std::numeric_limits<T>::infinity());
    const auto join = [](std::array<T, 2 * N> a, const std::array<T, 2 * N> &b) {
        for (size_t i = 0; i < N; ++i) {
            a[i]     = std::min(a[i], b[i]);
            a[N + i] = std::max(a[N + i], b[N + i]);
        }
        return a;
    };
    const auto part = [&](const tbb::blocked_range<size_t> &range, const std::array<T, 2 * N> &so_far) {
        std::array<T, 2 * N> out;
        body(range.begin(), range.end(), out.data());
        return join(so_far, out);
    };
    const tbb::blocked_range<size_t> all(0, groups, grain);
    return groups <= grain ? part(all, none) : tbb::parallel_reduce(all, none, part, join);
}

struct Buckets
{
    std::unique_ptr<Corner[]> corners;
    std::vector<uint32_t>     start;
    uint32_t                  shift    = 12;
    size_t                    vertices = 0;

    size_t count() const { return start.size() - 1; }
    size_t first(size_t b) const { return b << shift; }
    size_t last(size_t b) const { return std::min(vertices, (b + 1) << shift); }
};

Buckets bucket_corners(const std::vector<Vec3i32> &indices, size_t vertex_count)
{
    Buckets out;
    out.vertices = vertex_count;
    while ((vertex_count >> out.shift) >= 1024)
        ++out.shift;
    const size_t   buckets = ((vertex_count - 1) >> out.shift) + 1, faces = indices.size();
    const size_t   blocks  = std::max<size_t>(1, std::min<size_t>(faces / 16384, 4 * tbb::this_task_arena::max_concurrency()));
    const int32_t *idx     = indices.data()->data();
    std::vector<std::vector<uint32_t>> cursors(blocks);
    const auto block_begin = [&](size_t b) { return faces * b / blocks; };
    each(blocks, 1, [&](size_t begin, size_t end) {
        for (size_t b = begin; b < end; ++b) {
            cursors[b].assign(buckets, 0);
            am_corner_histogram(idx + block_begin(b) * 3, int64_t(block_begin(b + 1) - block_begin(b)), cursors[b].data(), out.shift);
        }
    });
    out.start.resize(buckets + 1);
    uint32_t total = 0;
    for (size_t k = 0; k < buckets; ++k) {
        out.start[k] = total;
        for (std::vector<uint32_t> &block : cursors)
            total += std::exchange(block[k], total);
    }
    out.start[buckets] = total;
    out.corners = buffer<Corner>(faces * 3);
    each(blocks, 1, [&](size_t begin, size_t end) {
        for (size_t b = begin; b < end; ++b)
            am_corner_scatter(idx, int64_t(block_begin(b)), int64_t(block_begin(b + 1)), cursors[b].data(), out.corners.get(), out.shift);
    });
    return out;
}

template<class Body> bool each_ring(const Buckets &buckets, size_t max_fan, const Body &body)
{
    std::atomic<bool> good{true};
    each(buckets.count(), 1, [&](size_t begin, size_t end) {
        struct Work
        {
            std::vector<uint32_t>       start;
            std::unique_ptr<uint32_t[]> ring;
            std::unique_ptr<int32_t[]>  scratch;
            size_t                      ring_size = 0, stride = 0;
        } work;
        work.start.resize((size_t(1) << buckets.shift) + 32);
        for (size_t b = begin; b < end && good.load(std::memory_order_relaxed); ++b) {
            const size_t count = buckets.start[b + 1] - buckets.start[b], first = buckets.first(b), last = buckets.last(b);
            if (count > work.ring_size) {
                work.ring_size = count + count / 4;
                work.ring      = buffer<uint32_t>(work.ring_size * 3 + 48);
            }
            const uint32_t widest = am_ring_build(buckets.corners.get() + buckets.start[b], int64_t(count), int64_t(first), work.start.data(), int64_t(last - first), work.ring.get());
            if (widest > max_fan) {
                good = false;
                return;
            }
            if (const size_t stride = (widest + 31) / 16 * 16; stride > work.stride) {
                work.stride  = stride;
                work.scratch = buffer<int32_t>(stride * 10);
            }
            Ring ring{};
            ring.start   = reinterpret_cast<const uint32_t*>(reinterpret_cast<uintptr_t>(work.start.data()) - first * sizeof(uint32_t));
            ring.corners = work.ring.get();
            ring.scratch = work.scratch.get();
            ring.stride  = work.stride * 4;
            if (!body(ring, b))
                good = false;
        }
    });
    return good;
}

bool match_rings(const std::vector<Vec3i32> &indices, size_t vertex_count, std::vector<Vec3i32> *neighbors, size_t *unused_vertices = nullptr)
{
    const Buckets buckets = bucket_corners(indices, vertex_count);
    if (neighbors)
        neighbors->resize(indices.size());
    std::atomic<size_t> unused{0};
    const bool          good = each_ring(buckets, MaxFaces, [&](Ring &ring, size_t b) {
        if (unused_vertices) {
            const uint32_t *start = ring.start + buckets.first(b);
            size_t          empty = 0;
            for (size_t i = 0, count = buckets.last(b) - buckets.first(b); i < count; ++i)
                empty += start[i] == start[i + 1];
            unused += empty;
        }
        ring.neighbors  = neighbors ? neighbors->data()->data() : nullptr;
        const int found = am_ring_neighbors(&ring, int64_t(buckets.first(b)), int64_t(buckets.last(b)));
        return neighbors ? (found & RingBail) == 0 : found == 0;
    });
    if (unused_vertices)
        *unused_vertices = unused;
    return good;
}

std::unique_ptr<uint32_t[]> join_corners(const std::vector<Vec3i32> &indices, size_t vertex_count)
{
    auto parents = buffer<uint32_t>(vertex_count);
    each(vertex_count, 65536, [&](size_t begin, size_t end) {
        for (size_t i = begin; i < end; ++i)
            parents[i] = uint32_t(i);
    });
    each(indices.size(), 16384, [&](size_t begin, size_t end) { am_union_corners(indices.data()->data(), parents.get(), begin, end); });
    return parents;
}

std::unique_ptr<uint32_t[]> join_faces(const std::vector<Vec3i32> &neighbors)
{
    const size_t   faces   = neighbors.size();
    const int32_t *links   = neighbors.data()->data();
    auto           parents = buffer<uint32_t>(faces);
    each(faces / 16, 1024, [&](size_t begin, size_t end) { am_union_init(links + begin * 48, parents.get() + begin * 16, uint32_t(begin * 16), end - begin); });
    for (size_t i = faces / 16 * 16; i < faces; ++i)
        parents[i] = std::min({ uint32_t(i), uint32_t(links[i * 3]), uint32_t(links[i * 3 + 1]), uint32_t(links[i * 3 + 2]) });
    each(faces, 16384, [&](size_t begin, size_t end) { am_union_faces(links, parents.get(), begin, end); });
    return parents;
}

size_t count_roots(const uint32_t *parents, size_t faces)
{
    size_t roots = 0;
    for (size_t i = 0; i < faces; ++i)
        roots += parents[i] == i;
    return roots;
}

void sum_volumes(const indexed_triangle_set &its, float &mesh, float *stl)
{
    const size_t   faces = its.indices.size(), padded = (faces + 15) / 16 * 16;
    const int32_t *idx   = its.indices.data()->data();
    const float   *verts = its.vertices.data()->data();
    const auto     parts = buffer<float>(padded * (stl ? 2 : 1));
    float         *other = stl ? parts.get() + padded : nullptr;
    each(faces / 16, 512, [&](size_t begin, size_t end) {
        am_volume(idx + begin * 48, verts, end - begin, verts, parts.get() + begin * 16, other ? other + begin * 16 : nullptr);
    });
    if (const size_t done = faces / 16 * 16; done < faces) {
        int32_t last[48] = {};
        std::copy(idx + done * 3, idx + faces * 3, last);
        am_volume(last, verts, 1, verts, parts.get() + done, other ? other + done : nullptr);
    }
    float a = 0.f, b = 0.f;
    if (other)
        for (size_t i = 0; i < faces; ++i) {
            a += parts[i];
            b += other[i];
        }
    else
        for (size_t i = 0; i < faces; ++i)
            a += parts[i];
    mesh = a;
    if (stl)
        *stl = b;
}

bool normal_reversed(stl_facet &facet)
{
    stl_normal normal;
    stl_calculate_normal(normal, &facet);
    stl_normalize_vector(normal);
    const auto close = [&normal](const stl_normal &other) {
        const stl_normal dif = (normal - other).cwiseAbs();
        return dif(0) < 0.001f && dif(1) < 0.001f && dif(2) < 0.001f;
    };
    stl_normal test = facet.normal;
    if (close(test))
        return false;
    stl_normalize_vector(test);
    if (close(test))
        return false;
    test *= -1.f;
    return close(test);
}

struct File
{
    int fd;
    explicit File(const char *path) : fd(::open(path, O_RDONLY | O_CLOEXEC)) {}
    ~File() { if (fd >= 0) ::close(fd); }
    bool read(void *out, size_t size, size_t offset) const
    {
        for (char *at = static_cast<char*>(out); size > 0;) {
            const ssize_t got = ::pread(fd, at, size, off_t(offset));
            if (got <= 0)
                return false;
            at += got;
            offset += size_t(got);
            size -= size_t(got);
        }
        return true;
    }
};

struct WeldBlock
{
    uint32_t                    count = 0, first = 0, vertices = 0;
    std::unique_ptr<uint16_t[]> corners, order;
    std::unique_ptr<float[]>    keys;
    std::vector<uint32_t>       shards;
};

struct WeldScratch
{
    char     records[WeldFaces * SIZEOF_STL_FACET + 64];
    float    keys[WeldFaces * 3 * 4];
    uint16_t slots[8192];
};

bool weld(const File &file, size_t offset, size_t faces, indexed_triangle_set &its)
{
    const size_t           blocks = (faces + WeldFaces - 1) / WeldFaces;
    uint32_t               bits   = 0;
    while (bits < 6 && (faces >> bits) > 8192)
        ++bits;
    const size_t           shards = size_t(1) << bits;
    std::vector<WeldBlock> parts(blocks);
    std::atomic<bool>      good{true};
    each(blocks, 1, [&](size_t begin, size_t end) {
        const auto work = std::unique_ptr<WeldScratch>(new WeldScratch);
        for (size_t b = begin; b < end && good.load(std::memory_order_relaxed); ++b) {
            const size_t first = b * WeldFaces, count = std::min(WeldFaces, faces - first);
            WeldBlock   &part  = parts[b];
            part.corners = buffer<uint16_t>(count * 3 + 16);
            int64_t found = -1;
            if (file.read(work->records, count * SIZEOF_STL_FACET, offset + first * SIZEOF_STL_FACET))
                found = am_weld_block(work->records + 12, int64_t(count), part.corners.get(), work->keys, work->slots);
            if (found < 0) {
                good = false;
                return;
            }
            part.count = uint32_t(found);
            part.keys  = buffer<float>((part.count + WeldPad) * 4);
            part.order = buffer<uint16_t>(part.count);
            part.shards.assign(shards + 1, 0);
            const auto shard = [&](uint32_t u) {
                uint32_t hash;
                std::memcpy(&hash, &work->keys[u * 4 + 3], sizeof(hash));
                return bits ? hash >> (32 - bits) : 0;
            };
            for (uint32_t u = 0; u < part.count; ++u)
                ++part.shards[shard(u) + 1];
            for (size_t s = 1; s <= shards; ++s)
                part.shards[s] += part.shards[s - 1];
            uint32_t next[64];
            std::copy_n(part.shards.begin(), shards, next);
            for (uint32_t u = 0; u < part.count; ++u) {
                const uint32_t at = next[shard(u)]++;
                part.order[at] = uint16_t(u);
                std::memcpy(&part.keys[at * 4], &work->keys[u * 4], 4 * sizeof(float));
            }
        }
    });
    if (!good)
        return false;
    size_t total = 0;
    for (WeldBlock &part : parts) {
        part.first = uint32_t(total);
        total += part.count;
    }
    const auto owners = buffer<uint32_t>(total);
    each(shards, 1, [&](size_t begin, size_t end) {
        std::vector<WeldSlot> slots;
        for (size_t s = begin; s < end; ++s) {
            size_t count = 0;
            for (const WeldBlock &part : parts)
                count += part.shards[s + 1] - part.shards[s];
            slots.assign(power_of_two(count + count / 4 + 1), WeldSlot{});
            const WeldTable table{ slots.data(), slots.size() - 1, owners.get() };
            for (const WeldBlock &part : parts)
                am_weld_shard(part.keys.get() + size_t(part.shards[s]) * 4, part.order.get() + part.shards[s], part.shards[s + 1] - part.shards[s], part.first, &table);
        }
    });
    each(blocks, 8, [&](size_t begin, size_t end) {
        for (size_t b = begin; b < end; ++b)
            for (uint32_t i = parts[b].first, last = i + parts[b].count; i < last; ++i)
                parts[b].vertices += owners[i] == i;
    });
    size_t vertices = 0;
    for (WeldBlock &part : parts)
        vertices += std::exchange(part.vertices, uint32_t(vertices));
    if (vertices > faces)
        return false;
    its.vertices.reserve(vertices + 2);
    its.vertices.resize(vertices);
    its.indices.resize(faces);
    const auto ids = buffer<uint32_t>(total);
    each(blocks, 8, [&](size_t begin, size_t end) {
        for (size_t b = begin; b < end; ++b) {
            uint32_t id = parts[b].vertices;
            for (uint32_t u = 0; u < parts[b].count; ++u)
                if (const uint32_t i = parts[b].first + u; owners[i] == i)
                    ids[i] = id++;
            for (uint32_t at = 0; at < parts[b].count; ++at)
                if (const uint32_t i = parts[b].first + parts[b].order[at]; owners[i] == i)
                    std::memcpy(its.vertices[ids[i]].data(), &parts[b].keys[at * 4], sizeof(stl_vertex));
        }
    });
    each(blocks, 8, [&](size_t begin, size_t end) {
        for (size_t b = begin; b < end; ++b) {
            uint32_t map[WeldFaces * 3];
            for (uint32_t u = 0; u < parts[b].count; ++u)
                map[u] = ids[owners[parts[b].first + u]];
            am_weld_apply(parts[b].corners.get(), int64_t(std::min(WeldFaces, faces - b * WeldFaces) * 3), map, its.indices[b * WeldFaces].data());
        }
    });
    return true;
}

}

bool enabled() { return state().load(std::memory_order_relaxed); }
void set_enabled(bool on) { state() = on; }

StlLoad load_stl(const char *path, int header_length, const ImportstlProgressFn &progress, indexed_triangle_set &its, TriangleMeshStats &stats)
{
    if (!enabled())
        return StlLoad::Unsupported;
    const File  file(path);
    struct stat info;
    if (file.fd < 0 || ::fstat(file.fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < STL_MIN_FILE_SIZE)
        return StlLoad::Unsupported;
    const size_t  size = size_t(info.st_size), offset = size_t(std::max(header_length, LABEL_SIZE)) + NUM_FACET_SIZE;
    unsigned char test[128];
    uint32_t      header_faces;
    if (size < offset + sizeof(test) || (size - offset) % SIZEOF_STL_FACET != 0 || !file.read(test, sizeof(test), offset) ||
        !file.read(&header_faces, sizeof(header_faces), offset - NUM_FACET_SIZE))
        return StlLoad::Unsupported;
    const size_t faces = (size - offset) / SIZEOF_STL_FACET;
    if (faces > MaxFaces || (faces != header_faces && std::none_of(std::begin(test), std::end(test), [](unsigned char c) { return c > 127; })))
        return StlLoad::Unsupported;

    indexed_triangle_set mesh;
    if (!weld(file, offset, faces, mesh) || !match_rings(mesh.indices, mesh.vertices.size(), nullptr))
        return StlLoad::Unsupported;

    const auto   parents = join_corners(mesh.indices, mesh.vertices.size());
    const size_t parts   = count_roots(parents.get(), mesh.vertices.size());
    for (size_t i = 0, left = parts; left > 0 && i < faces; ++i)
        if (const uint32_t v = uint32_t(mesh.indices[i][0]); parents[v] == v) {
            parents[v] = uint32_t(-1);
            stl_facet facet;
            if (!file.read(&facet, SIZEOF_STL_FACET, offset + i * SIZEOF_STL_FACET) || normal_reversed(facet))
                return StlLoad::Unsupported;
            --left;
        }
    float mesh_volume, stl_volume;
    sum_volumes(mesh, mesh_volume, &stl_volume);
    if (!(stl_volume >= 0.f))
        return StlLoad::Unsupported;

    if (progress)
        for (uint32_t i = 0, unit = uint32_t(faces) / 5 + 1; i < faces; i += unit) {
            bool cancel = false;
            std::string model_id, country_code;
            progress(int(i), int(faces), cancel, model_id, country_code);
            if (cancel)
                return StlLoad::Cancelled;
        }
    its                    = std::move(mesh);
    stats.number_of_facets = uint32_t(faces);
    stats.volume           = mesh_volume;
    stats.number_of_parts  = int(parts);
    stats.open_edges       = 0;
    return StlLoad::Loaded;
}

bool bounds(const std::vector<stl_vertex> &vertices, stl_vertex &min, stl_vertex &max)
{
    const size_t groups = vertices.size() / 16;
    if (!enabled() || groups < 8 || !finite(vertices))
        return false;
    float lanes[96];
    am_bounds(vertices.data()->data(), int64_t(groups), lanes);
    stl_vertex lo = vertices.back(), hi = lo;
    for (size_t i = groups * 16; i < vertices.size(); ++i) {
        lo = lo.cwiseMin(vertices[i]);
        hi = hi.cwiseMax(vertices[i]);
    }
    for (int i = 0; i < 48; ++i) {
        lo[i % 3] = std::min(lo[i % 3], lanes[i]);
        hi[i % 3] = std::max(hi[i % 3], lanes[48 + i]);
    }
    for (int i = 0; i < 3; ++i)
        for (float *value : { &lo[i], &hi[i] })
            if (*value == 0.f)
                *value = std::find_if(vertices.rbegin(), vertices.rend(), [i](const stl_vertex &v) { return v[i] == 0.f; })->operator[](i);
    min = lo;
    max = hi;
    return true;
}

bool volume(const indexed_triangle_set &its, float &out)
{
    if (!enabled() || its.indices.size() < 64 || !tail_readable(its.vertices))
        return false;
    sum_volumes(its, out, nullptr);
    return true;
}

bool face_neighbors(const indexed_triangle_set &its, std::vector<Vec3i32> &out)
{
    if (!enabled() || its.vertices.empty() || its.indices.size() < 64 || its.indices.size() > MaxFaces)
        return false;
    return match_rings(its.indices, its.vertices.size(), &out);
}

bool closed_parts(const indexed_triangle_set &its, int &parts)
{
    size_t unused = 0;
    if (!enabled() || its.vertices.empty() || its.indices.size() < 64 || its.indices.size() > MaxFaces || !match_rings(its.indices, its.vertices.size(), nullptr, &unused))
        return false;
    parts = int(count_roots(join_corners(its.indices, its.vertices.size()).get(), its.vertices.size()) - unused);
    return true;
}

bool count_patches(const std::vector<Vec3i32> &neighbors, size_t &out)
{
    if (!enabled() || neighbors.size() < 64 || neighbors.size() > MaxFaces)
        return false;
    out = count_roots(join_faces(neighbors).get(), neighbors.size());
    return true;
}

bool edge_ids(const indexed_triangle_set &its, const Transform3d &trafo, double tolerance, std::vector<Vec3i32> &ids, std::vector<char> &coplanar)
{
    const size_t faces = its.indices.size(), vertices = its.vertices.size();
    if (!enabled() || vertices == 0 || faces < 16 || faces > MaxFaces || !tail_readable(its.vertices))
        return false;
    const Buckets buckets = bucket_corners(its.indices, vertices);
    struct Part { int64_t count = 0; std::vector<char> coplanar; };
    std::vector<Part> parts(buckets.count());
    ids.resize(faces);
    if (!each_ring(buckets, MaxSortedFan, [&](Ring &ring, size_t b) {
            ring.edge_ids  = ids.data()->data();
            ring.vertices  = its.vertices.data()->data();
            ring.tolerance = tolerance;
            std::copy_n(rows(trafo).data(), 12, ring.trafo);
            parts[b].coplanar.resize(2 * size_t(buckets.start[b + 1] - buckets.start[b]) + 1);
            ring.coplanar  = parts[b].coplanar.data();
            parts[b].count = am_ring_edges(&ring, int64_t(buckets.first(b)), int64_t(buckets.last(b)));
            return parts[b].count >= 0;
        }))
        return false;
    std::vector<int32_t> offsets(parts.size());
    int64_t              total = 0;
    for (size_t p = 0; p < parts.size(); ++p) {
        offsets[p] = int32_t(total);
        total += parts[p].count;
    }
    if (total == 0 || total > std::numeric_limits<int32_t>::max())
        return false;
    coplanar.resize(size_t(total));
    each(parts.size(), 16, [&](size_t begin, size_t end) {
        for (size_t p = begin; p < end; ++p)
            std::copy_n(parts[p].coplanar.data(), parts[p].count, coplanar.data() + offsets[p]);
    });
    if (parts.size() > 1) {
        const int32_t *idx = its.indices.data()->data();
        int32_t       *out = ids.data()->data();
        each(faces / 16, 1024, [&](size_t begin, size_t end) { am_edge_offsets(idx + begin * 48, out + begin * 48, end - begin, offsets.data(), buckets.shift); });
        for (size_t f = faces / 16 * 16; f < faces; ++f)
            for (int j = 0; j < 3; ++j)
                out[f * 3 + j] += offsets[std::min(idx[f * 3 + j], idx[f * 3 + (j + 1) % 3]) >> buckets.shift];
    }
    return true;
}

bool transform(const std::vector<stl_vertex> &in, const Transform3f &trafo, std::vector<stl_vertex> &out)
{
    const size_t count = in.size();
    if (!enabled() || count < 16)
        return false;
    const std::array<float, 12> m = rows(trafo);
    out.reserve(count + 2);
    out.resize(count);
    each(count / 16, 1024, [&](size_t begin, size_t end) { am_transform(in[begin * 16].data(), out[begin * 16].data(), end - begin, m.data()); });
    am_transform(in[count - 16].data(), out[count - 16].data(), 1, m.data());
    return true;
}

bool heights(const std::vector<stl_vertex> &vertices, const Transform3d &trafo, std::vector<double> &out)
{
    const size_t count = vertices.size();
    if (!enabled() || count < 16)
        return false;
    const std::array<double, 12> m = rows(trafo);
    out.resize(count);
    each(count / 16, 1024, [&](size_t begin, size_t end) { am_heights(vertices[begin * 16].data(), &out[begin * 16], end - begin, &m[8]); });
    am_heights(vertices[count - 16].data(), &out[count - 16], 1, &m[8]);
    return true;
}

bool transformed_bounds(const std::vector<stl_vertex> &vertices, const Transform3d &trafo, Vec3d &min, Vec3d &max)
{
    const size_t count = vertices.size();
    if (!enabled() || count < 16 || !finite(vertices))
        return false;
    const std::array<double, 12> m = rows(trafo);
    const std::array<double, 48> lanes = widest<double, 24>(count / 16 + 1, 1024, [&](size_t begin, size_t end, double *out) {
        if (end > count / 16) {
            am_transformed_bounds(vertices[count - 16].data(), 1, m.data(), out);
            if (--end > begin) {
                double more[48];
                am_transformed_bounds(vertices[begin * 16].data(), int64_t(end - begin), m.data(), more);
                for (int i = 0; i < 24; ++i) {
                    out[i]      = std::min(out[i], more[i]);
                    out[24 + i] = std::max(out[24 + i], more[24 + i]);
                }
            }
        } else
            am_transformed_bounds(vertices[begin * 16].data(), int64_t(end - begin), m.data(), out);
    });
    for (int i = 0; i < 3; ++i) {
        min[i] = *std::min_element(&lanes[i * 8], &lanes[i * 8] + 8);
        max[i] = *std::max_element(&lanes[24 + i * 8], &lanes[24 + i * 8] + 8);
        for (double *value : { &min[i], &max[i] })
            if (*value == 0.)
                for (const stl_vertex &v : vertices)
                    if (const double at = (trafo * v.cast<double>())[i]; at == 0.) {
                        *value = at;
                        break;
                    }
    }
    return true;
}

bool transformed_bounds(const indexed_triangle_set &its, const Transform3f &trafo, Vec3f &min, Vec3f &max)
{
    const size_t faces = its.indices.size();
    if (!enabled() || faces < 16 || faces > MaxFaces || !tail_readable(its.vertices) || !finite(its.vertices))
        return false;
    const std::array<float, 12> m = rows(trafo);
    const int32_t              *idx = its.indices.data()->data();
    const float                *xyz = its.vertices.data()->data();
    const std::array<float, 96> lanes = widest<float, 48>(faces / 16, 512, [&](size_t begin, size_t end, float *out) {
        am_face_bounds(idx + begin * 48, xyz, int64_t(end - begin), m.data(), out);
    });
    float last[96];
    am_face_bounds(idx + (faces - 16) * 3, xyz, 1, m.data(), last);
    for (int i = 0; i < 3; ++i) {
        min[i] = std::min(*std::min_element(&lanes[i * 16], &lanes[i * 16] + 16), *std::min_element(last + i * 16, last + i * 16 + 16));
        max[i] = std::max(*std::max_element(&lanes[48 + i * 16], &lanes[48 + i * 16] + 16), *std::max_element(last + 48 + i * 16, last + 48 + i * 16 + 16));
    }
    return min.x() != 0.f && min.y() != 0.f && max.x() != 0.f && max.y() != 0.f && max.z() != 0.f;
}

bool slice(const std::vector<stl_vertex> &vertices, const std::vector<Vec3i32> &indices, const std::vector<Vec3i32> &edge_ids, const std::vector<float> &heights, Lines &out)
{
    const int64_t vertex_count = int64_t(vertices.size()), faces = int64_t(indices.size()), layers = int64_t(heights.size());
    if (!enabled() || layers < 2 || layers >= 65535 || vertex_count == 0 || faces == 0 || faces > MaxFaces || !tail_readable(vertices) || !finite(vertices))
        return false;
    std::vector<float> zs(size_t(layers) + 48, std::numeric_limits<float>::infinity());
    std::copy(heights.begin(), heights.end(), zs.begin());
    const float mean = (zs[layers - 1] - zs[0]) / float(layers - 1);
    float       base = zs[0] - 0.5f * mean, scale = 1.f / mean;
    bool        identity = mean > 0.f;
    for (int64_t i = 0; identity && i < layers; ++i)
        identity = int64_t((zs[i] - base) * scale) == i;
    int32_t cell_count = int32_t(layers);
    if (!identity) {
        float gap = zs[1] - zs[0];
        for (int64_t i = 2; i < layers; ++i)
            gap = std::min(gap, zs[i] - zs[i - 1]);
        if (!(gap > 0.f))
            return false;
        base  = zs[0];
        scale = 1.5f / gap;
        const float cells = (zs[layers - 1] - base) * scale;
        if (!(cells < 4.0e6f))
            return false;
        cell_count = int32_t(cells) + 2;
    }
    std::vector<int32_t> cells(cell_count);
    int32_t              filled = 0;
    for (int32_t i = 0; i < layers; ++i) {
        const int32_t cell = int32_t((zs[i] - base) * scale);
        if (cell < filled)
            return false;
        while (filled <= cell)
            cells[filled++] = i;
    }
    while (filled < cell_count)
        cells[filled++] = int32_t(layers) - 1;

    Slice shared{};
    shared.vertices    = vertices.data()->data();
    shared.zs          = zs.data();
    shared.layer_count = layers;
    shared.z_base      = base;
    shared.z_scale     = scale;
    shared.last_cell   = float(cell_count - 1);
    shared.identity    = identity;
    shared.cells       = cells.data();

    const auto codes = buffer<int32_t>(vertex_count + 16);
    struct Range { float min, max; };
    const auto code_range = [&](const tbb::blocked_range<int64_t> &range, Range so_far) {
        Slice part = shared;
        part.vertices     = shared.vertices + range.begin() * 48;
        part.vertex_count = std::min(vertex_count, range.end() * 16) - range.begin() * 16;
        part.codes        = codes.get() + range.begin() * 16;
        am_layer_codes(&part);
        return Range{ std::min(so_far.min, part.z_min), std::max(so_far.max, part.z_max) };
    };
    const tbb::blocked_range<int64_t> groups(0, (vertex_count + 15) / 16, 1024);
    const Range none{ std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity() };
    const Range z = groups.size() <= 1024 ? code_range(groups, none) :
        tbb::parallel_reduce(groups, none, code_range, [](Range a, Range b) { return Range{ std::min(a.min, b.min), std::max(a.max, b.max) }; });
    const double span = double(z.max) - double(z.min);
    if (!(std::fabs(double(zs[0])) * 0x1p-25 > span * 0x1p-51) || zs[0] < 0.f)
        return false;

    const int64_t threads     = tbb::this_task_arena::max_concurrency();
    const int64_t chunk_faces = std::max<int64_t>(8192, (faces / (threads * 3) + 15) / 16 * 16), chunks = (faces + chunk_faces - 1) / chunk_faces;
    const auto    face_codes  = buffer<uint16_t>((faces + 15) / 16 * 48);
    const auto    face_masks  = buffer<uint16_t>((faces + 15) / 16 * 2);
    std::vector<std::vector<int32_t>> counts(chunks);
    std::vector<std::vector<char*>>   cursors(chunks);
    const auto chunk_view = [&](int64_t c) {
        Slice         part  = shared;
        const int64_t first = c * chunk_faces;
        part.indices    = indices[first].data();
        part.edge_ids   = edge_ids[first].data();
        part.face_count = std::min(faces, first + chunk_faces) - first;
        part.codes      = codes.get();
        part.face_codes = face_codes.get() + first / 16 * 48;
        part.face_masks = face_masks.get() + first / 16 * 2;
        return part;
    };
    each(chunks, 1, [&](size_t begin, size_t end) {
        for (size_t c = begin; c < end; ++c) {
            counts[c].assign(4 * (layers + 1), 0);
            Slice part = chunk_view(c);
            part.histogram = counts[c].data();
            am_slice_count(&part);
            int64_t live = 0;
            for (int64_t i = 0; i < layers; ++i) {
                const int32_t *lane = &counts[c][i * 4];
                live += int64_t(lane[0]) + lane[1] + lane[2] + lane[3];
                counts[c][i] = int32_t(live);
            }
        }
    });
    out.offsets.assign(size_t(layers) + 1, 0);
    for (std::vector<char*> &chunk : cursors)
        chunk.resize(size_t(layers) + 8);
    size_t total = 0;
    for (int64_t i = 0; i < layers; ++i) {
        out.offsets[i] = total;
        for (int64_t c = 0; c < chunks; ++c)
            total += size_t(counts[c][i]);
    }
    out.offsets[layers] = total;
    out.records = buffer<char>((total + 1) * RecordSize + 64);
    for (int64_t i = 0; i < layers; ++i) {
        char *at = out.records.get() + out.offsets[i] * RecordSize;
        for (int64_t c = 0; c < chunks; ++c) {
            cursors[c][i] = at;
            at += size_t(counts[c][i]) * RecordSize;
        }
    }
    each(chunks, 1, [&](size_t begin, size_t end) {
        for (size_t c = begin; c < end; ++c) {
            Slice part = chunk_view(c);
            part.cursors = cursors[c].data();
            am_slice_emit(&part);
        }
    });
    return true;
}

bool chain(const Lines &lines, size_t layer, const std::vector<char> &coplanar, Polygons &out)
{
    const size_t count = lines.offsets[layer + 1] - lines.offsets[layer];
    if (count == 0)
        return true;
    if (count > (size_t(1) << 28))
        return false;
    struct Scratch
    {
        std::vector<uint64_t> slots;
        std::vector<uint32_t> next;
        std::vector<Loop>     loops;
        std::vector<Point>    points;
    };
    static thread_local Scratch scratch;
    const size_t slots = std::max<size_t>(16, power_of_two(count * 2));
    if (scratch.next.size() < count) {
        const size_t room = power_of_two(count);
        scratch.next.resize(room);
        scratch.loops.resize(room);
        scratch.points.resize(room + 1);
    }
    if (scratch.slots.size() < slots)
        scratch.slots.resize(slots);
    Chain         work{ lines.records.get() + lines.offsets[layer] * RecordSize, count, scratch.slots.data(), slots - 1, scratch.next.data(), coplanar.data(),
                        scratch.points.data(), scratch.loops.data() };
    const int64_t found = am_chain(&work);
    if (found < 0)
        return false;
    std::sort(scratch.loops.begin(), scratch.loops.begin() + found, [](const Loop &a, const Loop &b) { return a.key < b.key; });
    out.reserve(size_t(found));
    for (int64_t i = 0; i < found; ++i) {
        const Point *first = scratch.points.data() + scratch.loops[i].start;
        out.emplace_back(Points(first, first + scratch.loops[i].count));
    }
    return true;
}

}
