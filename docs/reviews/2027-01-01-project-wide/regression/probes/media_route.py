"""Exercise only the production catalog enumeration and selection branches. No audio library is linked."""
from pathlib import Path
import subprocess,tempfile,os
def src(ref,path):
    return subprocess.check_output(['git','show',ref+':src/audio/'+path],text=True)
fake=r'''
#include <algorithm>
#include <array>
#include <string>
#include <vector>
#include <optional>
#include <cstdint>
#include <map>
#include <cstdio>
struct PaDeviceInfo {const char *name; int hostApi=0,maxOutputChannels=2; double defaultLowOutputLatency=0,defaultSampleRate=44100;};
struct PaHostApiInfo {int type=7; const char* name="Test";};
struct PaStreamParameters {int device,channelCount,sampleFormat;double suggestedLatency;};
using PaDeviceIndex=int;
struct NativeBufferFrameLimits {};
constexpr int paNoDevice=-1,kOutputChannels=2,paInt16=0,paFormatIsSupported=0;
auto SelectPortAudioBufferFrameOptions(auto a, auto) {return std::vector<std::uint32_t>(a.begin(),a.end());}
int Pa_GetDeviceCount(){return 2;}
int Pa_GetDefaultOutputDevice(){return 0;} // held until PortAudio reinitializes
const PaDeviceInfo* Pa_GetDeviceInfo(int i){static const PaDeviceInfo d[]={{"A"},{"B"}};return d+i;}
const PaHostApiInfo* Pa_GetHostApiInfo(int){static const PaHostApiInfo h;return &h;}
int Pa_IsFormatSupported(auto,auto,double){return 0;}
namespace stable_hash {std::string hex64(std::string s){return s;} std::string fnv1a64(std::string s){return s;}}
struct Catalog{int streams=1;std::string session="test";std::map<std::string,std::vector<std::uint32_t>> rates;};
Catalog& portAudioCatalog(){static Catalog c;return c;}
namespace portaudio_endpoints {
constexpr int nativeHost=7;
int current=0;
struct Endpoint{std::string key,name,address;bool isDefault;};
std::optional<std::vector<Endpoint>> snapshot(){return std::vector<Endpoint>{{"device-a","A","A",current==0},{"device-b","B","B",current==1}};}
std::string address(int,std::string s){return s;}
std::string identifier(std::string s){return s;}
}
'''
manager=r'''
#include <functional>
namespace i18n {using Text=std::string; Text message(const char* s){return s;}}
using Volumes=int;
namespace player_settings {struct AudioSettings {std::string outputDeviceId; uint32_t requestedSampleRate=48000,requestedBufferFrames=0;bool monoAudio=false;};}
Volumes volumesFrom(auto){return 0;}
bool sameVolumes(int,int){return true;}
void updateVolumeFields(auto&,int){}
void appendMessage(std::string& a,std::string b){a+=b;}
template<typename T> bool contains(const std::vector<T>&v,const T&t){return std::find(v.begin(),v.end(),t)!=v.end();}
struct PlaybackSnapshot{bool active=true,valid=true;};
struct Playback{PlaybackSnapshot suspendAndDrain(){return {};}void leavePlaybackStopped(){} bool restorePlayback(auto,std::string&){return true;}};
enum class ApplyStatus{Applied,Unsupported,FailedStopped,FailedRolledBack};
struct ApplyResult{ApplyStatus status;RuntimeState effective;bool playbackResumed=false;std::string message;};
struct ApplicationAudio{
  RuntimeState previousState; Capabilities caps;
  std::function<int(StreamRequest)> choose;
  std::string opened;
  int live=0;
  RuntimeState runtimeState(){return previousState;}
  Capabilities capabilities(){return caps;}
  void setVolumes(int){}void setMonoAudio(bool){}
  bool restart(const StreamRequest& request,std::string&){int target=choose(request);opened+=char('A'+target);live=target==0?0:-1;return live>=0;}
  bool restore(const RuntimeState& previous,std::string&error);
};
struct AudioDeviceManager{
 ApplicationAudio runtime_;Playback playback_;
 player_settings::AudioSettings lastWorkingSettings_; int appliedVolumes_=0;
 ApplyResult apply(const player_settings::AudioSettings&);
 ApplyResult applyMixer(const player_settings::AudioSettings&);
 ApplyResult rollback(const RuntimeState&,const PlaybackSnapshot&,i18n::Text);
 ApplyResult remember(ApplyResult r){return r;}
 bool validateRequest(const StreamRequest&,const Capabilities&,i18n::Text&)const;
};
'''
def extract(s,key):
    start=s.index(key)
    return s[start:s.index('\n}',start)+2]
with tempfile.TemporaryDirectory() as p:
  for ref in ('cec7b762','62287429'):
    h=src(ref,'AudioBackend.h')
    s=src(ref,'AudioBackend.cpp')
    code=fake+h[h.index('struct DeviceInfo {'):h.index('using RenderCallback')]+s[s.index('struct PortAudioDeviceRecord {'):s.index('class PortAudioStream final')]
    m=src(ref,'AudioDeviceManager.cpp')
    code+=manager+extract(m,'StreamRequest requestFrom(')+extract(src(ref,'ApplicationAudio.cpp'),'bool ApplicationAudio::restore(')
    if ref=='62287429':code+=extract(m,'ApplyResult\nAudioDeviceManager::applyMixer(')
    code+=extract(m,'ApplyResult\nAudioDeviceManager::apply(')+extract(m,'bool AudioDeviceManager::validateRequest(')+extract(m,'ApplyResult AudioDeviceManager::rollback(')
    code+='\nint main(){StreamRequest request;\n'
    if ref=='cec7b762':
      code+='const auto devices_ = enumeratePortAudioDevices();\n'
    code+='auto select = [&](){\n'
    if ref=='62287429':
      code+='const auto devices = enumeratePortAudioDevices(false);\n'
    a=s.index('const PortAudioDeviceRecord *selected = nullptr;',s.index('class PortAudioFactory final'))
    code+=s[a:s.index('if (selected == nullptr',a)]
    code+='''
      return selected->index;
    };
    int shared=select();int first=select();portaudio_endpoints::current=1;int next=select();
    std::printf("shared=%d preview before=%d preview after default swap=%d\\n",shared,first,next);
    AudioDeviceManager m;auto &r=m.runtime_;
    r.previousState.request.sampleRate=48000;
    r.choose=[&](StreamRequest req){request=req;return select();};
    r.caps={true,true,true,{}};
    '''
    if ref=='62287429':
        code+='r.previousState.activeDeviceId="device-a";for(auto &d:enumeratePortAudioDevices(true))r.caps.outputDevices.push_back(d.info);'
    else:
        code+='for(auto &d:devices_)r.caps.outputDevices.push_back(d.info);'
    code+='''auto result=m.apply({});
    std::printf("reapply default 48k, B rejects all opens: attempts=%s live=%d status=%s\\n",r.opened.c_str(),r.live,result.status==ApplyStatus::Applied?"Applied":result.status==ApplyStatus::FailedStopped?"FailedStopped":"other");
    }'''
    exe=str(Path(p)/'probe')
    subprocess.run(['clang++','-std=c++20','-x','c++','-','-o',exe],input=code,text=True,env=dict(os.environ,TMPDIR=p),check=True)
    print(ref,flush=True);subprocess.run([exe],cwd=p,check=True)
