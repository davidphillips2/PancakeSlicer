#ifndef slic3r_MoveArchive_hpp_
#define slic3r_MoveArchive_hpp_

#include "GCodeProcessor.hpp"
#include "libslic3r/PackedBytes.hpp"

#include <tbb/task_group.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace Slic3r {

class LineMap
{
public:
    void         push_back(unsigned int line, size_t count = 1);
    void         back(unsigned int line);
    void         shift_tail(size_t count);
    size_t       size() const { return m_size; }
    unsigned int remap(unsigned int line, size_t &hint) const;
    unsigned int remap(unsigned int line) const
    {
        size_t hint = 0;
        return remap(line, hint);
    }

private:
    struct Run
    {
        size_t       first;
        unsigned int line;
    };
    size_t find(size_t index, size_t hint) const;

    std::vector<Run> m_runs;
    size_t           m_size{ 0 };
};

class MoveArchive
{
public:
    using Move                         = GCodeProcessorResult::MoveVertex;
    static constexpr size_t block_size = GCodeProcessorResult::Moves::chunk_size;

    MoveArchive(std::vector<Vec3d> offsets, bool joints, std::string spill_path = {});
    ~MoveArchive();
    MoveArchive(const MoveArchive &) = delete;
    MoveArchive &operator=(const MoveArchive &) = delete;

    size_t blocks() const { return m_blocks.size(); }
    bool   has_joints() const { return m_joints; }
    struct Block;
    void   append(std::unique_ptr<Move[]> moves, std::unique_ptr<JointPose[]> joints, bool finished);
    Block &open(std::unique_ptr<Move[]> moves, std::unique_ptr<JointPose[]> joints);
    void   close(Block &block, bool finished);
    std::unique_ptr<Move[]>      take_moves() { return this->take_free(m_free_moves); }
    std::unique_ptr<JointPose[]> take_joints() { return m_joints ? this->take_free(m_free_joints) : nullptr; }
    void   finish() { m_tasks.wait(); }
    template<class Moves, class Joints> void reclaim(Moves &moves, Joints &joints)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (; !m_free_moves.empty(); m_free_moves.pop_back())
            moves.add_spare_chunk(std::move(m_free_moves.back()));
        for (; !m_free_joints.empty(); m_free_joints.pop_back())
            joints.add_spare_chunk(std::move(m_free_joints.back()));
    }
    void   renumber(LineMap lines) { m_lines = std::move(lines); }
    void   read(size_t block, Move *moves, JointPose *joints) const;

    struct Extent
    {
        unsigned int  state;
        unsigned char extruder;
        Vec2f         low;
        Vec2f         high;
    };

    struct Block
    {
        std::unique_ptr<Move[]>                     open_moves;
        std::unique_ptr<JointPose[]>                open_joints;
        PackedBytes                                 bytes;
        size_t                                      size{ 0 };
        size_t                                      offset{ 0 };
        std::vector<uint16_t>                       single_precision;
        std::vector<std::pair<uint32_t, JointPose>> joints;
        std::vector<Extent>                         extents;
    };

    const std::vector<Extent> &extents(size_t block) const { return m_blocks[block].extents; }

private:
    template<class Item> std::unique_ptr<Item[]> take_free(std::vector<std::unique_ptr<Item[]>> &chunks)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!chunks.empty()) {
                std::unique_ptr<Item[]> chunk = std::move(chunks.back());
                chunks.pop_back();
                return chunk;
            }
        }
        return std::unique_ptr<Item[]>(new Item[block_size]());
    }
    void      pack(Block &block);
    void      seek(size_t offset) const;
    JointPose expected_joint(const Move &move, int single_precision_axes = 0) const;

    static constexpr int MaxPending = 8;

    std::vector<Vec3d>   m_offsets;
    bool                 m_joints;
    std::deque<Block>    m_blocks;
    LineMap              m_lines;
    std::string          m_spill_path;
    std::FILE           *m_spill{ nullptr };
    bool                 m_spill_unlinked{ false };
    size_t               m_spilled{ 0 };
    std::atomic<int>     m_pending{ 0 };
    mutable std::mutex   m_mutex;
    std::vector<std::vector<uint8_t>>         m_scratch;
    std::vector<std::unique_ptr<Move[]>>      m_free_moves;
    std::vector<std::unique_ptr<JointPose[]>> m_free_joints;
    tbb::task_group      m_tasks;
};

void finish_move(GCodeProcessorResult::MoveVertex &move);

class MoveReader
{
public:
    using Move                         = GCodeProcessorResult::MoveVertex;
    static constexpr size_t block_size = MoveArchive::block_size;

    explicit MoveReader(const GCodeProcessorResult &result);

    size_t      size() const { return m_result.moves.size(); }
    bool        has_joints() const { return m_has_joints; }
    const Move &operator[](size_t i)
    {
        const size_t block = i / block_size;
        if (m_slots[m_recent].block != block)
            this->load(block);
        return m_slots[m_recent].moves[i % block_size];
    }
    const JointPose &joint(size_t i)
    {
        (*this)[i];
        return m_slots[m_recent].joints[i % block_size];
    }

private:
    struct Slot
    {
        size_t                       block{ size_t(-1) };
        const Move                  *moves{ nullptr };
        const JointPose             *joints{ nullptr };
        std::unique_ptr<Move[]>      own_moves;
        std::unique_ptr<JointPose[]> own_joints;
    };
    void load(size_t block);

    const GCodeProcessorResult &m_result;
    bool                        m_has_joints;
    std::array<Slot, 2>         m_slots;
    size_t                      m_recent{ 0 };
};

}

#endif
