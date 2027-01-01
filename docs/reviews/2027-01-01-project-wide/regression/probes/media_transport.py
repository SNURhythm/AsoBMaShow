"""Compile three short service methods using only the C++ standard library and fake, silent transport.
Run from the checkout with python3 -B.
"""
from pathlib import Path
import subprocess, tempfile, os
def source(ref):
    return subprocess.check_output(['git','show',ref+':src/audio/MusicPlayerService.cpp']).decode()
def extract(s,key):
    st=s.index(key)
    return s[st:s.index('\n}',st)+2]
fake=r'''
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <optional>
#include <mutex>
#include <thread>
#include <utility>
#include <cassert>
namespace i18n {using Text=std::string; Text message(const char*s){return s;}}
namespace music_playlist {
struct MusicTrack {char representativeChart='A'; long long durationMicros=0;};
struct M{char name;long long durationMicros=0;};
M MakeNativeMetadata(MusicTrack t){return {t.representativeChart};}
}
namespace music_preparation {
struct PreparedMusic{bool success; int stream; std::string message; long long durationMicros;};
PreparedMusic PrepareMusicForPlayback(char track,bool,bool){return {track!='X',track,{},100};}
}
namespace native_music_player {
enum class ControlEvent{Previous,Next,Finished};
struct Event{ControlEvent event=ControlEvent::Finished;};
enum class PlaybackIntent{Play,Pause,Stop};
struct State{bool loaded=true,playing=false;char name='A';};
State state;
bool deny=false; bool handoff=false;
State GetState(){return state;}
bool LoadStream(int,hypothetical_metadata m,std::string&){state={true,false,m.name};return true;}
bool Play(std::string&e){if(deny){e="focus denied";return false;} return state.playing=state.loaded;}
bool Pause(std::string&){handoff=false;state.playing=false;return true;}
bool Stop(std::string&e){return Pause(e);}
bool SetPlaybackRate(int,std::string&){return true;}
PlaybackIntent RequestedPlaybackIntent(){return PlaybackIntent::Play;}
bool ApplyPlaybackIntent(std::string&e){return Play(e);}
void SetPlaybackIntent(PlaybackIntent){}
std::vector<std::string> DrainPlaybackErrors(){return {};}
bool IsCurrentControlMessage(Event){return true;}
#ifdef HEADCASE
std::vector<Event> DrainControlEvents(){return {{}};}
#else
std::vector<ControlEvent> DrainControlEvents(){return {ControlEvent::Finished};}
#endif
}
class MusicPlayerService {
public:
  std::mutex playbackAdmissionMutex,stateMutex;
  enum class PlaybackRequest{Next,Previous};
  bool storageMaintenance=false,stopping=false,renderCancelled=false;
  int playbackRate=1;
  std::atomic_uint64_t playbackRequestRevision{1};
  std::optional<music_playlist::MusicTrack> loadedTrack=music_playlist::MusicTrack{'A'},pendingSelection;
  // Last item, repeat off -> no successor.
  bool StartPlaybackAsyncAdmitted(PlaybackRequest,i18n::Text&,i18n::Text){return false;}
  bool PlayNextAsync(i18n::Text&,i18n::Text={}){return false;}
  bool PlayPreviousAsync(i18n::Text&){return false;}
  void EnsureNativeControlEventPump(){}
  void SyncNativeQueueLocked(){}
  void CommitPlaybackTrackLocked(music_playlist::MusicTrack t,music_preparation::PreparedMusic&,bool){loadedTrack=t;}
  void PublishNativeControlStatus(i18n::Text){}
  bool ProcessNativeControlEvents(i18n::Text&);
  void PlaybackWorker(music_playlist::MusicTrack,std::uint64_t,bool,i18n::Text,const std::stop_token&);
  bool Resume(std::string&);
};
'''.replace('hypothetical_metadata','music_playlist::M')
main=r'''
int main(){
  using namespace native_music_player;
  MusicPlayerService s;
  std::string status;
  assert(s.ProcessNativeControlEvents(status));
  assert(state.loaded && !state.playing);
  bool ok=s.Resume(status);
  std::printf("end-of-queue: native.loaded=%d resume=%d playing=%d status=%s\n",int(state.loaded),int(ok),int(state.playing),status.c_str());
  MusicPlayerService ended;
  state={true,false,'A'}; handoff=true;
  ended.PlaybackWorker({'X'},1,false,{},std::stop_token{});
  std::printf("preparation failure after EOF: handoff=%d native.loaded=%d playing=%d\n",int(handoff),int(state.loaded),int(state.playing));
  MusicPlayerService t;
  state={true,false,'A'}; // paused A, B loads instead, then audio focus denied
  deny=true;
  t.PlaybackWorker({'B'},1,false,{},std::stop_token{});
  deny=false;
  status.clear();
  ok=t.Resume(status);
  std::printf("handoff: native=%c retainedLoadedTrack=%c resume=%d playing=%d\n",state.name,t.loadedTrack?t.loadedTrack->representativeChart:'-',int(ok),int(state.playing));
}
'''
with tempfile.TemporaryDirectory() as p:
    for ref in ['cec7b762','62287429']:
        s=source(ref)
        code=fake+'\n'.join(extract(s,name) for name in ['bool MusicPlayerService::ProcessNativeControlEvents(\n    i18n::Text','bool MusicPlayerService::Resume(','void MusicPlayerService::PlaybackWorker('])+main
        exe=str(Path(p)/'t')
        subprocess.run(['clang++','-std=c++20', '-DHEADCASE' if ref=='62287429' else '-DOLDCASE', '-x','c++','-','-o',exe],input=code,text=True,env=dict(os.environ, TMPDIR=p),check=True)
        print(ref,flush=True)
        subprocess.run([exe],cwd=p,check=True)
