"""No actual devices or mounts. Run git-show headers on small files inside a private temporary child directory.
Inject a second euid *comparison* and a rejected hard link. Only this test subprocess has a 1024-byte file-size soft limit.
"""
from pathlib import Path
import subprocess,tempfile,os
def src(path):
    return subprocess.check_output(['git','show','62287429:src/'+path],text=True).replace('#pragma once','')
prefix=r'''
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <cassert>
namespace fs=std::filesystem;
static bool secondOwner=false;
static uid_t simulatedReader(){return ::geteuid()+(secondOwner?1:0);}
void unsupportedLink(const fs::path&,const fs::path&,std::error_code& ec){ec=std::make_error_code(std::errc::operation_not_supported);}
'''
stubs=r'''
namespace uuid{
std::string generateV4(){return "a50b0000-0000-4000-8000-000000000000";}
bool isCanonicalLowerV4(std::string_view s)noexcept{return s==generateV4();}
}
namespace atomic_file{
Operations defaultOperations(){
 return {.writeAndSync=[](const fs::path&p,std::span<const std::byte>,std::string&){return bool(std::ofstream(p));}};
}
}
'''
main=r'''
int main(){
  using replay_video_export::ExportWorkspace;
  fs::create_directory("cache");
  fs::create_directory("out");
  std::string msg;
  {ExportWorkspace first;assert(first.begin("cache","out","A",msg));}
  secondOwner=true;
  {ExportWorkspace other;bool ok=other.begin("cache","out","B",msg);std::printf("different uid test: root survives=%d result=%d error=%s\n",int(fs::exists("cache/AsoBMaShowVideoExport")),int(ok),msg.c_str());}
  secondOwner=false;
  {rendering::ImageExportPath png("out/test.png");assert(!png.path().empty());
   std::ofstream(png.temporaryFile())<<"test";
   std::error_code error;bool ok=png.publish(error);
   std::printf("non-Apple desktop branch, no hard links: png=%d error=%s\n",int(ok),error.message().c_str());}
  msg.clear();
  {ExportWorkspace job;assert(job.begin("cache","out","C",msg));
   std::ofstream(job.moviePath())<<std::string(4096,'a');
   std::signal(SIGXFSZ,SIG_IGN);
   rlimit r;assert(getrlimit(RLIMIT_FSIZE,&r)==0);const auto saved=r;r.rlim_cur=1024;assert(setrlimit(RLIMIT_FSIZE,&r)==0);
   bool ok=job.publish(msg);
   assert(setrlimit(RLIMIT_FSIZE,&saved)==0);
   std::printf("movie, no hard links + size cap: result=%d error=%s\n",int(ok),msg.c_str());}
  std::printf("after cleanup: out/C.mp4 exists=%d bytes=%lld of 4096\n",int(fs::exists("out/C.mp4")),fs::exists("out/C.mp4")?(long long)fs::file_size("out/C.mp4"):-1LL);
}
'''
h=src('replay/ReplayExportWorkspace.h').replace('#include "../AtomicFile.h"','').replace('#include "../Uuid.h"','').replace('::geteuid()','simulatedReader()').replace('fs::create_hard_link(', 'unsupportedLink(')
png=src('rendering/ImageExportPath.h').replace('#elif defined(__APPLE__)','#elif 0').replace('std::filesystem::create_hard_link(', 'unsupportedLink(')
with tempfile.TemporaryDirectory() as p:
    exe=str(Path(p)/'probe')
    code=prefix+src('AtomicFile.h')+src('Uuid.h')+stubs+h+png+main
    subprocess.run(['clang++','-std=c++20','-x','c++','-','-o',exe],input=code,text=True,env=dict(os.environ,TMPDIR=p),check=True)
    subprocess.run([exe],cwd=p,check=True)
