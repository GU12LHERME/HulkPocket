#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>
namespace hulkpocket::vkexp {
// Persistent store for runtime-generated SPIR-V (glslang costs milliseconds
// per shader on the RP6 and dominated cold-start stutters). Entries are keyed
// by the exact generator inputs RuntimeShaders already uses for its memory
// cache, so a disk hit is the same shader a compile would produce. The file
// is bound to an identity string (APK revision + install time): any other
// build or install ignores it. Every field is bounds-checked; a malformed,
// truncated or foreign file is rejected whole and never partially used.
inline uint64_t DiskFnv(const uint8_t* p,size_t n,uint64_t h=14695981039346656037ull){
    for(size_t i=0;i<n;++i){h^=p[i];h*=1099511628211ull;}
    return h;
}
// Unique temporary file, fsync and atomic rename; never a partial final file.
inline bool WriteFileAtomic(const std::string& path,const std::vector<uint8_t>& bytes){
    auto temp=path+".tmp.XXXXXX";
    int fd=mkstemp(temp.data());if(fd<0)return false;
    bool ok=true;
    for(size_t done=0;ok&&done<bytes.size();){
        auto n=write(fd,bytes.data()+done,bytes.size()-done);
        if(n<=0)ok=false;else done+=size_t(n);
    }
    if(ok&&fsync(fd)!=0)ok=false;
    if(close(fd)!=0)ok=false;
    if(ok&&std::rename(temp.c_str(),path.c_str())==0)return true;
    unlink(temp.c_str());return false;
}
// One background file write at a time, joined before the next and on
// destruction, so the renderer thread never waits on storage.
class BackgroundWriter {
    std::thread worker_;
public:
    ~BackgroundWriter(){Join();}
    void Join(){if(worker_.joinable())worker_.join();}
    template<class F> void Run(F&& f){Join();worker_=std::thread(std::forward<F>(f));}
};
class ShaderDiskStore {
public:
    using Code=std::shared_ptr<const std::vector<uint32_t>>;
    static constexpr uint64_t Magic=0x3156505348534c48ull; // "HLSHSPV1"
    static constexpr size_t EntryLimit=2048,KeyLimit=4096,WordLimit=262144,FileLimit=32u*1024*1024;
    static constexpr size_t HeaderBytes=32;
private:
    std::map<std::string,Code> entries_;
    std::string path_,identity_;
    bool dirty_=false;
    size_t loaded_=0,hits_=0,added_=0,saves_=0;
    const char* state_="off";
    template<class T> static void Put(std::vector<uint8_t>& b,T v){auto p=reinterpret_cast<const uint8_t*>(&v);b.insert(b.end(),p,p+sizeof v);}
    template<class T> static bool Get(const std::vector<uint8_t>& b,size_t& at,T& v){
        if(at>b.size()||b.size()-at<sizeof v)return false;
        std::memcpy(&v,b.data()+at,sizeof v);at+=sizeof v;return true;
    }
public:
    static std::vector<uint8_t> Serialize(const std::string& identity,const std::map<std::string,Code>& entries){
        std::vector<uint8_t> payload;
        Put(payload,uint32_t(entries.size()));
        for(const auto& [key,code]:entries){
            Put(payload,uint32_t(key.size()));payload.insert(payload.end(),key.begin(),key.end());
            Put(payload,uint32_t(code->size()));
            auto p=reinterpret_cast<const uint8_t*>(code->data());payload.insert(payload.end(),p,p+code->size()*4);
        }
        std::vector<uint8_t> out;out.reserve(HeaderBytes+payload.size());
        Put(out,Magic);Put(out,DiskFnv(reinterpret_cast<const uint8_t*>(identity.data()),identity.size()));
        Put(out,uint64_t(payload.size()));Put(out,DiskFnv(payload.data(),payload.size()));
        out.insert(out.end(),payload.begin(),payload.end());
        return out;
    }
    // Returns false (and leaves out empty) for any malformed or foreign file.
    static bool Parse(const std::vector<uint8_t>& b,const std::string& identity,std::map<std::string,Code>& out){
        out.clear();
        size_t at=0;uint64_t magic=0,id=0,size=0,sum=0;
        if(b.size()>FileLimit||!Get(b,at,magic)||!Get(b,at,id)||!Get(b,at,size)||!Get(b,at,sum))return false;
        if(magic!=Magic||id!=DiskFnv(reinterpret_cast<const uint8_t*>(identity.data()),identity.size())||
           size!=b.size()-HeaderBytes||sum!=DiskFnv(b.data()+HeaderBytes,b.size()-HeaderBytes))return false;
        uint32_t count=0;
        if(!Get(b,at,count)||count>EntryLimit)return false;
        std::map<std::string,Code> parsed;
        for(uint32_t i=0;i<count;++i){
            uint32_t klen=0,words=0;
            if(!Get(b,at,klen)||!klen||klen>KeyLimit||b.size()-at<klen)return false;
            std::string key(reinterpret_cast<const char*>(b.data()+at),klen);at+=klen;
            if(!Get(b,at,words)||words<5||words>WordLimit||(b.size()-at)/4<words)return false;
            std::vector<uint32_t> code(words);std::memcpy(code.data(),b.data()+at,size_t(words)*4);at+=size_t(words)*4;
            if(code[0]!=0x07230203u||!parsed.emplace(std::move(key),std::make_shared<const std::vector<uint32_t>>(std::move(code))).second)
                return false;
        }
        if(at!=b.size())return false;
        out=std::move(parsed);return true;
    }
    // Empty path or identity disables the store.
    void Configure(const std::string& path,const std::string& identity){
        entries_.clear();dirty_=false;loaded_=0;path_=path;identity_=identity;
        if(path_.empty()||identity_.empty()){path_.clear();state_="off";return;}
        std::ifstream in(path_,std::ios::binary|std::ios::ate);
        if(!in){state_="missing";return;}
        const auto size=in.tellg();
        if(size<std::streamoff(HeaderBytes)||size>std::streamoff(FileLimit)){state_="rejected";return;}
        std::vector<uint8_t> bytes(static_cast<size_t>(size));in.seekg(0);
        if(!in.read(reinterpret_cast<char*>(bytes.data()),bytes.size())||!Parse(bytes,identity_,entries_)){entries_.clear();state_="rejected";return;}
        loaded_=entries_.size();state_="loaded";
    }
    bool Enabled()const{return !path_.empty();}
    Code Find(const std::string& key){
        auto it=entries_.find(key);
        if(it==entries_.end())return {};
        ++hits_;return it->second;
    }
    void Add(const std::string& key,const Code& code){
        if(!Enabled()||!code||key.empty()||key.size()>KeyLimit||code->size()<5||code->size()>WordLimit||entries_.size()>=EntryLimit)return;
        if(entries_.emplace(key,code).second){dirty_=true;++added_;}
    }
    bool Dirty()const{return dirty_;}
    // Serializes now; the caller writes (possibly in the background).
    std::vector<uint8_t> TakeSnapshot(){dirty_=false;++saves_;return Serialize(identity_,entries_);}
    const std::string& Path()const{return path_;}
    const char* State()const{return state_;}
    size_t Loaded()const{return loaded_;}
    size_t Hits()const{return hits_;}
    size_t Added()const{return added_;}
    size_t Saves()const{return saves_;}
    size_t Size()const{return entries_.size();}
};
}
