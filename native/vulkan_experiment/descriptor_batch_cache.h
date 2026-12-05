#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>
namespace hulkpocket::vkexp {
// Exact-key, bounded, allocation-free table. Epoch changes only after the
// synchronous fence; collisions always compare the complete key.
template<size_t Limit> class DescriptorBatchCache {
    static_assert(Limit&&!(Limit&(Limit-1)));
public:
    using Key=std::array<uint64_t,8>;
private:
    struct Entry {Key key{};unsigned slot=0;uint32_t epoch=0;};
    std::array<Entry,Limit*2> entries_{};
    uint32_t epoch_=1;
    size_t size_=0;
    static size_t Hash(const Key& key){
        uint64_t h=14695981039346656037ull;
        for(auto value:key){h^=value;h*=1099511628211ull;h^=h>>32;}
        return size_t(h)&(Limit*2-1);
    }
public:
    std::pair<unsigned,bool> FindOrInsert(const Key& key,unsigned slot){
        size_t i=Hash(key);
        for(size_t n=0;n<entries_.size();++n,i=(i+1)&(entries_.size()-1)){
            auto& e=entries_[i];
            if(e.epoch!=epoch_){
                if(size_>=Limit||slot>=Limit)throw std::logic_error("Descriptor batch capacity");
                e={key,slot,epoch_};++size_;return {slot,true};
            }
            if(e.key==key)return {e.slot,false};
        }
        throw std::logic_error("Descriptor batch table exhausted");
    }
    void clear(){
        size_=0;
        if(++epoch_==0){entries_={};epoch_=1;}
    }
    size_t size()const{return size_;}
    bool empty()const{return !size_;}
};
}
