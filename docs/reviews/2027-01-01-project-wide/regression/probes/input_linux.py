"""Exercise the actual run() loop on a deterministic fake poll/read/X11 timeline."""
import pathlib, subprocess, tempfile
def show(rev,name):
    return subprocess.check_output(["git","show",rev+":src/input/"+name],text=True)
prefix=r'''
#include "InputTimestamp.h"
#include <array>
#include <atomic>
#include <cerrno>
#include <iostream>
#include <vector>
#include <mutex>
constexpr int EV_SYN=0,EV_KEY=1,SYN_DROPPED=3, POLLIN=1,POLLERR=8,POLLHUP=16,POLLNVAL=32;
using Window=int; using Display=int;
constexpr int None=0;
constexpr int linux_scancode_table[]={SDL_SCANCODE_S,SDL_SCANCODE_W};
struct pollfd{int fd;int events;int revents;};
struct input_event{unsigned input_event_sec,input_event_usec,type,code; int value;};
struct Fake {
    std::vector<int> fds_{0,1};
    int monitor_=2, step=0, scenario=0;
    std::atomic_bool running_=true;
    std::atomic<Window> window_{1};
    std::mutex lifecycleMutex_;
    uint64_t claimTimestampMicros_=0, now=0;
    bool claimed_=false;
    NativeKeyboardInputState keys_{[&](auto e){
        if(e.control.index==SDL_SCANCODE_S)std::cout<<e.timestampMicros<<(e.normalizedValue?"+ ":"- ");
    }};
    std::array<std::vector<input_event>,2> queue;
    void add(int device,unsigned t,int down,unsigned code=0){queue.at(device).push_back({0,t,EV_KEY,code,down});}
    void claim(uint64_t time){claimed_=true;claimTimestampMicros_=time;keys_.setClaimed(true,time);}
    void fallback(){std::abort();}
    void fallbackLocked(){std::abort();}
    uint64_t steadyMicros(){return now;}
    void XGetInputFocus(Display*,Window *w,int*){
        *w=(scenario>=2 && step==1)?2:1;
        // Both events arrive during the round trip, after readiness was sampled.
        if(scenario==1 && step==2){add(0,10000,0);add(1,11000,1);}
    }
    int poll(pollfd *fds,size_t n,int) {
        ++step;
        if(scenario<2) {
            if(step==1){claim(100);add(0,1000,1);now=1200;}
            if(step==2){
                add(1,9500,1,1);
                if(scenario==0){add(0,10000,0);add(1,11000,1);}
                now=11500;
            }
            if(step==3)now=12000;
            if(step==4){add(1,20000,0);now=20200;running_=false;}
        }else{
            // Unclaimed and away. A key on the other app exposes focus loss.
            if(step==1){add(0,100,1,1);add(0,150,0,1);now=200;}
            // Window already focused via mouse, no further key until the first gameplay press.
            if(step>=2 && step<=51)now=200+(step-1)*10000;
            if(step==52){claim(501000);now=510200;if(scenario==3){add(0,503000,1);now=503500;}}
            if(step==53){if(scenario==2)add(0,513000,1);now=513500;}
            if(step==54){add(0,520000,0);now=520100;running_=false;}
        }
        int result=0;
        for(unsigned i=0;i<n;++i){
            fds[i].revents=(i<2 && !queue[i].empty())?POLLIN:0;
            if(fds[i].revents)++result;
        }
        return result;
    }
    ssize_t read(int fd,input_event *events,size_t n){
        auto &q=queue.at(fd);
        if(q.empty()){errno=EAGAIN;return -1;}
        auto bytes=q.size()*sizeof(input_event);
        if(bytes>n)std::abort();
        std::copy(q.begin(),q.end(),events);q.clear();return bytes;
    }
'''
ending=r'''
};
int main(){
    int index=0;
    for(auto label:{"both fds ready","other fd ready after poll","focus restored, post-claim timeout","focus restored, no post-claim timeout"}){
        Fake f; f.scenario=index++;std::cout<<label<<" S=[";
        f.run(nullptr,{});std::cout<<"]\n";
    }
}
'''
for rev in ["cec7b762","62287429"]:
    print(rev,flush=True)
    backend=show(rev,"LinuxRealtimeKeyboardBackend.cpp")
    loop=backend[backend.index("  void run(Display"):backend.index("  std::atomic<Window> window_")]
    source=show(rev,"NativeKeyboardInputState.h").replace("#pragma once","")+prefix+loop+ending
    with tempfile.TemporaryDirectory() as d:
        out=pathlib.Path(d)/"probe"
        subprocess.run(["clang++","-std=c++20","-Isrc/input","-ISDL/include","-x","c++","-","-o",str(out)],input=source,text=True,check=True)
        subprocess.run([out],check=True)
