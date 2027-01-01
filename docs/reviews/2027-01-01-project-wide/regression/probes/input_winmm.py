"""Run in the supplied checkout. Only tiny isolated C++ fragments and synthetic notes."""
import pathlib, subprocess, tempfile

base, head = "cec7b762", "62287429"
def show(rev, name):
    return subprocess.check_output(["git","show",rev+":src/input/"+name], text=True)
old = show(base, "WinMidiInputBackend.cpp")
legacy = old[old.index("struct WinMidiDeviceDescriptor {"):old.index("std::uint64_t monotonicMicros()")]
legacy += old[old.index("std::vector<WinMidiDeviceDescriptor> enumerateDevices() {"):old.index("  const UINT deviceCount")]
legacy += '''  for (unsigned i=0; i<portCount; ++i) candidates.push_back({i, "1:2:3:Identical", "Identical"});\n'''
legacy += old[old.index("  std::map<std::string, std::size_t> totals;"):old.index("class WinMidiInputBackend final")]
source = r'''
#include <iostream>
#include <map>
#include <set>
#include <vector>
#include <span>
#include "StableHash.h"
#include "MidiMessageParser.cpp"
#include "input/WinMidiDeviceIdentity.h"
using UINT = unsigned;
unsigned portCount;
''' + legacy + r'''
using namespace input;
using Ports = std::vector<WinMidiDeviceDescriptor>;
std::string baseId() {return "midi:winmm:"+stable_hash::hex64(stable_hash::fnv1a64("1:2:3:Identical"));}
Ports legacyIds(unsigned n) {
  portCount=n;
  return enumerateDevices();
}
Ports newIds(unsigned n, const Ports &live) {
  std::map<unsigned,std::string> ids;
  for (auto &p : live) ids.emplace(p.deviceId,p.stableId);
  std::vector<input::WinMidiDeviceDescriptor> devices;
  for(unsigned i=0; i<n; ++i) devices.push_back({i,baseId(),"Identical"});
  assignWinMidiDeviceIds(devices,ids);
  Ports out;
  for(auto &d : devices) out.push_back({d.deviceId,d.stableId,d.displayName});
  return out;
}
void strike(const char *label, const Ports &saved, const Ports &live) {
  InputProfile profile;
  for (auto &p:saved) profile.bindings.push_back({
      .id="key"+std::to_string(p.deviceId), .scope={1,7}, .action={LogicalActionKind::Lane,int(p.deviceId)},
      .control={p.stableId,DeviceClass::Midi,ControlKind::MidiNote,60}});
  std::cout << label << " ids=";
  for(auto &p:live) std::cout<<"A"<<p.stableId.substr(baseId().size())<<" ";
  std::cout << "edges=";
  InputBindingResolver r(profile,{{1,7}}, {.onTransitions=[](auto events){
      for(auto &e:events) std::cout<<e.action.lane<<(e.pressed?"+":"-")<<" ";}});
  for(auto &p:live) {
     MidiMessageParser parser;
     for(auto &evt:parser.consume(p.stableId,std::array<std::uint8_t,6>{0x90,60,127,0x80,60,0},100)) r.consume(evt);
  }
  std::cout<<"\n";
}
int main() {
  auto oldPair=legacyIds(2), firstOnly=newIds(1,{}), afterAdd=newIds(2,firstOnly);
  strike("old pair saved, old 1->2 settled",oldPair,legacyIds(2));
  strike("old pair saved, new 1->2 settled",oldPair,afterAdd);
  strike("old pair saved, new 2 at launch ",oldPair,newIds(2,{}));
  strike("saved after new 1->2, same run  ",afterAdd,afterAdd);
  strike("saved after new 1->2, relaunch  ",afterAdd,newIds(2,{}));
  strike("old single, new 1->2 (intended)",legacyIds(1),afterAdd);
}
'''
source=source.replace('std::vector<WinMidiDeviceDescriptor>;','std::vector<::WinMidiDeviceDescriptor>;')
for rev in [base,head]:
    print("resolver",rev,flush=True)
    with tempfile.TemporaryDirectory() as d:
        getheader=lambda name: show(rev,name)
        for name in ("InputTypes.h","InputProfile.h","InputBindingResolver.h","GyroscopeTurntable.h"):
            (pathlib.Path(d)/name).write_text(getheader(name))
        for name in ("MidiMessageParser.cpp","MidiMessageParser.h"):
            (pathlib.Path(d)/name).write_text(getheader(name))
        probe = pathlib.Path(d)/'probe'
        subprocess.run(['clang++','-std=c++20','-I'+d,'-Isrc','-Isrc/input','-ISDL/include','-x','c++','-','-o',str(probe)],
                       input=show(rev,'InputBindingResolver.cpp')+'\n'+source,text=True,check=True)
        subprocess.run([probe],check=True)
