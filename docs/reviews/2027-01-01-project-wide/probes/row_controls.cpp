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
  for (int x : {180, 80}) {
    for (int end : {90, 65, 30}) {
      int clicks = 0, row = 0;
      RecyclerView<int> list([](int a, int b) { return a == b; });
      list.setSize(200, 205);
      list.itemHeight = 60;
      list.onCreateView = [&](const int &) {
        auto *item = new View();
        auto *button = new Button();
        button->setSize(130, 60);
        button->setOnClickListener([&] { ++clicks; });
        item->addView(button);
        return item;
      };
      list.onBind = [](View *, const int &, int, bool) {};
      list.onActivated = [&](const int &item, int) { row = item; };
      list.setItems(std::vector<int>{1, 2, 3, 4, 5, 6});
      auto send = [&](Uint32 type, int y) {
        auto event = finger(type, y);
        event.tfinger.x = float(x) / rendering::render_width;
        list.handleEvents(event);
      };
      send(SDL_EVENT_FINGER_DOWN, 90);
      send(SDL_EVENT_FINGER_MOTION, end);
      send(SDL_EVENT_FINGER_UP, end);
      std::cout << "x=" << x << " drag=" << 90-end << " offset=" << list.scrollOffset
                << " button=" << clicks << " row=" << row << "\n";
    }
  }
}
