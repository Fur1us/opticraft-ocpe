#pragma once

#include "platform/world/PopulationRegionAccessor.h"
#include "net/minecraft/src/Chunk.h"
#include "net/minecraft/src/ExtendedBlockStorage.h"

// Adapted from Samuel-DS-DSi-Port: inline tryGetBlockId with unsigned range checks
// to eliminate cross-TU call overhead during chunk population.
inline bool PopulationRegionAccessor::tryGetBlockId(int_t x, int_t y, int_t z, int_t &blockId)
{
    const unsigned relativeX = static_cast<unsigned>(x) - static_cast<unsigned>(baseBlockX);
    const unsigned relativeZ = static_cast<unsigned>(z) - static_cast<unsigned>(baseBlockZ);
    if (!active ||
        static_cast<unsigned>(y - WorldHeight::MIN_Y) >= static_cast<unsigned>(WorldHeight::HEIGHT - WorldHeight::MIN_Y) ||
        relativeX >= static_cast<unsigned>(CHUNK_AXIS * 16) ||
        relativeZ >= static_cast<unsigned>(CHUNK_AXIS * 16))
        return false;

    const int_t chunkIndex = static_cast<int_t>((relativeZ >> 4) * CHUNK_AXIS + (relativeX >> 4));
    const int_t sectionIndex = y >> 4;
    ExtendedBlockStorage *section = sections[chunkIndex][sectionIndex];
    if (section == nullptr)
    {
        ExtendedBlockStorage *const *storage = chunks[chunkIndex]->getBlockStorageArray();
        section = storage[sectionIndex];
        sections[chunkIndex][sectionIndex] = section;
    }
    blockId = section != nullptr
        ? section->getExtBlockID(static_cast<int_t>(relativeX & 15u), y & 15, static_cast<int_t>(relativeZ & 15u))
        : 0;
    return true;
}
