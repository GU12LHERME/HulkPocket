#pragma once
#include <vulkan/vulkan.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include <fstream>
#include <unistd.h>
namespace hulkpocket::vkexp {
// Vulkan cache data is opaque except for the version-one header.
// Reject wrong devices, versions, malformed headers and oversized input.
inline constexpr size_t PipelineDiskLimit=16*1024*1024;
inline bool ValidPipelineCache(const std::vector<uint8_t>& bytes,const VkPhysicalDeviceProperties& p){
    if(bytes.size()<32||bytes.size()>PipelineDiskLimit)return false;
    uint32_t words[4];std::memcpy(words,bytes.data(),sizeof(words));
    return words[0]>=32&&words[0]<=bytes.size()&&words[1]==VK_PIPELINE_CACHE_HEADER_VERSION_ONE&&
           words[2]==p.vendorID&&words[3]==p.deviceID&&!std::memcmp(bytes.data()+16,p.pipelineCacheUUID,VK_UUID_SIZE);
}
// A private disk envelope detects accidental corruption of the opaque
// driver payload before it reaches vkCreatePipelineCache.
inline uint64_t PipelineCacheChecksum(const std::vector<uint8_t>& data){
    uint64_t h=14695981039346656037ull;
    for(uint8_t b:data){h^=b;h*=1099511628211ull;}
    return h;
}
inline constexpr uint64_t PipelineCacheMagic=0x31434b504b4c5548ull;
inline std::vector<uint8_t> ReadPipelineCache(const std::string& path,const VkPhysicalDeviceProperties& p){
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if(!in)return {};
    const auto size=in.tellg();
    if(size<56||size>std::streamoff(PipelineDiskLimit+24))return {};
    uint64_t header[3]{};in.seekg(0);
    if(!in.read(reinterpret_cast<char*>(header),sizeof(header))||header[0]!=PipelineCacheMagic||
       header[1]!=uint64_t(size)-sizeof(header))return {};
    std::vector<uint8_t> data(static_cast<size_t>(header[1]));
    if(!in.read(reinterpret_cast<char*>(data.data()),data.size())||header[2]!=PipelineCacheChecksum(data)||!ValidPipelineCache(data,p))return {};
    return data;
}
// Same envelope as WritePipelineCache, for writing on a background thread.
inline std::vector<uint8_t> EncodePipelineCache(const std::vector<uint8_t>& bytes){
    if(bytes.size()<32||bytes.size()>PipelineDiskLimit)return {};
    const uint64_t header[]={PipelineCacheMagic,uint64_t(bytes.size()),PipelineCacheChecksum(bytes)};
    std::vector<uint8_t> out(sizeof(header)+bytes.size());
    std::memcpy(out.data(),header,sizeof(header));std::memcpy(out.data()+sizeof(header),bytes.data(),bytes.size());
    return out;
}
// Unique private temporary file and atomic replacement. Never leave a
// partly written cache at the final path. Failure is nonfatal.
inline bool WritePipelineCache(const std::string& path,const std::vector<uint8_t>& bytes){
    if(bytes.size()<32||bytes.size()>PipelineDiskLimit)return false;
    const uint64_t header[]={PipelineCacheMagic,uint64_t(bytes.size()),PipelineCacheChecksum(bytes)};
    auto temp=path+".tmp.XXXXXX";
    int fd=mkstemp(temp.data());if(fd<0)return false;
    FILE* out=fdopen(fd,"wb");
    if(!out){close(fd);unlink(temp.c_str());return false;}
    bool ok=std::fwrite(header,1,sizeof(header),out)==sizeof(header)&&std::fwrite(bytes.data(),1,bytes.size(),out)==bytes.size();
    if(std::fflush(out)!=0)ok=false;
    if(ok&&fsync(fd)!=0)ok=false;
    if(std::fclose(out)!=0)ok=false;
    if(ok&&std::rename(temp.c_str(),path.c_str())==0)return true;
    unlink(temp.c_str());return false;
}
}
