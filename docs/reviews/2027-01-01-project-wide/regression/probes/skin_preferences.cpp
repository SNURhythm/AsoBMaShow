#include "skin/beatoraja/GameplaySkinValidator.h"
#include "skin/beatoraja/SkinResourceCatalog.h"
#include "skin/package/SkinPackageStore.h"
#include "skin/package/SkinAliasDetector.h"
#include "skin/package/SkinPathPolicy.h"
#include "skin/package/SkinTreeSnapshotter.h"
#include "skin/beatoraja/GameplaySkinDocumentLoader.h"
#include <fstream>
#include <iostream>
using namespace skin;
namespace fs=std::filesystem;
struct Profiles: ISkinProfileSnapshotProvider {
 uint64_t beginSnapshotAllProfiles() override{return 1;}
 std::optional<AllSkinProfileSnapshotsResult> pollSnapshotAllProfiles(uint64_t) override{return AllSkinProfileSnapshotsResult{.complete=true};}
 void cancelSnapshotAllProfiles(uint64_t) noexcept override{}
 std::optional<ProfileInventoryCommitFence> tryAcquireInventoryCommitFence(const ProfileInventorySnapshot&) override{return makeInventoryCommitFence([]{});}
 ProfileInventoryMutationBarrier beginInventoryMutation() override{throw std::logic_error("unused");}
 void finishInventoryMutation(ProfileInventoryMutationBarrier&&) noexcept override{}
};
struct Owner: ISkinProfileSettingsOwner {
 VersionedSkinProfileSettings v; SkinProfileSettings pending;
 VersionedSkinProfileSettings snapshot(const SkinProfileId&, PresentationOrientation) const override {return v;}
 SkinProfileCommitResult beginCommit(const SkinProfileId&, PresentationOrientation, uint64_t g, SkinProfileSettings settings) override {
 if(g!=v.generation)throw std::logic_error("generation");
 pending=std::move(settings); return {.status=SkinProfileCommitResult::Status::Pending,.ticket=77};}
 SkinProfileCommitResult pollCommit(uint64_t t) override {v.settings=pending; ++v.generation; return {.status=SkinProfileCommitResult::Status::Persisted,.ticket=t,.snapshot=v};}
 void acknowledgeCommit(uint64_t) noexcept override {}
};
void write(fs::path path,std::string text){fs::create_directories(path.parent_path());std::ofstream(path)<<text;}
void diag(const auto& res){for(auto& d:res.diagnostics)std::cout<<d.code<<" ";std::cout<<"\n";}
VersionedSkinProfileSettings profile(SkinEntryId e,int m) {
 VersionedSkinProfileSettings v{.profileId={.opaque=m==920?"12345678-1234-1234-1234-123456789abc":"12345678-1234-1234-1234-123456789abd"},.generation=3};
 v.settings.selectedSkinEntries[6]=e;v.settings.entriesForTarget(6)[e].options["Mode"]=m;v.settings.sanitize();return v;}
int main(){
 std::cout<<std::unitbuf;
 auto name="fixture-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()); if(!fs::create_directory(name))return 3;
 auto dir=fs::current_path()/name;std::cout<<"fixture "<<name<<"\n";
 for(int test=0;test<4;++test){
 auto root=dir/std::to_string(test);
 SkinStorageRoots roots{.visiblePackages=root/"visible",.privateRevisions=root/"revisions",.privateCatalog=root/"catalog",.profileOverlays=root/"overlays",.liveSources=true};
 auto aliases=createPlatformSkinAliasDetector();Profiles profiles;SkinPackageCatalog catalog(roots.privateCatalog);
 SkinPackageStore store(roots,catalog,*aliases,profiles);store.recoverBeforeServiceStart();
 SkinResourcePreparationService resources; GameplaySkinValidator validator(resources);
 auto pkg=*normalizePackageId("Test").package;auto e=*normalizeEntryPath(pkg,test==1?"theme.lr2skin":"theme.json").entry;
 auto d=roots.visiblePackages/"Test";ProfileInventorySnapshot inv{.inventoryGeneration=1};
 auto scan=[&]{auto r=store.rescanVisibleSources({}, {},inv,validator);std::cout<<"scan generation="<<r.sourceGeneration<<" entries="<<catalog.snapshot()->entries.size()<<" ";diag(r);};
 auto direct=[&](EntryProfileSettings* conf){SkinTreeSnapshotter s(roots,*aliases);auto snap=s.snapshot(d,pkg,{},{});
 auto r=validator.validate(snap.prepared.value().readView(),e,conf,{});std::cout<<"direct selectable="<<(r.disposition==SkinValidationDisposition::SelectableGameplay)<<" ";
 if(r.metadata&&!r.metadata->files.empty())for(auto& c:r.metadata->files[0].choices)std::cout<<"["<<c<<"]"; diag(r);};
 if(test==0){
 std::cout<<"-- Random --\n";
 write(d/"theme.json",R"({"type":6,"name":"Theme","w":640,"h":480,"filepath":[{"name":"Art","path":"art/*","def":"red"}]})");
 write(d/"art/red/logo.bmp","x");scan();direct(nullptr);
 write(d/"art/Random/logo.bmp","x");write(roots.visiblePackages/"Other/other.json",R"({"type":6,"name":"Other","w":640,"h":480})");
 direct(nullptr);scan();
 }else if(test==1){
 std::cout<<"-- profile isolation --\n";
 write(d/"theme.lr2skin","#INFORMATION,6,Theme,fixture\n#CUSTOMOPTION,Mode,920,Day,Night\n#ENDOFHEADER\n#IF,920\n#SCENETIME,1000\n#ELSE\n#INCLUDE,night.csv\n#ENDIF\n");
 write(d/"night.csv","#SCENETIME,2000\n");
 auto a=profile(e,920),b=profile(e,921);inv.profiles={a,b};scan();
 auto activate=[&]{auto r=store.prepareActivation(a,e,a.settings,validator,{},6);std::cout<<"prepare Day="<<bool(r.prepared)<<" ";diag(r);};activate();
 write(d/"night.csv","#INCLUDE,night.csv\n");
 direct(&a.settings.entriesForTarget(6).at(e));direct(&b.settings.entriesForTarget(6).at(e));scan();activate();
 inv.profiles={a};scan();activate();
 std::cout<<"same live tree with both ";inv.profiles={a,b};scan();activate();
 }else if(test==3){
 std::cout<<"-- pinning --\n";
 write(d/"theme.json",R"({"type":6,"name":"Theme","w":640,"h":480,"filepath":[{"name":"Art","path":"art/*","def":"red"}],"source":[{"id":"sheet","path":"art/*"}],"image":[{"id":"tile","src":"sheet","x":0,"y":0,"w":1,"h":1}],"destination":[{"id":"tile","dst":[{"time":0,"x":0,"y":0,"w":640,"h":480}]}]})");
 auto bmp=[](unsigned char r,unsigned char b){unsigned char pixels[]={'B','M',58,0,0,0,0,0,0,0,54,0,0,0,40,0,0,0,1,0,0,0,1,0,0,0,1,0,24,0,0,0,0,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,b,0,r,0};return std::string((const char*)pixels,sizeof(pixels));};
 write(d/"art/red",bmp(255,0));
 SkinTreeSnapshotter s(roots,*aliases);auto snap=s.snapshot(d,pkg,{},{});auto revision=snap.prepared.value().readView();
 EntryProfileSettings saved;saved.filePaths["Art"]="red";
 auto load=[&](const RuntimeSkinConfigurationSelection* pin){auto files=LuaSkinFileSystem::create({.revision=revision,.entry=e}).fileSystem;
 auto r=GameplaySkinDocumentLoader{}.load({.sourceFormat=GameplaySkinSourceFormat::Json,.entry=e,.documentFileSystem=*files,.desiredSettings=&saved,.pinnedRuntimeSelection=pin,.expectedConfigurationDigest=skinConfigurationDigest(saved)});
 if(!r.document){diag(r);return RuntimeSkinConfigurationSelection{};}
 auto c=runtimeSkinConfigurationSelection(r.document->configuration);std::cout<<"pinned="<<bool(pin)<<" digest_matches="<<(r.configurationDigest==skinConfigurationDigest(saved))<<" runtime="<<c.orderedFiles.at(0).selectedValue<<"\n";return c;};
 auto pin=load(nullptr);fs::rename(d/"art/red",root/"first.bmp");write(d/"art/red.bmp",bmp(0,255));load(&pin);
 }else{
 std::cout<<"-- revision preferences --\n";
 write(root/"A/theme.json",R"({"type":6,"name":"Theme","w":640,"h":480,"property":[{"name":"Mode","item":[{"name":"Day","op":920},{"name":"Night","op":921}]}]})");
 write(root/"B/theme.json",R"({"type":6,"name":"Theme","w":640,"h":480,"property":[{"name":"Mode","item":[{"name":"Day","op":920}]}]})");
 auto install=[&](std::string x){auto p=store.prepareFolder(root/x,pkg,{},{});auto r=store.publish(std::move(p.prepared.value()),PackageCollisionPolicy::Replace,inv,validator,{},{});std::cout<<"install "<<x<<"="<<r.published<<" ";diag(r);};
 install("A");Owner o;o.v=profile(e,921);inv.profiles={o.v};
 auto prepare=[&](SkinPackageStore& st,bool edit){
 auto c=o.v.settings;if(edit)c.entriesForTarget(6)[e].options["Mode"]=920;
 auto r=st.prepareActivation(o.v,e,c,validator,{},6);if(!r.prepared){diag(r);return;}
 auto t=st.beginPreparedActivationCommit(std::move(*r.prepared),o);if(t.ticket)t=st.pollPreparedActivationCommit(t.ticket,o);
 std::cout<<"committed="<<(t.disposition==ActivationCommitDisposition::ActivatedRequested)<<" edit="<<edit<<" mode="<<o.v.settings.entriesForTarget(6).at(e).options.at("Mode")<<" ";diag(t);inv.profiles={o.v};};
 install("B");prepare(store,false);install("A");prepare(store,false);prepare(store,true);
 SkinPackageCatalog next(roots.privateCatalog);SkinPackageStore restarted(roots,next,*aliases,profiles);restarted.recoverBeforeServiceStart();
 std::cout<<"restart ";prepare(restarted,false);
 }
 }
}
