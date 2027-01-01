#include "../platform/SDLMainThread.h"
#include "TextInputBox.h"
#include "TextAnimationTiming.h"
#include "../input/SDLPointerEvent.h"
#include "../rendering/common.h"
#include "../rendering/ShaderManager.h"
#include "Button.h"
#include "IconText.h"
#include "AppTheme.h"
#include <SDL3/SDL_events.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>

namespace {
SDL_Cursor *s_ibeamCursor = nullptr;
SDL_Cursor *s_arrowCursor = nullptr;

SDL_Cursor *getCachedCursor(SDL_SystemCursor cursorType) {
  SDL_Cursor **slot =
      cursorType == SDL_SYSTEM_CURSOR_TEXT ? &s_ibeamCursor : &s_arrowCursor;
  if (*slot == nullptr) {
    *slot = platform::sdlMain<SDL_CreateSystemCursor>(cursorType);
  }
  return *slot;
}

void updateHoverCursor(bool useIBeam) {
  SDL_Cursor *current = platform::sdlMain<SDL_GetCursor>();
  if (!useIBeam && current != s_ibeamCursor) return;
  SDL_Cursor *target = getCachedCursor(useIBeam ? SDL_SYSTEM_CURSOR_TEXT
                                                : SDL_SYSTEM_CURSOR_DEFAULT);
  if (target != nullptr && current != target) {
    platform::sdlMain<SDL_SetCursor>(target);
  }
}

bool isInsideTextInput(const TextInputBox &input, float uiX, float uiY) {
  return uiX >= input.getX() && uiX <= input.getX() + input.getWidth() &&
         uiY >= input.getY() && uiY <= input.getY() + input.getHeight();
}

void fingerEventToUi(const SDL_TouchFingerEvent &event, float &uiX,
                     float &uiY) {
  rendering::normalizedToUi(event.x, event.y, uiX, uiY);
}

constexpr float kTouchFocusSlopUi = 12.0f;

bool isUtf8ContinuationByte(unsigned char value) {
  return (value & 0b11000000) == 0b10000000;
}

bool hasShortcutModifier(SDL_Keymod mods) {
  return (mods & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
}

bool hasShiftModifier(SDL_Keymod mods) { return (mods & SDL_KMOD_SHIFT) != 0; }

uint32_t sdlColorToAbgr(SDL_Color color) {
  return (static_cast<uint32_t>(color.r) << 24) |
         (static_cast<uint32_t>(color.g) << 16) |
         (static_cast<uint32_t>(color.b) << 8) | static_cast<uint32_t>(color.a);
}

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
size_t clampUtf8Boundary(const std::string &text, size_t pos) {
  pos = std::min(pos, text.size());
  while (pos < text.size() &&
         isUtf8ContinuationByte(static_cast<unsigned char>(text[pos]))) {
    ++pos;
  }
  return pos;
}
#endif

size_t utf8CharacterOffsetToByteOffset(const std::string &text,
                                       int characterOffset) {
  if (characterOffset <= 0) {
    return 0;
  }

  size_t byteOffset = 0;
  for (int i = 0; i < characterOffset && byteOffset < text.size(); ++i) {
    ++byteOffset;
    while (
        byteOffset < text.size() &&
        isUtf8ContinuationByte(static_cast<unsigned char>(text[byteOffset]))) {
      ++byteOffset;
    }
  }
  return byteOffset;
}

void submitRect(RenderContext &context, bgfx::ProgramHandle program, int x,
                int y, int width, int height, uint32_t color) {
  if (width <= 0 || height <= 0) {
    return;
  }
  const std::array vertices = {
      rendering::PosColorVertex{static_cast<float>(x), static_cast<float>(y),
                                0.0f, color},
      rendering::PosColorVertex{static_cast<float>(x + width),
                                static_cast<float>(y), 0.0f, color},
      rendering::PosColorVertex{static_cast<float>(x + width),
                                static_cast<float>(y + height), 0.0f, color},
      rendering::PosColorVertex{static_cast<float>(x),
                                static_cast<float>(y + height), 0.0f, color}};
  constexpr std::array<uint16_t, 6> indices = {0, 1, 2, 0, 2, 3};
  context.appendUiColor(
      vertices, indices,
      context.makeUiBatchState(
          program, BGFX_STATE_WRITE_RGB | BGFX_STATE_BLEND_ALPHA));
}
} // namespace

void TextInputBox::releaseCachedCursors() {
  TextHoverCursorScope::reset();
  if (s_ibeamCursor != nullptr) {
    platform::sdlMain<SDL_DestroyCursor>(s_ibeamCursor);
    s_ibeamCursor = nullptr;
  }
  if (s_arrowCursor != nullptr) {
    platform::sdlMain<SDL_DestroyCursor>(s_arrowCursor);
    s_arrowCursor = nullptr;
  }
}

TextInputBox::TextInputBox(const std::string &fontPath, int fontSize)
    : TextView(fontPath, fontSize) {
  View::setPadding(Edge::Left, 12.0f);
  View::setPadding(Edge::Right, 12.0f);
  viewRect = {getX(), getY(), getWidth(), getHeight()};
}

TextInputBox::~TextInputBox() {
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  HideIOSNativeTextEditor(this, false);
#endif
  unregisterPointerDownListener();
  if (isSelected) {
    platform::stopFocusedTextInput();
  }
}

std::string TextInputBox::getText() const { return displayedText(); }

TextInputBox::EditingDraft TextInputBox::editingDraft() const {
  // A rebuilt field starts a new native editor. Keep any visible preedit as
  // ordinary draft text, without firing the submit or editing-finished callback.
  if (!composition.empty()) {
    const auto cursor = compositionCursorDisplayPos();
    return {displayedText(), cursor, cursor};
  }
  return {editingText, cursorPos, selectionAnchor};
}

std::optional<TextInputBox::EditingDraft> TextInputBox::takeDraftForRebuild() {
  if (!isSelected || finishing_) return std::nullopt;
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  bool submit = false;
  if (!detachNativeTextEditor(submit) || !isSelected) return std::nullopt;
  // A Return already accepted by UIKit ends this edit exactly once. Closing
  // the editor for layout alone must preserve the draft without submitting.
  if (submit) {
    finishEditing(true);
    return std::nullopt;
  }
#endif
  return editingDraft();
}

void TextInputBox::restoreEditingDraft(const EditingDraft &draft) {
  setEditingText(draft.text);
  cursorPos = graphemes.atOrAfter(draft.cursor);
  selectionAnchor = graphemes.atOrAfter(draft.anchor);
  beginEditing();
}

void TextInputBox::beginEditing() {
  if (isSelected) return;
  applyYogaLayout();
  onSelected();
  refreshDisplay(false);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  showNativeTextEditor();
#else
  platform::startFocusedTextInput();
#endif
}

void TextInputBox::endEditing() { finishEditing(); }

bool TextInputBox::navigate(NavigationAction action, int) {
  if (hasComposition()) return false;
  if (isSelected && (action == NavigationAction::Back || action == NavigationAction::Confirm)) {
    finishEditing(action == NavigationAction::Confirm);
    return true;
  }
  if (action != NavigationAction::Confirm) return false;
  beginEditing();
  return true;
}

void TextInputBox::setClearable(bool value) {
  if (clearable == value) return;
  clearable = value;
  if (clearable && clearButton == nullptr) {
    clearButton = std::make_unique<Button>();
    auto *icon = new TextView(ui_icons::kFontAwesomeSolidPath,
                              std::max(12, fontSize - 2));
    icon->setText(ui_icons::textForCodepoint(ui_icons::kXmark));
    icon->setAlign(TextView::CENTER);
    icon->setVAlign(TextView::MIDDLE);
    icon->setOverflow(TextView::TextOverflow::Hidden);
    icon->setThemedColor(app_theme::textMuted);
    clearButton->setContentView(icon);
    clearButton->setOnClickListener([this]() { clearFromButton(); });
  }
  syncClearButton();
}

bool TextInputBox::isClearButtonVisible() const noexcept {
  return clearButton != nullptr && clearButton->getVisible();
}

void TextInputBox::syncTextInputRect(int cursorX, int cursorY) {
  if (!isSelected) return;
  const int lineHeight = std::max(1, rect.h > 0 ? rect.h : textLineHeight());
  const int lineWidth = std::max(1, getContentX() + getContentWidth() - cursorX);
  viewRect = nativeRectFromUiRect(cursorX, cursorY, lineWidth, lineHeight);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  if (nativeTextEditorVisible) {
    viewRect.h = std::max(1, viewRect.h + GetIOSNativeTextEditorHeight());
  }
#endif
  platform::onMain([&] { SDL_SetTextInputArea(SDL_GetKeyboardFocus(), &viewRect, 0); });
}

void TextInputBox::setEditingHint(const i18n::Text &hint) {
  editingHint_ = hint;
  syncEditingHint();
}

void TextInputBox::onLanguageChanged() {
  TextView::onLanguageChanged();
  syncEditingHint();
}

void TextInputBox::syncEditingHint() {
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  if (nativeTextEditorVisible) SetIOSNativeTextEditorHint(this, editingHint());
#endif
}

void TextInputBox::setEditingText(const std::string &newText) {
  if (editingText == newText && composition.empty() &&
      cursorPos == newText.size() && selectionAnchor == cursorPos &&
      !isDraggingSelection && activeTouchId == -1 && pendingFocusTouchId == -1) {
    return;
  }
  ui::invalidate();
  editingText = newText;
  graphemes.assign(editingText);
  clearComposition();
  cursorPos = editingText.size();
  selectionAnchor = cursorPos;
  isDraggingSelection = false;
  activeTouchId = -1;
  pendingFocusTouchId = -1;
  lastRenderedCaretCursor = static_cast<size_t>(-1);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  syncNativeTextEditorText();
#endif
  refreshDisplay(false);
}

void TextInputBox::onPointerInputCancelled() {
  pendingFocusTouchId = -1;
  activeTouchId = -1;
  isDraggingSelection = false;
  if (clearButton) clearButton->cancelPointerInput();
}

void TextInputBox::onPointerEventConsumed(const SDL_Event &event) {
  if (event.type == SDL_EVENT_MOUSE_BUTTON_UP &&
      event.button.button == SDL_BUTTON_LEFT &&
      event.button.which != SDL_TOUCH_MOUSEID) {
    isDraggingSelection = false;
  } else if ((event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) &&
             !sdl_pointer_event::isMouseSynthesizedTouch(event)) {
    if (event.tfinger.fingerID == pendingFocusTouchId) {
      pendingFocusTouchId = -1;
    }
    if (event.tfinger.fingerID == activeTouchId) {
      activeTouchId = -1;
      isDraggingSelection = false;
    }
  }
  if (clearButton) clearButton->notifyPointerEventConsumed(event);
}

bool TextInputBox::handleEventsImpl(SDL_Event &event) {
  if (isClearButtonVisible() && !clearButton->handleEvents(event)) {
    return false;
  }
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  if (nativeTextEditorVisible &&
      (event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_TEXT_EDITING ||
       event.type == SDL_EVENT_KEY_DOWN)) {
    return false;
  }
#endif

  EventDispatchLifetime lifetime(*this);
  bool displayChanged = false;
  bool textChanged = false;
  switch (event.type) {
  case SDL_EVENT_TEXT_INPUT:
    if (!isSelected) {
      return true;
    }
    clearComposition();
    textChanged = insertTextAtCursor(event.text.text != nullptr ? event.text.text : "");
    displayChanged = true;
    break;
  case SDL_EVENT_KEY_DOWN: {
    if (!isSelected) {
      return true;
    }

    const SDL_Keycode key = event.key.key;
    const SDL_Keymod mods = static_cast<SDL_Keymod>(event.key.mod);
    const bool shortcutHeld = hasShortcutModifier(mods);
    const bool shiftHeld = hasShiftModifier(mods);
    const bool navigationKey = key == SDLK_RIGHT || key == SDLK_LEFT ||
                               key == SDLK_HOME || key == SDLK_END;

    if (!composition.empty()) {
      if (key == SDLK_ESCAPE) {
        const std::string previousText = displayedText();
        clearComposition();
        displayChanged = true;
        textChanged = displayedText() != previousText;
        break;
      }
      if (navigationKey) {
        commitComposition();
      } else {
        break;
      }
    }

    if (shortcutHeld && key == SDLK_A) {
      selectAll();
      displayChanged = true;
      break;
    }
    if (shortcutHeld && key == SDLK_C) {
      copySelectionToClipboard();
      return false;
    }
    if (shortcutHeld && key == SDLK_X) {
      textChanged = copySelectionToClipboard() && deleteSelection();
      displayChanged = textChanged;
      break;
    }
    if (shortcutHeld && key == SDLK_V) {
      textChanged = pasteClipboardAtCursor();
      displayChanged = textChanged;
      break;
    }

    if (key == SDLK_BACKSPACE) {
      if (hasSelection()) {
        textChanged = deleteSelection();
      } else if (cursorPos > 0) {
        size_t prevPos = graphemes.previous(cursorPos);
        if (mods & SDL_KMOD_GUI) prevPos = 0;
        else if (mods & (SDL_KMOD_CTRL | SDL_KMOD_ALT))
          prevPos = graphemes.previousWord(editingText, cursorPos);
        editingText.erase(prevPos, cursorPos - prevPos);
        graphemes.assign(editingText);
        setCursor(prevPos, false);
        textChanged = true;
      }
      displayChanged = textChanged;
    } else if (key == SDLK_DELETE) {
      if (hasSelection()) {
        textChanged = deleteSelection();
      } else if (cursorPos < editingText.size()) {
        size_t nextPos = graphemes.next(cursorPos);
        if (mods & SDL_KMOD_GUI) nextPos = editingText.size();
        else if (mods & (SDL_KMOD_CTRL | SDL_KMOD_ALT))
          nextPos = graphemes.nextWord(editingText, cursorPos);
        editingText.erase(cursorPos, nextPos - cursorPos);
        graphemes.assign(editingText);
        setCursor(cursorPos, false);
        textChanged = true;
      }
      displayChanged = textChanged;
    } else if (key == SDLK_RIGHT) {
      if (hasSelection() && !shiftHeld) {
        setCursor(selectionEnd(), false);
      } else {
        setCursor(graphemes.next(cursorPos), shiftHeld);
      }
      displayChanged = true;
    } else if (key == SDLK_LEFT) {
      if (hasSelection() && !shiftHeld) {
        setCursor(selectionStart(), false);
      } else {
        setCursor(graphemes.previous(cursorPos), shiftHeld);
      }
      displayChanged = true;
    } else if (key == SDLK_HOME) {
      setCursor(0, shiftHeld);
      displayChanged = true;
    } else if (key == SDLK_END) {
      setCursor(editingText.size(), shiftHeld);
      displayChanged = true;
    } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
      if (!event.key.repeat) finishEditing(true);
      return false;
    }

    break;
  }
  case SDL_EVENT_TEXT_EDITING:
    if (!isSelected) {
      return true;
    }
    {
      const std::string previousText = displayedText();
      composition = event.edit.text != nullptr ? event.edit.text : "";
      compositionCursor = event.edit.start;
      compositionSelectionLength = event.edit.length;
      textChanged = displayedText() != previousText;
    }
    displayChanged = true;
    break;
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    if (event.button.button != SDL_BUTTON_LEFT ||
        event.button.which == SDL_TOUCH_MOUSEID) {
      break;
    }

    int screenX = static_cast<int>(event.button.x * rendering::widthScale);
    int screenY = static_cast<int>(event.button.y * rendering::heightScale);
    int x = 0;
    int y = 0;
    rendering::screenToUi(screenX, screenY, x, y);
    if (isInsideTextInput(*this, static_cast<float>(x),
                          static_cast<float>(y))) {
      commitComposition();
      onSelected();
      setCursor(posToCursor(x - getX(), y - getY()),
                hasShiftModifier(static_cast<SDL_Keymod>(platform::sdlMain<SDL_GetModState>())));
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
      showNativeTextEditor();
      isDraggingSelection = false;
#else
      platform::startFocusedTextInput();
      isDraggingSelection = true;
#endif
      displayChanged = true;
      break;
    }

    finishEditing();
    break;
  }
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (event.button.button == SDL_BUTTON_LEFT &&
        event.button.which != SDL_TOUCH_MOUSEID && isDraggingSelection) {
      isDraggingSelection = false;
      return false;
    }
    break;
  case SDL_EVENT_MOUSE_MOTION: {
    if (event.motion.which == SDL_TOUCH_MOUSEID) {
      break;
    }

    int screenX = static_cast<int>(event.motion.x * rendering::widthScale);
    int screenY = static_cast<int>(event.motion.y * rendering::heightScale);
    int x = 0;
    int y = 0;
    rendering::screenToUi(screenX, screenY, x, y);

    const bool overClear = isClearButtonVisible() && x >= clearButton->getX();
    if (!overClear && isInsideTextInput(*this, x, y)) {
      TextHoverCursorScope::request(updateHoverCursor);
    }
    if (isSelected && isDraggingSelection &&
        (event.motion.state & SDL_BUTTON_LMASK)) {
      setCursor(posToCursor(x - getX(), y - getY()), true);
      displayChanged = true;
      break;
    }

    break;
  }
  case SDL_EVENT_FINGER_DOWN: {
    pendingFocusTouchId = -1;
    if (activeTouchId != -1) {
      return true;
    }

    float x = 0.0f;
    float y = 0.0f;
    fingerEventToUi(event.tfinger, x, y);
    if (isInsideTextInput(*this, x, y)) {
      if (!isSelected) {
        pendingFocusTouchId = event.tfinger.fingerID;
        pendingFocusUiX = x;
        pendingFocusUiY = y;
        return false;
      }
      commitComposition();
      onSelected();
      setCursor(posToCursor(static_cast<int>(x) - getX(),
                            static_cast<int>(y) - getY()),
                false);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
      showNativeTextEditor();
      activeTouchId = event.tfinger.fingerID;
      isDraggingSelection = false;
#else
      platform::startFocusedTextInput();
      activeTouchId = event.tfinger.fingerID;
      isDraggingSelection = true;
#endif
      displayChanged = true;
      break;
    }

    finishEditing();
    break;
  }
  case SDL_EVENT_FINGER_MOTION: {
    if (event.tfinger.fingerID == pendingFocusTouchId) {
      float x = 0.0f;
      float y = 0.0f;
      fingerEventToUi(event.tfinger, x, y);
      if (std::fabs(x - pendingFocusUiX) >= kTouchFocusSlopUi ||
          std::fabs(y - pendingFocusUiY) >= kTouchFocusSlopUi) {
        pendingFocusTouchId = -1;
      }
      return true;
    }
    if (event.tfinger.fingerID != activeTouchId) {
      return true;
    }

    float x = 0.0f;
    float y = 0.0f;
    fingerEventToUi(event.tfinger, x, y);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
    if (isSelected) {
      return false;
    }
#endif
    if (isSelected && isDraggingSelection) {
      setCursor(posToCursor(static_cast<int>(x) - getX(),
                            static_cast<int>(y) - getY()),
                true);
      displayChanged = true;
      break;
    }
    return false;
  }
  case SDL_EVENT_FINGER_UP: {
    if (event.tfinger.fingerID == pendingFocusTouchId) {
      pendingFocusTouchId = -1;
      float x = 0.0f;
      float y = 0.0f;
      fingerEventToUi(event.tfinger, x, y);
      if (!isInsideTextInput(*this, x, y)) {
        return true;
      }
      commitComposition();
      onSelected();
      setCursor(posToCursor(static_cast<int>(x) - getX(),
                            static_cast<int>(y) - getY()),
                false);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
      showNativeTextEditor();
#else
      platform::startFocusedTextInput();
#endif
      refreshDisplay(false);
      return false;
    }
    if (event.tfinger.fingerID == activeTouchId) {
      activeTouchId = -1;
      isDraggingSelection = false;
      return false;
    }
    break;
  }
  }
  if (!lifetime.alive()) return false;
  if (displayChanged || textChanged) {
    refreshDisplay(textChanged);
    if (!lifetime.alive()) return false;
  }

  if (isSelected &&
      (event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_TEXT_EDITING ||
       event.type == SDL_EVENT_KEY_DOWN ||
       ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_MOTION) &&
        displayChanged) ||
       ((event.type == SDL_EVENT_FINGER_DOWN || event.type == SDL_EVENT_FINGER_MOTION) &&
        displayChanged))) {
    return false;
  }
  return true;
}
void TextInputBox::onMove(int newX, int newY) {
  TextView::onMove(newX, newY);
  syncClearButtonFrame();
  refreshDisplay(false);
}
void TextInputBox::onResize(int newWidth, int newHeight) {
  TextView::onResize(newWidth, newHeight);
  syncClearButtonFrame();
  refreshDisplay(false);
}

void TextInputBox::propagateThemeChange() {
  TextView::propagateThemeChange();
  if (clearButton != nullptr) {
    clearButton->propagateThemeChange();
  }
}

void TextInputBox::renderImpl(RenderContext &context) {
  static const bgfx::ProgramHandle kSimpleProgram =
      rendering::ShaderManager::getInstance().getProgram(SHADER_SIMPLE);
  const auto renderTextContent = [&]() {
    if (isSelected) {
      renderSelection(context, kSimpleProgram);
    }

    renderTextAtOffset(context, textOffsetX_);
    if (!isSelected) {
      return;
    }

    const size_t caretDisplayCursor =
        composition.empty() ? cursorPos : compositionCursorDisplayPos();
    const Uint64 currentTime = SDL_GetTicks();
    if (lastRenderedCaretCursor != caretDisplayCursor) {
      lastBlink = currentTime;
      lastRenderedCaretCursor = caretDisplayCursor;
    }

    const auto caret = text_animation::caret(lastBlink, currentTime);
    ui::requestRedrawAt(caret.redrawAt);

    if (caret.visible) {
      int caretX = 0;
      int caretY = 0;
      cursorToPos(caretDisplayCursor, text, caretX, caretY);
      int height = rect.h;
      if (height == 0) {
        height = textLineHeight();
      }
      submitRect(context, kSimpleProgram, caretX, caretY, 2, height,
                 sdlColorToAbgr(color));
    }

    if (!composition.empty()) {
      submitRect(context, kSimpleProgram, compositionX, compositionY,
                 compositionWidth, 2, 0xFFFFFFFF);
    }
  };

  if (getContentWidth() > 0 && getContentHeight() > 0) {
    ScissorScope scissor(context, getContentX(), getContentY(),
                         getContentWidth(), getContentHeight());
    renderTextContent();
  }

  if (isClearButtonVisible()) {
    clearButton->render(context);
  }
}

int TextInputBox::prefixWidth(const std::string &display, size_t offset) {
  if (offset == 0) return 0;
  if (offset >= display.size()) return measureTextWidth(display);
  return measureTextWidth(display.substr(0, offset));
}

void TextInputBox::revealEditingPosition(const std::string &display, int caret) {
  if (!isSelected || getContentWidth() <= 0) {
    textOffsetX_ = 0;
    return;
  }
  const int available = std::max(0, getContentWidth() - 2); // Leave room for the caret.
  const auto base = resolvedTextRect();
  const int width = std::max(base.w, caret);
  if (width <= available) {
    // Respect short centered and right-aligned values without clipping the caret.
    textOffsetX_ = std::min(0, getContentX() + available - base.x - caret);
    return;
  }
  int first = caret, last = caret;
  if (!composition.empty()) {
    const int start = prefixWidth(display, compositionDisplayStart());
    const int end = prefixWidth(display, compositionDisplayEnd());
    if (end - start <= available) {
      first = std::min(start, caret);
      last = std::max(end, caret);
    }
  }
  const int origin = getContentX() - base.x;
  int scroll = std::clamp(origin - textOffsetX_, 0, width - available);
  if (last > scroll + available) scroll = last - available;
  if (first < scroll) scroll = first;
  textOffsetX_ = origin - scroll;
}

void TextInputBox::cursorToPos(size_t cursorPos, const std::string &text,
                               int &x, int &y) {
  const SDL_Rect contentRect = resolvedTextRect();
  x = contentRect.x + textOffsetX_ + prefixWidth(text, cursorPos);
  y = contentRect.y;
}

size_t TextInputBox::posToCursor(int x, int y) {
  (void)y;
  const int localX = x + getX() - resolvedTextRect().x - textOffsetX_;
  if (localX <= 0) return 0;

  // Compare shaped prefixes at grapheme boundaries. Summing isolated glyph
  // widths loses kerning and accumulates rounding error on long searches.
  const auto &offsets = graphemes.offsets();
  const auto next = std::lower_bound(offsets.begin(), offsets.end(), localX,
      [&](size_t offset, int target) { return prefixWidth(editingText, offset) < target; });
  if (next == offsets.end()) return editingText.size();
  if (next == offsets.begin()) return *next;
  const auto previous = *std::prev(next);
  return localX - prefixWidth(editingText, previous) < prefixWidth(editingText, *next) - localX
             ? previous : *next;
}

bool TextInputBox::hasSelection() const { return selectionAnchor != cursorPos; }

size_t TextInputBox::selectionStart() const {
  return std::min(selectionAnchor, cursorPos);
}

size_t TextInputBox::selectionEnd() const {
  return std::max(selectionAnchor, cursorPos);
}

void TextInputBox::clearSelection() { selectionAnchor = cursorPos; }

void TextInputBox::setCursor(size_t newCursorPos, bool extendSelection) {
  newCursorPos = graphemes.atOrAfter(newCursorPos);
  if (extendSelection) {
    if (!hasSelection()) {
      selectionAnchor = cursorPos;
    }
    cursorPos = newCursorPos;
  } else {
    cursorPos = newCursorPos;
    selectionAnchor = cursorPos;
  }
  lastRenderedCaretCursor = static_cast<size_t>(-1);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  if (nativeTextEditorVisible) {
    syncNativeTextEditorSelection();
  }
#endif
}

bool TextInputBox::deleteSelection() {
  if (!hasSelection()) {
    return false;
  }
  const size_t start = selectionStart();
  const size_t end = selectionEnd();
  editingText.erase(start, end - start);
  graphemes.assign(editingText);
  cursorPos = graphemes.atOrAfter(start);
  selectionAnchor = cursorPos;
  lastRenderedCaretCursor = static_cast<size_t>(-1);
  return true;
}

bool TextInputBox::insertTextAtCursor(const std::string &insertedText) {
  if (insertedText.empty()) {
    return false;
  }
  const auto start = selectionStart();
  editingText.replace(start, selectionEnd() - start, insertedText);
  graphemes.assign(editingText);
  setCursor(start + insertedText.size(), false);
  return true;
}

void TextInputBox::selectAll() {
  selectionAnchor = 0;
  cursorPos = editingText.size();
  lastRenderedCaretCursor = static_cast<size_t>(-1);
}

bool TextInputBox::copySelectionToClipboard() const {
  if (!hasSelection()) return false;
  const std::string selectedText =
      editingText.substr(selectionStart(), selectionEnd() - selectionStart());
  if (platform::sdlMain<SDL_SetClipboardText>(selectedText.c_str())) return true;
  platform::sdlMain<SDL_ShowSimpleMessageBox>(
      SDL_MESSAGEBOX_WARNING, "AsoBMaShow", i18n::tr("readme.translation.copy_error"),
      platform::sdlMain<SDL_GetKeyboardFocus>());
  return false;
}

bool TextInputBox::pasteClipboardAtCursor() {
  if (!platform::sdlMain<SDL_HasClipboardText>()) {
    return false;
  }

  char *clipboardText = platform::sdlMain<SDL_GetClipboardText>();
  if (clipboardText == nullptr) {
    return false;
  }
  const bool textChanged = insertTextAtCursor(clipboardText);
  SDL_free(clipboardText);
  return textChanged;
}

void TextInputBox::clearComposition() {
  composition.clear();
  compositionCursor = 0;
  compositionSelectionLength = 0;
  lastRenderedCaretCursor = static_cast<size_t>(-1);
}

bool TextInputBox::commitComposition() {
  if (composition.empty()) {
    return false;
  }

  const size_t start = compositionDisplayStart();
  const size_t end = hasSelection() ? selectionEnd() : cursorPos;
  editingText.replace(start, end - start, composition);
  graphemes.assign(editingText);
  cursorPos = graphemes.atOrAfter(start + composition.size());
  selectionAnchor = cursorPos;
  clearComposition();
  platform::clearFocusedComposition();
  return true;
}

std::string TextInputBox::displayedText() const {
  std::string display = editingText;
  if (!composition.empty()) {
    const size_t replaceStart = compositionDisplayStart();
    const size_t replaceEnd = hasSelection() ? selectionEnd() : cursorPos;
    display.replace(replaceStart, replaceEnd - replaceStart, composition);
  }
  return display;
}

size_t TextInputBox::compositionDisplayStart() const {
  return hasSelection() ? selectionStart() : cursorPos;
}

size_t TextInputBox::compositionDisplayEnd() const {
  return compositionDisplayStart() + composition.size();
}

size_t TextInputBox::compositionCursorDisplayPos() const {
  if (composition.empty()) {
    return cursorPos;
  }
  return compositionDisplayStart() +
         utf8CharacterOffsetToByteOffset(composition, compositionCursor);
}

void TextInputBox::refreshDisplay(bool notifyTextChanged) {
  const std::string display = displayedText();
  TextView::setText(display);
  syncClearButton();
  const auto position = composition.empty() ? cursorPos : compositionCursorDisplayPos();
  const int caret = prefixWidth(display, position);
  revealEditingPosition(display, caret);
  updateCompositionGeometry(display);
  const auto origin = resolvedTextRect();
  syncTextInputRect(origin.x + textOffsetX_ + caret, origin.y);
  if (!notifyTextChanged) return;
  EventDispatchLifetime lifetime(*this);
  const auto callbacks = onTextChangedCallbacks;
  for (const auto &callback : callbacks) {
    callback(display);
    if (!lifetime.alive()) return;
  }
}

void TextInputBox::syncClearButton() {
  const bool visible = clearable && !displayedText().empty();
  if (clearButton != nullptr) {
    clearButton->setVisible(visible);
  }

  const int desiredPadding = visible ? 48 : 12;
  if (trailingContentPadding != desiredPadding) {
    trailingContentPadding = desiredPadding;
    View::setPadding(Edge::Right,
                     static_cast<float>(trailingContentPadding));
  }
  syncClearButtonFrame();
}

void TextInputBox::syncClearButtonFrame() {
  if (clearButton == nullptr) {
    return;
  }
  constexpr int kClearButtonWidth = 40;
  clearButton->setSize(kClearButtonWidth, getHeight());
  clearButton->setPositionNoLayout(getX() + getWidth() - kClearButtonWidth,
                                   getY());
}

void TextInputBox::clearFromButton() {
  if (editingText.empty() && composition.empty()) {
    return;
  }
  editingText.clear();
  graphemes.assign(editingText);
  clearComposition();
  platform::clearFocusedComposition();
  cursorPos = 0;
  selectionAnchor = 0;
  isDraggingSelection = false;
  lastRenderedCaretCursor = static_cast<size_t>(-1);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  syncNativeTextEditorText();
#endif
  refreshDisplay(true);
}

void TextInputBox::updateCompositionGeometry(const std::string &display) {
  if (composition.empty()) {
    compositionX = 0;
    compositionY = 0;
    compositionWidth = 0;
    compositionHeight = 0;
    return;
  }

  int compositionEndX = 0;
  int compositionEndY = 0;
  cursorToPos(compositionDisplayStart(), display, compositionX, compositionY);
  cursorToPos(compositionDisplayEnd(), display, compositionEndX,
              compositionEndY);
  compositionWidth = std::max(1, compositionEndX - compositionX);
  const int underlineHeight = 2;
  const int contentHeight =
      std::max(underlineHeight, rect.h > 0 ? rect.h : textLineHeight());
  compositionHeight = contentHeight;
  compositionY =
      resolvedTextRect().y + std::max(0, contentHeight - underlineHeight);
}

void TextInputBox::renderSelection(RenderContext &context,
                                   bgfx::ProgramHandle program) {
  int startX = 0;
  int startY = 0;
  int endX = 0;
  int endY = 0;
  if (!composition.empty()) {
    if (compositionSelectionLength <= 0) {
      return;
    }
    const size_t displayStart = compositionDisplayStart();
    const int selectionStartCharacters = std::max(0, compositionCursor);
    const int selectionEndCharacters =
        selectionStartCharacters + std::max(0, compositionSelectionLength);
    const size_t selectionStartOffset =
        utf8CharacterOffsetToByteOffset(composition, selectionStartCharacters);
    const size_t selectionEndOffset =
        utf8CharacterOffsetToByteOffset(composition, selectionEndCharacters);
    if (selectionStartOffset == selectionEndOffset) {
      return;
    }
    cursorToPos(displayStart + selectionStartOffset, text, startX, startY);
    cursorToPos(displayStart + selectionEndOffset, text, endX, endY);
  } else {
    if (!hasSelection()) {
      return;
    }
    cursorToPos(selectionStart(), editingText, startX, startY);
    cursorToPos(selectionEnd(), editingText, endX, endY);
  }

  const int selectionX = std::min(startX, endX);
  const int selectionWidth = std::max(1, std::abs(endX - startX));
  const int selectionHeight = rect.h > 0 ? rect.h : textLineHeight();
  const SDL_Color selectionColor = {70, 128, 210, 118};
  submitRect(context, program, selectionX, resolvedTextRect().y, selectionWidth,
             selectionHeight, sdlColorToAbgr(selectionColor));
}

SDL_Rect TextInputBox::nativeRectFromUiRect(int x, int y, int width,
                                            int height) const {
  SDL_Rect nativeRect = {x, y, std::max(1, width), std::max(1, height)};

  SDL_Window *window = platform::sdlMain<SDL_GetKeyboardFocus>();
  if (window == nullptr) {
    window = platform::sdlMain<SDL_GetMouseFocus>();
  }

  int logicalW = 0;
  int logicalH = 0;
  if (window != nullptr) {
    platform::windowSize(window, &logicalW, &logicalH);
  }

  if (logicalW > 0 && logicalH > 0 && rendering::window_width > 0 &&
      rendering::window_height > 0) {
    const float scaleX = static_cast<float>(logicalW) /
                         static_cast<float>(rendering::window_width);
    const float scaleY = static_cast<float>(logicalH) /
                         static_cast<float>(rendering::window_height);
    nativeRect.x =
        static_cast<int>(std::lround(static_cast<float>(x) * scaleX));
    nativeRect.y =
        static_cast<int>(std::lround(static_cast<float>(y) * scaleY));
    nativeRect.w =
        std::max(1, static_cast<int>(std::lround(width * scaleX)));
    nativeRect.h =
        std::max(1, static_cast<int>(std::lround(height * scaleY)));
  }

  return nativeRect;
}

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
void TextInputBox::showNativeTextEditor() {
  if (nativeTextEditorVisible) {
    return;
  }
  commitComposition();
  if (!isSelected) {
    onSelected();
  }
  platform::stopFocusedTextInput();
  nativeTextEditorVisible = true;
  isDraggingSelection = false;
  refreshDisplay(false);

  IOSNativeTextEditorConfig config;
  config.text = editingText;
  config.placeholder = editingHint();
  config.selectionStart = selectionStart();
  config.selectionEnd = selectionEnd();
  config.fontSize = std::max(12, fontSize);
  ShowIOSNativeTextEditor(config, this,
                          &TextInputBox::handleNativeTextEditorEvent);
}

bool TextInputBox::syncNativeTextEditorState(
    const IOSNativeTextEditorState &state, bool &selectionChanged) {
  const bool textChanged = editingText != state.text || !composition.empty();
  if (textChanged) {
    editingText = state.text;
    graphemes.assign(editingText);
    clearComposition();
  }

  const size_t newSelectionStart =
      clampUtf8Boundary(editingText, state.selectionStart);
  const size_t newSelectionEnd =
      clampUtf8Boundary(editingText, state.selectionEnd);
  selectionChanged =
      selectionAnchor != newSelectionStart || cursorPos != newSelectionEnd;
  if (selectionChanged) {
    selectionAnchor = newSelectionStart;
    cursorPos = newSelectionEnd;
    lastRenderedCaretCursor = static_cast<size_t>(-1);
    ui::invalidate();
  }

  return textChanged;
}

void TextInputBox::syncNativeTextEditorSelection() {
  SetIOSNativeTextEditorSelection(this, selectionStart(), selectionEnd());
}

void TextInputBox::syncNativeTextEditorText() {
  if (!nativeTextEditorVisible) {
    return;
  }
  SetIOSNativeTextEditorState(
      this, {.text = editingText,
             .selectionStart = selectionStart(),
             .selectionEnd = selectionEnd()});
}

void TextInputBox::handleNativeTextEditorEvent(
    IOSNativeTextEditorEvent event, const IOSNativeTextEditorState &state) {
  if (!isSelected) {
    isSelected = true;
    ui::invalidate();
    registerPointerDownListener();
  }
  bool selectionChanged = false;
  const bool textChanged = syncNativeTextEditorState(state, selectionChanged);

  const bool submitted = event == IOSNativeTextEditorEvent::Submitted;
  const bool closing = submitted || event == IOSNativeTextEditorEvent::Finished;
  nativeTextEditorVisible = !closing;
  EventDispatchLifetime lifetime(*this);
  if (textChanged || selectionChanged) refreshDisplay(textChanged);
  if (lifetime.alive() && closing) finishEditing(submitted);
}

void TextInputBox::handleNativeTextEditorEvent(
    void *context, IOSNativeTextEditorEvent event,
    const IOSNativeTextEditorState &state) {
  if (context == nullptr) {
    return;
  }
  static_cast<TextInputBox *>(context)->handleNativeTextEditorEvent(event,
                                                                    state);
}
#endif

void TextInputBox::onSelected() {
  if (isSelected) return;
  isSelected = true;
  lastRenderedCaretCursor = static_cast<size_t>(-1);
  ui::invalidate();
  registerPointerDownListener();
}

void TextInputBox::onUnselected() {
  if (isSelected) ui::invalidate();
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  if (nativeTextEditorVisible && !finishing_) {
    finishEditing();
    return;
  }
  HideIOSNativeTextEditor(this, false);
#endif
  unregisterPointerDownListener();
  isSelected = false;
  textOffsetX_ = 0;
  isDraggingSelection = false;
  activeTouchId = -1;
  pendingFocusTouchId = -1;
  commitComposition();
  clearSelection();
  TextView::setText(editingText);
}

void TextInputBox::registerPointerDownListener() {
  if (pointerDownListenerId != 0) {
    return;
  }
  pointerDownListenerId = View::addTemporaryEventListener(
      [this](SDL_Event &event) { handlePointerDownOutside(event); });
}

void TextInputBox::unregisterPointerDownListener() {
  View::removeTemporaryEventListener(pointerDownListenerId);
  pointerDownListenerId = 0;
}

void TextInputBox::handlePointerDownOutside(const SDL_Event &event) {
  if (!isSelected) {
    return;
  }

  float uiX = 0.0f;
  float uiY = 0.0f;
  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    if (event.button.button != SDL_BUTTON_LEFT ||
        event.button.which == SDL_TOUCH_MOUSEID) {
      return;
    }
    int x = 0;
    int y = 0;
    const int screenX =
        static_cast<int>(event.button.x * rendering::widthScale);
    const int screenY =
        static_cast<int>(event.button.y * rendering::heightScale);
    rendering::screenToUi(screenX, screenY, x, y);
    uiX = static_cast<float>(x);
    uiY = static_cast<float>(y);
    break;
  }
  case SDL_EVENT_FINGER_DOWN:
    fingerEventToUi(event.tfinger, uiX, uiY);
    break;
  default:
    return;
  }

  if (!isInsideTextInput(*this, uiX, uiY)) {
    finishEditing();
  }
}

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
bool TextInputBox::detachNativeTextEditor(bool &submit) {
  if (nativeTextEditorVisible) {
    nativeTextEditorVisible = false;
    // A button press or a layout reset can arrive after the UIKit mailbox
    // poll. Read the final state before any caller copies or submits it.
    if (auto final = HideIOSNativeTextEditor(this, true)) {
      submit = submit || final->event == IOSNativeTextEditorEvent::Submitted;
      bool selectionChanged = false;
      const bool changed = syncNativeTextEditorState(final->state, selectionChanged);
      EventDispatchLifetime lifetime(*this);
      if (changed || selectionChanged) refreshDisplay(changed);
      return lifetime.alive();
    }
  }
  return true;
}
#endif

void TextInputBox::finishEditing(bool submit) {
  if (!isSelected || finishing_) return;
  finishing_ = true;
  EventDispatchLifetime lifetime(*this);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  if (!detachNativeTextEditor(submit)) return;
#endif
  commitComposition();
  if (submit) {
    const auto text = displayedText();
    const auto callbacks = onSubmitCallbacks;
    for (const auto &callback : callbacks) {
      callback(text);
      if (!lifetime.alive()) return;
    }
  }
  notifyEditingFinished();
  if (!lifetime.alive()) return;
  onUnselected();
  finishing_ = false;
  platform::stopFocusedTextInput();
}

void TextInputBox::notifyEditingFinished() {
  EventDispatchLifetime lifetime(*this);
  const auto callbacks = onEditingFinishedCallbacks;
  for (const auto &callback : callbacks) {
    const auto text = getText();
    callback(text);
    if (!lifetime.alive()) return;
  }
}

size_t
TextInputBox::onTextChanged(std::function<void(const std::string &)> callback) {
  onTextChangedCallbacks.push_back(callback);
  return onTextChangedCallbacks.size() - 1;
}

void TextInputBox::removeOnTextChanged(
    std::function<void(const std::string &)> callback) {
  for (size_t i = 0; i < onTextChangedCallbacks.size(); i++) {
    if (onTextChangedCallbacks[i].target<void(const std::string &)>() ==
        callback.target<void(const std::string &)>()) {
      onTextChangedCallbacks.erase(onTextChangedCallbacks.begin() + i);
    }
  }
}

size_t
TextInputBox::onSubmit(std::function<void(const std::string &)> callback) {
  onSubmitCallbacks.push_back(callback);
  return onSubmitCallbacks.size() - 1;
}

void TextInputBox::removeOnSubmit(
    std::function<void(const std::string &)> callback) {
  for (size_t i = 0; i < onSubmitCallbacks.size(); i++) {
    if (onSubmitCallbacks[i].target<void(const std::string &)>() ==
        callback.target<void(const std::string &)>()) {
      onSubmitCallbacks.erase(onSubmitCallbacks.begin() + i);
    }
  }
}

size_t TextInputBox::onEditingFinished(
    std::function<void(const std::string &)> callback) {
  onEditingFinishedCallbacks.push_back(callback);
  return onEditingFinishedCallbacks.size() - 1;
}

void TextInputBox::removeOnEditingFinished(
    std::function<void(const std::string &)> callback) {
  for (size_t i = 0; i < onEditingFinishedCallbacks.size(); i++) {
    if (onEditingFinishedCallbacks[i].target<void(const std::string &)>() ==
        callback.target<void(const std::string &)>()) {
      onEditingFinishedCallbacks.erase(onEditingFinishedCallbacks.begin() + i);
    }
  }
}
