from contextlib import chdir
from tempfile import TemporaryDirectory
from review_probe import ROOT


with TemporaryDirectory(prefix="asobma-review-") as work, chdir(work):
    """Only the outbox observer, dirty predicate, field selection and initializers are real. No service or GUI."""
    import subprocess as sp, re
    from pathlib import Path
    root=str(ROOT)
    def src(f):
     return sp.check_output(['git','-C',root,'show',rev+':src/'+f],text=True)
    for rev in ('cec7b762','62287429'):
     ir=src('scene/SettingsSceneIr.cpp')
     model=src('ir/IrSettingsPresentation.cpp')
     scene=src('scene/SettingsScene.cpp')
     obs=re.findall(r'bool IrSettingsActionModel::observeOutboxRevision\(.*?\n}',model,re.S)
     dirty=ir[ir.rindex('  const bool cooldownChanged ='):]
     dirty=dirty[dirty.index(';')+1:dirty.index('\n}')].replace('context.irSubmissionService->outboxRevision()', 'outbox')
     init='\n'.join(re.findall(r'ir(?:ServerOrigin|ApiKey)Input->setEditingText\(.*?\);',ir)[:2])
     capture=''
     if obs:
      capture=scene[scene.index('    if (!*field || !(*field)->getSelected())'):scene.index('  for (const auto &[input, member] : volumeInputs)',scene.index('SettingsScene::captureLayoutEdit()'))]
      capture='for(auto **field:{&irServerOriginInput,&irApiKeyInput}){'+capture[:capture.index('    if (field ==')]+capture[capture.index('    auto draft ='):]
     code='''
    #include <functional>
    #include <optional>
    #include <iostream>
    #include <cstdint>
    #include <string>
    struct Model { std::optional<std::uint64_t> observedOutboxRevision_;
    '''+''.join(obs).replace('IrSettingsActionModel::','')+'''
    };
    struct Box {std::string text; bool selected; bool getSelected(){return selected;}
     void setEditingText(std::string t){text=t;}
     std::optional<std::string> takeDraftForRebuild(){return text;}
     void restoreEditingDraft(std::string t){text=t;selected=true;} };
    int main(){
     Model model; auto *irSettingsModel=&model;
     int lastLayoutWidth=800; bool revisionChanged=false,cooldownChanged=false;
     auto refresh=[&](int outbox){'''+dirty+'''};
     refresh(1);
     struct {std::string serverOrigin="saved";} presentation;
     for(int change:{0,1})for(int focus:{0,1,2}){
      Box a{"draft",focus==1},k{"typed",focus==2};
      auto *irServerOriginInput=&a,*irApiKeyInput=&k;
      auto capture=[&]()->std::function<void()>{'''+capture+'''return {};};
      lastLayoutWidth=800; refresh(1); lastLayoutWidth=800; refresh(1+change);
      if(lastLayoutWidth<0){
       auto restore=capture(); a={}; k={};
       '''+init+'''
       if(restore)restore();
      }
      std::cout<<"change="<<change<<" focus="<<focus<<" origin="<<a.text<<" key="<<(k.text.empty()?"empty":k.text)<<"\\n";
     }
    }
    '''
     print(rev,flush=True)
     try:
      sp.run(['clang++','-std=c++20','-x','c++','-','-o','ir_probe'],input=code,text=True,check=True)
      sp.run(['./ir_probe'],check=True)
     finally:
      Path('ir_probe').unlink(missing_ok=True)
