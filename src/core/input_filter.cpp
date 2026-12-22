#include "input_filter.h"

bool KeyEdgeFilter::press(uint32_t vk)
{
    if (vk >= 256)
        return false;
    if (down_[vk])
        return false;
    down_[vk] = true;
    return true;
}

void KeyEdgeFilter::release(uint32_t vk)
{
    if (vk < 256)
        down_[vk] = false;
}

void KeyEdgeFilter::reset()
{
    for (bool& value : down_)
        value = false;
}
