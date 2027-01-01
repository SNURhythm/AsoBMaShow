# Application localization

The built-in interface supports English, Korean, Japanese, Simplified Chinese,
and Traditional Chinese. On a new
installation the app uses the first supported language in SDL's device language
preferences, falling back to English. Settings → General → Language provides a
dropdown with System language, English, 한국어, 日本語, 简体中文, and 繁體中文.
Changes apply immediately, including when returning to an already open screen.

Language is saved in `application-ui-state.json`, independently of player
profiles. Existing files without a language preference keep the System default.
Unknown language values fall back to System without discarding toolbar state.

Use stable semantic IDs for application-owned labels and messages, for example
`i18n::tr("settings.audio.test_sound.label")`. `src/i18n/Messages.inc` contains
entries sorted by ID. Each entry contains a key followed by English, Korean,
Japanese, Simplified Chinese, and Traditional Chinese, in that order.

```cpp
{"settings.audio.test_sound.label", "Test Sound", "소리 테스트", "テスト音を再生", "测试声音", "測試聲音"},
```

The sorter keeps all five translations together, even across line breaks. It
checks both the staged and working copies before writing either. A missing
column fails both sorting and compilation. Names follow
the owning screen or component, control or state, and purpose. For example,
`settings.language.change_notice` is separate from the language control label.
Do not use sentence text, hashes, random values, or numbered placeholders as IDs.
Keep IDs unchanged when editing English copy or moving implementation code.

Enable the tracked pre-commit hook once per checkout with
`git config core.hooksPath .githooks` (requires Python 3). When
`src/i18n/Messages.inc` is staged, the hook sorts entries by ID in both the index
and the working copy. Unstaged translation edits remain unstaged. Commits that
do not stage the catalog leave it untouched. To sort the working copy manually,
run `python3 scripts/sort_translation_keys.py`.

Give independent controls separate contextual IDs even when their English text
matches: `settings.audio.apply.label` and `settings.display.apply.label` can be
translated independently. A control may reuse its ID when refreshing its text.
All five languages share the same ID. At runtime, an empty translation falls
back to English. The catalog tests require nonempty text in all five columns
before a translation can ship. Unknown
IDs remain visibly unchanged so mistakes can be diagnosed, and catalog tests
reject missing IDs.
Do not pass chart metadata, file paths, profile/playlist names, typed text,
serialized values, or third-party skin text through translation lookup.

Retained UI labels use `TextView::setLocalizedText(i18n::message("settings.audio.test_sound.label"))`.
The descriptor owns its ID and named arguments, so language changes can refresh
text in place without replacing views. Use nested `i18n::message` arguments for
translated values and raw strings for user content. Ordinary `setText` clears
any existing binding. Dropdown and context-menu labels also accept descriptors.
Scene language hooks refresh dynamic presentation while preserving input drafts,
selection, scroll, playback, and ongoing work.

For one-time sentences containing values, use `i18n::format` with an ID and named values:
`i18n::format("settings.display.preview.countdown.other", {{"seconds", "3"}})`.
The catalog value is `Reverting in {seconds} seconds`. Translate the entire sentence so that
word order can change. Replacement values are inserted verbatim, even when they
contain braces. Keep BMS standard grade, gauge, and judgement abbreviations when
players use them as technical terms.

All five languages use the full static Noto Sans CJK JP Regular and
Bold faces. Each weight covers the complete CJK repertoire in one file; `JP`
selects Japanese default forms for shared Han characters, not a Japanese-only
character subset. Separate JP/KR fallback assets are no longer required.
See [UI font sources and coverage](../ui-fonts.md) for provenance, licensing,
compatibility mappings, and regeneration instructions. Android and iOS package
the same files through the existing assets directory.

Validation includes locale negotiation, preference persistence and migration,
English fallback, lookup in all five languages, named substitution, catalog
consistency, and font coverage. Device-native system UI follows the operating
system language; third-party skins retain their own authored text.
