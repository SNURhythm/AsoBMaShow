#include "scene/play/GuidedAccessInstructionView.h"
#include "scene/ChartReadmeModal.h"
#include "scene/ChartSourceOverlay.h"
#include "view/LegalNoticeReader.h"
#include "scene/PublicApologyModal.h"
#include "view/FocusNavigation.h"
#include "library/DocumentLinks.h"
#include "library/ReadmeTranslation.h"
#include "rendering/ResponsiveUi.h"
#include "StorageTestSupport.h"
#include "view/RecyclerView.h"
#include <thread>
#include <chrono>
#include "rendering/UniformCache.h"
#include "view/TextInputBox.h"
#include "view/BlockingOverlayView.h"
#include "view/TextView.h"
#include "view/Button.h"
#include "view/OverlayPortal.h"
#include "view/DropdownView.h"
#include "view/ScrollView.h"
#include "i18n/Localization.h"
#include "view/IconText.h"
#include "view/UiTheme.h"
#include "view/AppTheme.h"
#include "scene/play/GuidedAccessReminder.h"
#include "scene/play/GuidedAccessButtonCue.h"
#include "ui/PresentationSchedule.h"

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

// Count real shaping requests without replacing SDL_ttf's measurements.
#undef TTF_GetStringSize
extern "C" bool SDLCALL TTF_GetStringSize(
    TTF_Font *, const char *, size_t, int *, int *);

// Keep modal tests deterministic and independent of system model downloads.
namespace readme_translation {
namespace test {
bool qualitySupported = true;
std::uint64_t active = 0;
int starts = 0;
bool highFidelity = false;
std::string source, target;
}
bool supported() { return true; }
bool qualitySelectionSupported() { return test::qualitySupported; }
void start(std::uint64_t id, const std::string &, const std::string &target,
           const std::string &source, bool highFidelity) {
  test::active = id; ++test::starts;
  test::source = source; test::target = target; test::highFidelity = highFidelity;
}
void stop(std::uint64_t id) { if (test::active == id) test::active = 0; }
}

namespace rendering {
bgfx::VertexLayout PosTexCoord0Vertex::ms_decl;
bgfx::VertexLayout PosColorVertex::ms_decl;
bgfx::VertexLayout PosTexVertex::ms_decl;
int window_width = design_width;
int window_height = design_height;
int render_width = design_width;
int render_height = design_height;
float widthScale = 1.0F;
float heightScale = 1.0F;
float ui_scale_x = 1.0F;
float ui_scale_y = 1.0F;
int ui_offset_x = 0;
int ui_offset_y = 0;
int ui_view_width = design_width;
int ui_view_height = design_height;
} // namespace rendering

namespace {

ipad_hardware::ButtonLocation testButtonLocation;
ipad_hardware::ButtonLocation GetIOSHardwareButtonLocation() { return testButtonLocation; }
struct TestSafeInsets { float top = 0, right = 0, bottom = 0, left = 0; };
TestSafeInsets GetIOSSafeAreaInsetsNormalized() { return {}; }
constexpr uint32_t kIconLock = 0xf023;
constexpr uint32_t kIconLockOpen = 0xf3c1;
struct ReminderUIFixture {
  View root;
  gameplay::GuidedAccessReminder guidedAccessReminder;
  struct { bool guidedAccessReminderSkipped = false; } options;
  View *guidedAccessReminderLayout = nullptr;
  TextView *guidedAccessReminderTitle = nullptr;
  TextView *guidedAccessReminderWhy = nullptr;
  GuidedAccessInstructionView *guidedAccessReminderHelp = nullptr;
  GuidedAccessInstructionView *guidedAccessReminderDisableHelp = nullptr;
  TextView *guidedAccessReminderIcon = nullptr;
  View *guidedAccessButtonMarker = nullptr;
  TextView *guidedAccessButtonHint = nullptr;
  TextView *guidedAccessButtonCheck = nullptr;
  View *pauseButton = nullptr, *practiceRestartButton = nullptr, *practiceHudText = nullptr;
  View *skinResetLayoutButton = nullptr, *pauseLayout = nullptr;
  void addView(View *view) { root.addView(view); }
  void returnFromGuidedAccessReminder() {}
  void showGuidedAccessReminder();
};
#include "guided_access_reminder_ui.inc"

int clearCompositionCalls = 0;
int stringSizeCalls = 0;
SDL_Rect nativeInputRect{};
bool copyAccepted = false;
int copyAlerts = 0;
std::string copiedText;
int pointerChangeCount = 0;
int textCursorToken, arrowCursorToken, otherCursorToken;
SDL_Cursor *testPointer = nullptr;

void expect(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

class InspectableTextInputBox final : public TextInputBox {
public:
  using TextInputBox::TextInputBox;

  [[nodiscard]] SDL_Rect textRect() const { return resolvedTextRect(); }
};

void testTextPresentationInvalidationAndDeadlines() {
  TextView text(app_theme::font, 20);
  text.setDeferredTextureMaterialization(true);
  text.setSize(100, 40);
  text.setText("A long text label that needs to scroll across its narrow frame");
  auto revision = ui::revisions();
  text.setAlign(TextView::RIGHT);
  expect(ui::revisions() != revision, "single-line alignment wakes presentation");
  revision = ui::revisions();
  text.setAlign(TextView::RIGHT);
  expect(ui::revisions() == revision, "equal alignment keeps presentation idle");
  text.setVAlign(TextView::BOTTOM);
  expect(ui::revisions() != revision, "vertical alignment wakes presentation");
  revision = ui::revisions();
  text.setVAlign(TextView::BOTTOM);
  text.setText(text.getText());
  text.setColor(text.currentColor());
  expect(ui::revisions() == revision, "equal text appearance stays idle");

  text.setAlign(TextView::LEFT);
  text.setOverflow(TextView::TextOverflow::Marquee);
  RenderContext context;
  ui::FrameDemand demand;
  {
    ui::FrameDemandScope scope(demand);
    text.render(context);
  }
  expect(!demand.animation && demand.redrawAt.has_value(),
         "visible marquee hold declares a timed redraw");
  demand = {};
  context.pushScissor(2000, 2000, 10, 10);
  {
    ui::FrameDemandScope scope(demand);
    text.render(context);
  }
  context.popScissor();
  expect(!demand.animation && !demand.redrawAt,
         "clipped marquee requests no redraw");

  TextInputBox input(app_theme::font, 20);
  input.setSize(200, 40);
  input.setEditingText("hello");
  revision = ui::revisions();
  input.setEditingText("hello");
  expect(ui::revisions() == revision, "equal editing text leaves caret timing alone");
  input.onSelected();
  expect(ui::revisions() != revision, "programmatic focus wakes the caret");
  demand = {};
  const auto before = SDL_GetTicks();
  {
    ui::FrameDemandScope scope(demand);
    input.render(context);
  }
  expect(!demand.animation && demand.redrawAt &&
             *demand.redrawAt >= before + 500 && *demand.redrawAt <= SDL_GetTicks() + 500,
         "focused caret declares its next blink instead of continuous frames");
  input.onUnselected();
  demand = {};
  {
    ui::FrameDemandScope scope(demand);
    input.render(context);
  }
  expect(!demand.animation && !demand.redrawAt, "unfocused input settles");
}

void click(TextInputBox &input, int x, int y) {
  SDL_Event down{};
  down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  down.button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  down.button.button = SDL_BUTTON_LEFT;
  down.button.which = 1;
  down.button.x = x;
  down.button.y = y;
  SDL_Event up = down;
  up.type = SDL_EVENT_MOUSE_BUTTON_UP;
  up.button.type = SDL_EVENT_MOUSE_BUTTON_UP;
  input.handleEvents(down);
  input.handleEvents(up);
}

void testDefaultHorizontalPadding() {
  InspectableTextInputBox input("assets/fonts/notosanscjkjp.ttf", 18);
  input.setSize(240, 52);
  input.applyYogaLayout();
  input.setEditingText("query");

  expect(input.textRect().x == input.getX() + 12,
         "left-aligned text uses the default leading inset");
}

void testLayoutDraftRestoresCursorAndSelectionWithoutCommitting() {
  TextInputBox::EditingDraft draft;
  int commits = 0;
  {
    TextInputBox input(app_theme::font, 18);
    input.setSize(240, 52);
    input.onEditingFinished([&](const std::string &) { ++commits; });
    input.restoreEditingDraft({"6한0", 1, 4});
    draft = input.editingDraft();
  }
  TextInputBox replacement(app_theme::font, 18);
  replacement.setSize(240, 52);
  replacement.onEditingFinished([&](const std::string &) { ++commits; });
  replacement.restoreEditingDraft(draft);
  expect(replacement.getSelected() && replacement.getText() == "6한0" && commits == 0,
         "a layout replacement restores the draft and focus without submitting");
  SDL_Event edit{};
  edit.type = SDL_EVENT_TEXT_INPUT;
  edit.text.text = "5";
  replacement.handleEvents(edit);
  expect(replacement.getText() == "650" && replacement.editingDraft().cursor == 2,
         "the restored UTF-8 range is replaced at the original caret");
  replacement.endEditing();
  expect(commits == 1, "only an explicit editing finish submits the new text");
}

void testSingleCompletionAndActiveImeArea() {
  TextInputBox input(app_theme::font, 18);
  input.setSize(300, 48);
  input.setEditingText("123");
  int submits = 0, finishes = 0;
  input.onSubmit([&](const std::string &value) {
    expect(value == "123", "submission sees the committed draft");
    ++submits;
    input.endEditing(); // A listener can also request a blur.
  });
  input.onEditingFinished([&](const std::string &) { ++finishes; });
  for (const auto key : {SDLK_RETURN, SDLK_KP_ENTER}) {
    input.beginEditing();
    SDL_Event enter{};
    enter.type = SDL_EVENT_KEY_DOWN;
    enter.key.key = key;
    enter.key.repeat = true;
    input.handleEvents(enter);
    expect(input.getSelected(), "a held Enter cannot submit a newly focused field");
    enter.key.repeat = false;
    input.handleEvents(enter);
    expect(!input.getSelected(), "keyboard confirmation ends editing");
    enter.key.repeat = true;
    input.handleEvents(enter);
    input.endEditing();
  }
  input.beginEditing();
  input.navigate(NavigationAction::Confirm, 1);
  input.endEditing();
  expect(submits == 3 && finishes == 3, "each keyboard or controller confirmation finishes once");

  input.beginEditing();
  SDL_Event edit{};
  edit.type = SDL_EVENT_TEXT_EDITING;
  edit.edit.text = "한";
  edit.edit.start = 1;
  input.handleEvents(edit);
  expect(input.hasComposition(), "the active editor has a preedit");
  const auto activeRect = nativeInputRect;
  TextInputBox inactive(app_theme::font, 18);
  inactive.setPosition(350, 140, YGPositionTypeAbsolute);
  inactive.setSize(200, 52);
  inactive.setEditingText("あ");
  inactive.applyYogaLayout();
  expect(nativeInputRect.x == activeRect.x && nativeInputRect.y == activeRect.y &&
             nativeInputRect.w == activeRect.w && nativeInputRect.h == activeRect.h,
         "layout and text of an inactive field cannot replace the active IME rectangle");
  SDL_Event cancel{};
  cancel.type = SDL_EVENT_KEY_DOWN;
  cancel.key.key = SDLK_ESCAPE;
  input.handleEvents(cancel);
  expect(!input.hasComposition() && input.getSelected() && input.getText() == "123",
         "Escape cancels only the pending preedit");
  input.endEditing();
  expect(submits == 3 && finishes == 4, "ordinary blur never submits");
  inactive.beginEditing();
  expect(nativeInputRect.x != activeRect.x || nativeInputRect.y != activeRect.y,
         "the next selected field installs its own native rectangle immediately");
  inactive.endEditing();
}

void testCutDeletesOnlyAfterClipboardSuccess() {
  TextInputBox input(app_theme::font, 18);
  input.setSize(300, 48);
  input.restoreEditingDraft({"가나다", 6, 3});
  int changes = 0;
  input.onTextChanged([&](const std::string &) { ++changes; });
  SDL_Event cut{};
  cut.type = SDL_EVENT_KEY_DOWN;
  cut.key.key = SDLK_X;
  cut.key.mod = SDL_KMOD_CTRL;
  copyAccepted = false;
  input.handleEvents(cut);
  const auto preserved = input.editingDraft();
  expect(preserved.text == "가나다" && preserved.cursor == 6 && preserved.anchor == 3 &&
             changes == 0 && copyAlerts == 1,
         "failed cut keeps raw text, cursor and selection and reports the failure");
  copyAccepted = true;
  input.handleEvents(cut);
  expect(copiedText == "나" && input.getText() == "가다" &&
             changes == 1 && copyAlerts == 1,
         "successful cut copies and removes exactly the selected text once");
  input.endEditing();
}

void testEditingGraphemesAndWordBoundaries() {
  TextInputBox input(app_theme::font, 18);
  input.setSize(340, 52);
  input.beginEditing();
  auto key = [&](SDL_Keycode code, SDL_Keymod mod = 0) {
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.key = code;
    event.key.mod = mod;
    input.handleEvents(event);
  };
  for (const auto mod : {SDL_KMOD_CTRL, SDL_KMOD_ALT}) {
    for (const std::string space : {" ", "  ", "　", "\u00a0"}) {
      input.setEditingText("가" + space + "나");
      key(SDLK_BACKSPACE, mod);
      expect(input.getText() == "가" + space, "one-letter word deletion keeps the preceding word");
      input.setEditingText("가" + space + "나다");
      key(SDLK_HOME);
      key(SDLK_DELETE, mod);
      expect(input.getText() == space + "나다", "forward word deletion leaves the following word");
      key(SDLK_DELETE, mod);
      expect(input.getText().empty(), "word deletion consumes leading spaces before a word");
    }
  }
  for (const std::string unit : {"が", "か\u3099", "가", "👨‍👩‍👧‍👦", "🇰🇷", "👍🏽"}) {
    input.setEditingText(unit);
    key(SDLK_BACKSPACE);
    expect(input.getText().empty(), "Backspace removes a complete visible character");
    input.setEditingText(unit + "x");
    key(SDLK_HOME);
    key(SDLK_RIGHT);
    expect(input.editingDraft().cursor == unit.size(), "Right follows extended grapheme boundaries");
    key(SDLK_LEFT, SDL_KMOD_SHIFT);
    key(SDLK_DELETE);
    expect(input.getText() == "x", "selection and Delete use the same grapheme boundary");
    input.setEditingText(unit + "x");
    key(SDLK_HOME);
    key(SDLK_DELETE);
    expect(input.getText() == "x", "forward Delete removes the whole character");
  }
  input.endEditing();
}

void testBorrowedSdl3TextIsCopied() {
  TextInputBox input("assets/fonts/notosanscjkjp.ttf", 18);
  input.setSize(240, 52);
  input.beginEditing();
  const std::string expected = std::string(96, 'a') + "한글";
  {
    std::string borrowed = expected;
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_EDITING;
    event.edit.text = borrowed.c_str();
    event.edit.start = 96;
    event.edit.length = 2;
    input.handleEvents(event);
    borrowed.assign(borrowed.size(), 'x');
  }
  expect(input.getText() == expected,
         "SDL3 composition copies borrowed text beyond the old fixed-size buffer");
  {
    std::string borrowed = expected;
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_INPUT;
    event.text.text = borrowed.c_str();
    input.handleEvents(event);
    borrowed.clear();
  }
  expect(input.getText() == expected,
         "committing SDL3 text replaces composition and owns the event text");
  input.endEditing();
}

void testClearButtonVisibilityAndCallback() {
  TextInputBox input("assets/fonts/notosanscjkjp.ttf", 18);
  input.setSize(240, 52);
  input.applyYogaLayout();
  input.setEditingText("query");

  int notifications = 0;
  std::string lastText;
  input.onTextChanged([&](const std::string &text) {
    ++notifications;
    lastText = text;
  });
  input.setClearable(true);

  expect(input.isClearButtonVisible(),
         "configured non-empty input shows its clear button");
  clearCompositionCalls = 0;
  click(input, input.getX() + input.getWidth() - 18,
        input.getY() + input.getHeight() / 2);
  expect(input.getText().empty(), "clear button clears the editing value");
  expect(clearCompositionCalls == 1,
         "clear button cancels the platform IME composition");
  expect(notifications == 1 && lastText.empty(),
         "clear button publishes exactly one normal text change");
  expect(!input.isClearButtonVisible(),
         "clear button hides after the field becomes empty");
}

void testEmptyInputHasNoClearHitTarget() {
  TextInputBox input("assets/fonts/notosanscjkjp.ttf", 18);
  input.setSize(240, 52);
  input.applyYogaLayout();
  input.setEditingText("");
  input.setClearable(true);

  expect(!input.isClearButtonVisible(),
         "configured empty input keeps its clear button hidden");
  click(input, input.getX() + input.getWidth() - 18,
        input.getY() + input.getHeight() / 2);
  expect(input.getSelected(),
         "empty input trailing edge remains part of the text field");
  input.onUnselected();
}

void testEmptyInputKeepsItsVisibleFrame() {
  struct RecordingBackend final : rendering::UiBatchBackend {
    std::vector<rendering::PosColorVertex> vertices;

    bool submit(const rendering::UiBatchSubmission &submission) noexcept override {
      vertices.insert(vertices.end(), submission.colorVertices.begin(),
                      submission.colorVertices.end());
      return true;
    }
  } backend;
  rendering::UiBatchRenderer renderer(backend);
  RenderContext context(renderer);
  context.pushScissor(0, 0, 300, 100);

  TextInputBox input("assets/fonts/notosanscjkjp.ttf", 18);
  input.setSize(240, 52);
  input.setBackgroundColor(Color(20, 30, 40, 255));
  input.setBorderColor(Color(80, 90, 100, 255));
  input.setBorderWidth(1);
  input.applyYogaLayout();

  for (const char *value : {"", "query", ""}) {
    input.setEditingText(value);
    renderer.begin();
    backend.vertices.clear();
    input.render(context);
    renderer.end();

    bool paintedBackground = false;
    bool paintedBorder = false;
    for (const auto &vertex : backend.vertices) {
      paintedBackground |= vertex.abgr == Color(20, 30, 40, 255).toABGR();
      paintedBorder |= vertex.abgr == Color(80, 90, 100, 255).toABGR();
    }
    expect(paintedBackground && paintedBorder,
           "input paints its background and border before typing and after "
           "clearing");
    expect(input.getWidth() == 240 && input.getHeight() == 52,
           "clearing text preserves the input layout frame");
  }

  click(input, 120, 26);
  expect(input.getSelected(), "cleared input remains clickable");
  input.onUnselected();
  context.popScissor();
}

void testFocusedInputConsumesItsInitiatingTouch() {
  TextInputBox input("assets/fonts/notosanscjkjp.ttf", 18);
  input.setSize(240, 52);
  input.setPositionNoLayout(450, 735, YGPositionTypeAbsolute);
  input.applyYogaLayout();
  input.setEditingText("needle");
  input.beginEditing();

  SDL_Event down{};
  down.type = SDL_EVENT_FINGER_DOWN;
  down.tfinger.type = SDL_EVENT_FINGER_DOWN;
  down.tfinger.fingerID = 7;
  down.tfinger.x = 570.0F / static_cast<float>(rendering::design_width);
  down.tfinger.y = 757.0F / static_cast<float>(rendering::design_height);
  expect(!input.handleEvents(down),
         "a focused native text input consumes its initiating touch");

  SDL_Event up = down;
  up.type = SDL_EVENT_FINGER_UP;
  up.tfinger.type = SDL_EVENT_FINGER_UP;
  expect(!input.handleEvents(up),
         "the initiating text touch keeps its matching release");
  input.endEditing();
}

SDL_Event selectionPointer(bool touch, Uint32 type, int x, int y,
                           SDL_FingerID id = 7) {
  SDL_Event event{};
  event.type = type;
  if (touch) {
    event.tfinger.touchID = 1;
    event.tfinger.fingerID = id;
    event.tfinger.x = static_cast<float>(x) / rendering::window_width;
    event.tfinger.y = static_cast<float>(y) / rendering::window_height;
  } else if (type == SDL_EVENT_MOUSE_MOTION) {
    event.motion.which = 1;
    event.motion.state = SDL_BUTTON_LMASK;
    event.motion.x = x;
    event.motion.y = y;
  } else {
    event.button.which = 1;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.x = x;
    event.button.y = y;
  }
  return event;
}

void testMeasuredCaretAndScrollingStayInSync() {
  TextInputBox input(app_theme::font, 18);
  input.setSize(720, 52);
  input.setClearable(true);
  input.setPadding(Edge::Left, 42);
  input.beginEditing();
  const auto click = [&](int x, bool touch = false) {
    auto down = selectionPointer(touch, touch ? SDL_EVENT_FINGER_DOWN : SDL_EVENT_MOUSE_BUTTON_DOWN,
                                 x, input.getY() + 20);
    auto up = selectionPointer(touch, touch ? SDL_EVENT_FINGER_UP : SDL_EVENT_MOUSE_BUTTON_UP,
                               x, input.getY() + 20);
    input.handleEvents(down);
    input.handleEvents(up);
  };
  for (const std::string text : {"AVAVAVAVAVAVAVAVAVz", "가나다라마바사z", "がい가a"}) {
    input.setEditingText(text);
    asobmashow::text::GraphemeBoundaries units;
    units.assign(text);
    for (const auto offset : units.offsets()) {
      const int x = input.getContentX() + input.measureTextWidth(text.substr(0, offset));
      click(x);
      expect(input.editingDraft().cursor == offset && nativeInputRect.x == x,
             "mouse hits and caret drawing use the same shaped prefix width");
    }
  }

  const auto key = [&](SDL_Keycode keycode, SDL_Keymod mod = 0) {
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.key = keycode;
    event.key.mod = mod;
    input.handleEvents(event);
  };
  const auto visible = [&] {
    return nativeInputRect.x >= input.getContentX() &&
           nativeInputRect.x + 2 <= input.getContentX() + input.getContentWidth();
  };
  input.setSize(200, 52);
  input.applyYogaLayout();
  const std::string longText = "가나다라마바사아자차카타파하あいうえおかきくけこ";
  input.setEditingText(longText);
  expect(visible() && input.isClearButtonVisible(), "the long query ends before the clear button");
  click(nativeInputRect.x, true);
  expect(input.editingDraft().cursor == longText.size(), "touch hit testing reverses horizontal scroll");
  key(SDLK_HOME);
  expect(input.editingDraft().cursor == 0 && nativeInputRect.x == input.getContentX(),
         "Home reveals the start of a scrolled query");
  key(SDLK_END);
  key(SDLK_LEFT, SDL_KMOD_SHIFT);
  expect(visible() && input.editingDraft().anchor == longText.size(),
         "shift selection keeps its trailing caret visible");
  const auto selected = input.editingDraft().cursor;
  click(nativeInputRect.x);
  expect(input.editingDraft().cursor == selected, "clicking after scrolling round-trips the caret");
  key(SDLK_END);
  SDL_Event edit{};
  edit.type = SDL_EVENT_TEXT_EDITING;
  edit.edit.text = "조합";
  edit.edit.start = 1;
  input.handleEvents(edit);
  expect(visible() && input.getText() == longText + "조합",
         "the composition cursor and preedit follow the horizontally scrolled text");
  key(SDLK_ESCAPE);
  key(SDLK_A, SDL_KMOD_CTRL);
  key(SDLK_BACKSPACE);
  expect(input.getText().empty() && !input.isClearButtonVisible() &&
             nativeInputRect.x == input.getContentX(),
         "clearing a scrolled input restores its original origin");
  input.endEditing();
}

void testHoverCursorAcrossFieldsAndOverlays() {
  View root(0, 0, 420, 210);
  const auto addInput = [](View &parent, int x, int y) {
    auto *input = new TextInputBox(app_theme::font, 18);
    input->setSize(140, 50);
    input->setPosition(x, y, YGPositionTypeAbsolute);
    parent.addView(input);
    return input;
  };
  addInput(root, 0, 0);
  auto *second = addInput(root, 150, 0);
  auto *scroll = new ScrollView(0, 60, 200, 60);
  scroll->setPosition(0, 60, YGPositionTypeAbsolute);
  auto *content = new View(0, 0, 200, 160);
  addInput(*content, 0, 75);
  scroll->setContentView(content);
  root.addView(scroll);
  root.applyYogaLayout();
  const auto move = [&](int x, int y, bool touch = false) {
    auto event = selectionPointer(false, SDL_EVENT_MOUSE_MOTION, x, y);
    event.motion.state = 0;
    if (touch) event.motion.which = SDL_TOUCH_MOUSEID;
    root.handleEvents(event);
  };
  const auto textPointer = reinterpret_cast<SDL_Cursor *>(&textCursorToken);
  const auto arrow = reinterpret_cast<SDL_Cursor *>(&arrowCursorToken);
  TextInputBox::releaseCachedCursors();
  testPointer = arrow;
  pointerChangeCount = 0;
  move(180, 20);
  move(190, 25);
  move(20, 25);
  move(321, 25, true);
  expect(testPointer == textPointer && pointerChangeCount == 1,
         "siblings and synthetic touch motion cannot reset a hovered text cursor");
  move(320, 25);
  move(325, 25);
  expect(testPointer == arrow && pointerChangeCount == 2,
         "leaving all fields resets the cursor only once");
  move(20, 150);
  expect(testPointer == arrow, "a clipped text field cannot claim the cursor outside its scroll area");
  move(180, 20);
  auto *overlay = new BlockingOverlayView(0, 0, 420, 210);
  overlay->setZIndex(10);
  root.addView(overlay);
  move(180, 20);
  expect(testPointer == arrow, "the modal overlay suppresses covered text fields");
  overlay->setVisible(false);
  second->setPosition(0, 0, YGPositionTypeAbsolute);
  root.applyYogaLayout();
  move(20, 25);
  expect(testPointer == textPointer, "overlapping inputs agree on the text cursor");
  auto *other = reinterpret_cast<SDL_Cursor *>(&otherCursorToken);
  testPointer = other;
  move(330, 25);
  expect(testPointer == other, "leaving a field preserves a cursor selected by another control");
}

void testConsumedReleaseEndsTextSelectionWithoutEndingEditing() {
  for (bool touch : {false, true}) {
    View root(0, 0, 240, 120);
    auto *input = new TextInputBox("assets/fonts/notosanscjkjp.ttf", 18);
    input->setSize(240, 50);
    input->setPosition(0, 0, YGPositionTypeAbsolute);
    input->setEditingText("needle");
    root.addView(input);
    auto *disabled = new Button(0, 60, 240, 50);
    disabled->setPosition(0, 60, YGPositionTypeAbsolute);
    disabled->setEnabled(false);
    root.addView(disabled);
    root.applyYogaLayout();
    input->beginEditing();
    int changes = 0;
    int finished = 0;
    input->onTextChanged([&](const std::string &) { ++changes; });
    input->onEditingFinished([&](const std::string &) { ++finished; });
    auto down = selectionPointer(touch, touch ? SDL_EVENT_FINGER_DOWN : SDL_EVENT_MOUSE_BUTTON_DOWN,
                                 120, 25);
    expect(!root.handleEvents(down), "focused field starts selection gesture");
    auto unrelated = selectionPointer(touch, touch ? SDL_EVENT_FINGER_UP : SDL_EVENT_MOUSE_BUTTON_UP,
                                      220, 80, 8);
    if (!touch) unrelated.button.button = SDL_BUTTON_RIGHT;
    expect(!root.handleEvents(unrelated), "disabled sibling consumes unrelated text release");
    auto move = selectionPointer(touch, touch ? SDL_EVENT_FINGER_MOTION : SDL_EVENT_MOUSE_MOTION,
                                 60, 25);
    expect(!root.handleEvents(move), "unrelated release preserves text selection gesture");
    auto up = selectionPointer(touch, touch ? SDL_EVENT_FINGER_UP : SDL_EVENT_MOUSE_BUTTON_UP,
                               220, 80);
    expect(!root.handleEvents(up), "disabled sibling consumes text selection release");
    expect(input->getSelected() && input->getText() == "needle" &&
               changes == 0 && finished == 0,
           "covered selection release preserves focus and text without callbacks");
    move = selectionPointer(touch, touch ? SDL_EVENT_FINGER_MOTION : SDL_EVENT_MOUSE_MOTION,
                            220, 25);
    expect(root.handleEvents(move),
           "released text selection does not capture subsequent pointer motion");
    down = selectionPointer(touch, touch ? SDL_EVENT_FINGER_DOWN : SDL_EVENT_MOUSE_BUTTON_DOWN,
                            120, 25, 9);
    expect(!root.handleEvents(down), "focused input accepts the next selection gesture");
    input->endEditing();
  }
}

void testConsumedReleaseCancelsPendingTextFocus() {
  View root(0, 0, 240, 120);
  auto *input = new TextInputBox("assets/fonts/notosanscjkjp.ttf", 18);
  input->setSize(240, 50);
  input->setPosition(0, 0, YGPositionTypeAbsolute);
  root.addView(input);
  auto *disabled = new Button(0, 60, 240, 50);
  disabled->setPosition(0, 60, YGPositionTypeAbsolute);
  disabled->setEnabled(false);
  root.addView(disabled);
  root.applyYogaLayout();
  auto down = selectionPointer(true, SDL_EVENT_FINGER_DOWN, 120, 25);
  expect(!root.handleEvents(down) && !input->getSelected(),
         "unfocused input waits for its touch release before opening the editor");
  auto up = selectionPointer(true, SDL_EVENT_FINGER_UP, 220, 80);
  expect(!root.handleEvents(up) && !input->getSelected(),
         "covered pending-focus release does not focus the input");
  up = selectionPointer(true, SDL_EVENT_FINGER_UP, 120, 25);
  expect(root.handleEvents(up) && !input->getSelected(),
         "a later unmatched release cannot revive cancelled pending focus");
  down = selectionPointer(true, SDL_EVENT_FINGER_DOWN, 120, 25, 9);
  up = selectionPointer(true, SDL_EVENT_FINGER_UP, 120, 25, 9);
  expect(!root.handleEvents(down) && !root.handleEvents(up) && input->getSelected(),
         "a fresh touch can still focus the input after cancellation");
  input->endEditing();
}

void testBeginEditingUsesTheLatestDeclaredInputFrame() {
  nativeInputRect = {};
  TextInputBox input("assets/fonts/notosanscjkjp.ttf", 18);
  input.setSize(240, 52);
  input.setPositionNoLayout(450, 735, YGPositionTypeAbsolute);
  input.beginEditing();

  expect(nativeInputRect.x >= input.getX() &&
             nativeInputRect.x < input.getX() + input.getWidth() &&
             nativeInputRect.y >= input.getY() &&
             nativeInputRect.y < input.getY() + input.getHeight() &&
             nativeInputRect.w > 0 && nativeInputRect.h > 0,
         "begin editing frames the platform editor at the declared touch "
         "target");
  input.endEditing();
}

void testLanguageRefreshPreservesRawTextAndFocusedInput() {
  i18n::setLanguage(i18n::Language::English);
  View root;
  auto *button = new Button(0, 0, 200, 40);
  auto *label = new TextView("assets/fonts/notosanscjkjp.ttf", 20);
  label->setDeferredTextureMaterialization(true);
  label->setLocalizedText(i18n::message("settings.options.reset.label"));
  button->setContentView(label);
  root.addView(button);
  auto *raw = new TextView("assets/fonts/notosanscjkjp.ttf", 20);
  raw->setDeferredTextureMaterialization(true);
  raw->setText("Reset");
  root.addView(raw);
  auto *input = new TextInputBox("assets/fonts/notosanscjkjp.ttf", 20);
  input->setSize(200, 40);
  input->setEditingHint(i18n::message("menu.selector.search.label"));
  expect(input->editingHint() == "Search songs…" && input->getText().empty(),
         "the empty editor has a translated purpose separate from the value");
  input->setEditingText("Reset");
  root.addView(input);
  input->beginEditing();
  int edits = 0;
  input->onTextChanged([&](const std::string &) { ++edits; });

  i18n::setLanguage(i18n::Language::Korean);
  root.propagateLanguageChange();
  expect(label->getText() == "초기화", "button content refreshes its bound message");
  expect(label->textureWidth() > 0 && label->textureHeight() > 0,
         "language refresh updates text geometry");
  expect(raw->getText() == "Reset", "raw metadata equal to English copy stays raw");
  expect(input->editingHint() == "곡 검색…" && input->editingDraft().cursor == 5,
         "the native hint follows language changes without replacing the selection");
  expect(input->getText() == "Reset" && input->getSelected() && edits == 0,
         "language refresh preserves focused input without an edit event");

  label->setText("초기화");
  i18n::setLanguage(i18n::Language::Japanese);
  root.propagateLanguageChange();
  expect(label->getText() == "초기화",
         "even an equal raw replacement clears the old message binding");
  input->endEditing();
  i18n::setLanguage(i18n::Language::English);
}

void testLanguageRefreshKeepsOpenDropdownScrollAndSelection() {
  i18n::setLanguage(i18n::Language::English);
  DropdownView dropdown({});
  DropdownView::State state;
  state.selectedId = "chosen";
  state.open = true;
  state.maxVisibleItems = 2;
  state.options.push_back({"chosen", i18n::message("settings.options.reset.label")});
  for (int i = 0; i < 8; ++i) {
    state.options.push_back({std::to_string(i), "Raw chart name"});
  }
  dropdown.refresh(state);
  ScrollView *menu = nullptr;
  TextView *trigger = nullptr;
  for (auto *child : dropdown.getChildren()) {
    if (auto *scroll = dynamic_cast<ScrollView *>(child)) menu = scroll;
    if (auto *button = dynamic_cast<Button *>(child)) {
      for (auto *content : button->getContentView()->getChildren()) {
        if (auto *text = dynamic_cast<TextView *>(content); text && !trigger) {
          trigger = text;
        }
      }
    }
  }
  expect(menu != nullptr && trigger != nullptr, "dropdown exposes its open menu and trigger");
  menu->setScrollOffset(44.0F);
  expect(menu->getScrollOffset() > 0.0F, "open dropdown has scrollable overflow");
  const float scrollBefore = menu->getScrollOffset();
  i18n::setLanguage(i18n::Language::Korean);
  dropdown.propagateLanguageChange();
  expect(trigger->getText() == "초기화", "selected option refreshes in the trigger");
  expect(menu->getVisible() && menu->getScrollOffset() == scrollBefore,
         "language refresh retains the open dropdown and menu scroll");
  dropdown.refresh(state);
  expect(trigger->getText() == "초기화" && menu->getScrollOffset() == scrollBefore,
         "refreshing the same semantic state does not rebuild translated options");
  i18n::setLanguage(i18n::Language::English);
}

void testDropdownWidthReuseAndInvalidation() {
  i18n::setLanguage(i18n::Language::English);
  DropdownView dropdown({});
  DropdownView::State state;
  state.label = "Display";
  state.selectedId = "one";
  state.options = {{"one", "A long display option for width measurement"},
                   {"two", "Another option"}};
  dropdown.refresh(state);
  const int initialWidth = dropdown.getWidth();
  expect(initialWidth > 160, "fixture exceeds the minimum dropdown width");

  stringSizeCalls = 0;
  for (int width = 200; width < 210; ++width) dropdown.setTriggerWidth(width);
  dropdown.setTriggerWidth(0);
  dropdown.refresh(state);
  expect(stringSizeCalls == 0,
         "unchanged dropdown labels are not reshaped during resize or refresh");
  expect(dropdown.getWidth() == initialWidth,
         "releasing a fixed trigger width restores the cached natural width");

  state.selectedId = "two";
  dropdown.refresh(state);
  expect(dropdown.getWidth() == initialWidth,
         "selection does not change the widest option");
  state.options[0].leadingColor = Color{255, 0, 0, 255};
  dropdown.refresh(state);
  expect(dropdown.getWidth() == initialWidth + 13,
         "adding an indicator invalidates cached horizontal chrome");
  state.options[0].leadingColor.reset();
  dropdown.refresh(state);
  expect(dropdown.getWidth() == initialWidth,
         "removing an indicator restores the previous width");
  state.label = "";
  dropdown.refresh(state);
  const int noPrefixWidth = dropdown.getWidth();
  expect(noPrefixWidth < initialWidth,
         "changing only the prefix invalidates the cached width");
  state.options[0].label = "Short";
  dropdown.refresh(state);
  expect(dropdown.getWidth() < noPrefixWidth,
         "shortening only an option invalidates the cached width");
  state.options.clear();
  dropdown.refresh(state);
  expect(dropdown.getWidth() == 160, "empty options restore the minimum width");

  state.label = "A deliberately wide prefix";
  state.options = {{"one", i18n::message("settings.options.reset.label")}};
  dropdown.refresh(state);
  const int englishWidth = dropdown.getWidth();
  i18n::setLanguage(i18n::Language::Korean);
  dropdown.setTriggerWidth(0);
  const int koreanWidth = dropdown.getWidth();
  expect(koreanWidth != englishWidth,
         "language revision invalidates width even before view propagation");
  dropdown.propagateLanguageChange();
  expect(dropdown.getWidth() == koreanWidth,
         "language propagation preserves the newly measured width");
  i18n::setLanguage(i18n::Language::English);
  dropdown.propagateLanguageChange();
  expect(dropdown.getWidth() == englishWidth,
         "switching back restores the original translated width");
}

void testLanguageRefreshReachesPortalOverlay() {
  i18n::setLanguage(i18n::Language::English);
  OverlayPortal portal;
  ScrollView overlay(0, 0, 200, 100);
  auto *content = new View();
  content->setHeight(600);
  auto *label = new TextView("assets/fonts/notosanscjkjp.ttf", 20);
  label->setDeferredTextureMaterialization(true);
  label->setLocalizedText(i18n::message("menu.refresh_list.label"));
  content->addView(label);
  overlay.setContentView(content);
  overlay.setScrollOffset(64.0F);
  portal.present(&overlay);
  i18n::setLanguage(i18n::Language::Japanese);
  portal.propagateLanguageChange();
  expect(label->getText() == "一覧を更新" && portal.isPresented(&overlay),
         "portal scroll content refreshes without being dismissed");
  expect(overlay.getScrollOffset() == 64.0F,
         "portal scroll position survives language refresh");
  portal.dismiss(&overlay);
  i18n::setLanguage(i18n::Language::English);
}

class MultilineTextProbe final : public TextView {
public:
  using TextView::TextView;
  int lineHeight() const { return rasterTextLineHeight(); }
  int rasterWidth(const std::string &value) { return measureRasterTextWidth(value); }
  std::vector<std::string> lines(int width) { return wrappedTextLines(width); }
  SDL_Surface *rasterizeRun(const std::string &value) {
    return renderFontSourceTextSurface(selectFont(static_cast<Uint32>(value.front())), value);
  }
  SDL_Surface *rasterizeLines(int wrapWidth = 0) {
    int width = 0;
    int height = 0;
    return renderFallbackTextSurface(wrapWidth, width, height);
  }
};

void testFallbackLineBreakReuseAndInvalidation() {
  MultilineTextProbe view("assets/fonts/fa-solid-900.ttf", 22);
  view.setDeferredTextureMaterialization(true);
  const std::string pair = "Mあ"; // Icon font plus a bundled CJK fallback.
  const int pairWidth = view.rasterWidth(pair);
  view.setText(pair + pair);
  expect(view.lines(pairWidth) == std::vector<std::string>({pair, pair}),
         "mixed-font wrapping keeps complete UTF-8 glyphs at the width boundary");
  stringSizeCalls = 0;
  expect(view.lines(pairWidth) == std::vector<std::string>({pair, pair}),
         "reused line breaks preserve both lines");
  expect(stringSizeCalls == 0, "unchanged line breaks do not reshape prefixes");

  expect(view.lines(pairWidth * 2) == std::vector<std::string>({pair + pair}),
         "a wider viewport invalidates line breaks");
  expect(view.lines(pairWidth) == std::vector<std::string>({pair, pair}),
         "returning to a narrower viewport recomputes line breaks");
  view.setText(pair + "M");
  expect(view.lines(pairWidth) == std::vector<std::string>({pair, "M"}),
         "editing text invalidates line breaks at the same width");
  view.setText("M\r\nあ");
  expect(view.lines(pairWidth) == std::vector<std::string>({"M", "あ"}),
         "explicit CRLF remains one line break after replacing text");
  view.setText("");
  expect(view.lines(pairWidth) == std::vector<std::string>({""}),
         "clearing text discards cached lines");
}

std::uint64_t alphaCoverage(SDL_Surface *surface) {
  expect(surface != nullptr, "descender text rasterizes");
  std::uint64_t coverage = 0;
  for (int y = 0; y < surface->h; ++y) {
    const auto *row = reinterpret_cast<const Uint32 *>(
        static_cast<const Uint8 *>(surface->pixels) + y * surface->pitch);
    for (int x = 0; x < surface->w; ++x) {
      Uint8 r, g, b, alpha;
      SDL_GetRGBA(row[x], SDL_GetPixelFormatDetails(surface->format), nullptr, &r, &g, &b, &alpha);
      coverage += alpha;
    }
  }
  return coverage;
}

void testComposedTextPreservesDescenders() {
  for (const auto *fontPath : {"assets/fonts/notosanscjkjp.ttf", "assets/fonts/arial.ttf",
                               "assets/fonts/fa-solid-900.ttf"}) {
    for (const int size : {18, 22, 32}) {
      for (const auto *text : {"y", "gjpqy", "Ready to play", "Accessibility"}) {
        // Font Awesome's uppercase letters are icons, so use lowercase-only
        // samples when comparing its fallback against one reference font run.
        if (std::string(fontPath) == "assets/fonts/fa-solid-900.ttf" &&
            text[0] >= 'A' && text[0] <= 'Z') continue;
        MultilineTextProbe view(fontPath, size);
        view.setDeferredTextureMaterialization(true);
        view.setColor({255, 255, 255, 255});
        view.setAlign(TextView::CENTER);
        view.setText(text);
        SDL_Surface *run = view.rasterizeRun(text);
        SDL_Surface *composed = view.rasterizeLines();
        if (alphaCoverage(run) != alphaCoverage(composed)) {
          std::cerr << "Descender clipping: " << text << " font=" << fontPath << " size=" << size
                    << " run=" << run->w << 'x' << run->h
                    << " composed=" << composed->w << 'x' << composed->h << '\n';
        }
        expect(alphaCoverage(run) == alphaCoverage(composed),
               "line composition must preserve every descender pixel from the font renderer");
        SDL_DestroySurface(composed);
        view.setText(std::string(text) + "\n" + text);
        SDL_Surface *multiline = view.rasterizeLines();
        expect(alphaCoverage(multiline) == 2 * alphaCoverage(run),
               "every explicit line must retain its descenders without overlapping the next line");
        expect(view.textureHeight() == (multiline->h + 1) / 2,
               "deferred layout height must match the complete multiline raster");
        SDL_DestroySurface(multiline);

        const int logicalWidth = (view.rasterWidth(text) + 1) / 2;
        view.setWidth(logicalWidth);
        view.setWrap(true);
        view.setText(std::string(text) + " " + text);
        view.applyYogaLayout();
        SDL_Surface *wrapped = view.rasterizeLines(logicalWidth * 2);
        expect(alphaCoverage(wrapped) == 2 * alphaCoverage(run),
               "automatic wrapping must preserve all descender pixels");
        expect(view.textureHeight() == (wrapped->h + 1) / 2,
               "wrapped layout height must match the complete glyph raster");
        SDL_DestroySurface(wrapped);
        SDL_DestroySurface(run);
      }
    }
  }
}

int firstInkX(SDL_Surface *surface, int top, int bottom) {
  expect(surface != nullptr, "multiline text rasterizes");
  int first = surface->w;
  for (int y = top; y < std::min(bottom, surface->h); ++y) {
    const auto *row = reinterpret_cast<const Uint32 *>(
        static_cast<const Uint8 *>(surface->pixels) + y * surface->pitch);
    for (int x = 0; x < surface->w; ++x) {
      Uint8 r, g, b, alpha;
      SDL_GetRGBA(row[x], SDL_GetPixelFormatDetails(surface->format), nullptr, &r, &g, &b, &alpha);
      if (alpha != 0) first = std::min(first, x);
    }
  }
  expect(first < surface->w, "each text line contains visible glyphs");
  return first;
}

void testMultilineAlignmentAcrossFonts() {
  for (const auto &glyph : {std::string("M"), std::string("あ"), std::string("가")}) {
    MultilineTextProbe view("assets/fonts/notosanscjkjp.ttf", 22);
    view.setDeferredTextureMaterialization(true);
    view.setColor({255, 255, 255, 255});
    const std::string longLine = glyph + glyph + glyph + glyph + glyph + glyph;
    view.setText(longLine + "\n" + glyph);
    SDL_Surface *left = view.rasterizeLines();
    const int leftX = firstInkX(left, view.lineHeight(), view.lineHeight() * 2);
    SDL_DestroySurface(left);
    const int spare = view.rasterWidth(longLine) - view.rasterWidth(glyph);
    view.setDeferredTextureMaterialization(false);
    expect(bgfx::isValid(view.textureHandle()), "left-aligned texture is materialized");
    view.setDeferredTextureMaterialization(true);
    for (const auto alignment : {TextView::CENTER, TextView::RIGHT}) {
      view.setAlign(alignment);
      expect(!bgfx::isValid(view.textureHandle()),
             "changing multiline alignment invalidates the previously rasterized texture");
      SDL_Surface *aligned = view.rasterizeLines();
      const int alignedX = firstInkX(aligned, view.lineHeight(), view.lineHeight() * 2);
      SDL_DestroySurface(aligned);
      expect(alignedX - leftX == (alignment == TextView::CENTER ? spare / 2 : spare),
             "alignment positions each primary or fallback text line independently");
    }
  }
}

std::string instructionText(GuidedAccessInstructionView &view) {
  std::string result;
  for (auto *row : view.getChildren()) {
    if (!result.empty()) result += '\n';
    for (auto *child : row->getChildren()) {
      auto *run = static_cast<TextView *>(child);
      result += run->getText();
      expect(run->getText().find("**") == std::string::npos,
             "formatting markers are never displayed");
      expect(run->getX() >= view.getContentX() &&
             run->getX() + run->getWidth() <= view.getContentX() + view.getContentWidth() &&
             run->getY() >= view.getContentY() &&
             run->getY() + run->getHeight() <= view.getContentY() + view.getContentHeight() &&
             run->textureHeight() <= run->getContentHeight(),
             "styled instructions fit their paragraph without clipping");
      const auto color = run->currentColor();
      const auto expected = run->fontWeight() == TextView::FontWeight::Bold
          ? app_theme::cyan() : app_theme::textSecondary();
      expect(color.r == expected.r && color.g == expected.g && color.b == expected.b,
             "setting targets use accent color and surrounding text stays secondary");
    }
  }
  return result;
}

std::string withoutEmphasis(std::string text) {
  for (auto marker = text.find("**"); marker != std::string::npos; marker = text.find("**")) {
    text.erase(marker, 2);
  }
  return text;
}

void checkReminderDescriptionAtCurrentSize() {
  for (const auto language : {i18n::Language::English, i18n::Language::Japanese,
                              i18n::Language::Korean}) {
    i18n::setLanguage(language);
    ReminderUIFixture fixture;
    fixture.root.setSize(rendering::window_width, rendering::window_height);
    fixture.showGuidedAccessReminder();
    fixture.root.applyYogaLayout();
    const auto *why = fixture.guidedAccessReminderWhy;
    const auto *title = fixture.guidedAccessReminderTitle;
    expect(title->pointSize() > why->pointSize() &&
           title->fontWeight() == TextView::FontWeight::Bold &&
           title->textureHeight() <= title->getContentHeight() &&
           title->textureWidth() <= title->getContentWidth(),
           "larger bold title fits above the explanation");
    auto *help = fixture.guidedAccessReminderHelp;
    auto *disableHelp = fixture.guidedAccessReminderDisableHelp;
    for (const auto *paragraph : {static_cast<const View *>(title), static_cast<const View *>(why),
                                  static_cast<const View *>(help), static_cast<const View *>(disableHelp)}) {
      expect(paragraph->getX() >= 32 &&
             paragraph->getX() + paragraph->getWidth() <= rendering::window_width - 32 &&
             paragraph->getY() >= 32 &&
             paragraph->getY() + paragraph->getHeight() <= rendering::window_height - 32,
             "reminder paragraphs stay inside the padded screen in either orientation");
    }
    expect(why->pointSize() > 22 && why->fontWeight() == TextView::FontWeight::Bold,
           "explanation is larger and bold");
    expect(why->textureWidth() <= why->getContentWidth() &&
           why->textureHeight() <= why->getContentHeight(),
           "separate explanation and instructions fit in the production layout");
    expect(help->getY() - (why->getY() + why->getHeight()) >= 24,
           "explanation has a clear paragraph gap before the setup steps");
    expect(disableHelp->getY() - (help->getY() + help->getHeight()) >= 24,
           "disable reminder note is spaced separately from setup steps");
    expect(why->currentColor().r == app_theme::cyan().r &&
           why->currentColor().g == app_theme::cyan().g &&
           why->currentColor().b == app_theme::cyan().b,
           "explanation uses the theme accent color");
    expect(help->getChildren().size() == 2, "setup keeps its two instruction lines");
    expect(instructionText(*disableHelp) == withoutEmphasis(
               i18n::tr("gameplay.ipad_gesture_reminder.disable_help")),
           "disable note preserves its localized wording");
    int emphasizedRuns = 0;
    for (auto *paragraph : {help, disableHelp}) {
      for (auto *row : paragraph->getChildren()) {
        for (auto *child : row->getChildren()) {
          emphasizedRuns += static_cast<TextView *>(child)->fontWeight() == TextView::FontWeight::Bold;
        }
      }
    }
    expect(emphasizedRuns == 4, "setup path, both setting names, and disable path are bold");
    // Button identity remains known even when a partial window suppresses the edge cue.
    for (const auto &entry : {
             std::pair{"iPad7,5", "gameplay.ipad_gesture_reminder.button.home"},
             std::pair{"iPad16,3", "gameplay.ipad_gesture_reminder.button.top"},
             std::pair{"unknown", "gameplay.ipad_gesture_reminder.button.unknown"}}) {
      testButtonLocation = ipad_hardware::locateButton(
          ipad_hardware::modelForIdentifier(entry.first),
          ipad_hardware::Orientation::Unknown, false);
      fixture.showGuidedAccessReminder();
      fixture.root.applyYogaLayout();
      const std::string expectedHelp = i18n::message(
          "gameplay.ipad_gesture_reminder.help",
          {{"button", i18n::message(entry.second)}}).resolve();
      const auto renderedHelp = instructionText(*help);
      expect(renderedHelp == withoutEmphasis(expectedHelp) &&
             renderedHelp.find("{button}") == std::string::npos,
             "instruction names the model's button or uses the unknown-model fallback");
    }
    testButtonLocation = {};
  }
  i18n::setLanguage(i18n::Language::English);
}

void testReminderDescriptionPreservesLineBreaks() {
  const int originalWidth = rendering::window_width;
  const int originalHeight = rendering::window_height;
  for (const auto size : {std::pair{1920, 1080}, std::pair{1080, 1920},
                          std::pair{720, 1280}, std::pair{1440, 1080}}) {
    rendering::window_width = size.first;
    rendering::window_height = size.second;
    checkReminderDescriptionAtCurrentSize();
  }
  rendering::window_width = originalWidth;
  rendering::window_height = originalHeight;
}

void testHardwareButtonCueTextFits() {
  for (const auto language : {i18n::Language::English, i18n::Language::Japanese,
                              i18n::Language::Korean}) {
    i18n::setLanguage(language);
    for (const auto key : {"gameplay.ipad_gesture_reminder.home_button",
                           "gameplay.ipad_gesture_reminder.top_button",
                           "gameplay.ipad_gesture_reminder.enabled"}) {
      TextView view("assets/fonts/notosanscjkjp.ttf", 22);
      view.setDeferredTextureMaterialization(true);
      view.setSize(360, 112);
      view.setPadding(Edge::All, 8);
      if (std::string(key) == "gameplay.ipad_gesture_reminder.enabled") {
        view.setPadding(Edge::Left, 48); // Space for the separate Font Awesome check.
      }
      view.setWrap(true);
      view.setAlign(TextView::CENTER);
      view.setLocalizedText(i18n::message(key));
      view.applyYogaLayout();
      expect(view.textureWidth() <= view.getContentWidth() &&
             view.textureHeight() <= view.getContentHeight(),
             "localized hardware cue fits inside its padded label");
    }
  }
  i18n::setLanguage(i18n::Language::English);
}

void testHardwareCueUsesRealViewHierarchy() {
  using namespace ipad_hardware;
  testButtonLocation = locateButton(modelForIdentifier("iPad16,3"), Orientation::LandscapeRight, true);
  ReminderUIFixture fixture;
  fixture.root.setSize(rendering::window_width, rendering::window_height);
  fixture.showGuidedAccessReminder();
  fixture.root.applyYogaLayout();
  expect(fixture.guidedAccessButtonHint->getVisible(), "idle cue is visible");
  expect(!fixture.guidedAccessButtonCheck->getVisible(), "idle cue has no success check");
  fixture.guidedAccessReminder.update(true, true, 1000);
  fixture.showGuidedAccessReminder();
  fixture.root.applyYogaLayout();
  expect(fixture.guidedAccessButtonCheck->getVisible(), "confirmation displays its check");
  expect(!fixture.guidedAccessReminderWhy->getVisible() &&
         !fixture.guidedAccessReminderDisableHelp->getVisible(),
         "confirmation hides the setup explanation and disable note");
  expect(fixture.guidedAccessButtonCheck->primaryFontPath() == ui_icons::kFontAwesomeSolidPath,
         "confirmation uses the Font Awesome face");
  expect(fixture.guidedAccessButtonCheck->getText() == ui_icons::textForCodepoint(0xf00c),
         "confirmation uses Font Awesome's check glyph");
  for (const auto orientation : {Orientation::Portrait, Orientation::PortraitUpsideDown,
                                 Orientation::LandscapeLeft, Orientation::LandscapeRight}) {
    testButtonLocation = locateButton(modelForIdentifier("iPad16,3"), orientation, true);
    fixture.showGuidedAccessReminder();
    fixture.root.applyYogaLayout();
    const auto *marker = fixture.guidedAccessButtonMarker;
    expect(marker->getWidth() > 0 && marker->getHeight() > 0 &&
           marker->getX() >= 0 && marker->getY() >= 0 &&
           marker->getX() + marker->getWidth() <= rendering::window_width &&
           marker->getY() + marker->getHeight() <= rendering::window_height,
           "hardware marker has visible geometry within the screen");
    const auto *hint = fixture.guidedAccessButtonHint;
    expect(hint->getWidth() > 0 && hint->getHeight() > 0 &&
           hint->getX() >= 0 && hint->getY() >= 0 &&
           hint->getX() + hint->getWidth() <= rendering::window_width &&
           hint->getY() + hint->getHeight() <= rendering::window_height,
           "hardware label has visible geometry within the screen");
    const auto *check = fixture.guidedAccessButtonCheck;
    const int textLeft = hint->getContentX() +
        (hint->getContentWidth() - hint->textureWidth()) / 2;
    expect(check->getX() >= hint->getX() &&
           check->getY() >= hint->getY() &&
           check->getY() + check->getHeight() <= hint->getY() + hint->getHeight() &&
           check->getX() + check->getWidth() <= textLeft - 4,
           "Font Awesome check stays inside the capsule and clear of its text after rotation");
  }
  for (const auto tick : {1600, 1795, 1800, 2000, 2999}) {
    fixture.guidedAccessReminder.update(true, true, tick);
    fixture.showGuidedAccessReminder();
    expect(fixture.guidedAccessButtonHint->getVisible() &&
           fixture.guidedAccessButtonMarker->getVisible() &&
           fixture.guidedAccessButtonCheck->getVisible(), "success cue remains visible until playback");
    expect(fixture.guidedAccessButtonCheck->currentColor().a == ui_theme::lime().a &&
           fixture.guidedAccessButtonHint->currentColor().a == ui_theme::textPrimary().a,
           "success text and Font Awesome check stay fully opaque");
    expect(!fixture.guidedAccessReminder.completed(), "cue does not shorten the startup delay");
  }
  fixture.guidedAccessReminder.reset();
  fixture.showGuidedAccessReminder();
  expect(fixture.guidedAccessButtonHint->getVisible() &&
         fixture.guidedAccessButtonHint->currentColor().a == ui_theme::textPrimary().a &&
         !fixture.guidedAccessButtonCheck->getVisible(), "interruption restores the idle cue");
  testButtonLocation = {};
  fixture.guidedAccessReminder.update(true, true, 2000);
  fixture.showGuidedAccessReminder();
  expect(!fixture.guidedAccessButtonHint->getVisible() &&
         !fixture.guidedAccessButtonCheck->getVisible(), "unknown location has no floating success icon");
}

void testDeferredTextKeepsRasterizedLineHeight() {
  constexpr int logicalSize = 20;
  constexpr int rasterScale = 2;
  constexpr const char *text = "Settings";
  TextView view("assets/fonts/notosanscjkjp.ttf", logicalSize);
  view.setDeferredTextureMaterialization(true);
  view.setText(text);

  TTF_Font *font = TTF_OpenFont("assets/fonts/notosanscjkjp.ttf",
                                logicalSize * rasterScale);
  expect(font != nullptr, "test font opens for text geometry comparison");
  int rasterWidth = 0;
  int rasterHeight = 0;
  expect(TTF_GetStringSize(font, text, 0, &rasterWidth, &rasterHeight),
         "SDL_ttf reports the unrendered text raster bounds");
  TTF_CloseFont(font);

  expect(view.textureHeight() ==
             (rasterHeight + rasterScale - 1) / rasterScale,
         "deferred text preserves the rasterized line height before rendering");
}

void testPrimaryTextMetricsMatchSdl3Raster() {
  constexpr const char *path = "assets/fonts/notosanscjkjp.ttf";
  constexpr int logicalSize = 24;
  TextView view(path, logicalSize);
  TTF_Font *reference = TTF_OpenFont(path, logicalSize * 2);
  expect(reference != nullptr, "reference font opens for SDL3 layout comparison");
  view.setDeferredTextureMaterialization(true);
  for (const int width : {83, 160, 300}) {
    view.setWidth(static_cast<float>(width));
    for (const bool wrapped : {false, true}) {
      view.setWrap(wrapped);
      for (const char *text : {"AVATAR office gjpqy", "  trailing spaces   ",
                               "Supercalifragilisticexpialidocious",
                               "音楽選択　設定 リプレイ 0123456789",
                               "음악 선택 설정 리플레이 최고 기록"}) {
        view.setText(text);
        view.applyYogaLayout();
        SDL_Surface *raster = wrapped
            ? TTF_RenderText_Blended_Wrapped(reference, text, 0,
                                             {255, 255, 255, 255}, width * 2)
            : TTF_RenderText_Blended(reference, text, 0, {255, 255, 255, 255});
        expect(raster != nullptr, "reference text rasterizes");
        if (view.textureWidth() != (raster->w + 1) / 2 ||
            view.textureHeight() != (raster->h + 1) / 2) {
          std::cerr << "SDL3 layout mismatch: " << text << " wrap=" << wrapped
                    << " width=" << width << " measured=" << view.textureWidth()
                    << 'x' << view.textureHeight() << " raster=" << raster->w
                    << 'x' << raster->h << '\n';
        }
        expect(view.textureWidth() == (raster->w + 1) / 2 &&
               view.textureHeight() == (raster->h + 1) / 2,
               "primary-font layout must match SDL3's rendered surface bounds");
        SDL_DestroySurface(raster);
      }
    }
  }
  view.setText("");
  expect(view.textureWidth() == 0 && view.textureHeight() == 0,
         "clearing text resets both dimensions after a wrapped layout");
  TTF_CloseFont(reference);
}

void testDeferredWrappedTextKeepsRasterizedLineHeight() {
  constexpr int logicalSize = 20;
  constexpr int rasterScale = 2;
  constexpr const char *text = "Settings";
  TextView view("assets/fonts/notosanscjkjp.ttf", logicalSize);
  view.setDeferredTextureMaterialization(true);
  view.setWrap(true);
  view.setText(text);
  view.setWidth(400.0F);
  view.applyYogaLayout();

  TTF_Font *font = TTF_OpenFont("assets/fonts/notosanscjkjp.ttf",
                                logicalSize * rasterScale);
  expect(font != nullptr,
         "test font opens for wrapped text geometry comparison");
  const int rasterHeight = TTF_GetFontLineSkip(font);
  TTF_CloseFont(font);

  expect(view.textureHeight() ==
             (rasterHeight + rasterScale - 1) / rasterScale,
         "deferred wrapped text preserves SDL_ttf line-skip height before "
         "rendering");
}

} // namespace

extern "C" bool SDLCALL TextInputBoxTest_SetClipboardText(const char *value) {
  if (copyAccepted) copiedText = value;
  return copyAccepted;
}

extern "C" bool SDLCALL TextInputBoxTest_ShowSimpleMessageBox(
    SDL_MessageBoxFlags, const char *, const char *, SDL_Window *) {
  ++copyAlerts;
  return true;
}

extern "C" SDL_Cursor *SDLCALL TextInputBoxTest_CreateSystemCursor(SDL_SystemCursor cursor) {
  return reinterpret_cast<SDL_Cursor *>(cursor == SDL_SYSTEM_CURSOR_TEXT
                                            ? &textCursorToken : &arrowCursorToken);
}

extern "C" void SDLCALL TextInputBoxTest_DestroyCursor(SDL_Cursor *) {}
extern "C" SDL_Cursor *SDLCALL TextInputBoxTest_GetCursor() { return testPointer; }
extern "C" bool SDLCALL TextInputBoxTest_SetCursor(SDL_Cursor *cursor) {
  ++pointerChangeCount;
  testPointer = cursor;
  return true;
}

extern "C" bool SDLCALL TextInputBoxTest_ClearComposition(SDL_Window *) {
  ++clearCompositionCalls;
  return true;
}

extern "C" bool SDLCALL TextInputBoxTest_SetTextInputArea(
    SDL_Window *, const SDL_Rect *rect, int) {
  nativeInputRect = rect != nullptr ? *rect : SDL_Rect{};
  return true;
}

extern "C" bool SDLCALL TextInputBoxTest_GetStringSize(
    TTF_Font *font, const char *text, size_t length, int *width, int *height) {
  ++stringSizeCalls;
  return TTF_GetStringSize(font, text, length, width, height);
}

void testReadmeModalDisplaysAndCloses() {
  const bool previousCompact = rendering::compactMenuCanvasActive;
  rendering::compactMenuCanvasActive = true;
  storage_test::TempDirectory directory;
  directory.write("chart.bms");
  std::string document = "Artist notes\n한글 notes\n";
  for (int i = 0; i < 100; ++i) document += "More notes\n";
  directory.write("readme.txt", document);
  View root(0, 0, 400, 600);
  auto modal = ChartReadmeModal::Create(&root);
  modal->resize(400, 600);
  modal->show(directory.root / "chart.bms", "Test chart");
  expect(modal->isVisible(), "readme menu opens a visible modal");
  auto *lines = dynamic_cast<DocumentTextReader *>(root.findViewByName("chartReadmeLines"));
  expect(lines != nullptr, "readme uses virtualized text rows");
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (lines->size() == 0 && std::chrono::steady_clock::now() < deadline) {
    modal->update();
    std::this_thread::yield();
  }
  expect(lines->size() >= 2 && lines->get(0).text == "Artist notes", "readme reader displays decoded selected file");
  auto *copy = dynamic_cast<Button *>(root.findViewByName("chartReadmeCopy"));
  auto *translate = dynamic_cast<Button *>(root.findViewByName("chartReadmeTranslate"));
  expect(copy && copy->isEnabled(), "loaded readme enables copying");
  expect(translate != nullptr, "readme exposes on-device translation action");
  auto *optionsScroll = dynamic_cast<ScrollView *>(root.findViewByName("chartReadmeTranslationScroll"));
  expect(optionsScroll != nullptr, "translation options have a bounded scrolling viewport");
  auto *content = optionsScroll->getContentView();
  expect(content->findViewByName("chartReadmeSource") != nullptr, "source language lives in translation settings");
  auto *standard = dynamic_cast<Button *>(content->findViewByName("chartReadmeStandard"));
  auto *fidelity = dynamic_cast<Button *>(content->findViewByName("chartReadmeHighFidelity"));
  expect(standard && fidelity, "readme owns both translation quality choices");
  expect(standard->isSelected() && !fidelity->isSelected(), "translation defaults to faster standard quality");
  auto *options = root.findViewByName("chartReadmeTranslationOptions");
  expect(options && !options->getVisible(), "translation settings are hidden in a dedicated modal");
  const auto clickButton = [&](const char *name) {
    auto *choice = root.findViewByName(name);
    if (!choice) choice = content->findViewByName(name);
    expect(choice != nullptr, "requested readme control exists");
    const int x = choice->getX() + choice->getWidth() / 2;
    const int y = choice->getY() + choice->getHeight() / 2;
    auto down = selectionPointer(false, SDL_EVENT_MOUSE_BUTTON_DOWN, x, y);
    auto up = selectionPointer(false, SDL_EVENT_MOUSE_BUTTON_UP, x, y);
    modal->handleEvents(down); modal->handleEvents(up);
  };
  lines->scrollOffset = 240;
  lines->rebindVisibleItems();
  const int starts = readme_translation::test::starts;
  clickButton("chartReadmeTranslate");
  expect(options->getVisible() && readme_translation::test::starts == starts,
         "Translate opens settings without starting translation");
  SDL_Event arrow{}; arrow.type = SDL_EVENT_KEY_DOWN; arrow.key.key = SDLK_DOWN;
  modal->handleEvents(arrow);
  expect(lines->scrollOffset == 240, "translation modal blocks reader keyboard scrolling");
  clickButton("chartReadmeSource");
  SDL_Event dropdownBack{}; dropdownBack.type = SDL_EVENT_KEY_DOWN; dropdownBack.key.key = SDLK_ESCAPE;
  modal->handleEvents(dropdownBack);
  expect(options->getVisible(), "Escape closes the dropdown before translation settings");
  dropdownBack.type = SDL_EVENT_KEY_UP; modal->handleEvents(dropdownBack);
  clickButton("chartReadmeSource");
  auto outsideDown = selectionPointer(false, SDL_EVENT_MOUSE_BUTTON_DOWN,
      optionsScroll->getX() + 10, optionsScroll->getY() - 20);
  auto outsideUp = outsideDown; outsideUp.type = SDL_EVENT_MOUSE_BUTTON_UP;
  modal->handleEvents(outsideDown); modal->handleEvents(outsideUp);
  dropdownBack.type = SDL_EVENT_KEY_DOWN; modal->handleEvents(dropdownBack);
  expect(!options->getVisible(), "tap on modal heading dismisses dropdown outside options scroll viewport");
  dropdownBack.type = SDL_EVENT_KEY_UP; modal->handleEvents(dropdownBack);
  clickButton("chartReadmeTranslate");
  clickButton("chartReadmeHighFidelity");
  expect(fidelity->isSelected() && !standard->isSelected(), "quality selection is exclusive inside translation modal");
  clickButton("chartReadmeTranslationCancel");
  expect(!options->getVisible() && lines->scrollOffset == 240 && readme_translation::test::starts == starts,
         "cancelling translation settings preserves the document and scroll");
  clickButton("chartReadmeTranslate");
  clickButton("chartReadmeTranslationStart");
  expect(!options->getVisible() && readme_translation::test::starts == starts + 1 &&
             readme_translation::test::highFidelity && readme_translation::test::source == "auto",
         "confirming translation submits the chosen options");
  const auto scrollRange = [&] { return std::max(0, lines->size() * lines->itemHeight - lines->getHeight()); };
  const auto atProgress = [&](double progress) {
    return std::abs(lines->scrollOffset - progress * scrollRange()) < 0.01;
  };
  const double originalProgress = lines->scrollOffset / scrollRange();
  readme_translation::deliver(readme_translation::test::active, readme_translation::State::Complete, document + document);
  modal->update();
  expect(atProgress(originalProgress), "first translated view inherits proportional reading position");
  lines->scrollOffset = 0.65 * scrollRange();
  lines->rebindVisibleItems();
  clickButton("chartReadmeOriginal");
  expect(atProgress(0.65), "switching to original shares the translated proportional position");
  lines->scrollOffset = 0.25 * scrollRange();
  lines->rebindVisibleItems();
  clickButton("chartReadmeTranslated");
  expect(atProgress(0.25), "switching to translated shares the new original proportional position");
  lines->scrollOffset = scrollRange();
  clickButton("chartReadmeOriginal");
  expect(atProgress(1.0), "document bottom maps to the other document bottom");
  lines->scrollOffset = 0;
  clickButton("chartReadmeTranslated");
  expect(atProgress(0.0), "document top maps to the other document top");
  lines->scrollOffset = 0.4 * scrollRange();
  lines->rebindVisibleItems();
  const double positionBeforeOptions = lines->scrollOffset;
  clickButton("chartReadmeTranslate");
  SDL_Event back{}; back.type = SDL_EVENT_KEY_DOWN; back.key.key = SDLK_ESCAPE;
  modal->handleEvents(back);
  expect(modal->isVisible() && !options->getVisible() && lines->scrollOffset == positionBeforeOptions,
         "Escape closes translation settings without closing or resetting the reader");
  back.type = SDL_EVENT_KEY_UP; modal->handleEvents(back);
  clickButton("chartReadmeTranslate");
  clickButton("chartReadmeTranslationStart");
  const double beforeShortResult = lines->scrollOffset / scrollRange();
  readme_translation::deliver(readme_translation::test::active, readme_translation::State::Complete, "Short result");
  modal->update();
  expect(scrollRange() == 0 && lines->scrollOffset == 0, "short translation stays within its scroll bounds");
  clickButton("chartReadmeOriginal");
  expect(atProgress(beforeShortResult), "switching back from a short translation retains shared progress");
  auto *encoding = root.findViewByName("chartReadmeEncoding");
  expect(encoding && copy->getY() >= encoding->getY() + encoding->getHeight(),
         "reader actions do not overlap larger mobile dropdown targets");
  modal->resize(280, 420);
  expect(lines->getWidth() <= 280 && lines->getHeight() > 0, "readme reader fits narrow viewport");
  SDL_Event escape{};
  escape.type = SDL_EVENT_KEY_DOWN;
  escape.key.key = SDLK_ESCAPE;
  expect(!modal->handleEvents(escape) && !modal->isVisible(), "readme close consumes Escape");
  escape.type = SDL_EVENT_KEY_UP;
  expect(!modal->handleEvents(escape), "closing key release cannot reach the selector");
  modal->show(directory.root / "chart.bms", "Reopened");
  modal->hide();
  modal->update();
  expect(!modal->isVisible(), "late readme completion cannot reopen a closed modal");
  rendering::compactMenuCanvasActive = previousCompact;
}

namespace platform_open {
bool openExternalUrl(std::string_view, std::string &) { return true; }
}

void testNativeSourceSurfaceLifetime() {
  struct Calls {
    int creates = 0, destroys = 0, highlights = 0, scrolls = 0, frames = 0;
    int syntaxUpdates = 0;
    native_document::Frame frame;
    std::shared_ptr<native_document::State> state;
  };
  struct Surface final : native_document::Surface {
    std::shared_ptr<Calls> calls;
    explicit Surface(std::shared_ptr<Calls> value) : calls(std::move(value)) { calls->state = state_; }
    ~Surface() override { ++calls->destroys; }
    void setFrame(native_document::Frame value) override { calls->frame = value; ++calls->frames; }
    void setAppearance(native_document::Appearance) override {}
    void setSyntax(std::shared_ptr<const bms_syntax::Document> syntax) override {
      expect(syntax->length == 9 && syntax->spans.size() == 3,
          "native source receives compact cached syntax spans");
      ++calls->syntaxUpdates;
    }
    void highlight(const std::vector<text_range::Range> &ranges, bool focus) override {
      expect(focus && ranges.size() == 1 && ranges[0].begin == 7,
          "native practice highlight receives original UTF-8 source range");
      ++calls->highlights;
    }
    void scroll(native_document::Scroll) override { ++calls->scrolls; }
  };
  const auto calls = std::make_shared<Calls>();
  {
    View root(0, 0, 400, 300);
    auto *overlay = new ChartSourceOverlay([&](const std::string &text,
        native_document::Frame frame, native_document::Appearance) {
      expect(text == "#00011:01", "native surface receives the decoded source unchanged");
      ++calls->creates;
      calls->frame = frame;
      return std::make_unique<Surface>(calls);
    });
    root.addView(overlay);
    overlay->show("#00011:01", {{7, 9}}, "Source");
    root.applyYogaLayout();
    auto *fallback = root.findViewByName("chartSourceText");
    expect(fallback && !fallback->getVisible(), "native surface replaces custom text rendering");
    auto *highlight = root.findViewByName("chartSourceHighlight");
    auto down = selectionPointer(false, SDL_EVENT_MOUSE_BUTTON_DOWN,
        highlight->getX() + 10, highlight->getY() + 10);
    auto up = selectionPointer(false, SDL_EVENT_MOUSE_BUTTON_UP,
        highlight->getX() + 10, highlight->getY() + 10);
    overlay->consumeEvent(down);
    overlay->consumeEvent(up);
    expect(calls->highlights == 1, "toolbar highlights and focuses the native document");
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.key = SDLK_DOWN;
    expect(overlay->consumeEvent(key) && calls->scrolls == 0,
        "native text owns keyboard selection and scrolling without duplicate SDL navigation");
    key.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    key.gbutton.button = SDL_GAMEPAD_BUTTON_DPAD_DOWN;
    expect(overlay->consumeEvent(key) && calls->scrolls == 1,
        "gamepad navigation reaches the native document");
    const int oldFrames = calls->frames;
    root.setSize(500, 400);
    root.applyYogaLayout();
    expect(calls->frames > oldFrames, "native surface follows source layout changes");
    root.propagateThemeChange();
    expect(calls->syntaxUpdates == 1, "highlighting, resizing and theme updates reuse syntax tokens");
    const auto oldState = calls->state;
    const auto nativeEscapeTime = SDL_GetTicksNS();
    oldState->requestDismiss();
    overlay->updateNative();
    expect(!overlay->getVisible() && calls->destroys == 1, "native Escape removes the surface");
    key = {};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.key = SDLK_ESCAPE;
    key.key.timestamp = nativeEscapeTime;
    expect(overlay->consumeEvent(key), "delayed original native Escape cannot leave the chart viewer");
    key.key.repeat = true;
    expect(overlay->consumeEvent(key), "native dismissal swallows held Escape after focus returns");
    key.key.repeat = false;
    key.key.timestamp = std::numeric_limits<Uint64>::max();
    expect(!overlay->consumeEvent(key), "a fresh Escape works even if native text consumed key-up");
    overlay->show("#00011:01", {{7, 9}}, "Source");
    oldState->requestDismiss();
    overlay->updateNative();
    expect(overlay->getVisible() && calls->creates == 2, "late dismissal cannot close a reopened document");
    overlay->hide();
    expect(calls->destroys == 2, "Close retires the native text surface");
    overlay->show("#00011:01", {{7, 9}}, "Source");
  }
  expect(calls->destroys == 3, "scene destruction removes an open native surface");
}

void testChartSourceOverlayNavigation() {
  View root(0, 0, 400, 300);
  auto *overlay = new ChartSourceOverlay();
  root.addView(overlay);
  overlay->show(R"({"title":"風"})", {}, "bmson", false);
  auto *sourceAction = dynamic_cast<Button *>(root.findViewByName("chartSourceHighlight"));
  auto *sourceStatus = root.findViewByName("chartSourceStatus");
  expect(sourceAction && !sourceAction->isEnabled() && sourceStatus &&
             sourceStatus->getVisible(), "bmson explains why highlighting is unavailable");
  overlay->hide();
  overlay->show("#BPM 120", {}, "BMS");
  expect(sourceAction->isEnabled() && !sourceStatus->getVisible(),
         "an empty BMS range still supports the highlight action");
  overlay->hide();
  const std::string prefix(40, '\n');
  overlay->show(prefix + "#00111:01020304\n" + std::string(40, '\n'),
      {{prefix.size() + 7, prefix.size() + 11}}, "Chart source");
  root.applyYogaLayout();
  expect(overlay->getWidth() == 400 && overlay->getHeight() == 300,
      "source overlay fills the viewer");
  auto *reader = dynamic_cast<DocumentTextReader *>(root.findViewByName("chartSourceText"));
  auto *highlight = dynamic_cast<Button *>(root.findViewByName("chartSourceHighlight"));
  expect(reader && highlight, "source overlay exposes text and highlight action");
  {
    auto down = selectionPointer(false, SDL_EVENT_MOUSE_BUTTON_DOWN,
        highlight->getX() + highlight->getWidth() / 2, highlight->getY() + highlight->getHeight() / 2);
    auto up = selectionPointer(false, SDL_EVENT_MOUSE_BUTTON_UP,
        highlight->getX() + highlight->getWidth() / 2, highlight->getY() + highlight->getHeight() / 2);
    overlay->consumeEvent(down);
    overlay->consumeEvent(up);
  }
  expect(reader->scrollOffset > 0, "selection action focuses the matching source data");
  SDL_Event event{};
  event.type = SDL_EVENT_KEY_DOWN;
  const double highlightedOffset = reader->scrollOffset;
  event.key.key = SDLK_DOWN;
  expect(overlay->consumeEvent(event) && reader->scrollOffset == highlightedOffset + reader->itemHeight,
      "Down scrolls one row after highlighting without resetting to the top");
  event.key.key = SDLK_UP;
  expect(overlay->consumeEvent(event) && reader->scrollOffset == highlightedOffset,
      "Up scrolls one row from the current document position");
  event.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
  event.gbutton.button = SDL_GAMEPAD_BUTTON_DPAD_DOWN;
  expect(overlay->consumeEvent(event) && reader->scrollOffset == highlightedOffset + reader->itemHeight,
      "gamepad Down scrolls one document row");
  event.gbutton.button = SDL_GAMEPAD_BUTTON_DPAD_UP;
  expect(overlay->consumeEvent(event) && reader->scrollOffset == highlightedOffset,
      "gamepad Up scrolls one document row");
  event.type = SDL_EVENT_KEY_DOWN;
  event.key.key = SDLK_HOME;
  expect(overlay->consumeEvent(event) && reader->scrollOffset == 0,
      "source handles keyboard scrolling before chart shortcuts");
  event.key.key = SDLK_DOWN;
  expect(overlay->consumeEvent(event) && reader->scrollOffset == reader->itemHeight,
      "Down advances from the top of an unselectable source document");
  event.key.key = SDLK_ESCAPE;
  expect(overlay->consumeEvent(event) && !overlay->getVisible(), "Escape closes only the source overlay");
  event.key.repeat = true;
  expect(overlay->consumeEvent(event), "held Escape cannot back out of the chart viewer");
  event.type = SDL_EVENT_KEY_UP;
  expect(overlay->consumeEvent(event), "source consumes its closing key release");
  event.type = SDL_EVENT_KEY_DOWN;
  event.key.key = SDLK_RIGHT;
  expect(!overlay->consumeEvent(event), "closed source restores practice marker shortcuts");
  overlay->show("#00011:01", {}, "Reopened");
  root.applyYogaLayout();
  {
    auto down = selectionPointer(false, SDL_EVENT_MOUSE_BUTTON_DOWN,
        highlight->getX() + highlight->getWidth() / 2, highlight->getY() + highlight->getHeight() / 2);
    auto up = selectionPointer(false, SDL_EVENT_MOUSE_BUTTON_UP,
        highlight->getX() + highlight->getWidth() / 2, highlight->getY() + highlight->getHeight() / 2);
    overlay->consumeEvent(down);
    overlay->consumeEvent(up);
  }
  expect(reader->scrollOffset == 0, "empty matches leave source readable");
  event.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
  event.gbutton.button = SDL_GAMEPAD_BUTTON_EAST;
  expect(overlay->consumeEvent(event) && !overlay->getVisible(), "gamepad back closes the overlay");
  event.type = SDL_EVENT_GAMEPAD_BUTTON_UP;
  expect(overlay->consumeEvent(event), "source consumes its closing gamepad release");
}

void testDocumentHighlightsWrapAndFocus() {
  View root(0, 0, 300, 180);
  auto *reader = new DocumentTextReader();
  reader->setWidthPercent(100)->setHeight(180);
  root.addView(reader);
  const std::string prefix(40, '\n');
  const std::string data(180, '1');
  reader->setDocumentText(prefix + "#00011:" + data + "\nTail");
  root.applyYogaLayout();
  reader->setHighlights({{prefix.size() + 7, prefix.size() + 7 + data.size()}}, true);
  expect(reader->scrollOffset > 0, "highlight focuses the first matched source row");
  bool found = false;
  for (int i = 0; i < reader->size(); ++i) {
    if (auto *row = reader->getViewByIndex(i)) {
      if (row->findViewByName("documentTextHighlight")) found = true;
    }
  }
  expect(found, "visible source data has highlight geometry");
  root.setWidth(180);
  root.applyYogaLayout();
  reader->setHighlights({{prefix.size() + 7, prefix.size() + 7 + data.size()}}, true);
  int marked = 0;
  for (int i = 0; i < reader->size(); ++i) {
    if (auto *row = reader->getViewByIndex(i)) {
      if (row->findViewByName("documentTextHighlight")) ++marked;
    }
  }
  expect(marked > 1, "highlights span wrapped rows after resizing");
  reader->setHighlights({}, true);
  for (int i = 0; i < reader->size(); ++i) {
    if (auto *row = reader->getViewByIndex(i))
      expect(!row->findViewByName("documentTextHighlight"), "recycled rows clear old highlights");
  }
  reader->setHighlights({{prefix.size() + 7, prefix.size() + 9}}, true);
  reader->setDocumentText("Other source");
  expect(reader->scrollOffset == 0 &&
      !reader->getViewByIndex(0)->findViewByName("documentTextHighlight"),
      "new source clears old highlights and scroll");
}

void testDocumentLinksDoNotHijackScrolling() {
  const auto links = document_links::find("Text <https://example.com/a?q=1&x=2>. (https://example.org/wiki/A_(B)). javascript:evil www.example.net");
  expect(links.size() == 3 && links[0].url == "https://example.com/a?q=1&x=2" &&
      links[1].url == "https://example.org/wiki/A_(B)" && links[2].url == "https://www.example.net",
      "document links preserve URL punctuation and accept bare www addresses");
  View root(0, 0, 400, 300);
  auto *reader = new LegalNoticeReader();
  reader->setWidthPercent(100)->setHeight(300);
  root.addView(reader);
  std::vector<std::string> opened;
  reader->onOpenUrl = [&](const std::string &url) { opened.push_back(url); };
  reader->setNotice("https://example.com/" + std::string(120, 'x') + "\n" + std::string(100, '\n'));
  root.applyYogaLayout();
  const auto send = [&](bool touch, Uint32 type, int x, int y) {
    auto event = selectionPointer(touch, type, x, y);
    root.handleEvents(event);
  };
  send(false, SDL_EVENT_MOUSE_BUTTON_DOWN, 20, 10);
  expect(opened.empty(), "link does not activate on mouse press");
  send(false, SDL_EVENT_MOUSE_BUTTON_UP, 20, 10);
  expect(opened.size() == 1 && opened.back().size() == 140,
      "completed click opens the full wrapped URL");
  send(true, SDL_EVENT_FINGER_DOWN, 20, 45);
  send(true, SDL_EVENT_FINGER_UP, 20, 45);
  expect(opened.size() == 2 && opened.back() == opened.front(), "wrapped URL continuation is clickable");
  send(true, SDL_EVENT_FINGER_DOWN, 20, 80);
  send(true, SDL_EVENT_FINGER_MOTION, 20, 20);
  send(true, SDL_EVENT_FINGER_UP, 20, 20);
  expect(opened.size() == 2 && reader->scrollOffset > 0, "swiping over a link scrolls without opening it");
  reader->scrollOffset = 0;
  send(false, SDL_EVENT_MOUSE_BUTTON_DOWN, 20, 10);
  send(false, SDL_EVENT_MOUSE_MOTION, 60, 10);
  send(false, SDL_EVENT_MOUSE_MOTION, 20, 10);
  send(false, SDL_EVENT_MOUSE_BUTTON_UP, 20, 10);
  expect(opened.size() == 2, "drag returning to its origin cannot activate a link");
  send(false, SDL_EVENT_MOUSE_BUTTON_DOWN, 20, 10);
  SDL_Event wheel{}; wheel.type = SDL_EVENT_MOUSE_WHEEL;
  wheel.wheel.mouse_x = 20; wheel.wheel.mouse_y = 10; wheel.wheel.y = -1;
  root.handleEvents(wheel);
  send(false, SDL_EVENT_MOUSE_BUTTON_UP, 20, 10);
  expect(opened.size() == 2, "wheel scrolling cancels an armed link");
  reader->scrollOffset = 0;
  send(true, SDL_EVENT_FINGER_DOWN, 20, 10);
  root.cancelPointerInput();
  send(true, SDL_EVENT_FINGER_UP, 20, 10);
  expect(opened.size() == 2, "cancelled pointer cannot open a link");
  reader->setNotice("https://example.com/" + std::string(120, 'x') + "\n" + std::string(100, '\n'));
  send(true, SDL_EVENT_FINGER_DOWN, 20, 80);
  send(true, SDL_EVENT_FINGER_MOTION, 20, 20);
  auto secondDown = selectionPointer(true, SDL_EVENT_FINGER_DOWN, 20, 10, 8);
  root.handleEvents(secondDown);
  auto secondUp = selectionPointer(true, SDL_EVENT_FINGER_UP, 20, 10, 8);
  root.handleEvents(secondUp);
  expect(opened.size() == 2, "second finger cannot activate a link during a scroll gesture");
  send(true, SDL_EVENT_FINGER_UP, 20, 20);

  const std::string url = "https://example.com/" + std::string(120, 'x');
  reader->setNotice(url + std::string(100, '\n'));
  root.applyYogaLayout();
  const std::string fragment = reader->get(1).text;
  reader->setNotice(url + "\n" + std::string(20, '\n') + fragment + std::string(20, '\n'));
  reader->setHeight(30);
  root.applyYogaLayout();
  expect(reader->getViewByIndex(1)->findViewByName("documentLinkUnderline") != nullptr,
      "wrapped URL fragment is underlined");
  int plainRow = 0;
  for (int i = 10; i < reader->size(); ++i) if (reader->get(i).text == fragment) { plainRow = i; break; }
  expect(plainRow > 0, "fixture contains an identical non-link row");
  reader->scrollOffset = plainRow * reader->itemHeight;
  reader->onLayout();
  expect(reader->getViewByIndex(plainRow)->findViewByName("documentLinkUnderline") == nullptr,
      "identical standalone text does not inherit a URL underline during recycling");

}

void testLegalNoticeReaderReflowsAndResets() {
  View root(0, 0, 400, 300);
  auto *reader = new LegalNoticeReader();
  reader->setWidthPercent(100)->setHeight(300);
  root.addView(reader);
  std::string notice;
  for (int i = 0; i < 200; ++i) notice += "Copyright notice with enough words to wrap on a narrow phone screen.\n";
  reader->setNotice(notice);
  root.applyYogaLayout();
  const auto wideCount = reader->size();
  expect(wideCount >= 200, "long legal notices retain every line");
  root.setWidth(200);
  root.applyYogaLayout();
  expect(reader->size() > wideCount, "legal notice reflows after orientation/width change");
  SDL_Event wheel{};
  wheel.type = SDL_EVENT_MOUSE_WHEEL;
  wheel.wheel.mouse_x = 50;
  wheel.wheel.mouse_y = 100;
  wheel.wheel.y = -10;
  root.handleEvents(wheel);
  expect(reader->scrollOffset > 0, "wheel reaches the legal viewport through its page");
  reader->scrollOffset = 0;
  auto down = selectionPointer(true, SDL_EVENT_FINGER_DOWN, 50, 200);
  root.handleEvents(down);
  auto move = selectionPointer(true, SDL_EVENT_FINGER_MOTION, 50, 100);
  root.handleEvents(move);
  expect(reader->scrollOffset > 0, "touch drag scrolls legal text through its page");
  auto up = selectionPointer(true, SDL_EVENT_FINGER_UP, 50, 100);
  root.handleEvents(up);
  reader->setNotice("Replacement notice");
  expect(reader->scrollOffset == 0, "changing notice resets scroll");
  expect(reader->size() < 10, "changing notice replaces old license lines");
}

void testPublicApologyIsOfflineScrollableAndClosable() {
  const auto savedLanguage = i18n::language();
  for (auto language : {i18n::Language::English, i18n::Language::Korean,
                        i18n::Language::Japanese, i18n::Language::SimplifiedChinese,
                        i18n::Language::TraditionalChinese}) {
    i18n::setLanguage(language);
    View root(0, 0, 390, 844);
    auto *modal = new PublicApologyModal();
    root.addView(modal);
    modal->resize(390, 844);
    modal->show();
    auto *reader = dynamic_cast<DocumentTextReader *>(modal->findViewByName("publicApologyText"));
    expect(reader && reader->size() > 100, "each apology language loads its complete bundled text");
    expect(!reader->onOpenUrl, "the apology reader is entirely offline");
    auto *original = modal->findViewByName("publicApologyOriginal");
    expect(original->getVisible() == (language != i18n::Language::Korean),
        "translations offer the Korean original");
    const auto translatedFirstLine = reader->get(0).text;
    FocusNavigation navigation;
    View *roots[]{&root};
    auto press = [&](NavigationAction action) {
      expect(navigation.handle(roots, action), "notice handles navigation inside its scope");
      navigation.refresh(roots);
    };
    press(NavigationAction::Last);
    expect(reader->scrollOffset > 0, "End reaches the end of the long notice");
    press(NavigationAction::First);
    expect(reader->scrollOffset == 0, "Home returns to the beginning");
    press(NavigationAction::Down);
    expect(reader->scrollOffset == reader->itemHeight, "arrow keys scroll the notice");
    if (language != i18n::Language::Korean) {
      press(NavigationAction::Next);
      press(NavigationAction::Confirm);
      expect(modal->getVisible() && reader->get(0).text.starts_with("안녕하세요"),
          "keyboard action opens the Korean original without closing");
      expect(reader->scrollOffset == 0, "changing language resets the document position");
      press(NavigationAction::Confirm);
      expect(reader->get(0).text == translatedFirstLine, "the original toggles back to the app language");
    }
    for (auto [width, height] : {std::pair{390, 844}, std::pair{844, 390}, std::pair{1280, 720}}) {
      root.setSize(width, height);
      modal->resize(width, height);
      root.applyYogaLayout();
      auto *close = modal->findViewByName("publicApologyClose");
      expect(reader->getWidth() > 0 && reader->getHeight() > 0, "notice has a usable viewport in both orientations");
      expect(close->getX() >= 0 && close->getY() >= 0 &&
          close->getX() + close->getWidth() <= width && close->getY() + close->getHeight() <= height,
          "the close action stays in the viewport");
    }
    press(NavigationAction::Back);
    expect(!modal->getVisible(), "Escape closes the notice");
    SDL_Event key{}; key.type = SDL_EVENT_KEY_DOWN; key.key.key = SDLK_ESCAPE;
    expect(!modal->consumeEvent(key), "closed notice releases scene input");
    root.setSize(390, 844);
    modal->resize(390, 844);
    modal->show();
    expect(reader->scrollOffset == 0 && reader->get(0).text == translatedFirstLine,
        "reopening starts at the beginning in the app language");
    auto *close = modal->findViewByName("publicApologyClose");
    auto down = selectionPointer(false, SDL_EVENT_MOUSE_BUTTON_DOWN,
        close->getX() + close->getWidth() / 2, close->getY() + close->getHeight() / 2);
    auto up = selectionPointer(false, SDL_EVENT_MOUSE_BUTTON_UP,
        close->getX() + close->getWidth() / 2, close->getY() + close->getHeight() / 2);
    modal->consumeEvent(down); modal->consumeEvent(up);
    expect(!modal->getVisible(), "pointer close dismisses the notice");
  }
  i18n::setLanguage(savedLanguage);
}

int main() {
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = 64;
  init.resolution.height = 64;
  expect(bgfx::init(init), "headless bgfx initializes for text input tests");

  testNativeSourceSurfaceLifetime();
  testChartSourceOverlayNavigation();
  testDocumentHighlightsWrapAndFocus();
  testDocumentLinksDoNotHijackScrolling();
  testLegalNoticeReaderReflowsAndResets();
  testPublicApologyIsOfflineScrollableAndClosable();
  testReadmeModalDisplaysAndCloses();
  testTextPresentationInvalidationAndDeadlines();

  testConsumedReleaseEndsTextSelectionWithoutEndingEditing();
  testConsumedReleaseCancelsPendingTextFocus();
  testMultilineAlignmentAcrossFonts();
  testComposedTextPreservesDescenders();
  testReminderDescriptionPreservesLineBreaks();
  testHardwareButtonCueTextFits();
  testHardwareCueUsesRealViewHierarchy();
  testLanguageRefreshPreservesRawTextAndFocusedInput();
  testLanguageRefreshReachesPortalOverlay();
  testLanguageRefreshKeepsOpenDropdownScrollAndSelection();
  testDropdownWidthReuseAndInvalidation();
  testFallbackLineBreakReuseAndInvalidation();
  testDefaultHorizontalPadding();
  testLayoutDraftRestoresCursorAndSelectionWithoutCommitting();
  testEditingGraphemesAndWordBoundaries();
  testCutDeletesOnlyAfterClipboardSuccess();
  testSingleCompletionAndActiveImeArea();
  testHoverCursorAcrossFieldsAndOverlays();
  testMeasuredCaretAndScrollingStayInSync();
  testBorrowedSdl3TextIsCopied();
  testClearButtonVisibilityAndCallback();
  testEmptyInputHasNoClearHitTarget();
  testEmptyInputKeepsItsVisibleFrame();
  testFocusedInputConsumesItsInitiatingTouch();
  testBeginEditingUsesTheLatestDeclaredInputFrame();
  testDeferredTextKeepsRasterizedLineHeight();
  testPrimaryTextMetricsMatchSdl3Raster();
  testDeferredWrappedTextKeepsRasterizedLineHeight();

  TextInputBox::releaseCachedCursors();
  rendering::ShaderManager::getInstance().release();
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
  return 0;
}
