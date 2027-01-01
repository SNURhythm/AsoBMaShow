#pragma once

#include "View.h"
#include "../i18n/Localization.h"
#include <bgfx/bgfx.h>
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <string>
#include <unordered_map>
#include <vector>

class TextGlyphAtlas;

class TextView : public View {
public:
  enum TextAlign { LEFT, CENTER, RIGHT };
  enum TextVAlign { TOP, MIDDLE, BOTTOM };
  enum class TextOverflow { Visible, Hidden, Marquee };
  enum class FontWeight { Regular, Bold };
  TextView(const std::string &fontPath, int fontSize,
           FontWeight fontWeight = FontWeight::Regular);
  ~TextView() override;

  void setText(const std::string &newText);
  void setLocalizedText(const i18n::Text &newText);
  [[nodiscard]] const std::string &getText() const { return text; }
  void setDeferredTextureMaterialization(bool deferred);
  // Reuse glyph textures for supported single-line ASCII; other text uses the
  // deferred surface renderer. textureHandle() still denotes only that surface.
  void setGlyphAtlasEnabled(bool enabled);
  void setColor(SDL_Color newColor);
  void setThemedColor(ThemeColorProvider provider);
  void setAlign(TextAlign newAlign);
  void setVAlign(TextVAlign newVAlign);
  void setOverflow(TextOverflow newOverflow);
  // Opt in to single-line shrinking before overflow; zero keeps the base size.
  void setMinimumFontSize(int minimumSize);
  void setWrap(bool enabled);
  void onLayout() override;
  void setStrikethrough(bool enabled);
  [[nodiscard]] bool hasStrikethrough() const { return strikethrough_; }
  [[nodiscard]] bgfx::TextureHandle textureHandle() const { return texture; }
  [[nodiscard]] int textureWidth() const { return rect.w; }
  [[nodiscard]] int textureHeight() const { return rect.h; }
  [[nodiscard]] int measureTextWidth(const std::string &utf8);
  [[nodiscard]] const std::string &primaryFontPath() const {
    return primaryFontPath_;
  }
  [[nodiscard]] int pointSize() const noexcept { return fontSize; }
  [[nodiscard]] FontWeight fontWeight() const noexcept {
    return fontWeight_;
  }
  [[nodiscard]] SDL_Color currentColor() const noexcept { return color; }

protected:
  [[nodiscard]] RenderBounds renderingBounds() const override;
  struct FontFace {
    TTF_Font *font = nullptr;
    std::string path;
  };
  struct SelectedFont {
    TTF_Font *font = nullptr;
    bool nativeSystemFont = false;
  };
  struct FontRun {
    SelectedFont source;
    std::string text;
  };

  void renderImpl(RenderContext &context) override;
  void renderTextAtOffset(RenderContext &context, int offsetX);
  void onThemeChanged() override;
  void onLanguageChanged() override;
  [[nodiscard]] SDL_Rect resolvedTextRect() const;
  [[nodiscard]] float marqueeOffset(int viewportWidth);
  [[nodiscard]] int textLineHeight() const;
  [[nodiscard]] int rasterTextLineHeight() const;
  [[nodiscard]] int measureRasterTextWidth(const std::string &utf8,
                                           int *rasterHeight = nullptr,
                                           int *leftPadding = nullptr);
  SelectedFont selectFont(Uint32 codepoint);
  [[nodiscard]] bool hasFontSource(const SelectedFont &source) const;
  [[nodiscard]] bool sameFontSource(const SelectedFont &lhs,
                                    const SelectedFont &rhs) const;
  [[nodiscard]] int measureFontSourceTextWidth(const SelectedFont &source,
                                               const std::string &utf8,
                                               int *rasterHeight = nullptr,
                                               int *ascent = nullptr,
                                               int *offsetX = nullptr,
                                               int *inkWidth = nullptr);
  [[nodiscard]] SDL_Surface *
  renderFontSourceTextSurface(const SelectedFont &source,
                              const std::string &utf8);
  [[nodiscard]] bool primaryFontSupportsText(const std::string &utf8) const;
  [[nodiscard]] bool usesPrimaryFontLayout() const;
  void ensureFontsForText(const std::string &utf8);
  void includeFontMetrics(TTF_Font *loadedFont);
  void includeNativeSystemFontMetrics();
  [[nodiscard]] TTF_Font *loadFallbackFontAt(size_t pathIndex, bool required);
  [[nodiscard]] const std::vector<std::string> &wrappedTextLines(int wrapWidth);
  [[nodiscard]] SDL_Surface *renderFallbackTextSurface(int wrapWidth,
                                                       int &surfaceWidth,
                                                       int &surfaceHeight);
  TextAlign align = TextAlign::LEFT;
  TextVAlign valign = TextVAlign::TOP;
  TextOverflow overflow = TextOverflow::Visible;
  TTF_Font *font = nullptr;
  std::vector<std::string> fallbackFontPaths;
  std::string primaryFontPath_;
  std::vector<FontFace> fontFaces;
  size_t nextFallbackFontPath = 0;
  std::unordered_map<Uint32, SelectedFont> fontSelectionCache;
  int fontSize = 0;
  int minimumFontSize = 0;
  FontWeight fontWeight_ = FontWeight::Regular;
  int fontStyle_ = TTF_STYLE_NORMAL;
  int fontRasterSize = 0;
  int fontLineHeight = 0;
  int fontLineSkip = 0;
  int fontAscent = 0;
  int fontDescent = 0;
  int nativeSystemFontLineHeight = 0;
  int nativeSystemFontAscent = 0;
  int nativeSystemFontDescent = 0;
  bool nativeSystemFontMetricsIncluded = false;
  bool ttfInitialized = false;

  SDL_Color color{};
  ThemeColorProvider themedColorProvider;
  SDL_Rect rect{};
  std::string text;
  bool wrapEnabled = false;
  bool strikethrough_ = false;
  bool deferTextureMaterialization = false;
  int currentWrapWidth = 0;
  bool metricsDirty = true;
  Uint64 marqueeStartedAt = 0;
  bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
  static YGSize measureFunc(YGNodeConstRef node, float width,
                            YGMeasureMode widthMode, float height,
                            YGMeasureMode heightMode);

  bgfx::UniformHandle s_texColor = BGFX_INVALID_HANDLE;
  void invalidateTexture();
  void updateTextMetrics(bool markDirty = true, int requestedWrapWidth = -1);
  void createTexture();

private:
  std::unique_ptr<TextGlyphAtlas> glyphAtlas;
  // One layout for the current text. Raster size and cached glyph selections
  // stay fixed for a view; alignment/color do not change its line breaks.
  std::vector<std::string> cachedWrappedLines;
  int cachedLineWrapWidth = -1;
  i18n::Text localizedText_{""};
  void setResolvedText(const std::string &newText);
  void releaseFontResources();
};
