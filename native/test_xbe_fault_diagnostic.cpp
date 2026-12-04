#include "xbe_fault_diagnostic.h"
#include "xbox_guest_address_space.h"
#include <cassert>
#include <string>
#include <sys/wait.h>
using namespace hulkpocket;
int main() {
    XboxGuestAddressSpace mem;
    int fd[2];assert(pipe(fd)==0);
    auto pid=fork();assert(pid>=0);
    if(pid==0){
        close(fd[0]);assert(dup2(fd[1],STDERR_FILENO)>=0);close(fd[1]);
        GuestFaultStack stack;
        InstallGuestFaultHandler(mem.Base());
        fault_ordinal=277;fault_thread=0x100;
        volatile auto* ptr=mem.Base()+0x08003000;
        *ptr=1;
        _exit(1);
    }
    close(fd[1]);char buf[512];std::string log;
    ssize_t n;
    while((n=read(fd[0],buf,sizeof(buf)))>0)log.append(buf,static_cast<size_t>(n));
    close(fd[0]);int status=0;assert(waitpid(pid,&status,0)==pid);
    assert(WIFEXITED(status)&&WEXITSTATUS(status)==128+SIGSEGV);
    assert(log.find("guest_address=0x0000000008003000")!=std::string::npos);
    assert(log.find("last_kernel=0x0000000000000115")!=std::string::npos);
    assert(pipe(fd)==0);
    pid=fork();assert(pid>=0);
    if(pid==0){
        close(fd[0]);assert(dup2(fd[1],STDERR_FILENO)>=0);close(fd[1]);
        GuestFaultStack stack;
        InstallGuestFaultHandler(mem.Base());
        fault_ordinal=181;fault_thread=0x100;fault_return=0x20a000;
        raise(SIGALRM);_exit(1);
    }
    close(fd[1]);log.clear();
    while((n=read(fd[0],buf,sizeof(buf)))>0)log.append(buf,static_cast<size_t>(n));
    close(fd[0]);assert(waitpid(pid,&status,0)==pid);
    assert(WIFEXITED(status)&&WEXITSTATUS(status)==128+SIGALRM);
    assert(log.find("Guest watchdog timeout")!=std::string::npos);
    assert(log.find("last_kernel=0x00000000000000B5")!=std::string::npos);
    assert(log.find("last_return=0x000000000020A000")!=std::string::npos);
    // Android preview mode: the fault lines also reach a pre-opened note file
    // and the previous handler (here SIG_DFL) runs, so the process dies by the
    // signal itself (the system crash handler would record a tombstone).
    char note_path[]="/tmp/hulk-fault-note-XXXXXX";
    int note=mkstemp(note_path);assert(note>=0);
    assert(pipe(fd)==0);
    pid=fork();assert(pid>=0);
    if(pid==0){
        close(fd[0]);assert(dup2(fd[1],STDERR_FILENO)>=0);close(fd[1]);
        GuestFaultStack stack;
        InstallGuestFaultHandler(mem.Base());
        fault_note_fd=note;fault_chain_previous=true;
        fault_ordinal=190;fault_thread=0x100;
        volatile auto* ptr=mem.Base()+0x08004000;
        *ptr=1;
        _exit(1);
    }
    close(fd[1]);log.clear();
    while((n=read(fd[0],buf,sizeof(buf)))>0)log.append(buf,static_cast<size_t>(n));
    close(fd[0]);assert(waitpid(pid,&status,0)==pid);
    assert(WIFSIGNALED(status)&&WTERMSIG(status)==SIGSEGV);
    assert(log.find("guest_address=0x0000000008004000")!=std::string::npos);
    std::string written;lseek(note,0,SEEK_SET);
    while((n=read(note,buf,sizeof(buf)))>0)written.append(buf,static_cast<size_t>(n));
    close(note);unlink(note_path);
    assert(written.find("guest_address=0x0000000008004000")!=std::string::npos);
    assert(written.find("last_kernel=0x00000000000000BE")!=std::string::npos);
}
