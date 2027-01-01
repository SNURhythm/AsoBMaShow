#pragma once

#include "../view/BlockingOverlayView.h"

#include <array>
#include <functional>
#include <string>
#include <vector>

class Button;
class TextView;

enum class NewcomerTutorialStep { Language, Folder, Tables, Download, PlayOptions };

struct NewcomerTutorialOptions {
  bool importChoices = false;
  bool showTables = true;
  std::string languagePreference = "system";
};

struct NewcomerTutorialCallbacks {
  std::function<bool(const std::string &)> saveLanguage;
  std::function<bool()> complete;
  std::function<View *(NewcomerTutorialStep)> target;
  std::function<void(NewcomerTutorialStep)> stepChanged;
};

// Owned by the scene's view tree. The spotlight blocks interactions with the
// highlighted controls: this tour explains actions without performing them.
class NewcomerTutorialView final : public BlockingOverlayView {
public:
  explicit NewcomerTutorialView(NewcomerTutorialCallbacks callbacks,
                                NewcomerTutorialOptions options = {});
  NewcomerTutorialStep step() const { return steps_[index_]; }
  void chooseLanguage(const std::string &language);
  void advance();
  void back();
  void skip();
  void updateLayout(int width, int height);

private:
  bool handleEventsImpl(SDL_Event &event) override;
  void onLanguageChanged() override;
  void refresh();
  void changeStep(std::size_t index);
  bool saveLanguage();
  void finish();

  NewcomerTutorialCallbacks callbacks_;
  std::vector<NewcomerTutorialStep> steps_{NewcomerTutorialStep::Language,
                                          NewcomerTutorialStep::Folder};
  std::size_t index_ = 0;
  std::string savedLanguage_;
  std::string requestedLanguage_;
  bool languageSaved_ = false;
  bool importChoices_ = false;
  bool saveFailed_ = false;
  std::array<View *, 4> scrims_{};
  View *highlight_ = nullptr;
  View *panel_ = nullptr;
  View *languages_ = nullptr;
  struct LanguageChoice {
    Button *button;
    TextView *caption;
    View *check;
  };
  std::array<LanguageChoice, 5> languageButtons_{};
  TextView *progress_ = nullptr;
  TextView *title_ = nullptr;
  TextView *body_ = nullptr;
  TextView *status_ = nullptr;
  TextView *nextText_ = nullptr;
  Button *back_ = nullptr;
};
