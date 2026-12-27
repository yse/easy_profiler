// Copyright (C) easy_profiler contributors. Licensed under MIT or Apache-2.0.

#ifndef EASY_PROFILER_MEDIAN_H
#define EASY_PROFILER_MEDIAN_H

#include <easy/details/profiler_public_types.h>

#include <cstddef>
#include <map>

namespace profiler {
namespace detail {

using DurationsCountMap = std::map<timestamp_t, std::size_t>;

inline timestamp_t calculateMedian(const DurationsCountMap& durations)
{
    std::size_t count = 0;
    for (const auto& entry : durations)
        count += entry.second;
    if (count == 0)
        return 0;

    // Each duration occupies the zero-based ranks [begin, end).
    const auto lowerRank = (count - 1) / 2;
    const auto upperRank = count / 2;
    std::size_t begin = 0;
    timestamp_t lower = 0;
    for (const auto& entry : durations)
    {
        const auto end = begin + entry.second;
        if (begin <= lowerRank && lowerRank < end)
            lower = entry.first;
        if (upperRank < end)
            return lower + (entry.first - lower) / 2;
        begin = end;
    }
    return 0;
}

} // namespace detail
} // namespace profiler

#endif // EASY_PROFILER_MEDIAN_H
