#pragma once
#include "xbe_kernel_io_completion.h"
#include "xbox_guest_address_space.h"
#include "hulk_trace_sample.h"
#include "../third_party/xboxxberecomp/kernel/crypto.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <dirent.h>
#include <fcntl.h>
#include <map>
#include <memory>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <limits>
#include <unistd.h>
#include <vector>
#include <optional>
#include <set>
namespace hulkpocket {
// Read-only disc directory, private title metadata files and the title save tree.
// Every guest component is opened relative to a
// directory descriptor with O_NOFOLLOW; guest paths never become host paths.
class XbeDiscFiles {
    XboxGuestAddressSpace& mem_;
    int root_=-1, partition1_=-1;
    static constexpr uint32_t kDosDevicesDirectory=0xfffffffdu; // Xbox ObDosDevicesDirectory() == (HANDLE)-3
    struct DirEntry {std::string name;struct stat metadata;};
    std::optional<uint64_t> disc_units_;
    struct File {
        int fd; bool directory,partition1; uint64_t pos=0;
        bool metadata_write=false;
        // Title save tree handle (UDATA\56550039\...): read/write, may be
        // deleted on close; parent/leaf locate it without guest paths.
        bool save=false,delete_on_close=false;
        uint64_t written=0; // save handles: bytes written through this handle
        int parent=-1;
        std::string leaf;
        std::vector<std::string> save_parts; // save handles: path components below the title save root
        std::shared_ptr<XbeIoCompletion> completion;
        uint32_t completion_key=0;
        bool listed=false;
        size_t next_entry=0;
        std::vector<DirEntry> entries;
        explicit File(int value,bool dir,bool hdd):fd(value),directory(dir),partition1(hdd){}
        ~File(){
            if(fd>=0)close(fd);
            if(parent>=0){
                if(delete_on_close&&!leaf.empty())unlinkat(parent,leaf.c_str(),directory?AT_REMOVEDIR:0);
                close(parent);
            }
        }
        File(const File&)=delete;
        File& operator=(const File&)=delete;
    };
    std::map<uint32_t,std::shared_ptr<File>> files_;
    // Guest object namespace only; never create host symbolic links.
    std::map<std::string,std::string> links_{{"D:","\\Device\\CdRom0"}};
    std::map<uint32_t,std::string> link_handles_;
    uint32_t next_=0x4000;
    static constexpr uint32_t invalid=0xc000000d, denied=0xc0000022,
        missing=0xc0000034, bad_handle=0xc0000008, small=0xc0000023;
    // FATX attributes. The extracted disc is read-only (READONLY, plus
    // DIRECTORY for folders). Partition1 holds the writable title save tree:
    // NORMAL files and plain DIRECTORY folders. Reporting the save files as
    // READONLY let the first save be created but kept the title from ever
    // overwriting it (RP6 acaf843: second save never reached NtWriteFile).
    static constexpr uint32_t Attributes(bool directory,bool partition1){
        return partition1?(directory?0x10u:0x80u):(directory?0x11u:0x01u);
    }
    static std::string Hex(uint32_t v){char b[9];std::snprintf(b,sizeof b,"%08X",v);return b;}
    // Save-tree diagnostics, each distinct line once (the title polls its
    // save list every frame while a save menu is open).
    std::set<std::string> save_notes_;
    // Compact reports: the first open of each distinct request always
    // prints, repeats are sampled (the save list is re-read every frame).
    std::set<std::string> opens_seen_;
    std::atomic<unsigned> open_trace_count_{0};
    bool trace_open_=true;
    uint64_t volume_total_=0,volume_available_=0;
    bool TraceOpen(const std::string& key){
        const bool fresh=opens_seen_.size()<4096&&opens_seen_.insert(key).second;
        return TraceSample(open_trace_count_)||fresh;
    }
    // Every operation on the title save tree, with its handle, while the
    // budget lasts (RP6 2cdfbb6: deduplicated lines hid what the title did
    // between reopening a save and closing it unwritten). The report keeps
    // the newest of these in their own section.
    unsigned save_lines_=0;
    static constexpr unsigned kSaveLineBudget=200000; // the report keeps the newest 1500
    void SaveLine(const std::string& text){
        if(save_lines_>=kSaveLineBudget)return;
        if(++save_lines_==kSaveLineBudget){std::fprintf(stderr,"XBOX SAVE TRACE budget reached\n");return;}
        std::fprintf(stderr,"XBOX SAVE %s t=%.1f\n",text.c_str(),ReportSeconds());
    }
    // Host check of the title's save format, on every open and written close
    // of a file named save.dat (facts from Thunderclap's notes on
    // core::XboxSaveDrive 0x00279490/0x00279630/0x00279af0): 8 KiB blocks,
    // each ending in a 20-byte XCalculateSignature digest of the bytes before
    // it, and a 4-byte header equal to the file size. The game reports error
    // 12 ("Damaged save game") and never writes over a save whose block 0
    // fails either check. host_hmac assumes the digest is HMAC-SHA1 keyed by
    // XboxSignatureKey; compare it with the guest's CRYPTO digests to
    // confirm that model before trusting sig_ok.
    uint32_t signature_key_=0;
    static uint32_t Le32(const uint8_t* p){return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
    static uint32_t Be32(const uint8_t* p){return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];}
    void CheckSave(int fd,const std::string& leaf,const char* when){
        if(fd<0||Upper(leaf)!="SAVE.DAT")return;
        struct stat st{};if(fstat(fd,&st)||!S_ISREG(st.st_mode))return;
        if(st.st_size<24||st.st_size>(1<<20)){SaveNote(std::string("CHECK when=")+when+" leaf="+leaf+" size="+std::to_string(st.st_size)+" (outside 24..1MiB, not checked)");return;}
        std::vector<uint8_t> data(size_t(st.st_size));
        size_t got=0;
        while(got<data.size()){auto n=pread(fd,data.data()+got,data.size()-got,off_t(got));if(n<0&&errno==EINTR)continue;if(n<=0)break;got+=size_t(n);}
        if(got!=data.size())return;
        std::array<uint8_t,16> key{};
        const bool keyed=signature_key_&&mem_.IsCommitted(signature_key_,16);
        if(keyed)mem_.Read(signature_key_,key.data(),key.size());
        unsigned blocks=0,ok=0;uint32_t first_host=0,first_stored=0;
        for(size_t off=0;off<data.size();off+=8192){
            const size_t end=std::min(off+8192,data.size());
            if(end-off<20)break;
            ++blocks;
            std::array<uint8_t,20> mac{};
            if(keyed)crypto::Hmac(key.data(),key.size(),data.data()+off,end-off-20,nullptr,0,mac.data());
            if(off==0){first_host=Be32(mac.data());first_stored=Be32(data.data()+end-20);}
            if(keyed&&std::memcmp(mac.data(),data.data()+end-20,20)==0)++ok;
        }
        const uint32_t header=Le32(data.data());
        char line[320];
        std::snprintf(line,sizeof line,"CHECK when=%s leaf=%s size=%zu header=%u header_ok=%u blocks=%u sig_ok=%u/%u host_hmac=%08X stored=%08X%s",
            when,leaf.c_str(),data.size(),header,unsigned(header==data.size()),blocks,ok,blocks,first_host,first_stored,keyed?"":" (no signature key)");
        last_save_check_=line;SaveNote(line);
    }
    std::string last_save_check_;
    void SaveNote(const std::string& text){
        if(save_notes_.size()>=256||!save_notes_.insert(text).second)return;
        std::fprintf(stderr,"XBOX SAVE %s\n",text.c_str());
    }
    void NoteSaveHandle(uint32_t h,const char* op,uint32_t cls,uint32_t status){
        auto it=files_.find(h);if(it==files_.end()||!it->second->partition1)return;
        SaveLine(std::string(op)+" h="+Hex(h)+" leaf="+it->second->leaf+" class="+std::to_string(cls)+" status="+Hex(status));
    }
    static std::string Upper(std::string s) {
        for(auto& c:s) if(c>='a'&&c<='z') c=char(c-32);
        return s;
    }
    static bool DriveName(std::string name,std::string& key){
        std::replace(name.begin(),name.end(),'/','\\');
        name=Upper(name);
        if(name.rfind("\\??\\",0)==0)name.erase(0,4);
        if(name.size()!=2||name[0]<'A'||name[0]>'Z'||name[1]!=':')return false;
        key=name;return true;
    }
    bool Ansi(uint32_t desc,std::string& out,bool allow_empty=false){
        if(!desc||!mem_.IsCommitted(desc,8))return false;
        const auto lengths=mem_.Read32(desc);
        const auto len=lengths&0xffffu,max=lengths>>16,p=mem_.Read32(desc+4);
        if(len>max||len>4096||(!len&&!allow_empty)||(len&&(!p||!mem_.IsCommitted(p,len))))return false;
        out.resize(len);if(len)mem_.Read(p,out.data(),len);
        return out.find('\0')==std::string::npos;
    }
    static bool DeviceTarget(std::string& target){
        std::replace(target.begin(),target.end(),'/','\\');
        const auto up=Upper(target);
        // A namespace binding may name an unmounted Xbox device. Opening
        // such a target must still fail; there is no fallback to host paths.
        if(up.rfind("\\DEVICE\\",0)!=0||target.size()<=8)return false;
        size_t start=8;
        while(start<target.size()){
            auto end=target.find('\\',start);
            auto part=target.substr(start,end==std::string::npos?end:end-start);
            if(part.empty()||part=="."||part==".."||part.find(':')!=std::string::npos)return false;
            for(unsigned char c:part)if(c<32||c>126)return false;
            if(end==std::string::npos)break;
            start=end+1;
        }
        while(target.size()>8&&target.back()=='\\')target.pop_back();
        return true;
    }
    static std::string Match(int dir,const std::string& name) {
        int copy=openat(dir,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
        if(copy<0) return {};
        DIR* d=fdopendir(copy);
        if(!d){close(copy);return {};}
        std::string result; const auto target=Upper(name);
        bool ambiguous=false;
        while(auto* e=readdir(d)) {
            std::string candidate=e->d_name;
            if(candidate==name){result=candidate;ambiguous=false;break;}
            if(Upper(candidate)==target) {
                if(!result.empty()) ambiguous=true;
                else result=candidate;
            }
        }
        closedir(d);return ambiguous?std::string{}:result;
    }
    // Enumerate descriptors, never follow symlinks or special files.
    // Bounded for malformed or accidentally oversized selected directories.
    static bool List(int dir,std::vector<DirEntry>& entries,size_t limit){
        int copy=openat(dir,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
        if(copy<0)return false;
        DIR* d=fdopendir(copy);
        if(!d){close(copy);return false;}
        bool ok=true;
        size_t seen=0;
        while(true){
            errno=0;auto* e=readdir(d);
            if(!e){if(errno)ok=false;break;}
            if(++seen>limit+2){ok=false;break;}
            std::string name=e->d_name;
            if(name=="."||name=="..")continue;
            struct stat st{};
            if(fstatat(dir,name.c_str(),&st,AT_SYMLINK_NOFOLLOW)){ok=false;break;}
            if(!S_ISREG(st.st_mode)&&!S_ISDIR(st.st_mode))continue;
            if(entries.size()>=limit||st.st_size<0){ok=false;break;}
            entries.push_back({std::move(name),st});
        }
        closedir(d);
        if(ok)std::sort(entries.begin(),entries.end(),[](const auto& a,const auto& b){
            const auto x=Upper(a.name),y=Upper(b.name);
            return x==y?a.name<b.name:x<y;
        });
        return ok;
    }
    static bool WildMatch(std::string pattern,std::string name){
        pattern=Upper(std::move(pattern));name=Upper(std::move(name));
        if(pattern=="*.*")pattern="*";
        size_t p=0,n=0,star=std::string::npos,retry=0;
        while(n<name.size()){
            if(p<pattern.size()&&(pattern[p]=='?'||pattern[p]==name[n])){++p;++n;}
            else if(p<pattern.size()&&pattern[p]=='*'){star=p++;retry=n;}
            else if(star!=std::string::npos){p=star+1;n=++retry;}
            else return false;
        }
        while(p<pattern.size()&&pattern[p]=='*')++p;
        return p==pattern.size();
    }
    static bool MeasureDisc(int dir,unsigned depth,size_t& remaining,uint64_t& sectors){
        if(depth>32||!remaining)return false;
        std::vector<DirEntry> entries;
        if(!List(dir,entries,std::min<size_t>(remaining,65536)))return false;
        remaining-=entries.size();
        for(const auto& entry:entries){
            if(S_ISDIR(entry.metadata.st_mode)){
                int child=openat(dir,entry.name.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
                if(child<0)return false;
                const bool ok=MeasureDisc(child,depth+1,remaining,sectors);
                close(child);if(!ok)return false;
            }else{
                const auto count=(uint64_t(entry.metadata.st_size)+2047)/2048;
                if(count>uint64_t(INT64_MAX)-sectors)return false;
                sectors+=count;
            }
        }
        return true;
    }
    int Resolve(std::string path,uint32_t root=0,bool* on_partition1=nullptr) {
        std::replace(path.begin(),path.end(),'/','\\');
        size_t start=0;
        int parent=root_;
        bool hdd=false;
        if(root&&root!=kDosDevicesDirectory){
            auto it=files_.find(root);
            if(it==files_.end()||!it->second->directory)return -1;
            if(!path.empty()&&(path.front()=='\\'||path.find(':')!=std::string::npos))return -1;
            parent=it->second->fd;hdd=it->second->partition1;
        }else{
            start=std::string::npos;
            // Resolve one DOS drive alias to an absolute guest device.
            // Targets are restricted to the Device namespace, so no cycles.
            std::string dos=path;
            if(root!=kDosDevicesDirectory&&Upper(dos).rfind("\\??\\",0)==0)dos.erase(0,4);
            if(dos.size()>=2&&dos[1]==':'){
                if(dos.size()>2&&dos[2]!='\\')return -1;
                auto it=links_.find(Upper(dos.substr(0,2)));
                if(it==links_.end())return -1;
                path=it->second+dos.substr(2);
            }else if(root==kDosDevicesDirectory)return -1;
            const auto upper=Upper(path);
            for(const std::string prefix:{"\\DEVICE\\CDROM0","\\DEVICE\\HARDDISK0\\PARTITION1"}){
                if(upper==prefix)start=prefix.size();
                else if(upper.rfind(prefix+"\\",0)==0)start=prefix.size()+1;
                else continue;
                if(prefix=="\\DEVICE\\HARDDISK0\\PARTITION1"){parent=partition1_;hdd=true;}
                break;
            }
            if(start==std::string::npos||parent<0)return -1;
        }
        if(on_partition1)*on_partition1=hdd;
        int dir=openat(parent,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
        if(dir<0)return -1;
        if(start==path.size())return dir;
        while(start<path.size()) {
            auto end=path.find('\\',start);
            auto part=path.substr(start,end==std::string::npos?end:end-start);
            if(part.empty()||part=="."||part==".."||part.find(':')!=std::string::npos||
               part.find('\0')!=std::string::npos){close(dir);return -1;}
            auto match=Match(dir,part);
            if(match.empty()){close(dir);return -1;}
            const bool last=end==std::string::npos||end+1==path.size();
            int fd=openat(dir,match.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK|
                          (end==std::string::npos?0:O_DIRECTORY));
            close(dir);
            if(fd<0)return -1;
            if(last){
                struct stat st{};
                if(fstat(fd,&st)||(!S_ISREG(st.st_mode)&&!S_ISDIR(st.st_mode))){close(fd);return -1;}
                return fd;
            }
            dir=fd;start=end+1;
        }
        close(dir);return -1;
    }
    // Only the observed XAPI TitleMeta.xbx OPEN_IF request may create
    // or write a host file. Never resolve a writable path through a DOS
    // alias, guest directory handle, symlink, or hardlink.
    static constexpr uint64_t kMetadataLimit=65536;
    uint32_t OpenTitleMetadata(uint32_t out,uint32_t iosb,const char* filename){
        bool hdd=false;
        int dir=Resolve("\\Device\\Harddisk0\\partition1\\UDATA\\56550039",0,&hdd);
        if(dir<0)return Finish(iosb,missing);
        struct stat st{},root{};
        if(!hdd||fstat(dir,&st)||fstat(partition1_,&root)||
           st.st_uid!=geteuid()||root.st_uid!=geteuid()||
           (st.st_mode&0022)||(root.st_mode&0022)||
           faccessat(dir,".",W_OK|X_OK,0)!=0){
            close(dir);return Finish(iosb,denied);
        }
        auto name=Match(dir,filename);
        bool created=false;int fd=-1;
        if(name.empty()){
            fd=openat(dir,filename,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK,0600);
            created=fd>=0;
        }else{
            // Opening without O_TRUNC cannot damage an unsafe existing file.
            // Reject special files before opening, then recheck descriptor.
            if(!fstatat(dir,name.c_str(),&st,AT_SYMLINK_NOFOLLOW)&&S_ISREG(st.st_mode)&&
               st.st_uid==geteuid()&&st.st_nlink==1&&!(st.st_mode&0022))
                fd=openat(dir,name.c_str(),O_WRONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
        }
        close(dir);
        if(fd<0)return Finish(iosb,denied);
        if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||
           st.st_nlink!=1||(st.st_mode&0022)||st.st_size<0||uint64_t(st.st_size)>kMetadataLimit){
            close(fd);return Finish(iosb,denied);
        }
        std::shared_ptr<File> file;
        try{file=std::make_shared<File>(fd,false,true);}catch(...){close(fd);throw;}
        file->metadata_write=true;
        const auto h=next_;next_+=4;
        files_.emplace(h,std::move(file));mem_.Write32(out,h);
        std::fprintf(stderr,"XBOX TITLE METADATA OPEN PASS created=%u file=%s (private file, max 64 KiB)\n",unsigned(created),filename);
        return Finish(iosb,0,created?2u:1u);
    }
    // Title save tree: \Device\Harddisk0\Partition1\UDATA\56550039 plus one
    // save directory and one file level (XAPI XCreateSaveGame layout). Names
    // follow FATX limits (1-42 printable characters, no \/:*?"<>|); ".." and
    // deeper paths never reach the writable code.
    static constexpr uint64_t kSaveFileLimit=16ull*1024*1024;
    static bool SaveName(const std::string& s){
        if(s.empty()||s.size()>42||s=="."||s=="..")return false;
        for(unsigned char c:s)if(c<32||c>126||std::strchr("\"*/:<>?\\|",c))return false;
        return true;
    }
    bool SavePath(std::string path,uint32_t root,std::vector<std::string>& parts){
        if(root!=0&&root!=kDosDevicesDirectory){
            // Relative to an open save-tree directory: XDeleteSaveGame opens
            // each entry with the save folder as RootDirectory (XAPI
            // 0x00212188), then clears its attributes and deletes it. These
            // were denied, so deleting (and overwriting) a save always failed
            // (RP6 29dfd83: A on an existing save went straight back to the
            // pause menu). Same name rules and depth limit as absolute paths.
            auto it=files_.find(root);
            if(it==files_.end()||!it->second->save||!it->second->directory||it->second->save_parts.empty())return false;
            std::replace(path.begin(),path.end(),'/','\\');
            while(!path.empty()&&path.back()=='\\')path.pop_back();
            if(path.empty()||path[0]=='\\')return false;
            parts=it->second->save_parts;
            for(size_t s=0;;){
                const auto e=path.find('\\',s);
                auto part=path.substr(s,e==std::string::npos?std::string::npos:e-s);
                if(!SaveName(part))return false;
                parts.push_back(std::move(part));
                if(e==std::string::npos)break;
                s=e+1;
            }
            return parts.size()<=2;
        }
        std::replace(path.begin(),path.end(),'/','\\');
        std::string dos=path;
        if(root!=kDosDevicesDirectory&&Upper(dos).rfind("\\??\\",0)==0)dos.erase(0,4);
        if(dos.size()>=2&&dos[1]==':'){
            if(dos.size()>2&&dos[2]!='\\')return false;
            auto it=links_.find(Upper(dos.substr(0,2)));
            if(it==links_.end())return false;
            path=it->second+dos.substr(2);
        }else if(root==kDosDevicesDirectory)return false;
        static const std::string prefix="\\DEVICE\\HARDDISK0\\PARTITION1\\UDATA\\56550039\\";
        if(path.size()<=prefix.size()||Upper(path).rfind(prefix,0)!=0)return false;
        std::string rest=path.substr(prefix.size());
        while(!rest.empty()&&rest.back()=='\\')rest.pop_back();
        parts.clear();
        for(size_t s=0;;){
            const auto e=rest.find('\\',s);
            auto part=rest.substr(s,e==std::string::npos?std::string::npos:e-s);
            if(!SaveName(part))return false;
            parts.push_back(std::move(part));
            if(e==std::string::npos)break;
            s=e+1;
        }
        return !parts.empty()&&parts.size()<=2;
    }
    // Owned, not group/world writable title directory (as OpenTitleMetadata).
    int SaveRoot(){
        bool hdd=false;
        int dir=Resolve("\\Device\\Harddisk0\\partition1\\UDATA\\56550039",0,&hdd);
        if(dir<0)return -1;
        struct stat st{},root{};
        if(!hdd||fstat(dir,&st)||fstat(partition1_,&root)||
           st.st_uid!=geteuid()||root.st_uid!=geteuid()||
           (st.st_mode&0022)||(root.st_mode&0022)||
           faccessat(dir,".",W_OK|X_OK,0)!=0){close(dir);return -2;}
        return dir;
    }
    // NtCreateFile dispositions 0 supersede, 1 open, 2 create, 3 open-if,
    // 4 overwrite, 5 overwrite-if; information 0 superseded, 1 opened,
    // 2 created, 3 overwritten. Every component is opened relative to a
    // directory descriptor with O_NOFOLLOW; symlinks, hardlinks, special
    // files and foreign or group/world-writable entries are refused.
    uint32_t OpenSave(uint32_t out,uint32_t iosb,uint32_t access,uint32_t disposition,uint32_t options,
                      const std::vector<std::string>& parts,const std::string& name){
        if(disposition>5||(options&0x41u)==0x41u)return Finish(iosb,invalid);
        if(files_.size()+link_handles_.size()>=256)return Finish(iosb,0xc000011fu);
        int dir=SaveRoot();
        if(dir==-1)return Finish(iosb,0xc000003au);
        if(dir<0)return Finish(iosb,denied);
        for(size_t i=0;i+1<parts.size();++i){
            const auto match=Match(dir,parts[i]);
            if(match.empty()){close(dir);return Finish(iosb,0xc000003au);}
            const int next=openat(dir,match.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
            close(dir);
            if(next<0)return Finish(iosb,0xc000003au);
            struct stat st{};
            if(fstat(next,&st)||st.st_uid!=geteuid()||(st.st_mode&0022)){close(next);return Finish(iosb,denied);}
            dir=next;
        }
        const bool want_dir=(options&1u)!=0;
        if(want_dir&&parts.size()!=1){close(dir);return Finish(iosb,denied);}
        const auto existing=Match(dir,parts.back());
        struct stat st{};
        const bool exists=!existing.empty();
        if(exists&&(fstatat(dir,existing.c_str(),&st,AT_SYMLINK_NOFOLLOW)||
           (!S_ISREG(st.st_mode)&&!S_ISDIR(st.st_mode))||st.st_uid!=geteuid()||(st.st_mode&0022)||
           (S_ISREG(st.st_mode)&&st.st_nlink!=1))){close(dir);return Finish(iosb,denied);}
        const std::string leaf=exists?existing:parts.back();
        uint32_t info=1;int fd=-1;bool is_dir=false;
        if(exists){
            if(disposition==2){close(dir);return Finish(iosb,0xc0000035u);}
            is_dir=S_ISDIR(st.st_mode);
            if(want_dir&&!is_dir){close(dir);return Finish(iosb,0xc0000103u);}
            if(is_dir&&(options&0x40u)){close(dir);return Finish(iosb,0xc00000bau);}
            if(is_dir){
                if(disposition==0||disposition==4||disposition==5){close(dir);return Finish(iosb,invalid);}
                fd=openat(dir,leaf.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
            }else{
                const bool truncate=disposition==0||disposition==4||disposition==5;
                fd=openat(dir,leaf.c_str(),O_RDWR|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK|(truncate?O_TRUNC:0));
                info=disposition==0?0u:truncate?3u:1u;
            }
        }else{
            if(disposition==1||disposition==4){close(dir);return Finish(iosb,missing);}
            if(want_dir){
                if(mkdirat(dir,leaf.c_str(),0700)){close(dir);return Finish(iosb,0xc0000185u);}
                fd=openat(dir,leaf.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);is_dir=true;
            }else fd=openat(dir,leaf.c_str(),O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK,0600);
            info=2;
        }
        if(fd<0){close(dir);return Finish(iosb,denied);}
        std::shared_ptr<File> file;
        try{file=std::make_shared<File>(fd,is_dir,true);}catch(...){close(fd);close(dir);throw;}
        file->save=true;file->parent=dir;file->leaf=leaf;file->delete_on_close=(options&0x1000u)!=0;
        file->save_parts=parts;file->save_parts.back()=leaf;
        if(!is_dir&&info!=2)CheckSave(file->fd,leaf,info==1?"open-rw":"overwrite");
        const auto h=next_;next_+=4;
        files_.emplace(h,std::move(file));mem_.Write32(out,h);
        SaveLine(std::string("OPEN PASS h=")+Hex(h)+" type="+(is_dir?"directory":"file")+" info="+std::to_string(info)+
                 " access="+Hex(access)+" disposition="+std::to_string(disposition)+" name="+LogName(name));
        return Finish(iosb,0,info);
    }
    uint32_t Finish(uint32_t iosb,uint32_t status,uint32_t info=0) {
        if(!mem_.IsCommitted(iosb,8)) return invalid;
        mem_.Write32(iosb,status);mem_.Write32(iosb+4,info);return status;
    }
    bool Name(uint32_t attrs,std::string& out,uint32_t& root) {
        if(!mem_.IsCommitted(attrs,12)) return false;
        root=mem_.Read32(attrs);
        return Ansi(mem_.Read32(attrs+4),out,root!=0);
    }
    bool ValidRoot(uint32_t root)const{
        return root==0||root==kDosDevicesDirectory||
            (Contains(root)&&files_.at(root)->directory);
    }
    static std::string LogName(std::string name){
        for(auto& c:name)if(static_cast<unsigned char>(c)<32||static_cast<unsigned char>(c)>126)c='?';
        return name;
    }
public:
    explicit XbeDiscFiles(XboxGuestAddressSpace& mem,const std::string& root={},const std::string& partition1={}):mem_(mem) {
        if(!root.empty()) {
            root_=open(root.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
            if(root_<0) throw std::runtime_error("Cannot open selected game directory");
            std::fprintf(stderr,"DISC ROOT OPEN PASS (read-only directory)\n");
        }else std::fprintf(stderr,"DISC ROOT NOT SELECTED\n");
        if(!partition1.empty()){
            partition1_=open(partition1.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
            if(partition1_<0){if(root_>=0)close(root_);throw std::runtime_error("Cannot open selected private Xbox partition1 directory");}
            struct stat disc{},data{};
            if(root_>=0&&(fstat(root_,&disc)||fstat(partition1_,&data)||
                (disc.st_dev==data.st_dev&&disc.st_ino==data.st_ino))){
                close(root_);close(partition1_);throw std::runtime_error("Disc and Xbox partition1 must be distinct");
            }
            std::fprintf(stderr,"XBOX PARTITION1 ROOT OPEN PASS (read-only directory)\n");
        }
    }
    ~XbeDiscFiles(){files_.clear();if(root_>=0)close(root_);if(partition1_>=0)close(partition1_);}
    XbeDiscFiles(const XbeDiscFiles&)=delete;
    XbeDiscFiles& operator=(const XbeDiscFiles&)=delete;
    uint32_t CreateLink(uint32_t name_desc,uint32_t target_desc){
        std::string name,target,key;
        if(!Ansi(name_desc,name)||!Ansi(target_desc,target)||!DriveName(name,key)||!DeviceTarget(target)){
            std::fprintf(stderr,"XBOX LINK CREATE unsupported name=%s target=%s\n",LogName(name).c_str(),LogName(target).c_str());
            return invalid;
        }
        auto it=links_.find(key);
        if(it!=links_.end()&&Upper(it->second)!=Upper(target)){
            std::fprintf(stderr,"XBOX LINK COLLISION name=%s existing=%s requested=%s\n",key.c_str(),it->second.c_str(),target.c_str());
            return 0xc0000035u;
        }
        links_[key]=target;
        std::fprintf(stderr,"XBOX LINK CREATE name=%s target=%s\n",key.c_str(),target.c_str());
        return 0;
    }
    uint32_t DeleteLink(uint32_t name_desc){
        std::string name,key;
        if(!Ansi(name_desc,name)||!DriveName(name,key))return invalid;
        const bool removed=links_.erase(key)!=0;
        std::fprintf(stderr,"XBOX LINK DELETE name=%s removed=%u\n",key.c_str(),unsigned(removed));
        return removed?0:missing;
    }
    uint32_t OpenLink(uint32_t out,uint32_t attrs){
        if(!out||!mem_.IsCommitted(out,4))return invalid;
        std::string name,key;uint32_t root=0;
        if(!Name(attrs,name,root)||!DriveName(name,key))return invalid;
        if(root!=0&&root!=kDosDevicesDirectory)return bad_handle;
        auto it=links_.find(key);if(it==links_.end())return missing;
        if(files_.size()+link_handles_.size()>=256)return 0xc000011fu;
        const auto h=next_;next_+=4;link_handles_.emplace(h,it->second);
        mem_.Write32(out,h);return 0;
    }
    uint32_t QueryLink(uint32_t h,uint32_t desc,uint32_t returned){
        auto it=link_handles_.find(h);if(it==link_handles_.end())return bad_handle;
        if(!desc||!mem_.IsCommitted(desc,8)||(returned&&!mem_.IsCommitted(returned,4)))return invalid;
        const auto max=mem_.Read32(desc)>>16,p=mem_.Read32(desc+4);
        const auto n=uint32_t(it->second.size());
        if(returned)mem_.Write32(returned,n);
        if(max<n)return small;
        if(!p||!mem_.IsCommitted(p,n))return invalid;
        mem_.Write(p,it->second.data(),n);mem_.Write32(desc,(max<<16)|n);
        return 0;
    }
    // Only regular read handles are supported here; duplicate handles
    // share the File object and therefore its completion association.
    uint32_t AssociateCompletion(uint32_t h,uint32_t iosb,std::shared_ptr<XbeIoCompletion> port,uint32_t key){
        if(!mem_.IsCommitted(iosb,8))return invalid;
        auto it=files_.find(h);if(it==files_.end())return Finish(iosb,bad_handle);
        if(it->second->directory||it->second->metadata_write||!port)return Finish(iosb,invalid);
        if(it->second->completion)return Finish(iosb,invalid);
        it->second->completion=std::move(port);it->second->completion_key=key;
        return Finish(iosb,0);
    }
    std::shared_ptr<XbeIoCompletion> Completion(uint32_t h,uint32_t& key)const{
        auto it=files_.find(h);if(it==files_.end())return {};
        key=it->second->completion_key;return it->second->completion;
    }
    bool Close(uint32_t h) {
        if(link_handles_.erase(h))return true;
        auto it=files_.find(h);if(it==files_.end())return false;
        if(it->second->partition1&&it->second->written)CheckSave(it->second->fd,it->second->leaf,"written");
        if(it->second->partition1)
            SaveLine("CLOSE h="+Hex(h)+" leaf="+it->second->leaf+" written="+std::to_string(it->second->written)+
                     (it->second->delete_on_close?" delete=1":""));
        files_.erase(it);return true;
    }
    void SetSignatureKey(uint32_t address){signature_key_=address;}
    const std::string& LastSaveCheck()const{return last_save_check_;}
    // Whether the last Open printed its request (the caller's DISC OPEN CALL
    // line follows the same decision; failures always print).
    bool TracedOpen()const{return trace_open_;}
    // Failed opens in the save tree (or relative to one of its handles) are
    // logged with their status: they never reached the report before, so a
    // denied delete was invisible.
    uint32_t Open(uint32_t out,uint32_t access,uint32_t attrs,uint32_t iosb,uint32_t disposition,uint32_t options){
        const auto status=OpenFile(out,access,attrs,iosb,disposition,options);
        if(status){
            std::string name;uint32_t root=0;
            if(Name(attrs,name,root)){
                const auto up=Upper(name);
                auto it=root?files_.find(root):files_.end();
                const bool save_tree=up.find("U:")!=std::string::npos||up.find("PARTITION1")!=std::string::npos||
                    (it!=files_.end()&&it->second->partition1);
                if(save_tree)SaveLine("OPEN FAIL status="+Hex(status)+" root="+Hex(root)+" access="+Hex(access)+
                    " disposition="+std::to_string(disposition)+" options="+Hex(options)+" name="+LogName(name));
            }
        }
        return status;
    }
    uint32_t OpenFile(uint32_t out,uint32_t access,uint32_t attrs,uint32_t iosb,uint32_t disposition,uint32_t options) {
        if(!mem_.IsCommitted(out,4)||!mem_.IsCommitted(iosb,8))return invalid;
        // Decode first for diagnostics even when policy denies the request.
        std::string name;uint32_t root=0;
        if(!Name(attrs,name,root)){
            std::fprintf(stderr,"DISC NAME INVALID attrs=%08X root=%08X options=%08X\n",attrs,root,options);
            return Finish(iosb,invalid);
        }
        trace_open_=TraceOpen(std::to_string(access)+"/"+std::to_string(disposition)+"/"+std::to_string(options)+"/"+name);
        if(trace_open_)std::fprintf(stderr,"DISC REQUEST root=%08X access=%08X disposition=%u options=%08X name=%s\n",
            root,access,disposition,options,LogName(name).c_str());
        // FILE_DIRECTORY_FILE is not a write. FILE_DELETE_ON_CLOSE is.
        // Never create or modify a file; OPEN_IF only opens existing entries.
        // XAPI opens existing private title directories with add/write
        // intent. Accept only this observed request; mutations are not
        // implemented and regular file writes remain forbidden.
        auto canonical=Upper(name);
        std::replace(canonical.begin(),canonical.end(),'/','\\');
        if(!canonical.empty()&&canonical.back()=='\\')canonical.pop_back();
        if(root==0&&access==0x40100000u&&disposition==3&&options==0x22u&&
           (canonical=="\\DEVICE\\HARDDISK0\\PARTITION1\\UDATA\\56550039\\TITLEMETA.XBX"||
            canonical=="\\DEVICE\\HARDDISK0\\PARTITION1\\UDATA\\56550039\\TITLEIMAGE.XBX"||
            canonical=="\\DEVICE\\HARDDISK0\\PARTITION1\\UDATA\\56550039\\SAVEIMAGE.XBX")){
            if(files_.size()+link_handles_.size()>=256)return Finish(iosb,0xc000011fu);
            const auto leaf=canonical.substr(canonical.find_last_of('\\')+1);
            return OpenTitleMetadata(out,iosb,leaf=="SAVEIMAGE.XBX"?"SaveImage.xbx":
                leaf=="TITLEIMAGE.XBX"?"TitleImage.xbx":"TitleMeta.xbx");
        }
        // Saves: create, overwrite or open-for-write inside the title save
        // tree (RP6 50a22bf: the title could not save). Plain read opens keep
        // the read-only path below.
        {
            std::vector<std::string> parts;
            const bool write_intent=(access&0x500d0116u)||disposition!=1||(options&0x1000u);
            if(write_intent&&SavePath(name,root,parts))return OpenSave(out,iosb,access,disposition,options,parts,name);
        }
        const bool title_directory_intent=root==0&&access==0x00120117u&&
            disposition==3&&options==0x00004021u&&
            (canonical=="\\DEVICE\\HARDDISK0\\PARTITION1\\TDATA\\56550039"||
             canonical=="\\DEVICE\\HARDDISK0\\PARTITION1\\UDATA\\56550039");
        if((disposition!=1&&disposition!=3)||(options&0x1000u)||
           ((access&0x500d0116u)&&!title_directory_intent))return Finish(iosb,denied);
        if((options&0x41u)==0x41u)return Finish(iosb,invalid);
        if(!ValidRoot(root))return Finish(iosb,bad_handle);
        if(files_.size()+link_handles_.size()>=256)return Finish(iosb,0xc000011fu);
        bool hdd=false;
        int fd=Resolve(name,root,&hdd);
        if(fd<0)return Finish(iosb,missing);
        struct stat st{};
        if(fstat(fd,&st)){close(fd);return Finish(iosb,0xc0000185u);}
        const bool directory=S_ISDIR(st.st_mode);
        if(title_directory_intent){
            if(!hdd||!directory||st.st_uid!=geteuid()||
               faccessat(fd,".",W_OK|X_OK,0)!=0){
                close(fd);return Finish(iosb,denied);
            }
            std::fprintf(stderr,"XBOX TITLE DIRECTORY OPEN PASS (existing private directory; file mutations unsupported)\n");
        }
        if(directory&&(options&0x40u)){close(fd);return Finish(iosb,0xc00000bau);}
        if(!directory&&(options&1u)){close(fd);return Finish(iosb,0xc0000103u);}
        std::shared_ptr<File> file;
        try{file=std::make_shared<File>(fd,directory,hdd);}catch(...){close(fd);throw;}
        if(trace_open_)std::fprintf(stderr,"DISC OPEN PASS type=%s name=%s\n",directory?"directory":"file",LogName(name).c_str());
        auto h=next_;next_+=4;
        if(hdd){
            file->leaf=name.substr(name.find_last_of("\\/")+1);
            if(!directory)CheckSave(file->fd,file->leaf,"open");
            SaveLine(std::string("OPEN READ h=")+Hex(h)+" type="+(directory?"directory":"file")+" access="+Hex(access)+
                     " disposition="+std::to_string(disposition)+" name="+LogName(name));
        }
        files_.emplace(h,std::move(file));mem_.Write32(out,h);
        return Finish(iosb,0,1);
    }
    bool Contains(uint32_t h)const{return files_.count(h)!=0;}
    uint32_t Duplicate(uint32_t h,uint32_t out,bool close_source){
        auto it=files_.find(h);if(it==files_.end())return bad_handle;
        if(!mem_.IsCommitted(out,4))return invalid;
        if(files_.size()+link_handles_.size()>=256)return 0xc000011fu;
        auto alias=next_;next_+=4;
        files_.emplace(alias,it->second);
        mem_.Write32(out,alias);
        if(close_source)files_.erase(h);
        return 0;
    }
    uint32_t Flush(uint32_t h,uint32_t iosb){
        if(!mem_.IsCommitted(iosb,8))return invalid;
        if(!Contains(h))return Finish(iosb,bad_handle);
        // Only the private metadata and save files may have dirty host data.
        const auto& f=*files_.at(h);
        if((f.metadata_write||(f.save&&!f.directory))&&fsync(f.fd))return Finish(iosb,0xc0000185u);
        return Finish(iosb,0);
    }
    uint32_t FullAttributes(uint32_t attrs,uint32_t out){
        if(!mem_.IsCommitted(out,56))return invalid;
        std::string name;uint32_t root=0;if(!Name(attrs,name,root))return invalid;
        if(!ValidRoot(root))return bad_handle;
        bool hdd=false;int fd=Resolve(name,root,&hdd);
        if(fd<0){if(hdd)SaveLine("ATTRIBUTES name="+LogName(name)+" status=C0000034");return missing;}
        struct stat st{};int status=fstat(fd,&st);close(fd);
        if(status||st.st_size<0)return 0xc0000185u;
        std::array<uint32_t,14> data{};
        auto put64=[&](unsigned i,uint64_t v){data[i]=uint32_t(v);data[i+1]=uint32_t(v>>32);};
        auto ticks=[](int64_t seconds){return seconds < -11644473600LL?0ull:uint64_t(seconds+11644473600LL)*10000000ull;};
        // POSIX has no portable creation timestamp. Match the existing
        // FileBasicInformation convention using last-modified time for creation.
        put64(0,ticks(st.st_mtime));put64(2,ticks(st.st_atime));
        put64(4,ticks(st.st_mtime));put64(6,ticks(st.st_ctime));
        const bool directory=S_ISDIR(st.st_mode);
        const auto size=directory?0ull:uint64_t(st.st_size);
        put64(8,(size+4095)&~uint64_t(4095));put64(10,size);
        data[12]=Attributes(directory,hdd);
        if(hdd)SaveLine("ATTRIBUTES name="+LogName(name)+" attributes="+Hex(data[12])+" size="+std::to_string(size));
        mem_.Write(out,data.data(),sizeof(data));return 0;
    }
    uint32_t Read(uint32_t h,uint32_t iosb,uint32_t buf,uint32_t len,uint32_t offset) {
        if(!mem_.IsCommitted(iosb,8)||!mem_.IsCommitted(buf,len)||len>64u*1024*1024)return invalid;
        auto it=files_.find(h);if(it==files_.end())return Finish(iosb,bad_handle);
        auto& f=*it->second;
        if(f.directory)return Finish(iosb,0xc00000bau);
        if(f.metadata_write)return Finish(iosb,denied); // write-only metadata file; save files are read/write
        int64_t pos=-2;
        if(offset){if(!mem_.IsCommitted(offset,8))return Finish(iosb,invalid);mem_.Read(offset,&pos,8);}
        if(pos==-2)pos=static_cast<int64_t>(f.pos);
        if(pos<0||uint64_t(pos)+len>uint64_t(INT64_MAX))return Finish(iosb,invalid);
        if(!len)return Finish(iosb,0);
        ssize_t n;
        do{n=pread(f.fd,mem_.Base()+buf,len,static_cast<off_t>(pos));}while(n<0&&errno==EINTR);
        if(n<0)return Finish(iosb,0xc0000185u);
        f.pos=uint64_t(pos)+uint64_t(n);
        if(!f.partition1)disc_read_bytes.fetch_add(uint64_t(n),std::memory_order_relaxed);
        if(f.partition1)SaveLine("READ h="+Hex(h)+" leaf="+f.leaf+" offset="+std::to_string(pos)+" requested="+std::to_string(len)+
                                 " got="+std::to_string(n));
        return Finish(iosb,n?0:0xc0000011u,static_cast<uint32_t>(n));
    }
    uint32_t WriteMetadata(uint32_t h,uint32_t iosb,uint32_t buf,uint32_t len,uint32_t offset){
        if(!mem_.IsCommitted(iosb,8))return invalid;
        auto it=files_.find(h);
        if(it==files_.end())return Finish(iosb,bad_handle);
        auto& f=*it->second;
        if(!(f.metadata_write||f.save)||f.directory||!f.partition1)return Finish(iosb,denied);
        const uint64_t limit=f.save?kSaveFileLimit:kMetadataLimit;
        if(len>limit||!mem_.IsCommitted(buf,len))return Finish(iosb,invalid);
        int64_t pos=-2;
        if(offset){if(!mem_.IsCommitted(offset,8))return Finish(iosb,invalid);mem_.Read(offset,&pos,8);}
        if(pos==-2)pos=static_cast<int64_t>(f.pos);
        if(pos<0||uint64_t(pos)>limit-len)return Finish(iosb,invalid);
        struct stat st{};
        if(fstat(f.fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||
           st.st_nlink!=1||(st.st_mode&0022))return Finish(iosb,denied);
        uint32_t done=0;
        while(done<len){
            auto n=pwrite(f.fd,mem_.Base()+buf+done,len-done,static_cast<off_t>(pos+done));
            if(n<0&&errno==EINTR)continue;
            if(n<=0){f.pos=uint64_t(pos)+done;return Finish(iosb,0xc0000185u,done);}
            done+=uint32_t(n);
        }
        f.pos=uint64_t(pos)+done;f.written+=done;
        // head: first 4 bytes (the title's size header at offset 0); tail:
        // first 4 bytes of the last 20 (a block trailer when the write ends
        // a block). No other save bytes are logged.
        const uint8_t* written=mem_.Base()+buf;
        std::fprintf(stderr,"XBOX %s WRITE PASS bytes=%u offset=%llu head=%08X tail=%08X size_after=%lld\n",f.save?"SAVE":"TITLE METADATA",done,
            static_cast<unsigned long long>(pos),done>=4?Le32(written):0u,done>=20?Be32(written+done-20):0u,
            fstat(f.fd,&st)?-1LL:static_cast<long long>(st.st_size));
        return Finish(iosb,0,done);
    }
    // Xbox FILE_DIRECTORY_INFORMATION (ANSI/OCHAR name, offset 0x40).
    // One entry per call, as in the pinned XboxXBERecomp implementation.
    uint32_t QueryDirectory(uint32_t h,uint32_t iosb,uint32_t out,uint32_t len,
                            uint32_t cls,uint32_t mask,bool restart){
        if(!mem_.IsCommitted(iosb,8))return invalid;
        auto it=files_.find(h);
        if(it==files_.end()||!it->second->directory)return Finish(iosb,bad_handle);
        if(cls!=1)return Finish(iosb,0xc0000003u);
        auto& file=*it->second;
        if(!file.listed||restart){
            std::string pattern="*";
            if(mask&&(!Ansi(mask,pattern)||pattern.find_first_of("\\/:")!=std::string::npos))
                return Finish(iosb,invalid);
            std::vector<DirEntry> found;
            if(!List(file.fd,found,65536))return Finish(iosb,0xc0000185u);
            found.erase(std::remove_if(found.begin(),found.end(),[&](const auto& e){
                return !WildMatch(pattern,e.name);
            }),found.end());
            file.entries=std::move(found);file.next_entry=0;file.listed=true;
        }
        if(file.next_entry>=file.entries.size()){
            if(file.partition1)SaveLine("LIST h="+Hex(h)+" end after="+std::to_string(file.next_entry));
            return Finish(iosb,file.next_entry?0x80000006u:0xc000000fu);
        }
        const auto& entry=file.entries[file.next_entry];
        if(file.partition1)SaveLine("LIST h="+Hex(h)+" entry="+entry.name+" size="+std::to_string(entry.metadata.st_size));
        const auto need=uint32_t(64+entry.name.size());
        if(len<need)return Finish(iosb,small);
        if(!mem_.IsCommitted(out,need))return Finish(iosb,invalid);
        std::array<uint32_t,16> data{};
        auto put64=[&](unsigned i,uint64_t v){data[i]=uint32_t(v);data[i+1]=uint32_t(v>>32);};
        auto ticks=[](int64_t seconds){return seconds < -11644473600LL?0ull:uint64_t(seconds+11644473600LL)*10000000ull;};
        const auto& st=entry.metadata;
        put64(2,ticks(st.st_mtime));put64(4,ticks(st.st_atime));
        put64(6,ticks(st.st_mtime));put64(8,ticks(st.st_ctime));
        const bool directory=S_ISDIR(st.st_mode);
        const auto size=directory?0ull:uint64_t(st.st_size);
        put64(10,size);put64(12,(size+4095)&~uint64_t(4095));
        data[14]=Attributes(directory,file.partition1);data[15]=uint32_t(entry.name.size());
        mem_.Write(out,data.data(),64);mem_.Write(out+64,entry.name.data(),entry.name.size());
        ++file.next_entry;return Finish(iosb,0,need);
    }
    // Xbox FS_INFORMATION_CLASS layout from nxdk xboxkrnl.h.
    // The directory-backed partition exposes backing filesystem capacity
    // in Xbox-style 16 KiB units. It does not claim a mounted FATX image.
    uint32_t QueryVolume(uint32_t h,uint32_t iosb,uint32_t out,uint32_t len,uint32_t cls){
        if(!mem_.IsCommitted(iosb,8))return invalid;
        auto it=files_.find(h);if(it==files_.end())return Finish(iosb,bad_handle);
        const bool hdd=it->second->partition1;
        std::array<uint32_t,8> data{};
        auto put64=[&](unsigned i,uint64_t v){data[i]=uint32_t(v);data[i+1]=uint32_t(v>>32);};
        uint32_t need=0;
        switch(cls){
            case 3: // FileFsSizeInformation
            case 7: { // FileFsFullSizeInformation
                need=cls==3?24:32;
                if(len<need)return Finish(iosb,small);
                if(!hdd){
                    // Extracted data only: logical payload sectors, not the
                    // physical DVD image layout or host free storage.
                    if(!disc_units_){
                        size_t remaining=262144;uint64_t sectors=0;
                        if(root_<0||!MeasureDisc(root_,0,remaining,sectors))
                            return Finish(iosb,0xc0000185u);
                        disc_units_=sectors;
                        std::fprintf(stderr,"XBOX VOLUME SIZE disc logical_payload_sectors=%llu sector_bytes=2048 (read-only extracted files)\n",
                            static_cast<unsigned long long>(sectors));
                    }
                    put64(0,*disc_units_);
                    if(cls==7){data[6]=1;data[7]=2048;}
                    else {data[4]=1;data[5]=2048;}
                    break;
                }
                struct statvfs st{};
                if(fstatvfs(it->second->fd,&st))return Finish(iosb,0xc0000185u);
                const uint64_t block=st.f_frsize?st.f_frsize:st.f_bsize;
                if(!block)return Finish(iosb,invalid);
                auto units=[&](uint64_t n){
                    // Avoid overflow, including on unusually large host volumes.
                    if(n>std::numeric_limits<uint64_t>::max()/block)
                        return std::numeric_limits<uint64_t>::max()/16384;
                    return n*block/16384;
                };
                const auto total=units(st.f_blocks);
                const auto available=std::min(total,units(st.f_bavail));
                const auto actual=std::min(total,units(st.f_bfree));
                put64(0,total);put64(2,available);
                if(cls==7){put64(4,actual);data[6]=32;data[7]=512;}
                else {data[4]=32;data[5]=512;}
                const bool changed=total!=volume_total_||available!=volume_available_;
                volume_total_=total;volume_available_=available;
                if(changed)std::fprintf(stderr,"XBOX VOLUME SIZE partition1 total_units=%llu available_units=%llu unit_bytes=16384 (host backed; title save tree writable)\n",
                    static_cast<unsigned long long>(total),static_cast<unsigned long long>(available));
                break;
            }
            case 4: // FileFsDeviceInformation: virtual device, read-only
                need=8;data[0]=hdd?7u:2u;data[1]=hdd?2u:3u;break;
            default:return Finish(iosb,0xc0000003u); // STATUS_INVALID_INFO_CLASS
        }
        if(len<need)return Finish(iosb,small);
        if(!mem_.IsCommitted(out,need))return Finish(iosb,invalid);
        mem_.Write(out,data.data(),need);return Finish(iosb,0,need);
    }
    uint32_t Query(uint32_t h,uint32_t iosb,uint32_t out,uint32_t len,uint32_t cls){
        const auto status=QueryFile(h,iosb,out,len,cls);NoteSaveHandle(h,"QUERY",cls,status);return status;
    }
    uint32_t Set(uint32_t h,uint32_t iosb,uint32_t in,uint32_t len,uint32_t cls){
        const auto status=SetFile(h,iosb,in,len,cls);NoteSaveHandle(h,"SET",cls,status);return status;
    }
private:
    uint32_t QueryFile(uint32_t h,uint32_t iosb,uint32_t out,uint32_t len,uint32_t cls) {
        if(!mem_.IsCommitted(iosb,8))return invalid;
        auto it=files_.find(h);if(it==files_.end())return Finish(iosb,bad_handle);
        struct stat st{};if(fstat(it->second->fd,&st))return Finish(iosb,0xc0000185u);
        std::array<uint32_t,14> data{};
        auto put64=[&](unsigned i,uint64_t v){data[i]=uint32_t(v);data[i+1]=uint32_t(v>>32);};
        uint32_t need=0;const bool directory=it->second->directory;
        const auto size=directory?0ull:uint64_t(st.st_size);
        const auto time=uint64_t(int64_t(st.st_mtime)+11644473600LL)*10000000;
        // Handle queries keep their historical disc answer (NORMAL files).
        const uint32_t attributes=it->second->partition1?Attributes(directory,true):(directory?0x11u:0x80u);
        switch(cls) {
            case 4:need=40;for(unsigned i=0;i<8;i+=2)put64(i,time);data[8]=attributes;break;
            case 5:need=24;put64(0,(size+4095)&~uint64_t(4095));put64(2,size);data[4]=1;data[5]=directory?0x100:0;break;
            case 14:if(directory)return Finish(iosb,invalid);need=8;put64(0,it->second->pos);break;
            case 34:need=56;for(unsigned i=0;i<8;i+=2)put64(i,time);
                put64(8,(size+4095)&~uint64_t(4095));put64(10,size);data[12]=attributes;break;
            default:return Finish(iosb,invalid);
        }
        if(len<need)return Finish(iosb,small);
        if(!mem_.IsCommitted(out,need))return Finish(iosb,invalid);
        mem_.Write(out,data.data(),need);return Finish(iosb,0,need);
    }
    uint32_t SetFile(uint32_t h,uint32_t iosb,uint32_t in,uint32_t len,uint32_t cls) {
        if(!mem_.IsCommitted(iosb,8))return invalid;
        auto it=files_.find(h);if(it==files_.end())return Finish(iosb,bad_handle);
        if(it->second->save&&cls!=14){
            auto& f=*it->second;
            switch(cls){
                case 13:{ // FileDispositionInformation: BOOLEAN DeleteFile
                    if(len<1||!mem_.IsCommitted(in,1))return Finish(iosb,invalid);
                    uint8_t del=0;mem_.Read(in,&del,1);
                    if(del&&f.directory){
                        std::vector<DirEntry> entries;
                        if(!List(f.fd,entries,65536))return Finish(iosb,0xc0000185u);
                        if(!entries.empty())return Finish(iosb,0xc0000101u); // DIRECTORY_NOT_EMPTY
                    }
                    f.delete_on_close=del!=0;return Finish(iosb,0);
                }
                case 19: // FileAllocationInformation: no preallocation on the host
                case 20:{ // FileEndOfFileInformation
                    if(f.directory||len<8||!mem_.IsCommitted(in,8))return Finish(iosb,invalid);
                    int64_t size;mem_.Read(in,&size,8);
                    if(size<0||uint64_t(size)>kSaveFileLimit)return Finish(iosb,invalid);
                    if(cls==20&&ftruncate(f.fd,static_cast<off_t>(size)))return Finish(iosb,0xc0000185u);
                    return Finish(iosb,0);
                }
                case 4: // FileBasicInformation: times/attributes are not stored by the host tree
                    return Finish(iosb,0);
                default:return Finish(iosb,denied);
            }
        }
        if(cls!=14)return Finish(iosb,denied);
        if(it->second->directory)return Finish(iosb,invalid);
        if(len<8||!mem_.IsCommitted(in,8))return Finish(iosb,invalid);
        int64_t pos;mem_.Read(in,&pos,8);
        if(pos<0)return Finish(iosb,invalid);
        it->second->pos=static_cast<uint64_t>(pos);return Finish(iosb,0);
    }
};
}
