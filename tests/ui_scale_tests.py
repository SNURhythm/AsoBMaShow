"""Exercise the production drawable-to-UI transform without a graphics device."""
from pathlib import Path
import os
import re
import subprocess
import tempfile
import unittest

from gameplay_terminal_scene_extract import extract
from support.fixture_compiler import FixtureCompiler


class UiScaleTests(unittest.TestCase):
    def test_scene_helpers_preserve_modal_and_custom_skin_safe_bounds(self):
        root = Path(__file__).resolve().parents[1]
        methods = []
        for name in ("MainMenuScene.cpp", "SettingsSceneShared.h"):
            production = (root / "src/scene" / name).read_text()
            namespace = Path(name).stem
            methods.append("namespace " + namespace + " {\n" +
                           extract(production, "struct SafeAreaInsets") + ";\n" +
                           extract(production, "SafeAreaInsets getSafeAreaInsetsUi()") + "\n}")
        preview = (root / "src/scene/SettingsScenePreview.cpp").read_text()
        creation = extract(preview, "void SettingsScene::ensurePreviewRenderer()")
        creation = creation[creation.index("const auto safe ="):creation.index("    previewSkinBounds =")]
        resize = extract(preview, "void SettingsScene::renderPreview()")
        resize = resize[resize.index("const auto safe ="):resize.index("  if (previewSkinBounds != bounds)")]
        gameplay = extract((root / "src/scene/play/GamePlayScene.cpp").read_text(),
                           "skin::UiLogicalRect gameplaySkinSafeUiBounds()")
        menu = (root / "src/scene/MainMenuScene.cpp").read_text()
        modals = "\n".join(extract(menu, "void MainMenuScene::" + name + "()")
                           for name in ("resizeTasksModal", "resizeParseLogModal"))
        source = r'''
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <initializer_list>
#include <string>
struct IOSNormalizedSafeAreaInsets { float top=0, left=0, bottom=0, right=0; } native;
auto GetIOSSafeAreaInsetsNormalized() { return native; }
namespace rendering { int window_width=800, window_height=1600; }
namespace skin { struct UiLogicalRect { double x,y,width,height; }; }
METHODS
GAMEPLAY
namespace SettingsSceneShared {
skin::UiLogicalRect createPreviewBounds() { CREATION return bounds; }
std::array<double,4> resizePreviewBounds() { RESIZE return bounds; }
}
enum class Edge { Top, Right, Bottom, Left };
struct View {
  struct LayoutBatchScope {};
  std::array<float,4> padding{};
  float width=0,height=0;
  View *panel=nullptr;
  View* setPadding(Edge edge,float value) { padding[int(edge)]=value; return this; }
  View* setWidth(float value) { width=value; return this; }
  View* setHeight(float value) { height=value; return this; }
  View* findViewByName(const std::string &) { return panel; }
  void refreshContentLayout() {}
};
auto getSafeAreaInsetsUi() { return MainMenuScene::getSafeAreaInsetsUi(); }
struct ModalScene {
  View tasks,parse,tasksPanel,parsePanel,tasksScroll,parseList;
  View *tasksModalRoot=&tasks,*parseLogModalRoot=&parse;
  View *tasksScrollView=&tasksScroll,*parseLogRecyclerView=&parseList;
  ModalScene() { tasks.panel=&tasksPanel;parse.panel=&parsePanel; }
  void resizeTasksModal();
  void resizeParseLogModal();
};
MODALS
int main(int argc,char **argv) {
  assert(argc==2);
  const bool preview=std::string(argv[1])=="preview";
  for (bool portrait : {true, false, true}) {
    rendering::window_width=portrait ? 800 : 1600;
    rendering::window_height=portrait ? 1600 : 320;
    for (float bottom : {0.0f, .125f, .25f}) {
      native={.125f, .125f, bottom, .25f};
      const auto check=[bottom](auto insets) {
        assert(insets.bottom==bottom*rendering::window_height);
        assert(insets.top==rendering::window_height/8);
        assert(insets.left==rendering::window_width/8);
        assert(insets.right==rendering::window_width/4);
      };
      if (preview) {
      check(SettingsSceneShared::getSafeAreaInsetsUi());
      const auto actual=gameplaySkinSafeUiBounds();
      const auto created=SettingsSceneShared::createPreviewBounds();
      const auto resized=SettingsSceneShared::resizePreviewBounds();
      assert(created.x==actual.x && created.y==actual.y &&
             created.width==actual.width && created.height==actual.height);
      assert((resized==std::array<double,4>{actual.x,actual.y,actual.width,actual.height}));
      } else {
      check(MainMenuScene::getSafeAreaInsetsUi());
      ModalScene scene;
      scene.resizeTasksModal();scene.resizeParseLogModal();
      for (const auto *modal : {&scene.tasks,&scene.parse}) {
        assert(modal->padding[2]==bottom*rendering::window_height);
        const float panelBottom=modal->padding[0]+
            (rendering::window_height-modal->padding[0]-modal->padding[2]+modal->panel->height)/2;
        assert(panelBottom<=rendering::window_height-bottom*rendering::window_height-16);
      }
      }
    }
  }
}
'''.replace("METHODS", "\n".join(methods)).replace("GAMEPLAY", gameplay)
        source = source.replace("CREATION", creation).replace("RESIZE", resize)
        source = source.replace("MODALS", modals.replace("MainMenuScene::", "ModalScene::"))
        with tempfile.TemporaryDirectory(prefix="asobmashow-safe-bounds-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text("#undef TARGET_OS_IOS\n#define TARGET_OS_IOS 1\n"
                            "#define TARGET_OS_SIMULATOR 0\n" + source)
            FixtureCompiler.from_environment(shared_headers=True).build([path], binary, Path(temp))
            for scenario in ("preview", "modals"):
                with self.subTest(scenario=scenario):
                    subprocess.run([str(binary), scenario], check=True)

    def test_settings_screen_layout_ignores_only_the_bottom_inset(self):
        root = Path(__file__).resolve().parents[1]
        shared = (root / "src/scene/SettingsSceneShared.h").read_text()
        helpers = "\n".join(extract(shared, name) + (";" if name.startswith("struct") else "")
                            for name in ("struct SafeAreaInsets", "struct LayoutMetrics",
                                         "inline SafeAreaInsets getSafeAreaInsetsUi()",
                                         "inline LayoutMetrics resolveLayoutMetrics()"))
        layout = (root / "src/scene/SettingsSceneLayout.cpp").read_text()
        init = extract(layout, "void SettingsScene::initView()")
        # Keep the complete root layout independent of the preceding edit-session snapshot.
        layout_start = init.index("  LayoutMetrics metrics = resolveLayoutMetrics();")
        root_layout = ("void SettingsScene::initView() {\n" +
                       init[layout_start:init.index("  if (previewActive)", layout_start)] + "}")
        content_start = init.index("  auto *content = new View();")
        content_end = init.index("  content->setAlignItems(YGAlignStretch);", content_start)
        content_layout = init[content_start:content_end]
        preview = extract(layout, "void SettingsScene::buildPreviewLayout(")
        height_start = preview.index("  const int panelHeight =")
        panel_height = preview[height_start:preview.index(";", height_start) + 1]
        source = r'''
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <initializer_list>
#include "rendering/ResponsiveUi.h"
struct IOSNormalizedSafeAreaInsets { float top=0,left=0,bottom=0,right=0; } native;
auto GetIOSSafeAreaInsetsNormalized() { return native; }
namespace rendering { int window_width=800,window_height=1600; }
HELPERS
enum class Edge { Top,Right,Bottom,Left };
enum class FlexDirection { Row,Column };
struct View {
  struct LayoutBatchScope {};
  std::array<float,4> padding{};
  View()=default;
  View(int,int,int,int) {}
  View* setPadding(Edge edge,float value) { padding[int(edge)]=value;return this; }
  void setFlexDirection(FlexDirection) {}
  void setGap(float) {}
  void setFlex(float) {}
  void setMinHeight(float) {}
};
struct SettingsScene { View *rootLayout=nullptr;void addView(View*) {} void initView(); };
ROOT_LAYOUT
View* contentLayout(const LayoutMetrics &metrics,bool portrait) {
  CONTENT_LAYOUT
  return content;
}
int previewPanelHeight(const LayoutMetrics &metrics) {
  const int foldButtonSize=metrics.compact ? 54 : 58;
  PANEL_HEIGHT
  return panelHeight;
}
int main() {
  for (int height : {1600,400,1600}) {
    rendering::window_height=height;
    for (float bottom : {0.0f,.125f,.25f}) {
      native={.125f,.125f,bottom,.25f};
      const auto metrics=resolveLayoutMetrics();
      SettingsScene scene;scene.initView();
      assert(scene.rootLayout->padding[0]==height/8+metrics.verticalPadding);
      assert(scene.rootLayout->padding[1]==200+metrics.horizontalPadding);
      assert(scene.rootLayout->padding[3]==100+metrics.horizontalPadding);
      assert(scene.rootLayout->padding[2]==metrics.verticalPadding);
      auto *content=contentLayout(metrics,height>rendering::window_width);
      assert(content->padding[2]==0);
      assert(previewPanelHeight(metrics)==height-height/8-2*metrics.verticalPadding);
      delete content;delete scene.rootLayout;
    }
  }
}
'''.replace("HELPERS", helpers).replace("ROOT_LAYOUT", root_layout)
        source = source.replace("CONTENT_LAYOUT", content_layout).replace("PANEL_HEIGHT", panel_height)
        with tempfile.TemporaryDirectory(prefix="asobmashow-settings-insets-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text("#undef TARGET_OS_IOS\n#define TARGET_OS_IOS 1\n"
                            "#define TARGET_OS_SIMULATOR 0\n" + source)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [path], binary, Path(temp),
                includes=[root / "src"])
            subprocess.run([str(binary)], check=True)

    def test_main_menu_layout_uses_real_yoga_for_rotation(self):
        root = Path(__file__).resolve().parents[1]
        method = extract((root / "src/scene/MainMenuScene.cpp").read_text(),
                         "void MainMenuScene::updatePanelLayout()") + "\n" + extract(
                             (root / "src/scene/MainMenuScene.cpp").read_text(),
                             "void MainMenuScene::updateMenuPresentation(bool portrait)") + "\n" + extract(
                                 (root / "src/scene/MainMenuScene.cpp").read_text(),
                                 "float MainMenuScene::portraitDetailsHeight(float availableHeight) const")
        method += "\n" + extract((root / "src/scene/MainMenuScene.cpp").read_text(), "void MainMenuScene::updatePhonePanelLayout()")
        method = extract((root / "src/view/ViewVisibility.h").read_text(), "inline void setLayoutVisible(") + "\n" + method
        method = extract((root / "src/scene/MainMenuScene.cpp").read_text(), "bool menuHeaderStacks()") + "\n" + method
        for signature in ("void MainMenuScene::updateSelectorVisibility()",
                          "void MainMenuScene::trackSearchPointer(",
                          "void MainMenuScene::updateSearchFocus()",
                          "void MainMenuScene::refreshPrimaryActionVisibility()",
                          "void MainMenuScene::setFindBmsButtonVisible(bool visible)",
                          "void MainMenuScene::setUnzipButtonVisible(bool visible)"):
            method += "\n" + extract((root / "src/scene/MainMenuScene.cpp").read_text(), signature)
        source = r'''
#include <yoga/Yoga.h>
#include "rendering/ResponsiveUi.h"
#include <array>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cmath>
#include <string>
#include <vector>
enum class FlexDirection { Column=YGFlexDirectionColumn, Row=YGFlexDirectionRow };
enum class Edge { Left=YGEdgeLeft, Right=YGEdgeRight, Top=YGEdgeTop, Bottom=YGEdgeBottom, All=YGEdgeAll };
struct View {
  struct LayoutBatchScope {};
  YGNodeRef node=YGNodeNew();
  std::string name;
  std::vector<View*> children;
  View* parent=nullptr;
  bool visible=true;
  explicit View(std::string n): name(n) {}
  View* setWidth(float v) { YGNodeStyleSetWidth(node,v);return this; }
  View* setHeight(float v) { YGNodeStyleSetHeight(node,v);return this; }
  View* setWidthPercent(float v) { YGNodeStyleSetWidthPercent(node,v);return this; }
  View* setMinWidth(float v) { YGNodeStyleSetMinWidth(node,v);return this; }
  View* setMinHeight(float v) { YGNodeStyleSetMinHeight(node,v);return this; }
  View* setFlex(float v) { YGNodeStyleSetFlex(node,v);return this; }
  View* setFlexShrink(float v) { YGNodeStyleSetFlexShrink(node,v);return this; }
  View* setFlexWrap(YGWrap v) { YGNodeStyleSetFlexWrap(node,v);return this; }
  View* setFlexDirection(FlexDirection v) { YGNodeStyleSetFlexDirection(node,YGFlexDirection(v));return this; }
  View* setGap(float v) { YGNodeStyleSetGap(node,YGGutterAll,v);return this; }
  View* setPadding(Edge e,float v) { YGNodeStyleSetPadding(node,YGEdge(e),v);return this; }
  View* setPosition(Edge e,float v) { YGNodeStyleSetPosition(node,YGEdge(e),v);return this; }
  View* setAlignItems(YGAlign v) { YGNodeStyleSetAlignItems(node,v);return this; }
  void applyYogaLayout() { YGNodeCalculateLayout(node,YGUndefined,YGUndefined,YGDirectionLTR); }
  void setAutoFitText(bool) {}
  void setVisible(bool v) { visible=v; }
  bool getVisible() { return visible; }
  bool selected=false;
  bool getSelected() const { return selected; }
  int getHeight() const { return YGNodeLayoutGetHeight(node); }
  void setDisplay(YGDisplay v) { YGNodeStyleSetDisplay(node,v); }
  bool moveTo(View& target) { if(parent==&target)return true; if(parent) { YGNodeRemoveChild(parent->node,node); std::erase(parent->children,this); } target.add(*this); return true; }
  void add(View& v) { v.parent=this; children.push_back(&v);YGNodeInsertChild(node,v.node,children.size()-1); }
  auto& getChildren() {return children;}
  View* findViewByName(const std::string &n) { if(name==n)return this; for(auto* c:children)if(auto* found=c->findViewByName(n))return found;return nullptr; }
};
enum { SDL_EVENT_FINGER_DOWN, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_FINGER_UP, SDL_EVENT_FINGER_CANCELED,
       SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_WINDOW_FOCUS_LOST };
struct SDL_Event { int type; };
struct Button:View {
  View content{"content"}, label{"selectorButtonLabel"}, icon{"selectorButtonIcon"};
  explicit Button(std::string n):View(n) { if (n!="options") { content.add(icon);content.add(label); } }
  View* getContentView() { return &content; }
  void setSelected(bool) {}
};
struct ScrollView:View { using View::View; void refreshContentLayout() {} };
struct ChartDetails:View { static constexpr float minimumChartHeight() { return 448; } View best{"best"}; ChartDetails():View("chart") { add(best); } void setCompact(bool) {} void setScoreContainer(View* v) { best.moveTo(v?*v:*this); } };
using ChartDetailsView = ChartDetails;
namespace rendering { int window_width=1080,window_height=1920; }
struct SafeAreaInsets { int top=30,right=0,bottom=20,left=0; };
SafeAreaInsets getSafeAreaInsetsUi() { return {}; }
constexpr int kRootPadding=0,kLibraryPanelWidth=350,kDetailsPanelWidth=540,kDetailsContentWidth=472;
constexpr int kMenuHeaderHeight=80,kPlayDockHeight=120;
constexpr int kPortraitMenuActionHeight=64,kMenuActionHeight=56;
enum class NewcomerTutorialStep { Download, PlayOptions };
struct Tutorial {
  bool visible=true;
  NewcomerTutorialStep current=NewcomerTutorialStep::Download;
  bool getVisible() const { return visible; }
  NewcomerTutorialStep step() const { return current; }
};
struct MainMenuScene {
  View* rootLayout;
  View *detailsContent_, *detailsControlsContent_;
  ScrollView *detailsControlsScroll_, *tutorialRightScroll_=nullptr;
  ChartDetails* chartDetailsView_;
  Button *readyPlayOptionsButton;
  View *chartActionsRow,*unzipButtonSlot,*findBmsButtonSlot,*replayButtonSlot;
  Button *replayButton,*rankingsButton,*startButton,*unzipButton,*findBmsButton;
  View *searchBox,*chartFilterButton,*chartSortButton,*replayButtonText,*rankingsButtonText;
  void updatePanelLayout(); void updateMenuPresentation(bool portrait);
  void updatePhonePanelLayout();
  float portraitDetailsHeight(float) const;
  View *primaryActionSlot_=nullptr;
  bool unzipButtonAvailable_=false;
  bool findBmsButtonAvailable_=false;
  Tutorial *tutorial_=nullptr;
  bool libraryDrawerOpen_=false,moreActionsOpen_=false,searchFocused_=false;
  bool searchPointerDown_=false,chartFilterPanelVisible=false,chartSortPanelVisible=false;
  double searchScrollBeforeFocus_=0,searchScrollAfterFocus_=0;
  struct Songs { double scrollOffset=0; void rebindVisibleItems() {} } songs;
  Songs *recyclerView=&songs;
  void setChartFilterPanelVisible(bool visible) { chartFilterPanelVisible=visible; }
  void trackSearchPointer(const SDL_Event &event);
  void updateSearchFocus();
  void updateSelectorVisibility();
  bool selectorTabActive() const { return true; }
  Button *parseLogButton=nullptr, *tasksButton=nullptr, *addFolderButton_=nullptr;
  void refreshPrimaryActionVisibility();
  void setFindBmsButtonVisible(bool visible);
  void setUnzipButtonVisible(bool visible);
};
PRODUCTION_METHOD
int main() {
  View body("mainMenuBody"),dock("mainMenuPlayDock"),header("mainMenuHeader"),tabs("mainMenuTabs"),wordmark("mainMenuWordmark"),searchRow("mainMenuSearchRow");
  View root("root"),browser("mainMenuBrowser"),library("mainMenuLibrary"),songs("mainMenuSongs"),details("mainMenuDetails"),actions("mainMenuLibraryActions"),button("button"),primary("mainMenuPrimaryActions"),controls("mainMenuControls"),list("list"),records("mainMenuRecordActions"),toolbar("mainMenuToolbar"),content("content"),controlsContent("controlsContent"),tools("tools"),unzipSlot("unzip"),findSlot("find"),replaySlot("replay"),search("search"),filter("filter"),sort("sort"),replayText("replayText"),rankingText("rankingText");
  View actionSlot("mainMenuPrimaryActionSlot"),viewer("viewer"),reveal("reveal"),divider("mainMenuDetailsDivider");
  ScrollView scroll("mainMenuDetailsScroll"),controlsScroll("controlsScroll");
  ChartDetails chart;
  Button settings("mainMenuSettings"),options("options"),replay("replay"),ranking("ranking"),start("start"),unzip("unzip"),find("find");
  std::array<View,6> summaryCells={View("heading"),View("assist"),View("gauge"),View("random"),View("speed"),View("target")};
  for(auto &cell:summaryCells) options.content.add(cell);
  root.setPadding(Edge::All,0)->setGap(0)->setAlignItems(YGAlignStretch);
  browser.setFlexDirection(FlexDirection::Row)->setGap(0)->setMinWidth(0)->setMinHeight(0);
  root.add(header);header.setHeight(80)->setFlexShrink(0)->setFlexDirection(FlexDirection::Row);header.add(wordmark);header.add(tabs);tabs.setWidth(320);header.add(toolbar);
  std::array<Button,5> tabButtons={Button("PLAY"),Button("COURSE"),Button("MUSIC"),Button("IR"),Button("KOMBO")};
  for(auto &tab:tabButtons){tabs.add(tab);tab.setHeight(66);}
  tabs.setFlexDirection(FlexDirection::Row)->setHeight(80);
  root.add(body);root.add(dock);body.setFlex(1)->setMinHeight(0)->setGap(0);
  dock.setHeight(120)->setFlexShrink(0)->setFlexDirection(FlexDirection::Row);
  body.add(browser);body.add(details);browser.add(library);browser.add(songs);
  library.add(actions);actions.add(button);library.add(list);list.setFlex(1);
  library.setPadding(Edge::All,14);button.setWidth(292)->setHeight(84);
  songs.setFlex(1)->setMinWidth(0)->setMinHeight(0)->setPadding(Edge::All,16);
  songs.add(searchRow);searchRow.setFlexDirection(FlexDirection::Row)->setGap(10);
  Button libraryToggle("mainMenuLibraryToggle"),done("mainMenuSearchDone"),more("mainMenuMore");
  libraryToggle.setWidth(66);done.setWidth(66);more.setHeight(66);
  searchRow.add(libraryToggle);searchRow.add(search);search.setFlex(1)->setMinWidth(0);
  searchRow.add(done);searchRow.add(filter);searchRow.add(sort);
  toolbar.setFlexDirection(FlexDirection::Row)->setGap(12);
  std::array<Button,3> headerButtons={Button("logs"),Button("tasks"),Button("files")};
  int widths[]={56,56,140};
  for(int i=0;i<3;++i){toolbar.add(headerButtons[i]);headerButtons[i].setWidth(widths[i]);}
  details.setGap(12)->setPadding(Edge::Bottom,16);details.add(scroll);details.add(primary);details.add(controls);
  details.add(divider);YGNodeStyleSetPositionType(divider.node,YGPositionTypeAbsolute);
  controls.setFlexDirection(FlexDirection::Column)->setAlignItems(YGAlignStretch)->setGap(8);
  controls.setFlex(1)->setMinWidth(0)->setMinHeight(0);controls.add(controlsScroll);
  controlsScroll.setWidthPercent(100)->setFlex(1)->setMinHeight(0);
  primary.setFlexShrink(0);scroll.setFlex(1)->setMinWidth(0)->setMinHeight(0);
  primary.add(actionSlot);actionSlot.setFlexShrink(0);actionSlot.add(start);actionSlot.add(findSlot);actionSlot.add(unzipSlot);
  primary.add(records);primary.add(tools);primary.add(more);primary.add(settings);
  tools.setFlexDirection(FlexDirection::Row);tools.add(viewer);tools.add(reveal);viewer.setFlex(1);reveal.setFlex(1);
  records.setFlexDirection(FlexDirection::Row);records.add(replaySlot);records.add(ranking);
  replaySlot.setFlex(1)->setMinWidth(0);ranking.setFlex(1)->setMinWidth(0);
  replaySlot.add(replay);replay.setWidthPercent(100);
  content.add(chart);content.add(options);
  unzipSlot.add(unzip);findSlot.add(find);unzipSlot.setVisible(false);unzipSlot.setDisplay(YGDisplayNone);findSlot.setVisible(false);findSlot.setDisplay(YGDisplayNone);
  MainMenuScene scene{&root,&content,&controlsContent,&controlsScroll,nullptr,&chart,&options,&tools,&unzipSlot,&findSlot,&replaySlot,&replay,&ranking,&start,&unzip,&find,&search,&filter,&sort,&replayText,&rankingText};
  scene.primaryActionSlot_=&actionSlot;
  scene.parseLogButton=&headerButtons[0];
  scene.tasksButton=&headerButtons[1];
  scene.addFolderButton_=&headerButtons[2];
  for (auto dimensions : {std::pair{800,1200},std::pair{1600,2200},std::pair{1080,1920},std::pair{1080,1440},std::pair{1080,1100},std::pair{1920,1080},std::pair{1440,1080},std::pair{1280,1080},std::pair{1080,1920}}) {
    rendering::window_width=dimensions.first;rendering::window_height=dimensions.second;
    root.setWidth(dimensions.first)->setHeight(dimensions.second);
    root.setPadding(Edge::Top,30)->setPadding(Edge::Bottom,0);
    content.setHeight(340);controlsContent.setHeight(260);
    YGNodeCalculateLayout(content.node,YGUndefined,YGUndefined,YGDirectionLTR);
    YGNodeCalculateLayout(controlsContent.node,YGUndefined,YGUndefined,YGDirectionLTR);
    scene.updatePanelLayout();YGNodeCalculateLayout(root.node,dimensions.first,dimensions.second,YGDirectionLTR);
    scene.updatePanelLayout();YGNodeCalculateLayout(root.node,dimensions.first,dimensions.second,YGDirectionLTR);
    if (dimensions.second>dimensions.first) {
      assert(YGNodeLayoutGetTop(divider.node)==0 && YGNodeLayoutGetHeight(divider.node)==1);
      assert(YGNodeLayoutGetWidth(divider.node)==YGNodeLayoutGetWidth(details.node));
    } else {
      assert(YGNodeLayoutGetLeft(divider.node)==0 && YGNodeLayoutGetWidth(divider.node)==1);
      assert(YGNodeLayoutGetTop(divider.node)==16);
    }
    const bool showWordmark=dimensions.second<=dimensions.first && dimensions.first>=1500;
    assert(wordmark.visible==showWordmark);
    assert(YGNodeStyleGetDisplay(wordmark.node)==(showWordmark?YGDisplayFlex:YGDisplayNone));
    assert(YGNodeStyleGetDisplay(tabs.node)==YGDisplayFlex);
    assert(YGNodeLayoutGetHeight(header.node)==(dimensions.first<1000?160:80));
    for(const auto &tab:tabButtons) {
      assert(YGNodeLayoutGetWidth(tab.node)>=100);
      assert(YGNodeLayoutGetLeft(tab.node)+YGNodeLayoutGetWidth(tab.node)<=YGNodeLayoutGetWidth(tabs.node)+1);
    }
    if(dimensions.first<1000)
      assert(YGNodeLayoutGetTop(toolbar.node)>=YGNodeLayoutGetHeight(tabs.node));
    for (auto *iconButton : {scene.parseLogButton,scene.tasksButton})
      assert(YGNodeLayoutGetWidth(iconButton->node)==YGNodeLayoutGetHeight(iconButton->node));
    assert(findSlot.parent==&actionSlot && unzipSlot.parent==&actionSlot && start.parent==&actionSlot);
    // Every replacement occupies the same slot, including across rotation.
    for (int action : {0,1,2,1,0}) {
      scene.setFindBmsButtonVisible(action==1);
      scene.setUnzipButtonVisible(action==2);
      root.applyYogaLayout();
      assert(start.visible==(action==0) && findSlot.visible==(action==1) && unzipSlot.visible==(action==2));
      auto *active=action==0?static_cast<View*>(&start):action==1?&findSlot:&unzipSlot;
      assert(YGNodeLayoutGetTop(active->node)==0);
      assert(YGNodeLayoutGetWidth(active->node)==YGNodeLayoutGetWidth(actionSlot.node));
      assert(YGNodeLayoutGetHeight(active->node)==YGNodeLayoutGetHeight(actionSlot.node));
    }
    scene.setUnzipButtonVisible(true);
    scene.setFindBmsButtonVisible(true);
    assert(findSlot.visible && !unzipSlot.visible && !start.visible);
    scene.setFindBmsButtonVisible(false);
    assert(unzipSlot.visible && !start.visible);
    Tutorial tour;
    scene.tutorial_=&tour;
    scene.refreshPrimaryActionVisibility();
    assert(findSlot.visible && !start.visible && !unzipSlot.visible);
    tour.current=NewcomerTutorialStep::PlayOptions;
    scene.refreshPrimaryActionVisibility();
    assert(!findSlot.visible && unzipSlot.visible);
    tour.current=NewcomerTutorialStep::Download;
    scene.setUnzipButtonVisible(false);
    assert(findSlot.visible && !start.visible);
    tour.visible=false;
    scene.refreshPrimaryActionVisibility();
    assert(start.visible && !findSlot.visible);
    scene.tutorial_=nullptr;
    scene.setUnzipButtonVisible(false);
    assert(YGNodeLayoutGetLeft(reveal.node)==YGNodeLayoutGetLeft(ranking.node));
    assert(YGNodeLayoutGetWidth(viewer.node)==YGNodeLayoutGetWidth(replaySlot.node));
    float bh=YGNodeLayoutGetHeight(browser.node),dh=YGNodeLayoutGetHeight(details.node);
    assert(YGNodeLayoutGetWidth(search.node)>=100 && "search remains usable on 4:3 and narrow landscape screens");
    assert(YGNodeLayoutGetLeft(toolbar.node)+YGNodeLayoutGetWidth(toolbar.node)<=dimensions.first+1);
    if(dimensions.second>dimensions.first) {
      // The menu extends through the bottom safe area, including after rotation.
      const float usable=dimensions.second-30-(dimensions.first<1000?160:80);
      assert(std::abs(dh-(476+34))<1 && std::abs(bh+dh-usable)<1);
      controlsContent.setHeight(400);
      YGNodeCalculateLayout(controlsContent.node,YGUndefined,YGUndefined,YGDirectionLTR);
      assert(scene.portraitDetailsHeight(usable)==std::min(650.0F,usable-320));
      assert(scene.portraitDetailsHeight(600)==280);
      controlsContent.setHeight(260);
      YGNodeCalculateLayout(controlsContent.node,YGUndefined,YGUndefined,YGDirectionLTR);
      assert(scene.portraitDetailsHeight(usable)==510);
      assert(YGNodeStyleGetMinHeight(chart.node).value == dh-34);
      assert(YGNodeStyleGetPadding(content.node,YGEdgeTop).value == 0 &&
             YGNodeStyleGetPadding(content.node,YGEdgeBottom).value == 0);
      assert(YGNodeLayoutGetLeft(songs.node)>YGNodeLayoutGetLeft(library.node));
      assert(std::abs(YGNodeLayoutGetHeight(library.node)-bh)<1);
      assert(std::abs(YGNodeLayoutGetWidth(library.node)/YGNodeLayoutGetWidth(browser.node)-.3)<.02);
      assert(YGNodeLayoutGetTop(details.node)>=YGNodeLayoutGetTop(browser.node)+bh);
      assert(chart.best.parent==&controlsContent && options.parent==&controlsContent && tools.parent==&primary);
      assert(primary.parent==&controls && settings.parent==&toolbar);
      assert(YGNodeLayoutGetHeight(records.node)==64 &&
             YGNodeLayoutGetHeight(ranking.node)<=YGNodeLayoutGetHeight(records.node));
      assert(YGNodeLayoutGetLeft(headerButtons.back().node)+YGNodeLayoutGetWidth(headerButtons.back().node)<=YGNodeLayoutGetWidth(toolbar.node)+1);
      assert(YGNodeLayoutGetHeight(scroll.node)>0 && YGNodeLayoutGetHeight(primary.node)==208);
      assert(YGNodeLayoutGetLeft(controls.node)>YGNodeLayoutGetLeft(scroll.node));
      assert(std::abs(YGNodeLayoutGetWidth(controls.node)-YGNodeLayoutGetWidth(scroll.node))<1);
      assert(YGNodeLayoutGetWidth(button.node)<=YGNodeLayoutGetWidth(library.node)-28+1);
    } else {
      assert(YGNodeLayoutGetHeight(dock.node)==120);
      assert(YGNodeStyleGetPadding(dock.node,YGEdgeBottom).value==0);
      assert(YGNodeStyleGetMinHeight(chart.node).value == 0);
      assert(YGNodeStyleGetPadding(content.node,YGEdgeTop).value == 0 &&
             YGNodeStyleGetPadding(content.node,YGEdgeBottom).value == 0);
      assert(YGNodeLayoutGetWidth(library.node)==350 && YGNodeLayoutGetWidth(details.node)==540);
      assert(std::abs(bh-dh)<1);
      assert(dock.children.size()==2 && dock.children[0]==&options && dock.children[1]==&actionSlot);
      assert(YGNodeLayoutGetTop(dock.node)+YGNodeLayoutGetHeight(dock.node)==dimensions.second);
      assert(YGNodeLayoutGetTop(actionSlot.node)+YGNodeLayoutGetHeight(actionSlot.node)==YGNodeLayoutGetHeight(dock.node));
      assert(!controls.visible && chart.best.parent==&chart && options.parent==&dock && actionSlot.parent==&dock && tools.parent==&primary);
      assert(primary.parent==&details && settings.parent==&toolbar);
      assert(YGNodeLayoutGetWidth(actionSlot.node)==YGNodeLayoutGetWidth(details.node));
      assert(YGNodeLayoutGetTop(tools.node)>=YGNodeLayoutGetTop(records.node)+YGNodeLayoutGetHeight(records.node));
      assert(YGNodeLayoutGetHeight(viewer.node)==76 && YGNodeLayoutGetHeight(ranking.node)==76);
      assert(YGNodeLayoutGetHeight(primary.node)==164 && YGNodeLayoutGetHeight(button.node)==56);
    }
    if(dimensions.second<=dimensions.first)continue;
    assert(YGNodeLayoutGetHeight(controlsScroll.node)>0);
    assert(YGNodeLayoutGetTop(primary.node)>=YGNodeLayoutGetHeight(controlsScroll.node));
    assert(YGNodeLayoutGetTop(primary.node)+YGNodeLayoutGetHeight(primary.node)<=YGNodeLayoutGetHeight(controls.node)+1);
    assert(YGNodeLayoutGetLeft(controls.node)+YGNodeLayoutGetWidth(controls.node)<=YGNodeLayoutGetWidth(details.node)+1);
  }
  rendering::compactMenuCanvasActive=true;
  for (const auto dimensions : {std::pair{585,1266},std::pair{1266,585},std::pair{960,540},std::pair{1470,750},std::pair{1020,600},std::pair{585,1266}}) {
    rendering::window_width=dimensions.first;rendering::window_height=dimensions.second;
    root.setWidth(dimensions.first)->setHeight(dimensions.second);
    scene.updatePanelLayout();root.applyYogaLayout();
    options.content.setWidth(YGNodeLayoutGetWidth(options.node))->setHeight(YGNodeLayoutGetHeight(options.node));
    options.content.applyYogaLayout();
    assert(library.visible==(dimensions.second>dimensions.first));
    assert(YGNodeStyleGetDisplay(songs.node)==YGDisplayFlex);
    assert(YGNodeStyleGetDisplay(details.node)==YGDisplayFlex);
    assert(YGNodeLayoutGetWidth(songs.node)>180);
    assert(YGNodeLayoutGetHeight(browser.node)>200);
    assert(YGNodeLayoutGetHeight(start.node)==(dimensions.second>dimensions.first ? 66 : YGNodeLayoutGetHeight(dock.node)));
    assert(YGNodeLayoutGetHeight(search.node)==66);
    for (auto *iconButton : {scene.parseLogButton,scene.tasksButton}) {
      assert(YGNodeLayoutGetWidth(iconButton->node)==66);
      assert(YGNodeLayoutGetHeight(iconButton->node)==66);
    }
    assert(YGNodeLayoutGetWidth(search.node)>100);
    assert(YGNodeLayoutGetHeight(scroll.node)>0);
    assert(root.findViewByName("mainMenuPhoneLibrary")==nullptr);
    assert(root.findViewByName("mainMenuPhoneDetails")==nullptr);
    if (dimensions.second > dimensions.first) {
      assert(YGNodeStyleGetDisplay(summaryCells[0].node)==YGDisplayFlex);
      assert(YGNodeLayoutGetHeight(details.node)<=380);
      assert(primary.parent==&controls && options.parent==&controlsContent);
      assert(YGNodeStyleGetDisplay(dock.node)==YGDisplayNone);
    } else {
      assert(YGNodeLayoutGetHeight(header.node)==80);
      assert(YGNodeLayoutGetWidth(search.node)>200);
      assert(YGNodeLayoutGetHeight(scroll.node)>=240);
      assert(YGNodeLayoutGetLeft(toolbar.node)+YGNodeLayoutGetWidth(toolbar.node)<=dimensions.first+1);
      for (auto &tab : tabButtons) assert(YGNodeLayoutGetWidth(tab.node)>=66);
      assert(more.visible && !records.visible && !tools.visible && libraryToggle.visible);
      scene.moreActionsOpen_=true;
      scene.updateSelectorVisibility();root.applyYogaLayout();
      assert(records.visible && tools.visible && YGNodeLayoutGetHeight(scroll.node)>0);
      scene.moreActionsOpen_=false;scene.libraryDrawerOpen_=true;
      scene.updateSelectorVisibility();root.applyYogaLayout();
      assert(library.visible && YGNodeLayoutGetWidth(library.node)>=250 && !details.visible);
      scene.libraryDrawerOpen_=false;scene.chartSortPanelVisible=true;
      search.selected=true;scene.updateSearchFocus();
      assert(!scene.chartSortPanelVisible);
      assert(!header.visible && !dock.visible && !library.visible && !details.visible);
      assert(done.visible && !filter.visible && !sort.visible);
      assert(YGNodeLayoutGetWidth(search.node)>dimensions.first-120);
      assert(YGNodeLayoutGetTop(searchRow.node)==0);
      scene.trackSearchPointer({SDL_EVENT_FINGER_DOWN});
      search.selected=false;scene.updateSearchFocus();
      assert(!header.visible && "do not move a result out from under the finger");
      scene.trackSearchPointer({SDL_EVENT_FINGER_UP});
      scene.updateSearchFocus();
      assert(header.visible && dock.visible && details.visible && filter.visible && sort.visible);
      for (size_t i=0;i<summaryCells.size();++i) {
        assert(summaryCells[i].visible==(i<=2 || i==4));
        if (!summaryCells[i].visible) continue;
        const auto cell=summaryCells[i].node;
        assert(YGNodeLayoutGetWidth(cell)>=120);
        assert(YGNodeLayoutGetTop(cell)+YGNodeLayoutGetHeight(cell)<=YGNodeLayoutGetHeight(options.node)-8);
        assert(YGNodeLayoutGetLeft(cell)+YGNodeLayoutGetWidth(cell)<=YGNodeLayoutGetWidth(options.node)+1);
      }
      assert(YGNodeLayoutGetHeight(options.node)==YGNodeLayoutGetHeight(dock.node));
      assert(YGNodeLayoutGetHeight(actionSlot.node)==YGNodeLayoutGetHeight(dock.node));
      assert(YGNodeLayoutGetWidth(options.node)+YGNodeLayoutGetWidth(actionSlot.node)==dimensions.first);
      assert(YGNodeLayoutGetWidth(details.node)<=350);
      assert(primary.parent==&details && actionSlot.parent==&dock && options.parent==&dock);
      assert(YGNodeLayoutGetTop(dock.node)+YGNodeLayoutGetHeight(dock.node)==dimensions.second);
    }
  }

}
'''.replace("PRODUCTION_METHOD", method)
        with tempfile.TemporaryDirectory(prefix="asobmashow-menu-yoga-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [path], binary, Path(temp),
                includes=[root / "yoga", root / "src"],
                objects=[os.environ.get("ASOBMASHOW_TEST_YOGA_LIBRARY",
                                       str(root / "cmake-build-debug/yoga/yoga/libyogacore.a"))])
            subprocess.run([str(binary)], check=True)

    def test_utility_rails_keep_compact_controls_and_feedback_in_bounds(self):
        root = Path(__file__).resolve().parents[1]
        methods = "\n".join(extract((root / f"src/scene/{name}.cpp").read_text(),
                                    f"void {name}::updateLayoutInsets()")
                            for name in ("MusicPlayerScene", "IrUploadsScene"))
        source = r'''
#include <yoga/Yoga.h>
#include "rendering/ResponsiveUi.h"
#include <algorithm>
#include <cassert>
#include <string>
#include <string_view>
#include <vector>
enum class FlexDirection { Column=YGFlexDirectionColumn, Row=YGFlexDirectionRow };
enum class Edge { Left=YGEdgeLeft, Right=YGEdgeRight, Top=YGEdgeTop, Bottom=YGEdgeBottom, All=YGEdgeAll };
struct View {
  struct LayoutBatchScope {};
  YGNodeRef node=YGNodeNew();
  std::string name;
  std::vector<View*> children;
  explicit View(std::string n=""):name(n) {}
  virtual ~View() { YGNodeFree(node); }
  View* setWidth(float v) { YGNodeStyleSetWidth(node,v);return this; }
  View* setHeight(float v) { YGNodeStyleSetHeight(node,v);return this; }
  View* setSize(float w,float h) { return setWidth(w)->setHeight(h); }
  View* setWidthPercent(float v) { YGNodeStyleSetWidthPercent(node,v);return this; }
  View* setMinWidth(float v) { YGNodeStyleSetMinWidth(node,v);return this; }
  View* setMinHeight(float v) { YGNodeStyleSetMinHeight(node,v);return this; }
  View* setFlex(float v) { YGNodeStyleSetFlex(node,v);return this; }
  View* setFlexShrink(float v) { YGNodeStyleSetFlexShrink(node,v);return this; }
  View* setFlexWrap(YGWrap v) { YGNodeStyleSetFlexWrap(node,v);return this; }
  View* setFlexDirection(FlexDirection v) { YGNodeStyleSetFlexDirection(node,YGFlexDirection(v));return this; }
  View* setGap(float v) { YGNodeStyleSetGap(node,YGGutterAll,v);return this; }
  View* setPadding(Edge e,float v) { YGNodeStyleSetPadding(node,YGEdge(e),v);return this; }
  View* setDisplay(YGDisplay v) { YGNodeStyleSetDisplay(node,v);return this; }
  void applyYogaLayout() { YGNodeCalculateLayout(node,YGUndefined,YGUndefined,YGDirectionLTR); }
  void add(View& v) { children.push_back(&v);YGNodeInsertChild(node,v.node,children.size()-1); }
  View* findViewByName(const std::string &n) { if(name==n)return this; for(auto* c:children)if(auto* found=c->findViewByName(n))return found;return nullptr; }
};
struct ScrollView:View { View* getContentView() {return this;} void refreshContentLayout() {} };
namespace rendering { int window_width=1920,window_height=1080; }
struct Insets { int top=20,right=12,bottom=24,left=12; };
Insets getSafeAreaInsetsUi() { return {}; }
constexpr int kRailWidth=300,kHeaderHeight=80,kScreenPadding=24;
struct MusicPlayerScene {
  View *rootLayout,*contentLayout,*libraryNavButton,*favoritesNavButton,*playlistsNavButton,*playerNavButton,*statusText;
  View *libraryList=nullptr,*favoritesList=nullptr,*videoOverlayRoot=nullptr;
  bool embeddedTab=true; int tabTopInset=180;
  int lastSafeTop=-1,lastSafeLeft=-1,lastSafeBottom=-1,lastSafeRight=-1;
  void updateLayoutInsets();
};
struct IrUploadsScene {
  View *rootLayout,*contentLayout,*headerLayout,*providerStatusText,*openIrSettingsButton,*candidateCountText,*refreshButton,*selectAllButton,*clearButton;
  bool embeddedTab=true; int tabTopInset=180;
  int lastSafeTop=-1,lastSafeLeft=-1,lastSafeBottom=-1,lastSafeRight=-1;
  void updateLayoutInsets();
};
PRODUCTION_METHODS
void within(const View &child,const View &parent) {
  assert(YGNodeStyleGetDisplay(child.node)==YGDisplayFlex);
  assert(YGNodeLayoutGetWidth(child.node)>0 && YGNodeLayoutGetHeight(child.node)>0);
  assert(YGNodeLayoutGetLeft(child.node)>=0 && YGNodeLayoutGetTop(child.node)>=0);
  assert(YGNodeLayoutGetLeft(child.node)+YGNodeLayoutGetWidth(child.node)<=YGNodeLayoutGetWidth(parent.node)+1);
  assert(YGNodeLayoutGetTop(child.node)+YGNodeLayoutGetHeight(child.node)<=YGNodeLayoutGetHeight(parent.node)+1);
}
int main() {
  View musicRoot,musicContent,musicRail("musicNavigationRail"),musicWorkspace;
  View library,favorites,playlists,player,spacer("musicNavigationSpacer"),status;
  musicRoot.add(musicContent);musicContent.setFlex(1)->setMinHeight(0);musicContent.add(musicRail);musicContent.add(musicWorkspace);
  musicRail.setFlexShrink(0);musicWorkspace.setFlex(1)->setMinWidth(0)->setMinHeight(0);
  for(auto *button:{&library,&favorites,&playlists,&player}) musicRail.add(*button);
  musicRail.add(spacer);spacer.setFlex(1);musicRail.add(status);status.setHeight(72);
  MusicPlayerScene music{&musicRoot,&musicContent,&library,&favorites,&playlists,&player,&status};
  View irRoot,irHeader,irContent,irRail("irProviderRail"),identity("irProviderIdentity"),title,providerStatus,settings,count,refresh,irWorkspace;
  View toolbar("irSelectionToolbar"),selectAll,clear,selection;
  irRoot.add(irHeader);irRoot.add(irContent);irContent.setFlex(1)->setMinHeight(0);
  irContent.add(irRail);irContent.add(irWorkspace);irRail.setFlexShrink(0);
  irRail.add(identity);identity.setMinWidth(0)->setGap(4);identity.add(title);title.setHeight(46);identity.add(providerStatus);
  irRail.add(settings);irRail.add(count);count.setHeight(32)->setWidthPercent(100);irRail.add(refresh);refresh.setWidthPercent(100);
  irWorkspace.setFlex(1)->setMinWidth(0)->setMinHeight(0)->setPadding(Edge::All,24);irWorkspace.add(toolbar);
  toolbar.setFlexDirection(FlexDirection::Row)->setGap(10)->setFlexShrink(0);
  toolbar.add(selectAll);selectAll.setWidth(146);toolbar.add(clear);clear.setWidth(112);toolbar.add(selection);selection.setFlex(1)->setHeight(32);
  IrUploadsScene ir{&irRoot,&irContent,&irHeader,&providerStatus,&settings,&count,&refresh,&selectAll,&clear};
  for (bool compact:{false,true,false}) {
    rendering::compactMenuCanvasActive=compact;
    for (int width:{1920,1000,585,390,800,1920}) {
      rendering::window_width=width;rendering::window_height=1266;
      music.updateLayoutInsets();ir.updateLayoutInsets();
      for(auto *button:{&library,&favorites,&playlists,&player,&status}) within(*button,musicRail);
      for(auto *child:{&identity,&settings,&count,&refresh}) within(*child,irRail);
      within(selectAll,toolbar);within(clear,toolbar);
      within(musicRail,musicContent);within(irRail,irContent);
      if(width<900) {
        assert(YGNodeLayoutGetTop(status.node)>=YGNodeLayoutGetTop(library.node)+YGNodeLayoutGetHeight(library.node));
        assert(YGNodeLayoutGetTop(refresh.node)>=YGNodeLayoutGetTop(settings.node)+YGNodeLayoutGetHeight(settings.node));
        assert(YGNodeLayoutGetTop(irWorkspace.node)>=YGNodeLayoutGetTop(irRail.node)+YGNodeLayoutGetHeight(irRail.node));
      }
    }
  }
}
'''.replace("PRODUCTION_METHODS", methods)
        with tempfile.TemporaryDirectory(prefix="asobmashow-utility-yoga-") as temp:
            path, binary = Path(temp) / "test.cpp", Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [path], binary, Path(temp),
                includes=[root / "yoga", root / "src"],
                objects=[os.environ.get("ASOBMASHOW_TEST_YOGA_LIBRARY",
                                       str(root / "cmake-build-debug/yoga/yoga/libyogacore.a"))])
            subprocess.run([str(binary)], check=True)

    def test_text_overflow_clips_and_shrinks_before_marquee(self):
        root = Path(__file__).resolve().parents[1]
        production = (root / "src/view/TextView.cpp").read_text()
        method = extract(production, "void TextView::renderImpl(RenderContext &context)")
        method += "\n" + extract(production, "void TextView::renderTextAtOffset(")
        # Exercise production geometry/overflow decisions before GPU submission.
        method = method[:method.index("  const auto submitText")] + "  lastDraw = drawRect; ++draws; if (!clip) ++unclippedDraws; }"
        method += "\n" + extract(production, "SDL_Rect TextView::resolvedTextRect() const")
        method += "\n" + extract(production, "float TextView::marqueeOffset(int viewportWidth)")
        source = r"""
#include <cmath>
#include <optional>
#include "view/TextAnimationTiming.h"
using Uint64 = std::uint64_t;
Uint64 ticks = 100;
Uint64 SDL_GetTicks() { return ticks; }
namespace ui {
int frames = 0;
Uint64 redraw = 0;
void requestAnimationFrame() { ++frames; }
void requestRedrawAt(Uint64 when) { redraw = when; }
}
struct SDL_Rect { int x,y,w,h; };
struct RenderContext { struct OpacityScope { OpacityScope(RenderContext &, float) {} }; };
namespace bgfx { bool isValid(int value) { return value != 0; } }
struct TextView {
  enum class TextOverflow { Visible, Hidden, Marquee };
  struct Atlas { bool prepare(int, const char *) { return false; } };
  Atlas *glyphAtlas = nullptr;
  int font = 0;
  const char *text = "";
  TextOverflow overflow = TextOverflow::Marquee;
  int texture=1, width=0, height=30, draws=0, unclippedDraws=0;
  bool wrapEnabled=false, strikethrough_=false;
  SDL_Rect rect{0,0,200,30};
  SDL_Rect lastDraw{};
  enum TextAlign { LEFT, CENTER, RIGHT };
  enum TextVAlign { TOP, MIDDLE, BOTTOM };
  TextAlign align = LEFT;
  TextVAlign valign = MIDDLE;
  int fontSize = 26, minimumFontSize = 0;
  Uint64 marqueeStartedAt = 0;
  struct Bounds { float x, y, width, height; };
  std::optional<Bounds> fit;
  SDL_Rect resolvedTextRect() const;
  void createTexture() { texture=1; }
  int getContentWidth() const { return width; }
  int getContentHeight() const { return height; }
  int getContentX() const { return 0; }
  int getContentY() const { return 0; }
  int textLineHeight() const { return 30; }
  float getRotationDegrees() { return 0; }
  std::optional<Bounds> textFitBounds() const { return fit; }
  float marqueeOffset(int);
  void renderImpl(RenderContext &);
  void renderTextAtOffset(RenderContext &, int);
};
PRODUCTION_METHOD
#include <cassert>
int main() {
  RenderContext context;
  for(auto overflow : {TextView::TextOverflow::Marquee, TextView::TextOverflow::Hidden}) {
    TextView text; text.overflow=overflow;
    text.renderImpl(context);
    assert(text.draws==0 && "zero-width clipped labels must not draw across neighbouring columns");
    text.width=2; text.renderImpl(context);
    assert(text.draws==1 && text.unclippedDraws==0);
    text.height=0; text.renderImpl(context);
    assert(text.draws==1 && "zero-height clipped labels must not draw across neighbouring rows");
  }
  TextView editor; editor.width=110; editor.overflow=TextView::TextOverflow::Hidden;
  editor.renderTextAtOffset(context, -92);
  assert(editor.lastDraw.x==-92 && editor.unclippedDraws==0 && editor.lastDraw.w==200);
  editor.renderImpl(context);
  assert(editor.lastDraw.x==0 && "an editor offset cannot leak to ordinary labels");
  ui::redraw=0;
  TextView title;
  title.minimumFontSize=18; title.rect={0,0,260,26}; title.height=34;
  title.width=300; title.renderImpl(context);
  assert(title.lastDraw.w==260 && title.lastDraw.h==26 && title.lastDraw.y==4);
  title.width=220; title.renderImpl(context);
  assert(title.lastDraw.w==220 && title.lastDraw.h==22 && title.lastDraw.x==0);
  assert(ui::redraw==0 && ui::frames==0);
  title.width=180; title.renderImpl(context);
  assert(title.lastDraw.w==180 && title.lastDraw.h==18 && ui::redraw==0);
  title.width=132; title.renderImpl(context);
  assert(title.lastDraw.w==180 && title.lastDraw.h==18 && title.lastDraw.x==0);
  assert(ui::redraw==800);
  ticks=1800; title.renderImpl(context); // 48-pixel travel + initial hold
  assert(title.lastDraw.x==-48 && title.lastDraw.x+title.lastDraw.w==title.width);
  title.width=300; title.renderImpl(context);
  assert(title.lastDraw.w==260 && title.lastDraw.x==0);
  title.minimumFontSize=0; title.width=132; title.renderImpl(context);
  assert(title.lastDraw.w==260); // existing labels keep their original size
  title.minimumFontSize=18; title.wrapEnabled=true; title.renderImpl(context);
  assert(title.lastDraw.w==260); // wrapping keeps its measured layout
  title.wrapEnabled=false; title.fit=TextView::Bounds{0,0,100,10}; title.renderImpl(context);
  assert(title.lastDraw.w==100 && title.lastDraw.h==10); // explicit fit still wins
}
""".replace("PRODUCTION_METHOD", method)
        with tempfile.TemporaryDirectory(prefix="asobmashow-marquee-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [path], binary, Path(temp), standard=23, includes=[root / "src"])
            subprocess.run([str(binary)], check=True)

    def test_preview_actions_share_a_row_in_both_orientations(self):
        root = Path(__file__).resolve().parents[1]
        layout = (root / "src/scene/SettingsSceneLayout.cpp").read_text()
        start = layout.index("  auto *previewActions = new View();")
        actions = layout[start:layout.index("  rootLayout->addView(previewPanel);", start)]
        source = r'''
#include <yoga/Yoga.h>
#include <cassert>
#include <cmath>
#include <initializer_list>
enum class FlexDirection { Row=YGFlexDirectionRow, Column=YGFlexDirectionColumn };
struct View {
  YGNodeRef node=YGNodeNew();
  View* setWidth(float v) { YGNodeStyleSetWidth(node,v); return this; }
  View* setMinWidth(float v) { YGNodeStyleSetMinWidth(node,v); return this; }
  View* setFlex(float v) { YGNodeStyleSetFlex(node,v); return this; }
  View* setWidthPercent(float v) { YGNodeStyleSetWidthPercent(node,v); return this; }
  void setFlexDirection(FlexDirection v) { YGNodeStyleSetFlexDirection(node,YGFlexDirection(v)); }
  void setFlexWrap(YGWrap v) { YGNodeStyleSetFlexWrap(node,v); }
  void setGap(float v) { YGNodeStyleSetGap(node,YGGutterAll,v); }
  void setAlignItems(YGAlign v) { YGNodeStyleSetAlignItems(node,v); }
  void setJustifyContent(YGJustify v) { YGNodeStyleSetJustifyContent(node,v); }
  void addView(View* v) { YGNodeInsertChild(node,v->node,YGNodeGetChildCount(node)); }
};
int main() {
  for (bool compact : {false,true}) for (int width : {280,472,660}) {
    struct { bool compact; } metrics{compact};
    View panel,restart,done;
    View *previewPanel=&panel,*restartButton=&restart,*doneButton=&done;
    panel.setWidth(width);
    restart.setWidth(300); done.setWidth(300);
    YGNodeStyleSetHeight(restart.node,60); YGNodeStyleSetHeight(done.node,60);
    PRODUCTION_ACTIONS
    YGNodeCalculateLayout(panel.node,width,YGUndefined,YGDirectionLTR);
    assert(YGNodeLayoutGetTop(restart.node)==YGNodeLayoutGetTop(done.node));
    assert(YGNodeLayoutGetLeft(done.node)>=YGNodeLayoutGetWidth(restart.node));
    assert(YGNodeLayoutGetLeft(done.node)+YGNodeLayoutGetWidth(done.node)<=width);
    assert(std::abs(YGNodeLayoutGetWidth(done.node)-YGNodeLayoutGetWidth(restart.node))<=1);
  }
}
'''.replace("PRODUCTION_ACTIONS", actions)
        with tempfile.TemporaryDirectory(prefix="asobmashow-preview-actions-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [path], binary, Path(temp),
                includes=[root / "yoga"],
                objects=[os.environ.get("ASOBMASHOW_TEST_YOGA_LIBRARY",
                                       str(root / "cmake-build-debug/yoga/yoga/libyogacore.a"))])
            subprocess.run([str(binary)], check=True)

    def test_preview_controls_render_after_hud(self):
        root = Path(__file__).resolve().parents[1]
        base = (root / "src/scene/Scene.h").read_text()
        settings = (root / "src/scene/SettingsScene.h").read_text()
        render = extract(base, "void render()")
        policy = extract(settings if "renderViewBeforeScene(" in settings else base,
                         "bool renderViewBeforeScene(")
        source = r'''
#include <cassert>
#include <string>
#include <vector>
std::vector<std::string> draws;
struct RenderContext { explicit RenderContext(int) {} struct UiBatchScope { explicit UiBatchScope(RenderContext&) {} }; };
struct View { void render(RenderContext&) { draws.push_back("settings pane"); } };
struct Scene {
  struct { int uiBatchRenderer=0; } context;
  std::vector<View*> views;
  virtual bool renderViewBeforeScene(const View*) const { return true; }
  virtual void renderScene() { draws.push_back("HUD"); }
  PRODUCTION_RENDER
};
struct SettingsScene : Scene {
  bool previewActive=true;
  PRODUCTION_POLICY
};
int main() {
  View pane;
  SettingsScene settings;
  settings.views={&pane};
  settings.render();
  assert((draws==std::vector<std::string>{"HUD","settings pane"}));
  draws.clear();settings.previewActive=false;settings.render();
  assert((draws==std::vector<std::string>{"settings pane","HUD"}));
}
'''.replace("PRODUCTION_RENDER", render).replace("PRODUCTION_POLICY", policy)
        with tempfile.TemporaryDirectory(prefix="asobmashow-preview-layering-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build([path], binary, Path(temp))
            subprocess.run([str(binary)], check=True)

    def test_gameplay_title_uses_bottom_right_only_in_portrait(self):
        root = Path(__file__).resolve().parents[1]
        renderer = (root / "src/scene/play/BMSRenderer.cpp").read_text()
        methods = extract(renderer, "float BMSRenderer::gameplayHudTitleWidth() const") + "\n" + extract(
            renderer, "std::array<float, 4> BMSRenderer::gameplayHudTitleRect() const")
        methods += "\n" + extract(renderer, "float gameplayHudMetricsHeight(bool showPacemaker)")
        methods += "\n" + extract(renderer, "float gameplayHudMetricsY(bool showPacemaker)")
        title = renderer[renderer.index("  std::string fullTitle = chart->Meta.Title;"):
                         renderer.index("  titleText->setAlign(TextView::LEFT);")]
        source = r'''
#include <string>
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include "settings/PresentationOrientation.h"
constexpr float kHudMargin=28;
namespace rendering {
int window_width=1080,window_height=1920;
struct Insets { int top=30,right=10,bottom=40,left=20; };
Insets uiSafeAreaInsets() { return {}; }
}
float baseGameplayHudTitleWidth() { return 430; }
float gameplayHudMetricsWidth() { return 430; }
struct BMSRenderer {
  player_settings::PresentationOrientation presentationOrientation=player_settings::PresentationOrientation::Portrait;
  float gameplayHudTitleWidth() const;
  std::array<float,4> gameplayHudTitleRect() const;
  float projectedLaneLeftUiInBand(float,float) const { return 200; }
};
PRODUCTION_METHODS
int main() {
  BMSRenderer renderer;
  for (int height : {1100,1440,1920,2340}) {
    rendering::window_height=height;
    const auto rect=renderer.gameplayHudTitleRect();
    assert(rect[0]+rect[2]==1080-10-28);
    assert(rect[1]+rect[3]==height-28);
    for (bool pacemaker : {false, true})
      assert(gameplayHudMetricsY(pacemaker)+gameplayHudMetricsHeight(pacemaker)==height-28);
    assert(rect[0]>=20+28+430+28 && rect[2]>=430);
  }
  renderer.presentationOrientation=player_settings::PresentationOrientation::Landscape;
  const auto rect=renderer.gameplayHudTitleRect();
  assert(rect[0]==20+28 && rect[1]==30+28 && rect[2]==200-48-18);
  const auto titleFor = [](std::string name, std::string subtitle) {
    struct Chart { struct { std::string Title, SubTitle; } Meta; } value{{name,subtitle}};
    const auto *chart=&value;
    struct Label {
      std::string text;
      int minimum=0;
      void setText(const std::string &value) { text=value; }
      void setMinimumFontSize(int value) { minimum=value; }
    } label;
    auto *titleText=&label;
    PRODUCTION_TITLE
    assert(label.minimum==18);
    return label.text;
  };
  assert(titleFor("Song", "[ANOTHER]")=="Song [ANOTHER]");
  assert(titleFor("Song", "")=="Song");
  assert(titleFor("", "Subtitle")=="Subtitle");
  assert(titleFor("", "").empty());
  assert(titleFor("곡명", "부제")=="곡명 부제");
}
'''.replace("PRODUCTION_METHODS", methods).replace("PRODUCTION_TITLE", title)
        with tempfile.TemporaryDirectory(prefix="asobmashow-title-hud-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [path], binary, Path(temp),
                includes=[root / "src"])
            subprocess.run([str(binary)], check=True)

    def test_same_pixels_refresh_display_and_mouse_scales_without_bgfx_reset(self):
        root = Path(__file__).resolve().parents[1]
        production = (root / "src/main.cpp").read_text()
        scale = extract(production, "void rendering::updateUIScale(int renderW, int renderH)")
        resize = extract(production, "auto applyWindowResize = [&](int logicalW, int logicalH)")
        source = r'''
#include "rendering/ResponsiveUi.h"
#include "settings/PresentationOrientationState.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <mutex>
#define APP_DEBUG_LOG(...)
int s_window=1, activeBgfxResetFlags=0;
float scale = 1;
float SDL_GetWindowDisplayScale(int) { return scale; }
namespace platform { template<auto F> auto sdlMain(int w) { return F(w); } }
namespace rendering {
constexpr int design_width=1920, design_height=1080;
int window_width, window_height, render_width=1280, render_height=720;
float widthScale=1, heightScale=1, ui_scale_x, ui_scale_y;
int ui_offset_x, ui_offset_y, ui_view_width, ui_view_height;
void updateUIScale(int,int);
}
SCALE
void getWindowDrawableSize(int, int, int, int &w, int &h) { w = 1280; h = 720; }
namespace bgfx { void reset(int,int,int) { assert(false); } }
struct { void resize(int,int) { assert(false); } } s_postProcess;
int main() {
  using namespace rendering;
  struct {
    std::atomic_bool replayVideoExportActive{false};
    std::atomic_int bgfxResetFlags{0};
    std::mutex bgfxRenderMutex;
    struct Pacer { void reset(std::chrono::steady_clock::time_point) {} } framePacer;
    void restoreGameplayRenderViews() {}
  } context;
  player_settings::PresentationOrientationState presentationOrientation;
  struct { void setPresentationOrientation(player_settings::PresentationOrientation) {} } sceneManager;
  RESIZE;
  responsiveMenuSceneActive = true;
  updateUIScale(1280,720);
  assert(window_width == 1920 && widthScale == 1);
  scale = 2;
  assert(applyWindowResize(1280,720));
  assert(window_width == 960 && compactMenuCanvasActive && widthScale == 1);
  assert(applyWindowResize(640,360));
  assert(widthScale * 320 == 640 && heightScale * 180 == 360);
}
'''.replace("SCALE", scale).replace("RESIZE", resize)
        with tempfile.TemporaryDirectory(prefix="asobmashow-same-pixels-") as temp:
            path = Path(temp) / "test.cpp"
            compiler = FixtureCompiler.from_environment(shared_headers=True)
            binary = Path(temp) / ("test" + compiler.executable_suffix)
            path.write_text(source)
            compiler.build([path], binary, Path(temp), standard=23, includes=[root / "src"])
            subprocess.run([str(binary)], check=True)

    def test_queued_rotation_precedes_start_input(self):
        root = Path(__file__).resolve().parents[1]
        production = (root / "src/main.cpp").read_text()
        geometry = extract(production, "bool isWindowGeometryEvent(")
        loop = extract(production, "while (pollApplicationEvent(&e))")
        signature = "auto flushPendingResize = [&]()"
        flush = extract(production, signature) + ";" if signature in production else ""
        source = r'''
#include "settings/PresentationOrientationState.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <functional>
#include <vector>
constexpr int SDL_EVENT_MOUSE_MOTION=1, SDL_EVENT_FINGER_MOTION=2, SDL_EVENT_WINDOW_FIRST=4, SDL_EVENT_WINDOW_LAST=8,
              SDL_EVENT_WINDOW_RESIZED=4, SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED=5,
              SDL_EVENT_WINDOW_METAL_VIEW_RESIZED=6, SDL_EVENT_WINDOW_DISPLAY_CHANGED=7,
              SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED=8, SDL_EVENT_KEY_DOWN=9,
              SDL_EVENT_FINGER_DOWN=10, SDL_EVENT_FINGER_UP=11, SDL_EVENT_FINGER_CANCELED=12,
              SDL_EVENT_MOUSE_BUTTON_DOWN=13, SDL_EVENT_MOUSE_BUTTON_UP=14;
struct SDL_Event {
  int type=0;
  struct { int data1=0, data2=0; } window;
  struct { int touchID=0, fingerID=0; } tfinger;
};
GEOMETRY
struct Registry {
  std::function<void(const SDL_Event&)> dispatch;
  void handleSdlEventAndDispatch(const SDL_Event &event) { dispatch(event); }
};
struct Context { Registry inputDeviceRegistry; };
int main() {
  using namespace player_settings;
  for (const int resizeType : {SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED,
                               SDL_EVENT_WINDOW_METAL_VIEW_RESIZED,
                               SDL_EVENT_WINDOW_DISPLAY_CHANGED, SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED}) {
  assert(isWindowGeometryEvent(SDL_Event{.type=resizeType}));
  PresentationOrientationState orientation;
  orientation.updateViewport(1920,1080);
  PresentationOrientation locked = PresentationOrientation::Landscape;
  std::vector<int> registryEvents, sceneEvents;
  Context context{{[&](const SDL_Event &event) {
    if (!isWindowGeometryEvent(event)) registryEvents.push_back(event.type);
    if (event.type == SDL_EVENT_KEY_DOWN) {
      orientation.setGameplayLocked(true);
      locked=orientation.orientation();
    }
  }}};
  std::vector<SDL_Event> events{
      {.type=SDL_EVENT_WINDOW_RESIZED,.window={1920,1080}},
      {.type=resizeType,.window={1080,1920}},
      {.type=SDL_EVENT_KEY_DOWN},
      {.type=SDL_EVENT_FINGER_DOWN}, {.type=SDL_EVENT_FINGER_MOTION}, {.type=SDL_EVENT_FINGER_UP},
      {.type=SDL_EVENT_FINGER_DOWN}, {.type=SDL_EVENT_FINGER_MOTION}, {.type=SDL_EVENT_FINGER_CANCELED},
      {.type=SDL_EVENT_MOUSE_BUTTON_DOWN}, {.type=SDL_EVENT_MOUSE_MOTION}, {.type=SDL_EVENT_MOUSE_BUTTON_UP}};
  std::size_t eventIndex=0;
  auto pollApplicationEvent=[&](SDL_Event *event) {
    if(eventIndex==events.size())return false;
    *event=events[eventIndex++];return true;
  };
  SDL_Event e, pendingResizeEvent;
  bool hasPendingResize=false;
  auto processEvent=[&](const SDL_Event &event) {
    if (!isWindowGeometryEvent(event)) sceneEvents.push_back(event.type);
    if(event.type>=SDL_EVENT_WINDOW_FIRST && event.type<=SDL_EVENT_WINDOW_LAST)orientation.updateViewport(event.window.data1,event.window.data2);
  };
FLUSH
LOOP
  if(hasPendingResize)processEvent(pendingResizeEvent);
  assert(locked==PresentationOrientation::Portrait);
  assert(orientation.orientation()==PresentationOrientation::Portrait);
  assert(sceneEvents.size()==10 && sceneEvents==registryEvents);
  }
}
'''.replace("GEOMETRY", geometry).replace("FLUSH", flush).replace("LOOP", loop)
        with tempfile.TemporaryDirectory(prefix="asobmashow-rotation-start-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [path], binary, Path(temp),
                includes=[root / "src"])
            subprocess.run([str(binary)], check=True)

    def test_result_rotation_discards_old_photo_status_labels(self):
        root = Path(__file__).resolve().parents[1]
        production = (root / "src/scene/ResultScene.cpp").read_text()
        cleanup = extract(production, "void ResultScene::cleanupScene()")
        update = extract(production, "void ResultScene::setResultPhotoExportPresentation(")
        pointers = set(re.findall(r"^  (\w+) = nullptr;", cleanup, re.M))
        pointers.add("resultTouchExportPhotoText")
        resets = set(re.findall(r"^  (\w+)\.(?:reset|clear)\(", cleanup, re.M))
        values = set(re.findall(r"^  (\w+) =", cleanup, re.M)) - pointers - resets
        fields = "\n".join("  Label *" + name + " = nullptr;" for name in sorted(pointers))
        fields += "\n" + "\n".join("  Resettable " + name + ";" for name in sorted(resets))
        fields += "\n" + "\n".join("  int " + name + " = 0;" for name in sorted(values))
        source = r'''
#include <cassert>
#include <string>
#include <string_view>
struct Label {
  bool alive = true;
  std::string text;
  void setText(const std::string& value) { assert(alive); text=value; }
};
struct Resettable { void reset() {} void clear() {} };
struct Rankings { void close(int) {} };
struct Context { Rankings *irRankingService = nullptr; };
struct Local {
  bool irObservedSnapshotInitialized = true;
  int irObservedSnapshotRevision = 1;
  std::string irActionDiagnostic;
};
enum class ResultPhotoExportPresentation { Ready, Saved };
std::string_view resultPhotoExportLabel(ResultPhotoExportPresentation value) {
  return value == ResultPhotoExportPresentation::Ready ? "Ready" : "Saved";
}
struct ResultScene {
  Context context;
  Local local;
FIELDS
  Local *localSource() { return &local; }
  void cleanupScene();
  void setResultPhotoExportPresentation(ResultPhotoExportPresentation);
};
METHODS
int main() {
  ResultScene scene;
  Label oldCustomLabel, newBuiltInLabel;
  scene.resultTouchExportPhotoText = &oldCustomLabel;
  scene.cleanupScene();
  oldCustomLabel.alive = false;
  scene.exportPhotoButtonText = &newBuiltInLabel;
  scene.setResultPhotoExportPresentation(ResultPhotoExportPresentation::Saved);
  assert(newBuiltInLabel.text == "Saved");
  scene.setResultPhotoExportPresentation(ResultPhotoExportPresentation::Ready);
  assert(newBuiltInLabel.text == "Ready");
  assert(scene.resultTouchExportPhotoText == nullptr);
}
'''.replace("FIELDS", fields).replace("METHODS", cleanup + "\n" + update)
        with tempfile.TemporaryDirectory(prefix="asobmashow-result-photo-rotation-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build([path], binary, Path(temp))
            subprocess.run([str(binary)], check=True)

    def test_result_rotation_resizes_custom_controls_and_safe_area(self):
        root = Path(__file__).resolve().parents[1]
        method = extract((root / "src/scene/ResultScene.cpp").read_text(),
                         "void ResultScene::resizeResultLayout()")
        source = r'''
#include <array>
#include <cassert>
#include <initializer_list>
constexpr int YGUndefined = -1;
enum class Edge { Top, Right, Bottom, Left };
namespace app_theme { constexpr int resultBackdrop() { return 42; } }
struct View {
  struct LayoutBatchScope {};
  int width = 0, height = 0, minimum = 0, background = 0;
  void setBackgroundColor(int color) { background=color; }
  std::array<int, 4> margins{};
  void setSize(int w, int h) { width=w; height=h; }
  void setWidth(int w) { width=w; }
  void setHeight(int h) { height=h; }
  void setMinHeight(int h) { minimum=h; }
  View* setMargin(Edge edge, int n) { margins[int(edge)]=n; return this; }
};
struct Button : View {};
struct ScrollView : View { void refreshContentLayout() {} };
struct DefaultSkin { static void resizeResultLayout(View*, int, int) {} };
namespace rendering {
int window_width=1920, window_height=1080;
struct Insets { int top=0, right=0, bottom=0, left=0; } safe;
Insets uiSafeAreaInsets() { return safe; }
}
struct ResultScene {
  View viewport, root, controls, confirmation;
  Button restore;
  View *viewportLayout=&viewport, *rootLayout=&root;
  View *resultTouchControlsOverlay=&controls;
  Button *resultTouchControlsRestore=&restore;
  View *courseExitConfirmation=&confirmation;
  ScrollView *resultScroll=nullptr;
  std::array<int, 6> resultLayoutSignature{};
  void resizeResultLayout();
};
PRODUCTION_METHOD
int main() {
  ResultScene scene;
  scene.resizeResultLayout();
  rendering::window_width=1080;
  rendering::window_height=2340;
  rendering::safe={140, 0, 90, 0};
  scene.resizeResultLayout();
  for (View* view : std::array<View*, 5>{&scene.viewport, &scene.root, &scene.controls,
                     &scene.restore, &scene.confirmation}) {
    assert(view->width==1080 && view->height==2340);
  }
  assert(scene.viewport.background==0); // Custom skins own their background.
  ScrollView scroll;
  scene.resultScroll=&scroll;
  scene.resultLayoutSignature={};
  scene.resizeResultLayout();
  assert(scene.viewport.background==app_theme::resultBackdrop());
  assert(scene.viewport.width==1080 && scene.viewport.height==2340);
  assert(scene.root.width==1080 && scene.root.minimum==2200);
  assert(scroll.margins[0]==140 && scroll.margins[2]==0);
  rendering::safe={160, 0, 100, 0};
  scene.resizeResultLayout();
  assert(scene.root.minimum==2180 && scroll.margins[0]==160 && scroll.margins[2]==0);
  rendering::window_width=2340;
  rendering::window_height=1080;
  rendering::safe={0, 140, 60, 140};
  scene.resizeResultLayout();
  assert(scene.viewport.background==app_theme::resultBackdrop());
  assert(scene.viewport.width==2340 && scene.viewport.height==1080);
  assert(scene.root.width==2060 && scene.root.minimum==1080 && scroll.margins[2]==0);
  assert(scene.controls.width==2340 && scene.controls.height==1080);
}
'''.replace("PRODUCTION_METHOD", method)
        with tempfile.TemporaryDirectory(prefix="asobmashow-result-rotation-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build([path], binary, Path(temp))
            subprocess.run([str(binary)], check=True)

    def test_orientation_numeric_controls_accept_their_own_ranges(self):
        root = Path(__file__).resolve().parents[1]
        shared = (root / "src/scene/SettingsSceneShared.h").read_text()
        methods = "\n".join(extract(shared, "inline float " + name + "(")
                            for name in ["clampLaneAngle", "clampLaneLength", "clampPlayAreaWidth"])
        source = r'''
#include "settings/PresentationGeometryPolicy.h"
#include <algorithm>
#include <cmath>
#include <cassert>
#include <limits>
struct AppSettings {
  player_settings::PresentationOrientation orientation = player_settings::PresentationOrientation::Landscape;
  auto geometryPolicy() const { return player_settings::presentationGeometryPolicy(orientation); }
};
PRODUCTION_METHODS
int main() {
  AppSettings settings;
  assert(clampLaneLength(settings, 32) == 12);
  assert(clampPlayAreaWidth(settings, 16) == 12);
  settings.orientation = player_settings::PresentationOrientation::Portrait;
  assert(clampLaneLength(settings, 32) == 32);
  assert(clampPlayAreaWidth(settings, 15) == 15);
  assert(clampPlayAreaWidth(settings, 1) == 2);
  assert(clampLaneAngle(settings, std::numeric_limits<float>::quiet_NaN()) == 0);
  assert(clampLaneLength(settings, std::numeric_limits<float>::infinity()) == 16);
}
'''.replace("PRODUCTION_METHODS", methods)
        with tempfile.TemporaryDirectory(prefix="asobmashow-orientation-controls-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [path], binary, Path(temp),
                includes=[root / "src"])
            subprocess.run([str(binary)], check=True)

    def test_portrait_camera_keeps_all_eight_lanes_in_view(self):
        root = Path(__file__).resolve().parents[1]
        method = extract((root / "src/main.cpp").read_text(),
                         "void resetViewTransform(uint16_t bgaWidth, uint16_t bgaHeight,")
        renderer = (root / "src/scene/play/BMSRenderer.cpp").read_text()
        configure = extract(renderer, "void BMSRenderer::configure(")
        frame_start = configure.index("const auto frame = rendering::framePortraitPlayfield(")
        frame_call = configure[frame_start:configure.index(";", frame_start) + 1]
        source = r'''
#include <algorithm>
#include "rendering/PortraitPlayfieldFraming.h"
#include <cassert>
#include <cmath>
#include <cstdint>
namespace bx {
struct Vec3 { float x, y, z; };
float toRad(float v) { return v * 3.14159265359f / 180; }
template<class... T> void mtxOrtho(T...) {}
}
namespace bgfx {
using ViewId = uint16_t;
struct Caps { bool homogeneousDepth = true; };
Caps* getCaps() { static Caps caps; return &caps; }
template<class... T> void setViewTransform(T...) {}
template<class... T> void setViewRect(T...) {}
}
struct Camera {
  bx::Vec3 eye{}, at{};
  float aspect = 0;
  Camera& edit() { return *this; }
  Camera& setFov(float) { return *this; }
  Camera& setPosition(bx::Vec3 p) { eye = p; return *this; }
  Camera& setLookAt(bx::Vec3 p) { at = p; return *this; }
  Camera& setAspectRatio(float a) { aspect = a; return *this; }
  template<class... T> Camera& setViewRect(T...) { return *this; }
  Camera& commit() { return *this; }
  void render() {}
};
namespace rendering {
int window_width = 1920, window_height = 1080, render_width = 1920, render_height = 1080;
int ui_offset_x = 0, ui_offset_y = 0, ui_view_width = 1920, ui_view_height = 1080;
constexpr int ui_view = 0, bga_view = 1, bga_layer_view = 2, clear_view = 3;
struct Insets { int top=0, right=0, bottom=0, left=0; } safe;
Insets uiSafeAreaInsets() { return safe; }
Camera game_camera;
Camera* main_camera = &game_camera;
}
namespace gameplay_geometry { constexpr float kPlayAreaCenterX = 4; }
struct AppSettings {
  float laneLength = 8, laneAngleDegrees = 13.4;
  player_settings::PresentationOrientation orientation = player_settings::PresentationOrientation::Landscape;
  const AppSettings &presentation() const { return *this; }
  auto activePresentationOrientation() const { return orientation; }
  float playAreaWidthForKeyMode(int) const { return 8; }
};
PRODUCTION_METHOD
auto configuredRendererFrame(float configuredLaneLength, float playAreaWidth,
                             float angle, float aspect) {
  const auto safe=rendering::uiSafeAreaInsets();
  RENDERER_FRAME_CALL
  return frame;
}
int main() {
  using namespace rendering;
  AppSettings settings;
  resetViewTransform(1920,1080,4,5,6,settings);
  assert(std::abs(game_camera.eye.z + 2.1f) < .0001f);
  for (int height : {1440, 1920, 2340}) {
    settings.orientation = player_settings::PresentationOrientation::Portrait;
    settings.laneLength = 16;
    settings.laneAngleDegrees = 0;
    window_width = 1080;
    window_height = height;
    resetViewTransform(1080,height,4,5,6,settings);
    const float angle = bx::toRad(settings.presentation().laneAngleDegrees);
    const float depthAtJudge = -game_camera.eye.y * std::sin(angle)
                              - game_camera.eye.z * std::cos(angle);
    const float visibleWidth = 2 * depthAtJudge * std::tan(bx::toRad(60))
                               * game_camera.aspect;
    assert(visibleWidth >= 8 && "portrait camera must show scratch and all seven keys");
    safe={120,20,0,30};
    resetViewTransform(1080,height,4,5,6,settings);
    const auto eye=game_camera.eye, target=game_camera.at;
    safe.bottom=120;
    const auto frame=configuredRendererFrame(settings.laneLength, 8,
        settings.laneAngleDegrees, float(window_width)/window_height);
    assert(-frame.cameraDepth==eye.z && frame.lookAtY==target.y &&
           "renderer reconfiguration must keep the same edge-to-edge framing");
    resetViewTransform(1080,height,4,5,6,settings);
    assert(game_camera.eye.z==eye.z && game_camera.at.y==target.y &&
           "bottom safe area must not shift or shrink the built-in playfield");
    safe={};
  }
}
'''.replace("PRODUCTION_METHOD", method).replace("RENDERER_FRAME_CALL", frame_call)
        with tempfile.TemporaryDirectory(prefix="asobmashow-portrait-camera-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [path], binary, Path(temp), standard=23,
                includes=[root / "src"])
            subprocess.run([str(binary)], check=True)

    def test_replay_export_restores_menu_geometry_and_density(self):
        root = Path(__file__).resolve().parents[1]
        exporter = (root / "src/ReplayVideoExporter.cpp").read_text()
        methods = "\n".join(extract(exporter, signature) + ";" for signature in (
            "struct ReplayVideoRenderGeometryState",
            "void restoreReplayVideoRenderGeometry(",
            "class ScopedReplayVideoRenderGeometry"))
        methods += "\n" + extract((root / "src/main.cpp").read_text(),
                                     "void rendering::updateUIScale(int renderW, int renderH)")
        source = r'''
#include "rendering/ResponsiveUi.h"
#include <cassert>
int s_window=1;
float SDL_GetWindowDisplayScale(int) { return 3.0f; }
namespace platform { template<auto F> auto sdlMain(int w) { return F(w); } }
namespace rendering {
constexpr int design_width=1920, design_height=1080;
int window_width=585, window_height=1266, render_width=1170, render_height=2532;
float widthScale=3, heightScale=3, ui_scale_x=2, ui_scale_y=2;
int ui_offset_x=0,ui_offset_y=0,ui_view_width=1170,ui_view_height=2532;
void updateUIScale(int,int);
}
METHODS
template<class Geometry> void finishGeometry(Geometry &geometry) {
  if constexpr (requires { geometry.restorePrimaryAndFinish(); })
    geometry.restorePrimaryAndFinish();
  else
    geometry.restorePrimary();
}
int main() {
  using namespace rendering;
  responsiveMenuSceneActive=true;
  compactMenuCanvasActive=true;
  {
    ScopedReplayVideoRenderGeometry geometry(1170,2532);
    for (int frame=0;frame<2;++frame) {
      geometry.applyExport();
      assert(window_width==1080 && !compactMenuCanvasActive);
      geometry.restorePrimary();
      assert(window_width==585 && window_height==1266);
      assert(responsiveMenuSceneActive && compactMenuCanvasActive);
    }
    geometry.applyExport();
  }
  assert(window_width==585 && responsiveMenuSceneActive && compactMenuCanvasActive);
  {
    ScopedReplayVideoRenderGeometry geometry(1920,1080);
    geometry.applyExport();
    assert(window_width==1920 && !responsiveMenuSceneActive);
    // Final render cleanup restores the menu before releasing renderer ownership.
    finishGeometry(geometry);
    assert(window_width==585 && window_height==1266 && compactMenuCanvasActive);
    // The owner can resize while the export worker finishes encoding the MP4.
    updateUIScale(2532,1170);
    assert(window_width==1266 && window_height==585 && compactMenuCanvasActive);
  }
  assert(window_width==1266 && window_height==585 &&
         render_width==2532 && render_height==1170 &&
         "finished export destruction must not overwrite a newer viewport");
}
'''.replace("METHODS", methods)
        with tempfile.TemporaryDirectory(prefix="asobmashow-export-geometry-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [path], binary, Path(temp), standard=23,
                includes=[root / "src"])
            subprocess.run([str(binary)], check=True)

    def test_phone_menu_canvas_preserves_tablet_and_gameplay_coordinates(self):
        root = Path(__file__).resolve().parents[1]
        source = r"""
#include "rendering/ResponsiveUi.h"
#include <cassert>
int main() {
  using rendering::responsiveMenuCanvasWidth;
  using rendering::usesCompactMenuCanvas;
  assert(usesCompactMenuCanvas(1170, 2532, 3, true));
  assert(usesCompactMenuCanvas(2532, 1170, 3, true));
  assert(usesCompactMenuCanvas(1080, 2400, 3, true)); // Android density.
  assert(!usesCompactMenuCanvas(1600, 2560, 2, true));
  assert(!usesCompactMenuCanvas(1200, 1800, 2, true)); // 600-point breakpoint.
  assert(usesCompactMenuCanvas(599, 900, 1, true));
  assert(!usesCompactMenuCanvas(1170, 2532, 3, false));
  assert(responsiveMenuCanvasWidth(1170, 2532, 390, true) == 585);
  assert(responsiveMenuCanvasWidth(2532, 1170, 844, true) == 1266);
  assert(responsiveMenuCanvasWidth(2048, 2732, 1024, false) == 1080);
  assert(responsiveMenuCanvasWidth(2732, 2048, 1366, false) == 1920);
  assert(responsiveMenuCanvasWidth(1170, 2532, 390, false) == 1080);
  assert(responsiveMenuCanvasWidth(2532, 1170, 844, false) == 1920);
  // A 66-unit phone control occupies 44 logical points at either pixel density.
  for (const int density : {2, 3}) {
    const int drawable = 390 * density;
    const auto canvas = responsiveMenuCanvasWidth(drawable, 844 * density, 390, true);
    assert(66.0 * drawable / canvas / density == 44.0);
  }
}
"""
        with tempfile.TemporaryDirectory(prefix="asobmashow-phone-canvas-") as temp:
            path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [path], binary, Path(temp), standard=23,
                includes=[root / "src"])
            subprocess.run([str(binary)], check=True)

    def test_portrait_and_landscape_keep_readable_units_and_valid_coordinates(self):
        root = Path(__file__).resolve().parents[1]
        method = extract((root / "src/main.cpp").read_text(),
                         "void rendering::updateUIScale(int renderW, int renderH)")
        source = r'''
#include <cassert>
#include <cmath>
#include "rendering/ResponsiveUi.h"
void *s_window = nullptr;
float SDL_GetWindowDisplayScale(void *) { return 1; }
namespace platform { template<auto Function> float sdlMain(void *window) { return Function(window); } }
namespace rendering {
constexpr int design_width = 1920, design_height = 1080;
int render_width = 1, render_height = 1;
int window_width = 1920, window_height = 1080;
int ui_view_width = 1920, ui_view_height = 1080;
int ui_offset_x = 0, ui_offset_y = 0;
float ui_scale_x = 1, ui_scale_y = 1;
void updateUIScale(int, int);
}
PRODUCTION_METHOD
int main() {
  using namespace rendering;
  updateUIScale(1920, 1080);
  assert(window_width == 1920 && window_height == 1080);
  updateUIScale(1080, 1920);
  assert(window_width == 1080 && window_height == 1920 &&
         "portrait must not shrink a 1920-unit desktop across a phone");
  assert(ui_scale_x == 1 && ui_scale_y == 1);
  updateUIScale(1170, 2532);
  assert(window_width == 1080 && window_height == 2337);
  assert(std::abs(585 / ui_scale_x - 540) < .01f);
  assert(std::abs(1266 / ui_scale_y - 1168.6154f) < .01f);
  updateUIScale(2532, 1170);
  assert(window_width == 1920 && window_height == 887);
  updateUIScale(0, 0);
  assert(render_width == 2532 && render_height == 1170 &&
         "transient zero-sized drawables must preserve the last valid transform");
  assert(std::isfinite(ui_scale_x) && ui_scale_x > 0);
}
'''.replace("PRODUCTION_METHOD", method)
        with tempfile.TemporaryDirectory(prefix="asobmashow-ui-scale-") as temp:
            source_path = Path(temp) / "test.cpp"
            binary = Path(temp) / "test"
            source_path.write_text(source)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [source_path], binary, Path(temp), standard=23,
                includes=[root / "src"])
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
