from contextlib import chdir
from tempfile import TemporaryDirectory
from review_probe import ROOT


with TemporaryDirectory(prefix="asobma-review-") as work, chdir(work):
    import os, subprocess as sp
    from pathlib import Path
    r=ROOT
    def get(p): return sp.check_output(['git','-C',r,'show',rev+':src/'+p],text=True)
    def ext(s, start):
     i=s.index(start); j=s.index('{',i); d=1
     while d:
      j+=1; d+=(s[j]=='{')-(s[j]=='}')
     return s[i:j+1]
    for rev in ['cec7b762','62287429']:
     head=rev=='62287429'
     model=get('scene/SettingsAudioVideoModel.cpp')
     scene=get('scene/SettingsSceneAudioVideo.cpp')
     manager=get('video/DisplaySettingsManager.h').replace('#pragma once','')+get('video/DisplaySettingsManager.cpp').replace('#include "DisplaySettingsManager.h"','')
     code=manager.replace("findDisplay(", "managerFindDisplay(")+"""
    #include <iostream>
    namespace i18n { Text message(const char *key,std::initializer_list<std::pair<std::string_view, Text>>) { return Text(key); } std::string Text::resolve() const {return literal_;} }
    using namespace player_settings;
    using namespace display;
    struct Backend : IDisplayBackend {
     Capabilities c{.canChangeMode=true,.canSelectDisplay=true,.canSelectResolution=true,.canChangeVsync=true,.displays={{0,"a",{{1280,720,60}}},{1,"b",{{1920,1080,60}}}}};
     RuntimeState s;
     Capabilities capabilities() const override{return c;}
     RuntimeState capture() const override{return s;}
     bool apply(const VideoSettings &v,std::string &) override{if(v.displayIndex>=c.displays.size())return false;s.settings=v;return true;}
     RestoreStatus restore(const RuntimeState &snap,std::string &) override{s=snap;return RestoreStatus::Restored;}
    };
    struct Cap : IFrameCapRuntime {
     unsigned value = 0;
     unsigned currentFrameCap() const override{return value;}
     bool applyFrameCap(unsigned cap,std::string &) override{value=cap;return true;}
    };
    struct SettingsAudioVideoSession {
     struct Settings { AudioVideoSettings audioVideo; } &settings_;
     DisplaySettingsManager &displayManager_;
     int writes=0;
     void persist(){++writes;} void persist(i18n::Text &){++writes;}
     bool displayPreviewBlocking_=false;
     std::optional<VideoSettings> displayPreviewCandidate_;
     std::chrono::steady_clock::time_point displayPreviewDeadline_;
     ApplyResult beginDisplayPreview(const VideoSettings &,std::chrono::steady_clock::time_point);
    };
    """+ext(model,'const display::DisplayInfo *\nfindDisplay(')+ext(model,'display::ApplyResult SettingsAudioVideoSession::beginDisplayPreview(')+"""
    struct SettingsScene {
     struct Context {SettingsAudioVideoSession::Settings &settings;DisplaySettingsManager *displaySettingsManager;} context;
     VideoSettings displayDraft; std::uint64_t displayRevision=0;
     void syncDisplayGeometry();void resetDisplayDraft();
    };
    """
     if head:
      code+=ext(scene,"void SettingsScene::syncDisplayGeometry(")+ext(scene,"void SettingsScene::resetDisplayDraft(")
     else:
      assert 'displayDraft = context.settings.audioVideo.video;' in ext(scene,'void SettingsScene::ensureAudioVideoSession(')
      code+='void SettingsScene::resetDisplayDraft(){displayDraft = context.settings.audioVideo.video;}'
     code+="""
    int main(){
     Backend b;Cap cap;
     SettingsAudioVideoSession::Settings settings;
     auto &saved=settings.audioVideo.video;
     saved={.displayIndex=1,.width=1920,.height=1080};
     b.s.settings=saved;
     DisplaySettingsManager m(b,cap,saved);SettingsAudioVideoSession session{settings,m};SettingsScene scene{{settings,&m}};
     b.c.displays.pop_back();b.s.settings=VideoSettings{};
     """+('m.onDisplaysChanged();' if head else '')+"""
     scene.resetDisplayDraft();scene.displayDraft.frameCap=60;
     auto result=session.beginDisplayPreview(scene.displayDraft,{});
     std::cout<<"status="<<int(result.status)<<" writes="<<session.writes<<" preview="<<m.hasPendingPreview()<<" saved="<<saved.displayIndex<<"/"<<saved.width<<"x"<<saved.height<<" cap="<<saved.frameCap<<"\\n";
    }
    """
     sp.run(['clang++','-std=c++20','-I'+str(r/'src/video'),'-x','c++','-','-o','display-probe'],input=code,text=True,check=True)
     print(rev,sp.check_output(['./display-probe'],text=True).strip())
    Path('display-probe').unlink()
