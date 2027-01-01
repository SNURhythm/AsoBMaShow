from contextlib import chdir
from tempfile import TemporaryDirectory
from review_probe import ROOT


with TemporaryDirectory(prefix="asobma-review-") as work, chdir(work):
    # Only extract the touch dispatch paths. Geometry is identity and both offsets are away from edges.
    import subprocess as sp
    from pathlib import Path
    root=str(ROOT)
    def source(name): return sp.check_output(['git','-C',root,'show',rev+':src/view/'+name],text=True)
    def body(s, label):
     i=s.index(label); j=s.index('{',i); d=1
     while d:
      j+=1; d+=(s[j]=='{')-(s[j]=='}')
     return s[i:j+1].replace(' override','')
    down='case SDL_EVENT_FINGER_DOWN: {'
    motion='case SDL_EVENT_FINGER_MOTION: {'
    for rev in ('cec7b762','62287429'):
     r=source('RecyclerView.h')
     scroll=source('ScrollView.cpp')
     button=body(source('Button.cpp'),'bool Button::handleEventsImpl')
     handle=body(r,'inline bool handleEventsImpl')
     code="""
    #include <cmath>
    #include <iostream>
    #include <vector>
    enum{SDL_EVENT_MOUSE_BUTTON_DOWN,SDL_EVENT_MOUSE_BUTTON_UP,SDL_EVENT_MOUSE_MOTION,SDL_EVENT_FINGER_DOWN,SDL_EVENT_FINGER_MOTION,SDL_EVENT_FINGER_UP,SDL_EVENT_FINGER_CANCELED};
    using SDL_FingerID=int;
    struct SDL_TouchFingerEvent {float x,y;int touchID=1,fingerID=1,timestamp=0;};
    struct SDL_Event {int type;SDL_TouchFingerEvent tfinger;};
    struct EventDispatchLifetime{EventDispatchLifetime(auto&){} bool alive(){return true;}};
    namespace sdl_pointer_event{bool isMouseSynthesizedTouch(auto&){return false;}bool isTouchSynthesizedMouse(auto&){return false;}}
    namespace rendering{void normalizedToUi(float x,float y,float&a,float&b){a=x;b=y;}}
    void fingerEventToUi(const auto&e,float&x,float&y){x=e.x;y=e.y;}
    void eventToUi(const auto&e,float&x,float&y){x=e.x;y=e.y;}
    bool isInsideButton(auto&,float x,float){return x>100;}
    struct Row{
     int activeTouchId=-1;
     void cancelPointerInput(){activeTouchId=-1;}
     void notifyPointerEventConsumed(const SDL_Event &e){if(e.type==SDL_EVENT_FINGER_CANCELED)cancelPointerInput();}
     bool handleEvents(SDL_Event &event){switch(event.type){"""+body(button,down)+"""}return true;}
    };
    struct Base{
     float scrollOffset=0,touchPressX=0,touchPressY=0,touchLastY=0;
     int touchId=-1,touchDevice=0,touchPressIndex=-1;
     bool touchDragging=false,childDragging=false;
     struct Momentum{void beginDrag(int){} void recordDragDelta(float,int){} void stop(){}}touchMomentum;
     void revealScrollbar(){} void clampScrollOffset(){} void updateContentPosition(){} void updateVisibleItems(bool){}
     bool isInside(float,float){return true;}bool isInsideContent(float,float){return true;}
     int itemCount(){return 30;} int indexAtUiY(float){return 1;}
    };
    struct List:Base{
     Row row;std::vector<std::pair<Row*,int>>viewEntries{{&row,1}};std::vector<Row*> recycledViewEntries;
     void cancelPointerInput(){onPointerInputCancelled();}
     """+body(r,'inline bool scrollBy(float')+body(r,'void onPointerInputCancelled()')+body(r,'void onPointerEventConsumed(')
     code+=body(r,'bool ownsTouch')+body(r,'bool withinTapSlop') if rev=='62287429' else body(r,'inline static bool shouldForwardEventToVisibleItems')
     code+=handle[:handle.index('switch (event.type) {')]+'switch(event.type){'+body(handle,down)+body(handle,motion)+'} return true;}'
     code+="""
     bool handleEvents(SDL_Event&e){return handleEventsImpl(e);}
    };
    struct Outer:Base{
     List list; List *contentView=&list;
     int activeTouchId=-1;
     float pressedTouchUiX=0,pressedTouchUiY=0,lastTouchUiY=0;
     bool touchPressedInside=false,touchCapturedByContent=false,cancelTouchClick=false;
     """+next(l for l in scroll.splitlines() if 'constexpr float kDragThresholdUi' in l).replace('constexpr','static constexpr')+body(scroll,'bool ScrollView::scrollBy(').replace('ScrollView::','')+"""
     bool send(int type,float x,float y){SDL_Event event{type,{x,y}};switch(type){"""+body(scroll[scroll.index('bool ScrollView::handleEventsImpl'):],down)+body(scroll[scroll.index('bool ScrollView::handleEventsImpl'):],motion)+"""
     }return true;}
    };
    int main(){for(float x:{150.f,50.f}){Outer v;v.send(SDL_EVENT_FINGER_DOWN,x,150);
     for(float y:{125.f,100.f}){v.send(SDL_EVENT_FINGER_MOTION,x,y);
     std::cout<<(x>100?"button":"blank")<<" dy="<<150-y<<" inner="<<v.list.scrollOffset<<" outer="<<v.scrollOffset<<"\\n";}}}
    """
     sp.run(['clang++','-std=c++20','-x','c++','-','-o','nested-probe'],input=code,text=True,check=True)
     print(rev,sp.check_output(['./nested-probe'],text=True).strip())
    Path('nested-probe').unlink()
