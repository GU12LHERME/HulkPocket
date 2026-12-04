#pragma once

#include <vulkan/vulkan.h>
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <vector>

namespace gpu {

// Only optimal-tiled images share these blocks; buffers/linear images stay separate.
class ImageMemory {
public:
    struct Allocation {
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize offset = 0, size = 0;
    };

    bool Allocate(VkDevice dev, const VkMemoryRequirements& req, uint32_t type,
                  bool dedicated, VkImage image, Allocation& out) {
        constexpr VkDeviceSize kBlockSize = 32ull << 20;
        if (!dedicated && req.size <= kBlockSize / 2) {
            // HulkPocket: best fitting aligned free span, not first fit.
            // Prefer an exact fit to preserve larger contiguous ranges.
            Block* best=nullptr;size_t best_range=0;VkDeviceSize best_waste=~VkDeviceSize(0);
            for(auto& b:blocks_){
                if(b.dedicated||b.type!=type)continue;
                for(size_t i=0;i<b.free.size();++i){
                    const auto r=b.free[i];
                    const auto padding=(req.alignment-r.offset%req.alignment)%req.alignment;
                    if(padding>r.size||req.size>r.size-padding)continue;
                    auto waste=r.size-req.size;
                    if(waste<best_waste){best=&b;best_range=i;best_waste=waste;}
                }
                if(!best_waste)break;
            }
            if(best&&Take(*best,req,out,best_range)){
                live_bytes_+=out.size;++allocations_;++reuses_;return true;
            }
        }
        VkMemoryDedicatedAllocateInfo di{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        di.image = image;
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.pNext = dedicated ? &di : nullptr;
        ai.memoryTypeIndex = type;
        ai.allocationSize = dedicated || req.size > kBlockSize / 2 ? req.size : kBlockSize;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkResult r = vkAllocateMemory(dev, &ai, nullptr, &memory);
        // A small image may still fit when a whole block no longer fits in the heap.
        if (r == VK_ERROR_OUT_OF_DEVICE_MEMORY && ai.allocationSize != req.size) {
            ai.allocationSize = req.size;
            r = vkAllocateMemory(dev, &ai, nullptr, &memory);
        }
        if (r != VK_SUCCESS) return false;
        blocks_.push_back({memory, type, dedicated, 0, {{0, ai.allocationSize}}, ai.allocationSize});
        reserved_bytes_ += ai.allocationSize;++new_blocks_;
        bool ok = Take(blocks_.back(), req, out,0);
        if(ok){live_bytes_+=out.size;++allocations_;}
        assert(ok);
        return ok;
    }

    // Called only after the image is destroyed and its GPU work has completed.
    void Free(VkDevice dev, Allocation& a) {
        if (!a.memory) return;
        auto it = std::find_if(blocks_.begin(), blocks_.end(), [&](const Block& b) { return b.memory == a.memory; });
        assert(it != blocks_.end());
        assert(live_bytes_>=a.size);live_bytes_-=a.size;++frees_;freed_bytes_+=a.size;
        if (--it->live == 0) {
            reserved_bytes_ -= it->size;released_bytes_+=it->size;++released_blocks_;
            vkFreeMemory(dev, it->memory, nullptr);
            blocks_.erase(it);
        } else {
            auto& ranges = it->free;
            ranges.push_back({a.offset, a.size});
            std::sort(ranges.begin(), ranges.end(), [](Range x, Range y) { return x.offset < y.offset; });
            for (size_t i = 1; i < ranges.size();) {
                if (ranges[i - 1].offset + ranges[i - 1].size == ranges[i].offset) {
                    ranges[i - 1].size += ranges[i].size;
                    ranges.erase(ranges.begin() + i);
                } else ++i;
            }
        }
        a = {};
    }

    VkDeviceSize ReservedBytes() const { return reserved_bytes_; }
    std::size_t BlockCount() const { return blocks_.size(); }
    struct Stats{
        VkDeviceSize live=0,free=0,largest=0,freed=0,released=0;
        uint64_t ranges=0,allocations=0,frees=0,reuses=0,new_blocks=0,released_blocks=0;
    };
    Stats Telemetry()const{
        Stats s{};s.live=live_bytes_;s.freed=freed_bytes_;s.released=released_bytes_;
        s.allocations=allocations_;s.frees=frees_;s.reuses=reuses_;s.new_blocks=new_blocks_;s.released_blocks=released_blocks_;
        for(const auto& b:blocks_)for(auto r:b.free){s.free+=r.size;s.largest=std::max(s.largest,r.size);++s.ranges;}
        return s;
    }

private:
    struct Range { VkDeviceSize offset, size; };
    struct Block {
        VkDeviceMemory memory;
        uint32_t type;
        bool dedicated;
        uint32_t live;
        std::vector<Range> free;
        VkDeviceSize size;
    };
    static bool Take(Block& b, const VkMemoryRequirements& req, Allocation& out,size_t i) {
        if(i<b.free.size()){
            Range r = b.free[i];
            VkDeviceSize padding = (req.alignment - r.offset % req.alignment) % req.alignment;
            if (padding > r.size || req.size > r.size - padding) return false;
            VkDeviceSize offset = r.offset + padding, end = offset + req.size;
            b.free.erase(b.free.begin() + i);
            if (padding) b.free.push_back({r.offset, padding});
            if (end < r.offset + r.size) b.free.push_back({end, r.offset + r.size - end});
            out = {b.memory, offset, req.size};
            ++b.live;
            return true;
        }
        return false;
    }
    std::vector<Block> blocks_;
    VkDeviceSize reserved_bytes_ = 0,live_bytes_=0,freed_bytes_=0,released_bytes_=0;
    uint64_t allocations_=0,frees_=0,reuses_=0,new_blocks_=0,released_blocks_=0;
};

}  // namespace gpu
