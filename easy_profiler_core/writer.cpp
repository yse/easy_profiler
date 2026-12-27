/************************************************************************
* file name         : writer.cpp
* ----------------- :
* creation time     : 2018/05/08
* authors           : Sergey Yagovtsev, Victor Zarubkin
* emails            : yse.sey@gmail.com, v.s.zarubkin@gmail.com
* ----------------- :
* description       : The file contains implementation of fillTreesFromFile function
*                   : which reads profiler file and fill profiler blocks tree.
* ----------------- :
* license           : Lightweight profiler library for c++
*                   : Copyright(C) 2016-2019  Sergey Yagovtsev, Victor Zarubkin
*                   :
*                   : Licensed under either of
*                   :     * MIT license (LICENSE.MIT or http://opensource.org/licenses/MIT)
*                   :     * Apache License, Version 2.0, (LICENSE.APACHE or http://www.apache.org/licenses/LICENSE-2.0)
*                   : at your option.
*                   :
*                   : The MIT License
*                   :
*                   : Permission is hereby granted, free of charge, to any person obtaining a copy
*                   : of this software and associated documentation files (the "Software"), to deal
*                   : in the Software without restriction, including without limitation the rights
*                   : to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
*                   : of the Software, and to permit persons to whom the Software is furnished
*                   : to do so, subject to the following conditions:
*                   :
*                   : The above copyright notice and this permission notice shall be included in all
*                   : copies or substantial portions of the Software.
*                   :
*                   : THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
*                   : INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR
*                   : PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE
*                   : LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
*                   : TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE
*                   : USE OR OTHER DEALINGS IN THE SOFTWARE.
*                   :
*                   : The Apache License, Version 2.0 (the "License")
*                   :
*                   : You may not use this file except in compliance with the License.
*                   : You may obtain a copy of the License at
*                   :
*                   : http://www.apache.org/licenses/LICENSE-2.0
*                   :
*                   : Unless required by applicable law or agreed to in writing, software
*                   : distributed under the License is distributed on an "AS IS" BASIS,
*                   : WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
*                   : See the License for the specific language governing permissions and
*                   : limitations under the License.
************************************************************************/

#include <fstream>
#include <iterator>
#include <algorithm>
#include <limits>

#include <easy/writer.h>
#include <easy/profiler.h>

#include "alignment_helpers.h"

//////////////////////////////////////////////////////////////////////////

extern const uint32_t EASY_PROFILER_SIGNATURE;
extern const uint32_t EASY_PROFILER_FORMAT_VERSION;

EASY_CONSTEXPR auto BaseCSwitchSize = sizeof(profiler::SerializedCSwitch) + 1;

//////////////////////////////////////////////////////////////////////////

struct BlocksRange
{
    profiler::block_index_t begin;
    profiler::block_index_t   end;

    BlocksRange(profiler::block_index_t size = 0)
        : begin(0), end(size)
    {
    }
};

struct ThreadSelection
{
    const profiler::thread_blocks_tree_t::value_type& thread;
    profiler::BlocksTree::children_t blocks;
    profiler::BlocksTree::children_t cswitches;
    profiler::block_index_t blocksCount = 0; // includes nested blocks

    explicit ThreadSelection(const profiler::thread_blocks_tree_t::value_type& entry)
        : thread(entry)
    {
    }
};

//////////////////////////////////////////////////////////////////////////

template <typename T>
static void write(std::ostream& _stream, const char* _data, T _size)
{
    _stream.write(_data, _size);
}

template <class T>
static void write(std::ostream& _stream, const T& _data)
{
    _stream.write((const char*)&_data, sizeof(T));
}

static bool update_progress_write(std::atomic<int>& progress, int new_value, std::ostream& _log)
{
    auto oldprogress = progress.exchange(new_value, std::memory_order_release);
    if (oldprogress < 0)
    {
        _log << "Writing was interrupted";
        return false;
    }

    return true;
}

//////////////////////////////////////////////////////////////////////////

static BlocksRange findRange(const profiler::bookmarks_t& bookmarks, profiler::timestamp_t beginTime, profiler::timestamp_t endTime)
{
    const auto size = static_cast<profiler::block_index_t>(bookmarks.size());
    BlocksRange range;

    if (size == 0)
        return range;

    if (beginTime <= bookmarks.front().pos && bookmarks.back().pos <= endTime)
        return BlocksRange(size); // All bookmarks inside range

    const auto first_it = std::lower_bound(bookmarks.begin(), bookmarks.end(), beginTime,
                                           [](const profiler::Bookmark& element, profiler::timestamp_t value)
    {
        return element.pos < value;
    });

    const auto last_it = std::upper_bound(first_it, bookmarks.end(), endTime,
                                          [](profiler::timestamp_t value, const profiler::Bookmark& element)
    {
        return value < element.pos;
    });

    range.begin = static_cast<profiler::block_index_t>(std::distance(bookmarks.begin(), first_it));
    range.end = static_cast<profiler::block_index_t>(std::distance(bookmarks.begin(), last_it));

    return range;
}

static bool measureBlock(const profiler::BlocksTree& block, const profiler::block_getter_fn& getter,
                         const profiler::descriptors_list_t& descriptors, profiler::block_id_t descriptors_count,
                         uint64_t& usedMemorySize, profiler::block_index_t& blocksCount)
{
    // Runtime names can refer to aliases after the static table stored in the file.
    const auto id = block.node->id();
    if (id >= descriptors.size() || descriptors[id] == nullptr || descriptors[id]->id() >= descriptors_count)
        return false;

    ++blocksCount;
    if (descriptors[id]->type() == profiler::BlockType::Value)
        usedMemorySize += sizeof(profiler::ArbitraryValue) + block.value->data_size();
    else
        usedMemorySize += sizeof(profiler::SerializedBlock) + strlen(block.node->name()) + 1;

    for (auto index : block.children)
    {
        if (!measureBlock(getter(index), getter, descriptors, descriptors_count, usedMemorySize, blocksCount))
            return false;
    }
    return true;
}

//////////////////////////////////////////////////////////////////////////

static void serializeBlocks(std::ostream& output, std::vector<char>& buffer,
                            const profiler::BlocksTree::children_t& children,
                            const profiler::block_getter_fn& getter, const profiler::descriptors_list_t& descriptors)
{
    for (auto index : children)
    {
        const auto& child = getter(index);
        serializeBlocks(output, buffer, child.children, getter, descriptors);

        // Serialize self
        const auto& desc = *descriptors[child.node->id()];
        uint16_t usedMemorySize = 0;

        if (desc.type() == profiler::BlockType::Value)
        {
            usedMemorySize = static_cast<uint16_t>(sizeof(profiler::ArbitraryValue)) + child.value->data_size();
            buffer.resize(usedMemorySize + sizeof(uint16_t));
            unaligned_store16(buffer.data(), usedMemorySize);
            memcpy(buffer.data() + sizeof(uint16_t), child.value, static_cast<size_t>(usedMemorySize));
        }
        else
        {
            usedMemorySize = static_cast<uint16_t>(sizeof(profiler::SerializedBlock)
                                                   + strlen(child.node->name()) + 1);

            buffer.resize(usedMemorySize + sizeof(uint16_t));
            unaligned_store16(buffer.data(), usedMemorySize);
            memcpy(buffer.data() + sizeof(uint16_t), child.node, static_cast<size_t>(usedMemorySize));

            if (child.node->id() != desc.id())
            {
                // This block id is dynamic. Restore it's value like it was before in the input .prof file
                auto block = reinterpret_cast<profiler::SerializedBlock*>(buffer.data() + sizeof(uint16_t));
                block->setId(desc.id());
            }
        }

        write(output, buffer.data(), buffer.size());
        if (!output)
            return;
    }
}

static void serializeContextSwitches(std::ostream& output, std::vector<char>& buffer,
                                     const profiler::BlocksTree::children_t& children,
                                     const profiler::block_getter_fn& getter)
{
    for (auto index : children)
    {
        const auto& child = getter(index);

        const auto usedMemorySize = static_cast<uint16_t>(BaseCSwitchSize + strlen(child.cs->name()));

        buffer.resize(usedMemorySize + sizeof(uint16_t));
        unaligned_store16(buffer.data(), usedMemorySize);
        memcpy(buffer.data() + sizeof(uint16_t), child.cs, static_cast<size_t>(usedMemorySize));

        write(output, buffer.data(), buffer.size());
        if (!output)
            return;
    }
}

static size_t descriptorRecordSize(const profiler::SerializedBlockDescriptor& descriptor)
{
    return sizeof(descriptor) + strlen(descriptor.name()) + strlen(descriptor.file()) + 2U;
}

static void serializeDescriptors(std::ostream& output, std::vector<char>& buffer,
                                 const profiler::descriptors_list_t& descriptors,
                                 profiler::block_id_t descriptors_count)
{
    for (profiler::block_id_t i = 0; i < descriptors_count; ++i)
    {
        const auto& desc = *descriptors[i];
        const auto usedMemorySize = static_cast<uint16_t>(descriptorRecordSize(desc));

        buffer.resize(usedMemorySize + sizeof(uint16_t));
        unaligned_store16(buffer.data(), usedMemorySize);
        memcpy(buffer.data() + sizeof(uint16_t), &desc, static_cast<size_t>(usedMemorySize));

        write(output, buffer.data(), buffer.size());
        if (!output)
            return;
    }
}

static bool calculateDescriptorsMemorySize(const profiler::descriptors_list_t& descriptors,
                                           profiler::block_id_t descriptors_count,
                                           uint64_t& memorySize)
{
    if (descriptors_count > descriptors.size())
        return false;

    memorySize = 0;
    for (profiler::block_id_t i = 0; i < descriptors_count; ++i)
    {
        const auto descriptor = descriptors[i];
        if (descriptor == nullptr || descriptor->id() != i)
            return false;

        const size_t recordSize = descriptorRecordSize(*descriptor);
        if (recordSize > std::numeric_limits<uint16_t>::max())
            return false;

        memorySize += recordSize;
    }

    return memorySize != 0;
}

static void serializeBookmarks(std::ostream& output, const profiler::bookmarks_t& bookmarks, const BlocksRange& range)
{
    for (auto i = range.begin; i < range.end; ++i)
    {
        const auto& bookmark = bookmarks[i];

        const auto usedMemorySize = static_cast<uint16_t>(profiler::Bookmark::BaseSize + bookmark.text.size());
        write(output, usedMemorySize);
        write(output, bookmark.pos);
        write(output, bookmark.color);
        write(output, bookmark.text.c_str(), bookmark.text.size() + 1);
    }
}

//////////////////////////////////////////////////////////////////////////

static profiler::block_index_t writeTrees(std::atomic<int>& progress, std::ostream& str,
                                          const profiler::SerializedData& serialized_descriptors,
                                          const profiler::descriptors_list_t& descriptors,
                                          profiler::block_id_t descriptors_count,
                                          const profiler::thread_blocks_tree_t& trees,
                                          const profiler::bookmarks_t& bookmarks,
                                          const profiler::block_getter_fn& block_getter,
                                          profiler::timestamp_t begin_time,
                                          profiler::timestamp_t end_time,
                                          profiler::processid_t pid,
                                          std::ostream& log)
{
    if (!str)
    {
        log << "Output stream is not writable";
        return 0;
    }

    if (trees.empty() || serialized_descriptors.empty() || descriptors_count == 0 || begin_time > end_time)
    {
        log << "Nothing to save";
        return 0;
    }

    // Header memory sizes describe payload bytes, excluding uint16_t record prefixes.
    uint64_t usedMemorySizeDescriptors = 0;
    if (!calculateDescriptorsMemorySize(descriptors, descriptors_count, usedMemorySizeDescriptors))
    {
        log << "Invalid descriptor table";
        return 0;
    }

    uint64_t usedMemorySize = 0;
    profiler::block_index_t totalBlocks = 0;
    std::vector<ThreadSelection> selections;
    selections.reserve(trees.size());

    // Context switches can arrive out of order. Keep the selected indices in
    // input order and use them for both the header and the serialized records.
    profiler::timestamp_t beginTime = begin_time, endTime = end_time;
    const auto select = [&](const profiler::Event& event)
    {
        if (event.begin() > end_time || event.end() < begin_time)
            return false;
        // An interval ending at the left edge is outside. A point there is inside.
        if (event.end() == begin_time && event.begin() < begin_time)
            return false;

        beginTime = std::min(beginTime, event.begin());
        endTime = std::max(endTime, event.end());
        return true;
    };

    size_t i = 0;
    for (const auto& kv : trees)
    {
        selections.emplace_back(kv);
        auto& selection = selections.back();
        for (auto index : kv.second.children)
        {
            const auto& block = block_getter(index);
            if (select(*block.node))
            {
                selection.blocks.push_back(index);
                if (!measureBlock(block, block_getter, descriptors, descriptors_count,
                                  usedMemorySize, selection.blocksCount))
                {
                    log << "Invalid descriptor table";
                    return 0;
                }
            }
        }

        for (auto index : kv.second.sync)
        {
            const auto& cs = *block_getter(index).cs;
            if (select(cs))
            {
                selection.cswitches.push_back(index);
                usedMemorySize += BaseCSwitchSize + strlen(cs.name());
            }
        }
        totalBlocks += selection.blocksCount + static_cast<profiler::block_index_t>(selection.cswitches.size());

        ++i;
        if (!update_progress_write(progress, static_cast<int>(15U * i / trees.size()), log))
            return 0;
    }

    BlocksRange bookmarksRange;
    uint16_t bookmarksCount = 0;
    if (!bookmarks.empty())
    {
        bookmarksRange = findRange(bookmarks, begin_time, end_time);
        bookmarksCount = static_cast<uint16_t>(bookmarksRange.end - bookmarksRange.begin);
        if (bookmarksCount != 0)
        {
            beginTime = std::min(beginTime, bookmarks[bookmarksRange.begin].pos);
            endTime = std::max(endTime, bookmarks[bookmarksRange.end - 1].pos);
        }
    }

    if (totalBlocks == 0)
    {
        log << "Nothing to save";
        return 0;
    }

    // Write data to stream
    write(str, EASY_PROFILER_SIGNATURE);
    write(str, EASY_PROFILER_FORMAT_VERSION);
    write(str, pid);

    // write 0 because we do not need to convert time from ticks to nanoseconds (it's already converted)
    write<int64_t>(str, 0LL); // CPU frequency

    write(str, beginTime);
    write(str, endTime);

    write(str, usedMemorySize);
    write(str, usedMemorySizeDescriptors);
    write(str, totalBlocks);
    write(str, descriptors_count);
    write(str, static_cast<uint32_t>(trees.size()));
    write(str, bookmarksCount);
    write(str, static_cast<uint16_t>(0)); // padding

    std::vector<char> buffer;

    // Serialize all descriptors
    serializeDescriptors(str, buffer, descriptors, descriptors_count);

    // Serialize all blocks
    i = 0;
    for (const auto& selection : selections)
    {
        const auto& tree = selection.thread.second;
        const auto nameSize = static_cast<uint16_t>(tree.thread_name.size() + 1);
        write(str, selection.thread.first);
        write(str, nameSize);
        write(str, tree.name(), nameSize);

        write(str, static_cast<profiler::block_index_t>(selection.cswitches.size()));
        serializeContextSwitches(str, buffer, selection.cswitches, block_getter);

        write(str, selection.blocksCount);
        serializeBlocks(str, buffer, selection.blocks, block_getter, descriptors);

        if (!str)
            break;

        ++i;
        if (!update_progress_write(progress,
                                   40 + static_cast<int>(57U * i / trees.size()), log))
            return 0;
    }

    write(str, EASY_PROFILER_SIGNATURE);

    // Serialize bookmarks
    if (bookmarksCount != 0)
    {
        serializeBookmarks(str, bookmarks, bookmarksRange);
        write(str, EASY_PROFILER_SIGNATURE);
    }

    if (!str.flush())
    {
        log << "Failed to write profile";
        return 0;
    }

    return totalBlocks;
}

//////////////////////////////////////////////////////////////////////////

extern "C" PROFILER_API profiler::block_index_t writeTreesToFile(std::atomic<int>& progress, const char* filename,
                                                                 const profiler::SerializedData& serialized_descriptors,
                                                                 const profiler::descriptors_list_t& descriptors,
                                                                 profiler::block_id_t descriptors_count,
                                                                 const profiler::thread_blocks_tree_t& trees,
                                                                 const profiler::bookmarks_t& bookmarks,
                                                                 profiler::block_getter_fn block_getter,
                                                                 profiler::timestamp_t begin_time,
                                                                 profiler::timestamp_t end_time,
                                                                 profiler::processid_t pid,
                                                                 std::ostream& log)
{
    if (!update_progress_write(progress, 0, log))
        return 0;

    std::ofstream outFile(filename, std::fstream::binary);
    if (!outFile.is_open())
    {
        log << "Can not open file " << filename;
        return 0;
    }

    const auto result = writeTrees(progress, outFile, serialized_descriptors, descriptors, descriptors_count,
                                   trees, bookmarks, block_getter, begin_time, end_time, pid, log);
    outFile.close();
    if (result == 0)
        return 0;
    if (!outFile)
    {
        log << "Failed to close file " << filename;
        return 0;
    }

    return update_progress_write(progress, 100, log) ? result : 0;
}

//////////////////////////////////////////////////////////////////////////

extern "C" PROFILER_API profiler::block_index_t writeTreesToStream(std::atomic<int>& progress, std::ostream& str,
                                                                   const profiler::SerializedData& serialized_descriptors,
                                                                   const profiler::descriptors_list_t& descriptors,
                                                                   profiler::block_id_t descriptors_count,
                                                                   const profiler::thread_blocks_tree_t& trees,
                                                                   const profiler::bookmarks_t& bookmarks,
                                                                   profiler::block_getter_fn block_getter,
                                                                   profiler::timestamp_t begin_time,
                                                                   profiler::timestamp_t end_time,
                                                                   profiler::processid_t pid,
                                                                   std::ostream& log)
{
    if (!update_progress_write(progress, 0, log))
        return 0;

    try
    {
        const auto result = writeTrees(progress, str, serialized_descriptors, descriptors, descriptors_count,
                                       trees, bookmarks, block_getter, begin_time, end_time, pid, log);
        if (result == 0)
            return 0;

        return update_progress_write(progress, 100, log) ? result : 0;
    }
    catch (const std::ios_base::failure& error)
    {
        log << "Failed to write profile: " << error.what();
        return 0;
    }
}

//////////////////////////////////////////////////////////////////////////
