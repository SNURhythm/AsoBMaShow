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
  rendering::render_width = rendering::window_width = 1920;
  rendering::render_height = rendering::window_height = 1080;
  rendering::ui_scale_x = rendering::ui_scale_y = 1;
  int clicked = 0;
  RecyclerView<int> list([](int a, int b) { return a == b; });
  list.setSize(200,205);
  list.itemHeight = 60;
  list.onCreateView = [&](const int &) { return new Button(); };
  list.onBind = [&](View *view, const int &item, int, bool) {
    static_cast<Button *>(view)->setOnClickListener([&, item]{ clicked = item; });
  };
  list.setItems(std::vector<int>{1,2,3,4,5,6});
  auto deliver = [&](View &target, Uint32 type, int y, int id=1) {
    auto e = finger(type,y,id);
    return target.handleEvents(e);
  };
  for (int y : {90, 200, 220, 270, 330}) {
    clicked = 0;
    deliver(list, SDL_EVENT_FINGER_DOWN, y);
    deliver(list, SDL_EVENT_FINGER_UP, y);
    std::cout << "clip bottom=" << list.getContentY()+list.getContentHeight()
              << " y=" << y << " clicked=" << clicked << "\n";
  }
  clicked = 0;
  deliver(list, SDL_EVENT_FINGER_DOWN, 90);
  list.clear();
  list.setItems(std::vector<int>{101,102,103,104,105,106});
  deliver(list, SDL_EVENT_FINGER_UP, 90);
  std::cout << "pressed 2, clear, reuse, released=" << clicked << "\n";
  for (bool cancel : {false, true}) {
    int clicks = 0;
    View page;
    page.setSize(200, 200);
    auto *button = new Button();
    button->setSize(200, 200);
    button->setOnClickListener([&]{ ++clicks; });
    page.addView(button);
    deliver(page, SDL_EVENT_FINGER_DOWN, 90);
    if (cancel) page.cancelPointerInput();
    page.setVisible(false);
    deliver(page, SDL_EVENT_FINGER_UP, 90);
    page.setVisible(true);
    for (int id : {2,3,4}) {
      deliver(page, SDL_EVENT_FINGER_DOWN, 90, id);
      deliver(page, SDL_EVENT_FINGER_UP, 90, id);
    }
    std::cout << "cancel=" << cancel << " three new taps after page returns=" << clicks << "\n";
  }
}
