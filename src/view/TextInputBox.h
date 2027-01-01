#pragma once

#include "../targets.h"
#include "../text/GraphemeBoundaries.h"
#include "View.h"
#include "TextView.h"
#include <bgfx/bgfx.h>
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <string>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class Button;

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
#include "../iOSNatives.hpp"
#endif

class TextInputBox : public TextView {
public:
  TextInputBox(const std::string &fontPath, int fontSize);
  ~TextInputBox() override;
  static void releaseCachedCursors();

  struct EditingDraft {
    std::string text;
    size_t cursor = 0;
    size_t anchor = 0;
  };
  [[nodiscard]] EditingDraft editingDraft() const;
  [[nodiscard]] std::optional<EditingDraft> takeDraftForRebuild();
  void restoreEditingDraft(const EditingDraft &draft);
  void setEditingHint(const i18n::Text &hint);
  [[nodiscard]] std::string editingHint() const { return editingHint_.resolve(); }
  void setEditingText(const std::string &newText);
  void beginEditing();
  void endEditing();

  void onSelected() override;
  void onUnselected() override;
  void onMove(int newX, int newY) override;
  void onResize(int newWidth, int newHeight) override;
  void propagateThemeChange() override;

  void setClearable(bool clearable);
  [[nodiscard]] bool isClearButtonVisible() const noexcept;

  size_t onTextChanged(std::function<void(const std::string &)> callback);
  void removeOnTextChanged(std::function<void(const std::string &)> callback);
  size_t onSubmit(std::function<void(const std::string &)> callback);
  void removeOnSubmit(std::function<void(const std::string &)> callback);
  size_t onEditingFinished(std::function<void(const std::string &)> callback);
  void removeOnEditingFinished(
      std::function<void(const std::string &)> callback);

  [[nodiscard]] std::string getText() const;

  [[nodiscard]] inline bool getSelected() const { return isSelected; }
  [[nodiscard]] bool hasComposition() const override { return !composition.empty(); }
  [[nodiscard]] bool isEditingText() const override { return isSelected; }
  [[nodiscard]] bool isFocusable() const override { return true; }
  bool navigate(NavigationAction action, int) override;

private:
  bool handleEventsImpl(SDL_Event &event) override;
  void onPointerEventConsumed(const SDL_Event &event) override;
  void onPointerInputCancelled() override;
  void renderImpl(RenderContext &context) override;
  void onLanguageChanged() override;
  void syncEditingHint();
  i18n::Text editingHint_;
  std::string editingText;
  asobmashow::text::GraphemeBoundaries graphemes;
  std::string composition;
  int compositionCursor = 0;
  int compositionSelectionLength = 0;
  int compositionX = 0;
  int compositionY = 0;
  int compositionWidth = 0;
  int compositionHeight = 0;
  bool isSelected = false;
  bool finishing_ = false;
  bool isDraggingSelection = false;
  SDL_FingerID activeTouchId = -1;
  SDL_FingerID pendingFocusTouchId = -1;
  float pendingFocusUiX = 0.0f;
  float pendingFocusUiY = 0.0f;
  bool nativeTextEditorVisible = false;
  std::unique_ptr<Button> clearButton;
  bool clearable = false;
  int trailingContentPadding = 12;
  int textOffsetX_ = 0;
  uint64_t pointerDownListenerId = 0;
  size_t selectionAnchor = 0;
  size_t lastRenderedCaretCursor = static_cast<size_t>(-1);
  Uint64 lastBlink = 0;
  SDL_Rect viewRect;
  size_t cursorPos = 0;
  std::vector<std::function<void(const std::string &)>> onTextChangedCallbacks;
  std::vector<std::function<void(const std::string &)>> onSubmitCallbacks;
  std::vector<std::function<void(const std::string &)>>
      onEditingFinishedCallbacks;

  [[nodiscard]] int prefixWidth(const std::string &display, size_t offset);
  void revealEditingPosition(const std::string &display, int caret);
  // convert cursor position to x, y position
  void cursorToPos(size_t cursorPos, const std::string &text, int &x, int &y);

  // convert x, y position to cursor position
  size_t posToCursor(int x, int y);

  bool hasSelection() const;
  size_t selectionStart() const;
  size_t selectionEnd() const;
  void clearSelection();
  void setCursor(size_t newCursorPos, bool extendSelection);
  bool deleteSelection();
  bool insertTextAtCursor(const std::string &insertedText);
  void clearComposition();
  bool commitComposition();
  void selectAll();
  bool copySelectionToClipboard() const;
  bool pasteClipboardAtCursor();
  std::string displayedText() const;
  size_t compositionDisplayStart() const;
  size_t compositionDisplayEnd() const;
  size_t compositionCursorDisplayPos() const;
  void refreshDisplay(bool notifyTextChanged);
  void updateCompositionGeometry(const std::string &display);
  void renderSelection(RenderContext &context, bgfx::ProgramHandle program);
  SDL_Rect nativeRectFromUiRect(int x, int y, int width, int height) const;
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  void showNativeTextEditor();
  bool detachNativeTextEditor(bool &submit);
  bool syncNativeTextEditorState(const IOSNativeTextEditorState &state,
                                 bool &selectionChanged);
  void syncNativeTextEditorSelection();
  void syncNativeTextEditorText();
  void handleNativeTextEditorEvent(IOSNativeTextEditorEvent event,
                                   const IOSNativeTextEditorState &state);
  static void handleNativeTextEditorEvent(void *context,
                                          IOSNativeTextEditorEvent event,
                                          const IOSNativeTextEditorState &state);
#endif
  void registerPointerDownListener();
  void unregisterPointerDownListener();
  void handlePointerDownOutside(const SDL_Event &event);
  void finishEditing(bool submit = false);
  void notifyEditingFinished();
  void syncTextInputRect(int cursorX, int cursorY);
  void syncClearButton();
  void syncClearButtonFrame();
  void clearFromButton();
};
