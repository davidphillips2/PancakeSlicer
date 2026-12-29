//Copyright (c) 2020 Ultimaker B.V.
//CuraEngine is released under the terms of the AGPLv3 or higher.

#ifndef UTILS_HALF_EDGE_GRAPH_H
#define UTILS_HALF_EDGE_GRAPH_H


#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

#include "HalfEdge.hpp"
#include "HalfEdgeNode.hpp"

namespace Slic3r::Arachne
{
class GraphMemory
{
public:
    GraphMemory() = default;
    GraphMemory(const GraphMemory&) = delete;
    GraphMemory& operator=(const GraphMemory&) = delete;

    void* take(size_t size, size_t align)
    {
        size_t start = (used + align - 1) / align * align;
        if (start + size > capacity)
        {
            capacity = std::max(size, std::clamp<size_t>(capacity * 2, 4096, 262144));
            blocks.emplace_back(new std::byte[capacity]);
            start = 0;
        }
        used = start + size;
        return blocks.back().get() + start;
    }

private:
    std::vector<std::unique_ptr<std::byte[]>> blocks;
    size_t used = 0;
    size_t capacity = 0;
};

template<class T>
struct GraphAllocator
{
    using value_type = T;

    GraphMemory* memory;

    GraphAllocator(GraphMemory& memory) : memory(&memory) {}
    template<class U> GraphAllocator(const GraphAllocator<U>& other) : memory(other.memory) {}

    T* allocate(size_t count) { return static_cast<T*>(memory->take(count * sizeof(T), alignof(T))); }
    void deallocate(T*, size_t) noexcept {}

    template<class U> bool operator==(const GraphAllocator<U>& other) const { return memory == other.memory; }
    template<class U> bool operator!=(const GraphAllocator<U>& other) const { return memory != other.memory; }
};

template<class T>
class GraphList
{
    static_assert(std::is_trivially_destructible_v<T>);

    struct Block
    {
        std::unique_ptr<std::byte[]> bytes;
        T*                           first;
        size_t                       count;
        size_t                       capacity;
    };

public:
    class iterator
    {
    public:
        explicit iterator(const GraphList& list) : list(&list), block(list.before.size())
        {
            enter_next_block();
            skip_removed();
        }

        T& operator*() const { return *at; }
        bool operator!=(std::nullptr_t) const { return at != nullptr; }

        iterator& operator++()
        {
            step();
            skip_removed();
            return *this;
        }

    private:
        void step()
        {
            if (at != last)
                at += direction;
            else
                enter_next_block();
        }

        void skip_removed()
        {
            while (at != nullptr && at->removed())
                step();
        }

        void enter_next_block()
        {
            if (direction < 0)
            {
                while (block > 0)
                {
                    const Block& here = list->before[--block];
                    if (here.count > 0)
                    {
                        at = here.first + here.count - 1;
                        last = here.first;
                        return;
                    }
                }
                direction = 1;
                at = nullptr;
            }
            for (; block < list->after.size(); ++block)
            {
                const Block& here = list->after[block];
                if (at == nullptr)
                    at = here.first;
                else if (at != here.first + here.count - 1)
                    ++at;
                else
                {
                    at = nullptr;
                    continue;
                }
                last = here.first + here.count - 1;
                return;
            }
        }

        const GraphList* list;
        size_t block;
        T* at = nullptr;
        T* last = nullptr;
        std::ptrdiff_t direction = -1;
    };

    void reserve_front(size_t count) { add_block(before, count); }

    template<class... Args> T& emplace_front(Args&&... args)
    {
        T& added = emplace(before, std::forward<Args>(args)...);
        added.data.rank = middle_rank - ++front_count;
        return added;
    }

    template<class... Args> T& emplace_back(Args&&... args)
    {
        T& added = emplace(after, std::forward<Args>(args)...);
        added.data.rank = middle_rank + back_count++;
        return added;
    }

    size_t size() const { return front_count + back_count; }
    bool empty() const { return size() == 0; }
    iterator begin() const { return iterator(*this); }
    std::nullptr_t end() const { return nullptr; }

private:
    static constexpr uint32_t middle_rank = uint32_t(1) << 31;
    static constexpr size_t line_size = 64;
    static constexpr size_t smallest_block = 32;
    static constexpr size_t largest_block = 2048;

    static void add_block(std::vector<Block>& blocks, size_t capacity)
    {
        if (!blocks.empty() && blocks.back().count == 0)
            return;
        std::unique_ptr<std::byte[]> bytes(new std::byte[capacity * sizeof(T) + line_size]);
        const auto address = reinterpret_cast<uintptr_t>(bytes.get());
        T* const first = reinterpret_cast<T*>(bytes.get() + (line_size - address % line_size) % line_size);
        blocks.push_back({ std::move(bytes), first, 0, capacity });
    }

    template<class... Args> static T& emplace(std::vector<Block>& blocks, Args&&... args)
    {
        if (blocks.empty() || blocks.back().count == blocks.back().capacity)
            add_block(blocks, blocks.empty() ? smallest_block : std::min(blocks.back().capacity * 2, largest_block));
        Block& block = blocks.back();
        return *new (block.first + block.count++) T(std::forward<Args>(args)...);
    }

    std::vector<Block> before;
    std::vector<Block> after;
    uint32_t front_count = 0;
    uint32_t back_count = 0;
};

template<class node_data_t, class edge_data_t, class derived_node_t, class derived_edge_t>
class HalfEdgeGraph
{
public:
    using edge_t = derived_edge_t;
    using node_t = derived_node_t;
    using Edges = GraphList<edge_t>;
    using Nodes = GraphList<node_t>;

    Edges edges;
    Nodes nodes;
};

}
#endif
