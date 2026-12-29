#include "net/minecraft/src/RenderList.h"

#include "net/minecraft/src/WorldRenderer.h"
#include "platform/RenderAPI.h"

#include <algorithm>
#include <utility>

// Defined in RenderAPI_GL.cpp (PSP backend): returns the first texture bound
// inside an emulated display list, or 0 if none. Used to batch terrain draws
// by texture so glBindTexture runs once per texture instead of once per section.
int renderGetDisplayListTexture(int list);

RenderList::RenderList()
{
    originX = 0;
    originY = 0;
    originZ = 0;
    viewerX = 0.0;
    viewerY = 0.0;
    viewerZ = 0.0;
    displayListIds.reserve(4096);
    initialized = false;
}

void RenderList::setup(int i, int j, int k, double d, double d1, double d2)
{
    initialized = true;
    displayListIds.clear();
    originX = i;
    originY = j;
    originZ = k;
    viewerX = d;
    viewerY = d1;
    viewerZ = d2;
}

bool RenderList::matchesPos(int i, int j, int k)
{
    return initialized && i == originX && j == originY && k == originZ;
}

void RenderList::addTerrainRenderer(WorldRenderer *renderer, int_t pass)
{
    if (renderer == nullptr)
        return;

    const int_t list = renderer->getGLCallListForPass(pass);
    if (list < 0)
        return;

    displayListIds.push_back(list);
    if (displayListIds.size() >= displayListIds.capacity())
        render();
}

void RenderList::render()
{
    if (!initialized)
        return;
    if (displayListIds.empty())
        return;

#if PLATFORM_PSP
    // Batch by texture without per-frame heap allocation: group consecutive
    // distinct textures using a reusable scratch buffer while preserving
    // front-to-back order within each texture.
    const std::size_t n = displayListIds.size();
    if (n > 1)
    {
        static std::vector<std::pair<int, int>> s_texListScratch;
        s_texListScratch.resize(n);
        int firstTex = renderGetDisplayListTexture(displayListIds[0]);
        bool allSameTex = true;
        for (std::size_t idx = 0; idx < n; ++idx)
        {
            const int id = displayListIds[idx];
            const int tex = renderGetDisplayListTexture(id);
            if (tex != firstTex)
                allSameTex = false;
            s_texListScratch[idx] = {tex, id};
        }
        if (!allSameTex)
        {
            // Insertion sort is stable, in-place (0 heap allocs), and fast for
            // nearly-sorted / small section counts (typical <= 48).
            for (std::size_t idx = 1; idx < n; ++idx)
            {
                const auto key = s_texListScratch[idx];
                std::size_t j = idx;
                while (j > 0 && s_texListScratch[j - 1].first > key.first)
                {
                    s_texListScratch[j] = s_texListScratch[j - 1];
                    --j;
                }
                s_texListScratch[j] = key;
            }
            for (std::size_t idx = 0; idx < n; ++idx)
                displayListIds[idx] = s_texListScratch[idx].second;
        }
    }
#endif

    const float translateX = static_cast<float>(static_cast<double>(originX) - viewerX);
    const float translateY = static_cast<float>(static_cast<double>(originY) - viewerY);
    const float translateZ = static_cast<float>(static_cast<double>(originZ) - viewerZ);
    renderPushMatrix();
    renderTranslate(translateX, translateY, translateZ);
    renderCallDisplayLists(static_cast<int>(displayListIds.size()), displayListIds.data());
    renderPopMatrix();
}

void RenderList::reset()
{
    initialized = false;
    displayListIds.clear();
}
