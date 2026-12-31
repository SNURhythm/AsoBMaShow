#include "LibraryFolderItemView.h"
#include "Button.h"
#include "ClearLampColors.h"
#include "IconText.h"
#include "UiTheme.h"
#include "MainMenuTheme.h"
#include "GoalTargetBubble.h"
#include <algorithm>

namespace {
constexpr int kBottomGap = 6;
constexpr int kDepthIndent = 28;
constexpr int kCardLeftPadding = 8;
constexpr int kLeafCardLeftPadding = 2;
constexpr int kItemGap = 8;
constexpr int kExpandableItemGap = 0;
constexpr int kDisclosureWidth = 14;
constexpr int kLeafDisclosureWidth = 4;
constexpr int kCountWidth = 48;
constexpr int kChevronRightIcon = 0xf0da;
constexpr int kChevronDownIcon = 0xf0d7;
} // namespace

LibraryFolderItemView::LibraryFolderItemView(int x, int y, int width,
                                             int height, bool goalBubbleInOverlay)
    : View(x, y, width, height), goalBubbleInOverlay_(goalBubbleInOverlay) {
  setFlexDirection(FlexDirection::Column);
  setAlignItems(YGAlignStretch);
  setPadding(Edge::Bottom, kBottomGap);

  contentCard = new View();
  contentCard->setFlexDirection(FlexDirection::Row);
  contentCard->setAlignItems(YGAlignCenter);
  contentCard->setHeight(height > kBottomGap ? height - kBottomGap : height);
  contentCard->setFlexShrink(0);
  contentCard->setPadding(Edge::All, 8);
  contentCard->setPadding(Edge::End, 24);
  contentCard->setGap(kItemGap);
  addView(contentCard);

  disclosureView = new TextView(ui_icons::kFontAwesomeSolidPath, 15);
  disclosureView->setWidth(kDisclosureWidth);
  disclosureView->setHeight(26);
  disclosureView->setAlign(TextView::CENTER);
  disclosureView->setVAlign(TextView::MIDDLE);
  disclosureView->setOverflow(TextView::TextOverflow::Hidden);
  disclosureView->setFlexShrink(0);
  contentCard->addView(disclosureView);

  clearLamp = new View();
  clearLamp->setWidth(5)->setHeight(26)->setFlexShrink(0);
  clearLamp->setCornerRadius(3.0f);
  contentCard->addView(clearLamp);

  labelView = new TextView(main_menu_theme::font, 24);
  labelView->setVAlign(TextView::MIDDLE);
  labelView->setOverflow(TextView::TextOverflow::Marquee);
  labelView->setFlex(1);
  labelView->setFlexShrink(1);
  labelView->setMinWidth(0);
  contentCard->addView(labelView);
  groupLabelView = new TextView(main_menu_theme::font, 24, TextView::FontWeight::Bold);
  groupLabelView->setVAlign(TextView::MIDDLE);
  groupLabelView->setOverflow(TextView::TextOverflow::Hidden);
  groupLabelView->setFlex(1)->setMinWidth(0);
  contentCard->addView(groupLabelView);
  sectionLabelView = new TextView(main_menu_theme::font, 18);
  sectionLabelView->setVAlign(TextView::MIDDLE);
  sectionLabelView->setFlex(1)->setMinWidth(0);
  sectionLabelView->setThemedColor(main_menu_theme::muted);
  contentCard->addView(sectionLabelView);
  sectionRule = new View();
  sectionRule->setPositionType(YGPositionTypeAbsolute)->setPosition(Edge::Top, 0);
  sectionRule->setPosition(Edge::Left, 8)->setPosition(Edge::Right, 24)->setHeight(1);
  sectionRule->setThemedBackgroundColor(main_menu_theme::rule);
  contentCard->addView(sectionRule);

  countView = new TextView(main_menu_theme::font, 20);
  countView->setAlign(TextView::RIGHT);
  countView->setVAlign(TextView::MIDDLE);
  countView->setOverflow(TextView::TextOverflow::Hidden);
  countView->setWidth(kCountWidth);
  contentCard->addView(countView);
  goalButton=new Button();
  goalButton->setWidth(36)->setHeight(36)->setFlexShrink(0)->setCornerRadius(10);
  goalButton->setName("folderGoalButton");
  auto *goalContent = new View();
  goalContent->setAlignItems(YGAlignCenter)->setJustifyContent(YGJustifyCenter);
  goalIconView = new TextView(ui_icons::kFontAwesomeSolidPath, 17);
  goalIconView->setName("folderGoalFlag");
  goalOutlineView = new TextView("assets/fonts/fa-regular-400.ttf", 17);
  goalOutlineView->setName("folderGoalOutline");
  for (auto *flag : {goalIconView, goalOutlineView}) {
    flag->setText(ui_icons::textForCodepoint(0xf024));
    flag->setAlign(TextView::CENTER);
    flag->setVAlign(TextView::MIDDLE);
    flag->setWidth(24)->setHeight(24);
    goalContent->addView(flag);
  }
  goalButton->setContentView(goalContent);
  goalBubble = new GoalTargetBubble();
  if (!goalBubbleInOverlay_) addView(goalBubble);
  refreshGoalButton();
  contentCard->addView(goalButton); setGoalAction({});

  // The open folder keeps its fill while the keyboard explores other rows.
  focusOutline_ = new View();
  focusOutline_->setPositionType(YGPositionTypeAbsolute);
  for (auto edge : {Edge::Left, Edge::Top, Edge::Right, Edge::Bottom})
    focusOutline_->setPosition(edge, 0);
  focusOutline_->setBorderWidth(3);
  focusOutline_->setVisible(false);
  contentCard->addView(focusOutline_);
}

void LibraryFolderItemView::setItem(const std::string &label, int depth,
                                    int count, bool selected, int clearRank,
                                    bool clearMarkFolder, bool expandable,
                                    bool expanded, uint32_t icon, bool section) {
  sectionHeader = section;
  rootItem = depth == 0 && !section;
  itemDepth = depth;
  itemClearRank = clearRank;
  itemClearMarkFolder = clearMarkFolder;
  const bool leaf = !expandable;
  contentCard->setMargin(Edge::Left, 0);
  contentCard->setPadding(Edge::Left, std::max(0, itemDepth) * kDepthIndent + kCardLeftPadding);
  contentCard->setGap(icon ? 14 : 8);
  disclosureView->setWidth(section ? 0 : icon ? 28 : expandable ? kDisclosureWidth : kLeafDisclosureWidth);
  disclosureView->setText(icon ? ui_icons::textForCodepoint(icon) :
      expandable ? ui_icons::textForCodepoint(expanded ? kChevronDownIcon : kChevronRightIcon) : "");
  labelView->setVisible(!rootItem && !section);
  labelView->setDisplay(rootItem || section ? YGDisplayNone : YGDisplayFlex);
  sectionLabelView->setVisible(section);
  sectionLabelView->setDisplay(section ? YGDisplayFlex : YGDisplayNone);
  groupLabelView->setVisible(rootItem);
  groupLabelView->setDisplay(rootItem ? YGDisplayFlex : YGDisplayNone);
  sectionRule->setVisible(section);
  clearLamp->setVisible(hasClearLampColor(clearRank));
  clearLamp->setDisplay(hasClearLampColor(clearRank) ? YGDisplayFlex : YGDisplayNone);
  auto *activeLabel = section ? sectionLabelView : rootItem ? groupLabelView : labelView;
  activeLabel->setDeferredTextureMaterialization(true);
  activeLabel->setText(label);
  const bool showCount = count >= 0;
  countView->setWidth(showCount ? kCountWidth : 0);
  countView->setText(showCount ? std::to_string(count) : "");
  if (hasClearLampColor(clearRank)) {
    auto glow = clearLampColorForRank(clearRank);
    auto core = glow;
    core.r = static_cast<uint8_t>((3 * core.r + 255) / 4);
    core.g = static_cast<uint8_t>((3 * core.g + 255) / 4);
    core.b = static_cast<uint8_t>((3 * core.b + 255) / 4);
    core.a = 255;
    clearLamp->setBackgroundColor(core);
    if (clearRank == kClearTypeHardClearRank) glow = Color(140, 185, 255, 255);
    glow.a = 160;
    clearLamp->setShadow(glow, 0, 0, 10);
  } else {
    clearLamp->clearBackgroundColor();
    clearLamp->clearShadow();
  }
  if (selected && !section) {
    onSelected();
  } else {
    onUnselected();
  }
  activeLabel->setDeferredTextureMaterialization(false);
}

void LibraryFolderItemView::onSelected() {
  if (sectionHeader) return;
  selected = true;
  focusOutline_->setThemedBorderColor(main_menu_theme::onAction);
  refreshGoalButton();
  groupLabelView->setOverflow(TextView::TextOverflow::Marquee);
  contentCard->setThemedBackgroundColor(main_menu_theme::action);
  contentCard->setCornerRadius(0);
  contentCard->setBorderWidth(0);
  disclosureView->setThemedColor(main_menu_theme::onAction);
  (rootItem ? groupLabelView : labelView)->setThemedColor(main_menu_theme::onAction);
  countView->setThemedColor(main_menu_theme::onAction);
}

void LibraryFolderItemView::onUnselected() {
  selected = false;
  focusOutline_->setThemedBorderColor(main_menu_theme::accent);
  refreshGoalButton();
  groupLabelView->setOverflow(TextView::TextOverflow::Hidden);
  contentCard->clearBackgroundColor();
  contentCard->setCornerRadius(0);
  contentCard->setBorderWidth(0);
  disclosureView->setThemedColor(main_menu_theme::muted);
  if (!sectionHeader) {
    (rootItem ? groupLabelView : labelView)->setThemedColor(main_menu_theme::ink);
  }
  countView->setThemedColor(main_menu_theme::muted);
}

void LibraryFolderItemView::setGoalAction(std::function<void()> action) {
  goalButton->setVisible(bool(action));
  goalButton->setDisplay(action ? YGDisplayFlex : YGDisplayNone);
  goalButton->setOnClickListener(std::move(action));
  refreshGoalButton();
}

void LibraryFolderItemView::setGoalState(bool present, bool achieved) {
  goalPresent = present;
  goalAchieved = present && achieved;
  refreshGoalButton();
}

void LibraryFolderItemView::refreshGoalButton() {
  goalBubble->showFor(selected && goalPresent && !goalAchieved && goalButton->getVisible());
  goalButton->setSelected(goalPresent);
  goalButton->propagateThemeChange();
  goalIconView->setVisible(goalPresent);
  goalIconView->setDisplay(goalPresent ? YGDisplayFlex : YGDisplayNone);
  goalOutlineView->setVisible(!goalPresent);
  goalOutlineView->setDisplay(goalPresent ? YGDisplayNone : YGDisplayFlex);
  goalOutlineView->setThemedColor(selected ? main_menu_theme::onSelected : main_menu_theme::secondary);
  goalIconView->setThemedColor(goalPresent
      ? (goalAchieved ? app_theme::lime : (selected ? main_menu_theme::selectedAccent : main_menu_theme::accent))
      : (selected ? main_menu_theme::selectedSecondary : main_menu_theme::muted));
}

LibraryFolderItemView::~LibraryFolderItemView() {
  if (goalBubbleInOverlay_) delete goalBubble;
}

void LibraryFolderItemView::setGoalTarget(int lampRank, const std::string &lamp, const std::string &score, const std::string &coverage) {
  goalBubble->setTarget(lampRank, lamp, score, coverage);
  refreshGoalButton();
}

void LibraryFolderItemView::renderGoalBubble(RenderContext &context) {
  if (!goalBubbleInOverlay_ || !selected || !getVisible()) return;
  goalBubble->placeFor(*goalButton, *this, rendering::window_width, rendering::window_height, true);
  goalBubble->applyYogaLayout();
  goalBubble->render(context);
}

void LibraryFolderItemView::onLayout() {
  View::onLayout();
  if (goalBubble) goalBubble->placeFor(*goalButton, *this, rendering::window_width, rendering::window_height, goalBubbleInOverlay_);
}

void LibraryFolderItemView::onMove(int, int) {
  if (goalBubble) goalBubble->placeFor(*goalButton, *this, rendering::window_width, rendering::window_height, goalBubbleInOverlay_);
}

void LibraryFolderItemView::onThemeChanged() {
  View::onThemeChanged();
  if (goalBubbleInOverlay_ && goalBubble) goalBubble->propagateThemeChange();
}
