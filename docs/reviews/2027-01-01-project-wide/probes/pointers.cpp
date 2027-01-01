#include "view/RecyclerView.h"
#include "view/ScrollView.h"
#include "view/Button.h"
#include <iostream>
static SDL_Event finger(Uint32 type, int y, int id=1) {
  SDL_Event event{};
  event.type=type;
  event.tfinger.touchID=1;
  event.tfinger.fingerID=id;
  event.tfinger.x=80.0f/rendering::render_width;
  event.tfinger.y=float(y)/rendering::render_height;
  return event;
}
int main() {
  rendering::render_width=rendering::window_width=1920;
  rendering::render_height=rendering::window_height=1080;
  rendering::ui_scale_x=rendering::ui_scale_y=1;
  RecyclerView<int> list([](int a,int b){return a==b;});
  list.setSize(200,200);
  list.itemHeight=60;
  list.onCreateView=[](const int &){return new View();};
  list.onBind=[](View*,const int&,int,bool){};
  int value=0;
  list.onActivated=[&](const int &item,int){value=item;};
  auto reset=[&] { list.cancelPointerInput();list.setItems(std::vector<int>{1,2,3,4,5,6});value=0; };
  auto send=[&](Uint32 type,int y,int id=1){auto e=finger(type,y,id);list.handleEvents(e);};
  for(int button : {SDL_BUTTON_LEFT,SDL_BUTTON_RIGHT,SDL_BUTTON_MIDDLE}) {
    reset();
    SDL_Event e{};
    e.button.x=80; e.button.y=90; e.button.which=1; e.button.button=button;
    e.type=SDL_EVENT_MOUSE_BUTTON_DOWN; list.handleEvents(e);
    std::cout<<"mouse "<<button<<" down "<<value;
    e.type=SDL_EVENT_MOUSE_BUTTON_UP; list.handleEvents(e);
    std::cout<<" up "<<value<<"\n";
  }
  reset();
  send(SDL_EVENT_FINGER_DOWN,90);
  list.setItems(std::vector<int>{21,22,23,24,25,26});
  send(SDL_EVENT_FINGER_UP,90);
  std::cout<<"pressed 2, items replaced, release activated "<<value<<"\n";
  reset();
  send(SDL_EVENT_FINGER_DOWN,90);
  send(SDL_EVENT_FINGER_MOTION,70);
  send(SDL_EVENT_FINGER_UP,70);
  std::cout<<"ordered value "<<value<<" offset "<<list.scrollOffset<<"\n";
  reset();
  send(SDL_EVENT_FINGER_DOWN,90);
  send(SDL_EVENT_FINGER_UP,70);
  send(SDL_EVENT_FINGER_MOTION,70);
  std::cout<<"main-loop order value "<<value<<" offset "<<list.scrollOffset<<"\n";
  reset();
  send(SDL_EVENT_FINGER_DOWN,90);
  send(SDL_EVENT_FINGER_MOTION,50);
  send(SDL_EVENT_FINGER_DOWN,90,2);
  send(SDL_EVENT_FINGER_UP,90,2);
  send(SDL_EVENT_FINGER_MOTION,30);
  send(SDL_EVENT_FINGER_UP,30);
  std::cout<<"second contact value "<<value<<" offset "<<list.scrollOffset<<"\n";
}
