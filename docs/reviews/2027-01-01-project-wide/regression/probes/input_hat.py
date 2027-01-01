"""Compare the real SDL hat paths and resolver around a synthetic attempt boundary."""
import pathlib, subprocess, tempfile
def show(rev, name):
    return subprocess.check_output(["git","show",rev+":src/input/"+name],text=True)
for rev in ["cec7b762","62287429"]:
    sdl = show(rev,"SDLInputBackend.cpp")
    parts=sdl[sdl.index("std::size_t SDLInputBackend::translateRealtimeInputsUnclaimed("):sdl.index("std::optional<std::string>\nSDLInputBackend::realtimeDisconnectedDeviceId")]
    parts+=sdl[sdl.index("void SDLInputBackend::publishHat("):]
    main=r'''
#include <SDL3/SDL_events.h>
#include <iostream>
#include <map>
#include <mutex>
#include <memory>
#include <functional>
#include <vector>
#include <string>
using namespace input;
struct DeviceRecord {
    bool gameController=false;
    std::vector<Uint8> hatValues{0};
    InputDeviceSnapshot snapshot{.stableId="hat",.deviceClass=DeviceClass::Joystick};
};
struct SDLInputBackend {
    std::map<SDL_JoystickID,DeviceRecord> devices_{{13,{}}};
    std::mutex devicesMutex_;
    std::function<void(PhysicalInputEvent)> publishInput;
    uint64_t toMicros(uint64_t t){return t/1000;}
    std::optional<PhysicalInputEvent> translateRealtimeInput(const SDL_Event &){return {};}
    std::size_t translateRealtimeInputsUnclaimed(const SDL_Event &, std::span<PhysicalInputEvent>);
    void publishHat(DeviceRecord &, int, Uint8, std::uint64_t);
};
''' + parts + r'''
int main() {
    for (bool rt:{false,true}) for (bool fresh:{false,true}) {
        SDLInputBackend backend;
        InputProfile p;
        p.bindings.push_back({.id="up",.scope={1,7},.action={LogicalActionKind::Retry,0},.control={"hat",DeviceClass::Joystick,ControlKind::Hat,0,ControlDirection::Up}});
        std::string edges,cmds;
        auto create=[&]{ return std::make_unique<InputBindingResolver>(p,std::vector<InputScope>{{1,7}}, InputBindingResolver::Callbacks{.onTransitions=[&](auto ts){
            for (auto &t:ts) cmds+=t.pressed?"retry+ ":"retry- ";
        }});};
        auto resolver=create();
        backend.publishInput=[&](PhysicalInputEvent e) {
            edges+=e.control.direction==ControlDirection::Right?"R":"U";
            edges+=e.normalizedValue?"+ ":"- ";
            resolver->consume(e);
        };
        auto step=[&](Uint8 bits){
            if(!rt){backend.publishHat(backend.devices_.at(13),0,bits,1000);return;}
            SDL_Event e{};
            e.type=SDL_EVENT_JOYSTICK_HAT_MOTION;
            e.jhat.which=13; e.jhat.hat=0; e.jhat.value=bits; e.jhat.timestamp=1000;
            std::array<PhysicalInputEvent,4> buf;
            auto n=backend.translateRealtimeInputsUnclaimed(e,buf);
            for(unsigned i=0;i<n;i++)backend.publishInput(buf[i]);
        };
        step(SDL_HAT_RIGHT); step(SDL_HAT_RIGHTUP);
        std::cout<<(rt?"realtime":"ordinary")<<" fresh="<<fresh<<" initial=["<<cmds<<"]";
        if(fresh)resolver=create();
        edges.clear();cmds.clear();
        step(SDL_HAT_UP);
        std::cout<<" physical=["<<edges<<"] logical=["<<cmds<<"]";
        cmds.clear(); step(SDL_HAT_CENTERED); step(SDL_HAT_UP);
        std::cout<<" neutral then re-press=["<<cmds<<"]\n";
    }
}
'''
    print(rev,flush=True)
    with tempfile.TemporaryDirectory() as d:
        getheader=lambda name: show(rev,name)
        for name in ("InputTypes.h","InputProfile.h","InputBindingResolver.h","GyroscopeTurntable.h"):
            (pathlib.Path(d)/name).write_text(getheader(name))
        out=pathlib.Path(d)/"probe"
        subprocess.run(["clang++","-std=c++20","-I"+d,"-Isrc","-Isrc/input","-ISDL/include","-x","c++","-","-o",str(out)],input=show(rev,"InputBindingResolver.cpp")+"\n"+main,check=True,text=True)
        subprocess.run([out],check=True)
