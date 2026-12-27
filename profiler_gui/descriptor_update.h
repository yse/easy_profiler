// Copyright (C) easy_profiler contributors. Licensed under MIT or Apache-2.0.

#pragma once

#include <easy/reader.h>
#include <cassert>

namespace profiler_gui {

// Only regular blocks have descriptor IDs. In a context switch the same
// bytes hold a thread ID, so walk the tree rather than the flat block array.
inline void shiftRuntimeIds(const profiler::BlocksTree::children_t& children,
                            const profiler::block_getter_fn& getBlock,
                            profiler::block_id_t first, profiler::block_id_t shift)
{
    for (auto index : children)
    {
        const auto& block = getBlock(index);
        if (block.node->id() >= first)
            block.node->setId(block.node->id() + shift);
        shiftRuntimeIds(block.children, getBlock, first, shift);
    }
}

// The reader appends one alias per runtime name after the static descriptors.
// Rebind those aliases to the new storage, keeping them out of the file count.
inline void updateDescriptors(profiler::descriptors_list_t& current, uint32_t& staticCount,
                              profiler::descriptors_list_t& incoming,
                              const profiler::thread_blocks_tree_t& threads,
                              const profiler::block_getter_fn& getBlock)
{
    const auto newCount = static_cast<uint32_t>(incoming.size());
    if (staticCount < current.size())
    {
        // The caller clears the profile before accepting a shorter table.
        assert(newCount >= staticCount);
        incoming.reserve(incoming.size() + (current.size() - staticCount));
        for (size_t i = staticCount; i < current.size(); ++i)
            incoming.push_back(incoming[current[i]->id()]);

        if (newCount > staticCount)
        {
            for (const auto& thread : threads)
                shiftRuntimeIds(thread.second.children, getBlock, staticCount, newCount - staticCount);
        }
    }

    current.swap(incoming);
    staticCount = newCount;
}

} // namespace profiler_gui
