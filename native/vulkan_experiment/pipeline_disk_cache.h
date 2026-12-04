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
inline std::vector<uint8_t> ReadPipelineCache(const std::string& path,const VkPhysicalDeviceProperties& p){
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if(!in)return {};
    const auto size=in.tellg();
    if(size<32||size>std::streamoff(PipelineDiskLimit))return {};
    std::vector<uint8_t> data(static_cast<size_t>(size));in.seekg(0);
    if(!in.read(reinterpret_cast<char*>(data.data()),data.size())||!ValidPipelineCache(data,p))return {};
    return data;
}
// Unique private temporary file and atomic replacement. Never leave a
// partly written cache at the final path. Failure is nonfatal.
inline bool WritePipelineCache(const std::string& path,const std::vector<uint8_t>& bytes){
    auto temp=path+".tmp.XXXXXX";
    int fd=mkstemp(temp.data());if(fd<0)return false;
    FILE* out=fdopen(fd,"wb");
    if(!out){close(fd);unlink(temp.c_str());return false;}
    bool ok=std::fwrite(bytes.data(),1,bytes.size(),out)==bytes.size();
    if(std::fflush(out)!=0)ok=false;
    if(ok&&fsync(fd)!=0)ok=false;
    if(std::fclose(out)!=0)ok=false;
    if(ok&&std::rename(temp.c_str(),path.c_str())==0)return true;
    unlink(temp.c_str());return false;
}
}
