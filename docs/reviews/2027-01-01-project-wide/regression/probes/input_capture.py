"""In-memory capture and profile fragments. No settings files, device services or UI."""
import pathlib, subprocess, tempfile
def show(rev,name):
    return subprocess.check_output(["git","show",rev+":src/"+name],text=True)
fake=r'''
class InputDeviceRegistry {
 public:
    std::function<void(const input::PhysicalInputEvent&)> fire;
    uint64_t subscribeInput(auto fn,bool){fire=fn;return 1;}
    uint64_t subscribeDevices(auto){return 2;}
    void unsubscribe(uint64_t t){if(t==1)fire={};}
    bool isConnected(std::string_view) const {return true;}
};
'''
stub_translation=r'''
namespace i18n {
using Text=std::string;
Text message(std::string s,std::initializer_list<std::pair<std::string,std::string>> = {}){return s;}
}
'''
main=r'''
#include <memory>
#include "settings/NumericInput.h"
#include "input/VirtualControllerConfig.cpp"
#include <iostream>
#include "GyroscopeTurntable.cpp"
#include "GyroscopeInputBackendCore.cpp"
using namespace input;
using Capture=InputCaptureController;
int main(){
    InputDeviceRegistry registry;
    int saves=0;
    auto save=[&](const InputProfile&,std::string &){++saves;return true;};
    for(std::string draft:{"","0","0.65","0.55"}){
        InputProfile p;
        p.bindings.push_back({.id="original",.scope={1,7},.action={LogicalActionKind::Lane,0},
            .control={"pad",DeviceClass::GameController,ControlKind::Axis,1,ControlDirection::Positive},
            .deadZone=0.05f,.activationThreshold=0.65f,.releaseThreshold=0.30f});
        Capture c(registry,p,save);
        saves=0;
#if TIP
        // Same-tab resize with an active dynamic text field reaches endEditing.
        // Exercise its actual numeric conversion and updateBinding/sanitize path.
        auto *inputCaptureController=&c;
        std::string initial="0.65",text=draft;
        float value=p.bindings.front().activationThreshold;
        auto onCommit=[&](float v){ c.updateBinding("original",{.activationThreshold=v}); };
        auto finish=[&](){ /*FINISH_BODY*/ };
        finish();
#endif
        auto &b=p.bindings.front();
        std::cout<<"resize draft=["<<draft<<"] saves="<<saves<<" dead/activation/release="<<b.deadZone<<"/"<<b.activationThreshold<<"/"<<b.releaseThreshold<<"\n";
    }
    for(bool changeTab : {false,true}){
        InputProfile p;
        auto make=[&](){return std::make_unique<Capture>(registry,p,save);};
        auto axis=[&](float v){registry.fire({.control={"pad",DeviceClass::GameController,ControlKind::Axis,1},.normalizedValue=v});};
        auto capture=make();
        saves=0;
        axis(0.8f);
        if(changeTab){
            capture->cancel();
#if TIP
            capture.reset();
            capture=make();
#endif
        }
        capture->begin({1,7},{LogicalActionKind::Lane,0});
        axis(0.79f);
        std::cout<<"changeTab="<<changeTab<<" after 0.8 -> 0.79 saves="<<saves<<" listening="<<(capture->state()==Capture::State::Listening);
        axis(0);axis(0.8f);
        std::cout<<" after neutral -> 0.8 saves="<<saves<<"\n";
    }
    {
        InputProfile p;
        p.bindings.push_back({.id="saved", .scope={2,7}, .action={LogicalActionKind::ScratchClockwise,0},
            .control={std::string(kGyroscopeTurntableStableId),DeviceClass::Gyroscope,ControlKind::Axis,kGyroscopeTurntableAxis,ControlDirection::Positive}});
        GyroscopeInputBackendCore core({});
        core.start(true,0);
        core.setEnabled(p.hasGyroscopeBindings(),1);
        auto start=core.takeCommand();
        core.sensorStartSucceeded(2);
        Capture c(registry,p,save);
#if TIP
        c.copyToPlayerOne("saved");
        if(p.bindings.size()!=2)return 1;
        auto copiedId=p.bindings.back().id;
        c.removeBinding(copiedId);
#else
        c.removeBinding("saved");
#endif
        core.setEnabled(p.hasGyroscopeBindings(),3);
        auto finish=core.takeCommand();
        std::cout<<"gyro UI actions modeled, remaining="<<p.bindings.size()<<" demand="<<p.hasGyroscopeBindings()
                 <<" started="<<(start==GyroscopeSensorCommand::Start)<<" stopped="<<(finish==GyroscopeSensorCommand::Stop)<<"\n";
    }
#if TIP
    for(int version:{2,12})for(int mode:{4,6,8}){
        int incorrect=0,hidden=0;
        for(int pos=0;pos<mode;++pos){
            InputProfile p;
            p.bindings.push_back({.id="saved",.scope={2,mode},.action={LogicalActionKind::Lane,pos},.control={"keyboard",DeviceClass::Keyboard,ControlKind::Key,4}});
            if(version<3)input_profile::migrateCompactScratchlessLaneBindings(p);
            auto source=p.bindings.front();
            auto rows=settings_scene::inputActionsForScope({2,mode},p.bindings);
            if (std::ranges::find(rows,source.action,&settings_scene::InputActionDefinition::action)==rows.end()){++hidden;continue;}
            Capture c(registry,p,save); c.copyToPlayerOne("saved");
            if(p.bindings.size()!=2)return 2;
            auto expected=*input_profile::chartLaneForKeyPosition(mode,pos), dest=p.bindings.back().action.lane;
            if(dest!=expected){
                ++incorrect;
                std::cout<<"v"<<version<<" mode="<<mode<<" savedPosition="<<pos<<" migratedLane="<<source.action.lane<<" copiedLane="<<dest<<" expected="<<expected<<"\n";
            }
        }
        std::cout<<"v"<<version<<" mode="<<mode<<" wrong="<<incorrect<<" hidden="<<hidden<<" correct="<<mode-incorrect-hidden<<"\n";
    }
#endif
}
'''
for rev in ["cec7b762","62287429"]:
    print(rev,flush=True)
    tip=rev=="62287429"
    def read(path):return show(rev,"input/"+path)
    ui=show(rev,"scene/SettingsSceneInput.cpp")
    assert ("inputCaptureController.reset();" in ui[ui.index("void SettingsScene::updateInputSettingsState()"):ui.index("void SettingsScene::refreshInputMonitorText()")])==tip
    assert ("if (savedOnly)" in ui)==tip
    header=read("InputCaptureController.h").replace("#pragma once","").replace('#include "InputDeviceRegistry.h"',fake)
    cpp=read("InputCaptureController.cpp").replace('#include "InputCaptureController.h"',header)
    cpp=cpp[:cpp.index("void InputCaptureController::toggleBindingInversion(")]+cpp[cpp.index("InputCaptureController::State InputCaptureController::state()"):]
    profile=read("InputProfile.cpp")
    rows=show(rev,"scene/SettingsSceneInputActions.h").replace("#pragma once","").replace('#include "../i18n/Localization.h"',stub_translation) if tip else ""
    scene=show(rev,"scene/SettingsScene.cpp")
    assert ("finishSelectedSettingsEdit(views);" in scene)==tip
    body=""
    if tip:
        offset=ui.index("if (!inputCaptureController || text == initial) return;")
        body=ui[offset:ui.index("});",offset)]
    source="\n".join([read("InputBindingResolver.cpp"),profile,cpp,rows,main.replace("/*FINISH_BODY*/",body)])
    with tempfile.TemporaryDirectory() as d:
        getheader=read
        for name in ("InputTypes.h","InputProfile.h","InputBindingResolver.h","GyroscopeTurntable.h"):
            (pathlib.Path(d)/name).write_text(getheader(name))
        for name in ("IInputBackend.h","GyroscopeTurntable.cpp","GyroscopeInputBackendCore.cpp","GyroscopeInputBackendCore.h"):
            (pathlib.Path(d)/name).write_text(getheader(name))
        if tip:(pathlib.Path(d)/"InputBindingDirection.h").write_text(getheader("InputBindingDirection.h"))
        source=source.replace('#include "../input/InputTypes.h"', '#include "InputTypes.h"')
        path=pathlib.Path(d)/"probe"
        subprocess.run(["clang++","-std=c++20","-I"+d,"-Isrc","-Isrc/input","-Isrc/scene","-ISDL/include","-DTIP="+str(int(tip)),"-x","c++","-","-o",str(path)],input=source,text=True,check=True)
        subprocess.run([path],check=True)
