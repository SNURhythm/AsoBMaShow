"""Selected production queue/scene methods, in-memory stand-in for repository and no native output."""
from pathlib import Path
import subprocess, tempfile, os
def src(ref,path):
    return subprocess.check_output(['git','show',ref+':src/'+path], text=True)
def extract(s,key):
    st=s.index(key)
    return s[st:s.index('\n}',st)+2]
fake=r'''
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <optional>
#include <mutex>
#include <filesystem>
#include <unordered_set>
#include <cassert>
namespace bms_parser {struct ChartMeta{std::string BmsPath; int RandomValues=0;};}
'''
decl=r'''
using namespace music_playlist;
struct MusicPlayerStateRecord {int queueSourcePlaylistId=0,repeatMode=0,queueCursorIndex=-1; std::string queueDisplayName;};
struct Store{
 std::string db;
 bool fail=false;
 bool SaveNowPlayingState(const std::vector<bms_parser::ChartMeta>& c,MusicPlayerStateRecord) {
   if(fail)return false;
   db.clear();for(auto&m:c)db+=m.BmsPath;return true;
 }
 bool AppendNowPlayingTrack(const bms_parser::ChartMeta&t,MusicPlayerStateRecord){if(fail)return false;db+=t.BmsPath;return true;}
};
namespace music_preparation {struct PreparedMusic {int randomValues=0;long long durationMicros=0;};}
namespace i18n {std::string tr(const char* s){return s;}}
bool isNowPlayingPlaylistId(int id){return id==0;}
struct MusicPlayerService {
 mutable std::mutex stateMutex;
 MusicQueue queue;
 std::optional<MusicTrack> loadedTrack,pendingSelection;
 std::vector<MusicTrack> sessionPersistentQueueTracks;
 bool sessionOnlyQueueOrder=false;
 bool clubMode=false;
 void PersistQueueCursorLocked(){}
 void CommitPlaybackTrackLocked(MusicTrack,music_preparation::PreparedMusic&,bool);
 MusicPlayerStateRecord persistedState;
 Store repository;
 struct Status{bool loaded;};
 Status PlaybackState(){return {bool(loadedTrack)};}
 bool EnsureRepositoryReadyLocked(std::string&){return true;}
 void SyncNativeQueueLocked(){}
 int repeatModeToRecordValue(QueueRepeatMode m){return int(m);}
 std::optional<MusicTrack> CurrentTrackSnapshot() const;
 MusicQueueSnapshot QueueSnapshot() const;
 void SetNowPlaying(std::vector<MusicTrack>,std::size_t);
 bool AppendToQueue(const MusicTrack&,std::size_t,std::string,std::string&);
#ifdef HEADCASE
 void SetPlaylist(std::vector<MusicTrack>,std::size_t,std::string,int=0);
 void SetPlaylistAfterCurrentRemoved(std::vector<MusicTrack>,std::size_t,std::string,int=0);
 bool PersistQueueTracksLocked(int=0);
#else
 void SetPlaylist(std::vector<MusicTrack>,std::size_t,std::string);
 void SetPlaylistAfterCurrentRemoved(std::vector<MusicTrack>,std::size_t,std::string);
 void PersistQueueTracksLocked();
 void PersistQueueTracksLocked(const std::vector<MusicTrack>&,bool);
#endif
};
struct MusicPlayerScene {
 int selectedPlaylistId=3,selectedPlaylistIndex=2,pendingClearPlaylistId=0;
 bool selectedPlaylistIsActiveQueue(){return false;}
 std::optional<MusicTrack> selectedPlaylistTrack(){return playlistTracks.at(selectedPlaylistIndex);}
 void selectPlaylistTrack(int){}
 void removePlaylistTrack();
 struct Context{MusicPlayerService musicPlayer;} context;
 std::vector<MusicTrack> playlistTracks;
 std::string selectedPlaylistName(){return "Example";}
 void setStatus(std::string){}
 void refreshActiveQueueList(bool){}
 void syncActiveQueueAfterPlaylistEdit(bool,const std::optional<MusicTrack>&,int,std::optional<int>={},std::optional<int>={});
 void replaceNowPlaying(std::vector<MusicTrack>,int,const std::string&);
};
'''.replace('>={}', '> = {}')
main=r'''
MusicTrack song(char ch){MusicTrack t;t.trackId=t.chartId=t.representativeChart.BmsPath=std::string(1,ch);t.storedItemId=ch;return t;}
int main(){
 MusicPlayerScene sc;auto&s=sc.context.musicPlayer;auto&raw=sc.playlistTracks;
 for(char c:std::string("ABCD"))raw.push_back(song(c));
 s.SetPlaylist(raw,0,"Example"
#ifdef HEADCASE
 ,3
#endif
 );
 s.loadedTrack=*s.queue.Current();
 std::swap(raw[2],raw[3]);
 sc.syncActiveQueueAfterPlaylistEdit(true,s.CurrentTrackSnapshot(),2);
 auto visible=s.QueueSnapshot().tracks;std::swap(visible[2],visible[3]);
 sc.replaceNowPlaying(visible,2,"");
 auto snap=s.QueueSnapshot();
 std::printf("named then now playing: order=%s loaded=%s cursor=%d detachedNext=%d next=%s\n",s.repository.db.c_str(),s.loadedTrack->trackId.c_str(),int(snap.currentIndex.value_or(-1)),int(snap.detachedCurrentNextIndex.value_or(-1)),s.queue.PeekNext()->trackId.c_str());
 MusicPlayerScene pending;auto&r=pending.context.musicPlayer;pending.selectedPlaylistId=0;
 r.SetNowPlaying({song('A'),song('B'),song('C'),song('D')},0);
 r.loadedTrack=*r.queue.Current();auto c=r.queue.Tracks()[2];
#ifdef HEADCASE
 r.pendingSelection=c;
#else
 r.SetNowPlaying(r.queue.Tracks(),2);
#endif
 pending.playlistTracks=r.queue.Tracks();
 pending.removePlaylistTrack();
#ifdef HEADCASE
 r.pendingSelection.reset();music_preparation::PreparedMusic done;r.CommitPlaybackTrackLocked(c,done,false);
#else
 r.loadedTrack=c;
#endif
 auto end=r.QueueSnapshot();
 std::printf("remove preparing C: order=%s loaded=%s cursor=%d detachedNext=%d next=%s\n",r.repository.db.c_str(),r.loadedTrack->trackId.c_str(),int(end.currentIndex.value_or(-1)),int(end.detachedCurrentNextIndex.value_or(-1)),r.queue.PeekNext()->trackId.c_str());
 MusicPlayerService u;std::string error;
 u.SetNowPlaying({song('A'),song('B')},0);
 u.repository.fail=true;
 u.SetNowPlaying({song('A')},0);
 u.repository.fail=false;
 bool ok=u.AppendToQueue(song('C'),0,"Now Playing",error);
 std::string ui;for(auto&t:u.queue.Tracks())ui+=t.trackId;
 std::printf("one rejected rewrite, append: ok=%d ui=%s persisted=%s\n",int(ok),ui.c_str(),u.repository.db.c_str());
}
'''
with tempfile.TemporaryDirectory() as p:
  for ref in ['cec7b762','62287429']:
    h=src(ref,'audio/MusicPlaylist.h')
    q=src(ref,'audio/MusicPlaylist.cpp')
    s=src(ref,'audio/MusicPlayerService.cpp')
    a=src(ref,'scene/MusicPlayerScene.cpp')
    code=fake+h[h.index('namespace music_playlist'):h.index('std::string TrackIdForChart')]+h[h.index('class MusicQueue'):]
    code+='\nnamespace music_playlist {\n'+extract(q,'bool SameTrackIdentity(')+extract(q,'std::optional<std::size_t> FindTrackIndex(')+q[q.index('void MusicQueue::'):]
    code+=decl+s[s.index('void MusicPlayerService::SetNowPlaying('):s.index('bool MusicPlayerService::ShuffleQueue(')]
    code+=s[s.index('MusicPlayerService::PersistQueueTracksLocked(')-5:s.index('void MusicPlayerService::PersistQueueCursorLocked()')]
    code+='std::optional<music_playlist::MusicTrack> '+extract(s,'MusicPlayerService::CurrentTrackSnapshot() const')
    code+=extract(s,'music_playlist::MusicQueueSnapshot MusicPlayerService::QueueSnapshot() const')
    code+=extract(a,'int adjustedDetachedNextIndex(')
    remove=extract(a,'void MusicPlayerScene::removePlaylistTrack()')
    code+=remove[:remove.index('  std::string errorMessage;')]+'}\n'
    if ref=='62287429': code+=extract(s,'void MusicPlayerService::CommitPlaybackTrackLocked(')
    code+='\n'.join(extract(a,key) for key in ['void MusicPlayerScene::syncActiveQueueAfterPlaylistEdit(', 'void MusicPlayerScene::replaceNowPlaying('])+main
    exe=str(Path(p)/'t')
    subprocess.run(['clang++','-std=c++20','-DHEADCASE' if ref=='62287429' else '-DOLDCASE','-x','c++','-','-o',exe],input=code,text=True,env=dict(os.environ,TMPDIR=p),check=True)
    print(ref,flush=True)
    subprocess.run([exe],cwd=p,check=True)
