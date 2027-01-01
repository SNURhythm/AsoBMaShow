#include "GameplaySkinDocumentLoader.h"

#include "GameplaySkinBuiltinCatalog.h"
#include "JsonGameplaySkinDecoder.h"
#include "Lr2GameplaySkinDecoder.h"
#include "Lr2SkinCsvParser.h"
#include "Lr2SkinHeaderDecoder.h"
#include "Lr2SkinPath.h"
#include "LuaSkinRuntime.h"
#include "LuaSkinTableDecoder.h"
#include "MusicSelectSkinModelResolver.h"
#include "SkinFileChoice.h"
#include "SkinModelValidator.h"
#include "../GameplaySkinTraits.h"
#include "../SkinTargetTraits.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace skin {
namespace {

struct DecodedGameplaySkinDocument {
  std::optional<BeatorajaSkinHeader> header;
  std::optional<BeatorajaSkinConfiguration> configuration;
  std::optional<EntryProfileSettings> reconciledSettings;
  std::optional<BeatorajaSkinModel> model;
  std::unique_ptr<LuaSkinRuntime> runtime;
  bool cancelled = false;
  bool fatal = false;
  std::vector<SkinDiagnostic> diagnostics;
};

SkinDiagnostic documentDiagnostic(std::string code, std::string message,
                                  std::string virtualPath = {}) {
  return {.code = std::move(code),
          .message = std::move(message),
          .virtualPath = std::move(virtualPath),
          .severity = DiagnosticSeverity::Error};
}

void appendMoved(std::vector<SkinDiagnostic> &destination,
                 std::vector<SkinDiagnostic> &source) {
  destination.insert(destination.end(),
                     std::make_move_iterator(source.begin()),
                     std::make_move_iterator(source.end()));
}

void appendFailure(std::vector<SkinDiagnostic> &diagnostics,
                   std::optional<SkinDiagnostic> failure,
                   std::string_view fallbackCode,
                   std::string_view fallbackMessage,
                   std::string_view virtualPath = {}) {
  if (failure) {
    diagnostics.push_back(std::move(*failure));
  } else {
    diagnostics.push_back(documentDiagnostic(
        std::string(fallbackCode), std::string(fallbackMessage),
        std::string(virtualPath)));
  }
}

void appendFileFailure(std::vector<SkinDiagnostic> &diagnostics,
                       const std::optional<SkinFileFailure> &failure,
                       std::string code, std::string message,
                       const SkinEntryId &entry) {
  diagnostics.push_back(documentDiagnostic(
      std::move(code), failure ? failure->message : std::move(message),
      failure ? failure->virtualPath : entry.packageRelativePath));
}

bool hasErrors(std::span<const SkinDiagnostic> diagnostics) {
  return std::ranges::any_of(diagnostics, [](const SkinDiagnostic &diagnostic) {
    return diagnostic.severity == DiagnosticSeverity::Error;
  });
}

bool cancellationRequested(const GameplaySkinDocumentRequest &request,
                           DecodedGameplaySkinDocument &result) {
  if (!request.stop.stop_requested()) {
    return false;
  }
  result.cancelled = true;
  return true;
}

bool requestMatchesEntry(const GameplaySkinDocumentRequest &request,
                         DecodedGameplaySkinDocument &result) {
  const auto classified =
      gameplaySkinSourceFormatForPath(request.entry.packageRelativePath);
  if (!classified || *classified != request.sourceFormat ||
      request.documentFileSystem.entry() != request.entry) {
    result.diagnostics.push_back(documentDiagnostic(
        "skin.document.source_mismatch",
        "Gameplay skin source classification does not match its retained "
        "entry filesystem.",
        request.entry.packageRelativePath));
    return false;
  }
  return true;
}

std::uint64_t documentByteLimit(const GameplaySkinDocumentRequest &request,
                                std::size_t standard) {
  return request.safetyPolicy.documentByteLimit(
      static_cast<std::uint64_t>(standard));
}

DecodedGameplaySkinDocument decodeLua(GameplaySkinDocumentRequest &request,
                                      bool configured) {
  DecodedGameplaySkinDocument result;
  if (!request.luaFileSystem ||
      request.luaFileSystem->entry() != request.entry) {
    result.diagnostics.push_back(documentDiagnostic(
        "skin_lua_filesystem_create_failed",
        "Lua gameplay document requires its exact retained entry filesystem.",
        request.entry.packageRelativePath));
    return result;
  }
  auto runtime = LuaSkinRuntime::create(
      {.purpose = request.luaPurpose,
       .fileSystem = std::move(request.luaFileSystem),
       .safetyPolicy = request.safetyPolicy,
       .httpTransport = std::move(request.luaHttpTransport),
       .audioBackend = std::move(request.luaAudioBackend),
       .stop = request.stop,
       .externalActionsEnabled = configured && request.externalActionsEnabled,
       .openBrowser = std::move(request.openBrowser)});
  if (!runtime.runtime) {
    appendFailure(result.diagnostics, std::move(runtime.failure),
                  "skin_lua_runtime_create_failed",
                  "Lua gameplay document runtime could not be created",
                  request.entry.packageRelativePath);
    return result;
  }

  LuaSkinTableDecoder decoder(request.safetyPolicy);
  auto headerValue = configured && request.loadHeaderLua
                         ? request.loadHeaderLua(*runtime.runtime)
                         : runtime.runtime->loadHeader();
  if (!headerValue.value) {
    appendFailure(result.diagnostics, std::move(headerValue.failure),
                  "skin_lua_header_load_failed",
                  "Lua skin header could not be loaded",
                  request.entry.packageRelativePath);
    return result;
  }
  auto decodedHeader = decoder.decodeHeader(*headerValue.value);
  appendMoved(result.diagnostics, decodedHeader.diagnostics);
  headerValue.value.reset();
  if (!decodedHeader.header || hasErrors(result.diagnostics) ||
      cancellationRequested(request, result)) {
    return result;
  }
  result.header = std::move(decodedHeader.header);

  auto reconciliation = reconcileSkinConfiguration(
      *result.header, request.desiredSettings, request.documentFileSystem,
      request.pinnedRuntimeSelection);
  appendMoved(result.diagnostics, reconciliation.diagnostics);
  if (!reconciliation.configuration || hasErrors(result.diagnostics) ||
      cancellationRequested(request, result)) {
    return result;
  }
  result.configuration = std::move(reconciliation.configuration);
  result.reconciledSettings = std::move(reconciliation.reconciledSettings);
  const std::string reconciledDigest =
      skinConfigurationDigest(*result.reconciledSettings);
  if (result.configuration->lowercaseSha256.empty() ||
      result.configuration->lowercaseSha256 != reconciledDigest) {
    result.configuration.reset();
    result.reconciledSettings.reset();
    result.diagnostics.push_back(documentDiagnostic(
        "skin.document.configuration_digest_invalid",
        "Reconciled gameplay skin configuration has an inconsistent digest.",
        request.entry.packageRelativePath));
    return result;
  }
  if (!request.expectedConfigurationDigest.empty() &&
      result.configuration->lowercaseSha256 !=
          request.expectedConfigurationDigest) {
    result.diagnostics.push_back(documentDiagnostic(
        "skin.session.configuration_digest_mismatch",
        "Fresh gameplay skin configuration does not match the validated "
        "activation digest.",
        request.entry.packageRelativePath));
    return result;
  }
  if (!configured) {
    return result;
  }
  if (!request.loadConfiguredLua) {
    result.diagnostics.push_back(documentDiagnostic(
        "skin_lua_initial_state_missing",
        "Lua gameplay document requires an initialized frame authority.",
        request.entry.packageRelativePath));
    return result;
  }

  BeatorajaSkinModelDecodeResult decodedModel;
  const LuaConfiguredGameplayDocumentContinuation loadAndDecode = [&] {
    auto value = runtime.runtime->loadConfigured(*result.configuration);
    if (value.value && !hasErrors(result.diagnostics) &&
        !cancellationRequested(request, result)) {
      decodedModel =
          result.header->type == 5
              ? decoder.decodeMusicSelect(
                    *value.value,
                    {.runtime = *runtime.runtime,
                     .builtins = gameplaySkinBuiltinCatalog(),
                     .safetyPolicy = request.safetyPolicy})
              : decoder.decodeGameplay(
                    *value.value,
                    {.runtime = *runtime.runtime,
                     .builtins = gameplaySkinBuiltinCatalog(),
                     .safetyPolicy = request.safetyPolicy});
      appendMoved(result.diagnostics, decodedModel.diagnostics);
    }
    return value;
  };
  auto configuredValue = request.loadConfiguredLua(
      *runtime.runtime, *result.configuration, result.diagnostics, loadAndDecode);
  if (!configuredValue.value) {
    appendFailure(result.diagnostics, std::move(configuredValue.failure),
                  "skin_lua_configured_load_failed",
                  "Lua gameplay skin configured phase could not be loaded",
                  request.entry.packageRelativePath);
    return result;
  }
  if (hasErrors(result.diagnostics) ||
      cancellationRequested(request, result)) {
    return result;
  }
  configuredValue.value.reset();
  if (!decodedModel.model || hasErrors(result.diagnostics) ||
      cancellationRequested(request, result)) {
    return result;
  }
  if (result.header->type == 5) {
    auto resolved = MusicSelectSkinModelResolver{}.resolve(*decodedModel.model);
    if (resolved.songList) {
      for (auto &object : decodedModel.model->objects) {
        if (std::holds_alternative<SkinSongListObject>(object.payload)) {
          object.payload = *resolved.songList;
        }
      }
    }
  }
  result.model = std::move(decodedModel.model);
  result.runtime = std::move(runtime.runtime);
  return result;
}

DecodedGameplaySkinDocument decodeJson(GameplaySkinDocumentRequest &request,
                                       bool configured) {
  DecodedGameplaySkinDocument result;
  const auto bytes = request.documentFileSystem.readEntry(documentByteLimit(
      request, JsonGameplaySkinDecoderPolicy::maxDocumentBytes));
  if (bytes.failure) {
    appendFileFailure(result.diagnostics, bytes.failure,
                      "skin_json_read_failed",
                      "JSON gameplay document could not be read",
                      request.entry);
    return result;
  }
  if (cancellationRequested(request, result)) {
    return result;
  }
  JsonGameplaySkinDecoder decoder;
  auto decoded = decoder.decode(bytes.bytes, request.entry,
                                request.desiredSettings,
                                gameplaySkinBuiltinCatalog(),
                                request.safetyPolicy, request.stop, {}, {},
                                request.pinnedRuntimeSelection);
  if (decoded.header && decoded.configuration && decoded.reconciledSettings &&
      !decoded.header->files.empty() && !decoded.cancelled) {
    BeatorajaSkinHeader fileHeader;
    fileHeader.files = decoded.header->files;
    auto files = reconcileSkinConfiguration(
        fileHeader, &*decoded.reconciledSettings, request.documentFileSystem,
        request.pinnedRuntimeSelection);
    appendMoved(result.diagnostics, files.diagnostics);
    if (!files.configuration) {
      result.fatal = true;
      return result;
    }
    // Only execution and the chooser need resolved filenames. The raw JSON
    // file values remain the source of the persisted configuration digest.
    for (auto &file : files.configuration->orderedFiles) {
      if (const auto index = skinFileChoiceIndex(file.choices, file.selectedValue)) {
        file.selectedValue = file.choices[*index];
      }
    }
    decoded.configuration->orderedFiles = std::move(files.configuration->orderedFiles);
  }
  if (configured && decoded.requiresLua && decoded.model &&
      decoded.configuration && decoded.reconciledSettings &&
      !decoded.cancelled && !hasErrors(decoded.diagnostics)) {
    const auto &digest = decoded.configuration->lowercaseSha256;
    if (digest.empty() ||
        digest != skinConfigurationDigest(*decoded.reconciledSettings) ||
        (!request.expectedConfigurationDigest.empty() &&
         digest != request.expectedConfigurationDigest)) {
      result.diagnostics.push_back(documentDiagnostic(
          "skin.session.configuration_digest_mismatch",
          "JSON property configuration does not match the validated identity.",
          request.entry.packageRelativePath));
      return result;
    }
    if (!request.luaFileSystem ||
        request.luaFileSystem->entry() != request.entry ||
        !request.loadConfiguredLua) {
      result.diagnostics.push_back(documentDiagnostic(
          "skin_lua_initial_state_missing",
          "Scripted JSON requires its retained filesystem and initial frame.",
          request.entry.packageRelativePath));
      return result;
    }
    auto created = LuaSkinRuntime::create(
        {.purpose = request.luaPurpose,
         .fileSystem = std::move(request.luaFileSystem),
         .safetyPolicy = request.safetyPolicy,
         .httpTransport = std::move(request.luaHttpTransport),
         .audioBackend = std::move(request.luaAudioBackend),
         .stop = request.stop,
         .externalActionsEnabled = request.externalActionsEnabled,
         .openBrowser = std::move(request.openBrowser)});
    if (!created.runtime) {
      appendFailure(result.diagnostics, std::move(created.failure),
                    "skin_lua_runtime_create_failed",
                    "JSON property runtime could not be created",
                    request.entry.packageRelativePath);
      return result;
    }
    JsonGameplaySkinDecodeResult scripted;
    const auto selected = runtimeSkinConfigurationSelection(*decoded.configuration);
    const LuaConfiguredGameplayDocumentContinuation loadAndDecode = [&] {
      auto value = created.runtime->loadConfiguredProperties(*decoded.configuration);
      if (value.value && !cancellationRequested(request, result)) {
        scripted = decoder.decode(
            bytes.bytes, request.entry, &*decoded.reconciledSettings,
            gameplaySkinBuiltinCatalog(), request.safetyPolicy, request.stop, {},
            [&](std::string_view script, SkinBindingKind kind) {
              const auto scriptKind =
                  kind == SkinBindingKind::TimerProperty
                      ? LuaCallbackScriptKind::Timer
                      : kind == SkinBindingKind::Event ||
                                kind == SkinBindingKind::FloatWriter ||
                                kind == SkinBindingKind::StringWriter
                            ? LuaCallbackScriptKind::Statement
                            : LuaCallbackScriptKind::ReturnExpression;
              return created.runtime->compileCallbackScript(script, scriptKind);
            }, &selected);
      }
      return value;
    };
    auto loaded = request.loadConfiguredLua(*created.runtime,
                                           *decoded.configuration,
                                           result.diagnostics, loadAndDecode);
    if (!loaded.value) {
      appendFailure(result.diagnostics, std::move(loaded.failure),
                    "skin_lua_configured_load_failed",
                    "JSON properties could not be configured",
                    request.entry.packageRelativePath);
      return result;
    }
    loaded.value.reset();
    if (scripted.configuration) {
      scripted.configuration->orderedFiles = std::move(decoded.configuration->orderedFiles);
    }
    decoded = std::move(scripted);
    result.runtime = std::move(created.runtime);
  }
  result.header = std::move(decoded.header);
  result.configuration = std::move(decoded.configuration);
  result.reconciledSettings = std::move(decoded.reconciledSettings);
  result.model = std::move(decoded.model);
  result.cancelled = result.cancelled || decoded.cancelled;
  appendMoved(result.diagnostics, decoded.diagnostics);
  (void)cancellationRequested(request, result);
  return result;
}

void resolveLr2ResourcePaths(std::vector<Lr2SkinCommand> &commands,
                             const SkinEntryId &entry) {
  for (auto &command : commands) {
    std::size_t field = 0;
    if (command.name == "IMAGE" || command.name == "LR2FONT") field = 1;
    else if (command.name == "CUSTOMFILE") field = 2;
    else if (command.name == "DST_PM_CHARA_1P" ||
             command.name == "DST_PM_CHARA_2P") field = 7;
    else if (command.name == "DST_PM_CHARA_ANIMATION") field = 12;
    else if (command.name == "SRC_PM_CHARA_IMAGE") field = 3;
    if (field != 0 && field <= command.fields.size()) {
      command.fields[field - 1] =
          lr2EntryRelativePath(entry, command.fields[field - 1]);
    }
  }
}

DecodedGameplaySkinDocument decodeLr2(GameplaySkinDocumentRequest &request,
                                      bool configured) {
  DecodedGameplaySkinDocument result;
  const auto bytes = request.documentFileSystem.readEntry(documentByteLimit(
      request, Lr2SkinCsvParserLimits::maxDocumentBytes));
  if (bytes.failure) {
    appendFileFailure(result.diagnostics, bytes.failure,
                      "skin_lr2_read_failed",
                      "LR2 gameplay document could not be read", request.entry);
    return result;
  }
  const std::uint64_t requestedLimit = documentByteLimit(
      request, Lr2SkinCsvParserLimits::maxDocumentBytes);
  const std::size_t aggregateLimit = static_cast<std::size_t>(
      std::min<std::uint64_t>(requestedLimit,
                              std::numeric_limits<std::size_t>::max()));
  Lr2SkinCsvParser parser(
      {.maximumDocumentBytes = aggregateLimit,
       .maximumIncludeDepth = Lr2SkinCsvParserLimits::maxIncludeDepth});
  auto rootParsed = parser.parse(
      request.documentFileSystem, request.entry.packageRelativePath,
      bytes.bytes, request.stop,
      {.includeExpansion = Lr2IncludeExpansionMode::Preserve});
  appendMoved(result.diagnostics, rootParsed.diagnostics);
  if (rootParsed.cancelled || cancellationRequested(request, result)) {
    result.cancelled = true;
    return result;
  }
  if (rootParsed.fatal) {
    result.fatal = true;
    return result;
  }

  Lr2SkinHeaderDecoder headerDecoder;
  resolveLr2ResourcePaths(rootParsed.commands, request.entry);
  auto decodedHeader = headerDecoder.decode(rootParsed.commands);
  appendMoved(result.diagnostics, decodedHeader.diagnostics);
  result.header = std::move(decodedHeader.header);
  if (!result.header || !skinTargetTraitForType(result.header->type)) {
    return result;
  }

  // LR2 custom-file defaults commonly omit the extension. Use the same
  // directory-backed choices as Lua/JSON, retaining LR2's option semantics.
  BeatorajaSkinHeader fileHeader;
  fileHeader.files = result.header->files;
  EntryProfileSettings settings = request.desiredSettings
      ? *request.desiredSettings : EntryProfileSettings{};
  // Older LR2 sessions persisted the authored default verbatim, including
  // extensionless labels. Re-resolve those defaults to actual file choices.
  for (const auto &file : fileHeader.files) {
    const auto saved = settings.filePaths.find(file.name);
    if (saved != settings.filePaths.end() && saved->second == file.defaultValue) {
      settings.filePaths.erase(saved);
    }
  }
  auto files = reconcileSkinConfiguration(
      fileHeader, &settings, request.documentFileSystem,
      request.pinnedRuntimeSelection);
  appendMoved(result.diagnostics, files.diagnostics);
  if (!files.configuration) {
    result.fatal = true;
    return result;
  }
  settings.filePaths = files.reconciledSettings.filePaths;

  Lr2GameplaySkinDecoder gameplayDecoder;
  auto reconciled = reconcileLr2GameplaySkinConfiguration(
      *result.header, &settings, request.pinnedRuntimeSelection);
  appendMoved(result.diagnostics, reconciled.diagnostics);
  if (reconciled.fatal || !reconciled.configuration) {
    result.fatal = true;
    return result;
  }
  Lr2SkinParseOptions options{
      .includeExpansion = Lr2IncludeExpansionMode::ConditionAware,
      .optionStates = std::move(reconciled.configuration->optionStates)};
  const auto selected = runtimeSkinConfigurationSelection(*reconciled.configuration);
  if (configured) {
    options.booleanProperty = std::move(request.lr2BooleanProperty);
  }
  auto parsed = parser.parse(
      request.documentFileSystem, request.entry.packageRelativePath,
      bytes.bytes, request.stop, options);
  appendMoved(result.diagnostics, parsed.diagnostics);
  if (parsed.cancelled || cancellationRequested(request, result)) {
    result.cancelled = true;
    return result;
  }
  if (parsed.fatal) {
    result.fatal = true;
    return result;
  }
  resolveLr2ResourcePaths(parsed.commands, request.entry);
  auto decoded = gameplayDecoder.decode(
      *result.header, parsed.commands, &settings,
      gameplaySkinBuiltinCatalog(), request.safetyPolicy, request.stop, {},
      &options, &selected);
  if (decoded.configuration) {
    decoded.configuration->orderedFiles =
        std::move(files.configuration->orderedFiles);
    decoded.configuration->filePaths = std::move(files.configuration->filePaths);
  }
  result.configuration = std::move(decoded.configuration);
  result.reconciledSettings = std::move(decoded.reconciledSettings);
  result.model = std::move(decoded.model);
  result.fatal = decoded.fatal;
  result.cancelled = decoded.cancelled;
  appendMoved(result.diagnostics, decoded.diagnostics);
  (void)cancellationRequested(request, result);
  return result;
}

DecodedGameplaySkinDocument decode(GameplaySkinDocumentRequest &request,
                                   bool configured) {
  DecodedGameplaySkinDocument result;
  if (cancellationRequested(request, result) ||
      !requestMatchesEntry(request, result)) {
    return result;
  }
  switch (request.sourceFormat) {
  case GameplaySkinSourceFormat::Lua:
    return decodeLua(request, configured);
  case GameplaySkinSourceFormat::Json:
    return decodeJson(request, configured);
  case GameplaySkinSourceFormat::Lr2:
    return decodeLr2(request, configured);
  }
  result.diagnostics.push_back(documentDiagnostic(
      "skin.document.source_unsupported",
      "Gameplay skin source format is unsupported.",
      request.entry.packageRelativePath));
  return result;
}

void verifyConfigurationDigest(DecodedGameplaySkinDocument &decoded,
                               const SkinEntryId &entry) {
  if (!decoded.configuration || !decoded.reconciledSettings) {
    return;
  }
  const std::string digest =
      skinConfigurationDigest(*decoded.reconciledSettings);
  if (decoded.configuration->lowercaseSha256 == digest && !digest.empty()) {
    return;
  }
  decoded.configuration.reset();
  decoded.reconciledSettings.reset();
  decoded.model.reset();
  decoded.runtime.reset();
  decoded.diagnostics.push_back(documentDiagnostic(
      "skin.document.configuration_digest_invalid",
      "Reconciled gameplay skin configuration has an inconsistent digest.",
      entry.packageRelativePath));
}

ValidatedBeatorajaSkinModel
admitMusicSelectModel(BeatorajaSkinModel model) {
  ValidatedBeatorajaSkinModel result{.model = std::move(model)};
  for (const auto &definition : result.model.resources) {
    std::visit(
        [&](const auto &resource) {
          if constexpr (requires { resource.authoredName; }) {
            if (!resource.authoredName.empty()) {
              result.resourceIds.insert_or_assign(resource.authoredName,
                                                  resource.id);
            }
          }
        },
        definition);
  }
  for (const auto &object : result.model.objects) {
    result.objectIds.try_emplace(object.authoredName, object.id);
  }
  return result;
}

} // namespace

InspectedGameplaySkinDocument GameplaySkinDocumentLoader::inspect(
    GameplaySkinDocumentRequest request) const {
  InspectedGameplaySkinDocument result;
  try {
    DecodedGameplaySkinDocument decoded = decode(request, false);
    verifyConfigurationDigest(decoded, request.entry);
    if (decoded.fatal) {
      decoded.header.reset();
      decoded.configuration.reset();
      decoded.reconciledSettings.reset();
    }
    result.header = std::move(decoded.header);
    result.configuration = std::move(decoded.configuration);
    result.reconciledSettings = std::move(decoded.reconciledSettings);
    result.cancelled = decoded.cancelled;
    result.diagnostics = std::move(decoded.diagnostics);
  } catch (...) {
    result.diagnostics.push_back(documentDiagnostic(
        "skin.document.inspect_failed",
        "Gameplay skin document inspection failed closed.",
        request.entry.packageRelativePath));
  }
  return result;
}

GameplaySkinDocumentLoadResult GameplaySkinDocumentLoader::load(
    GameplaySkinDocumentRequest request) const {
  GameplaySkinDocumentLoadResult result;
  try {
    DecodedGameplaySkinDocument decoded = decode(request, true);
    verifyConfigurationDigest(decoded, request.entry);
    result.cancelled = decoded.cancelled;
    if (decoded.reconciledSettings) {
      result.reconciledSettings = *decoded.reconciledSettings;
    }
    if (decoded.configuration) {
      result.configurationDigest = decoded.configuration->lowercaseSha256;
    }
    if (decoded.cancelled) {
      result.diagnostics = std::move(decoded.diagnostics);
      return result;
    }
    if (request.sourceFormat != GameplaySkinSourceFormat::Lua &&
        !request.expectedConfigurationDigest.empty() &&
        result.configurationDigest != request.expectedConfigurationDigest) {
      decoded.diagnostics.push_back(documentDiagnostic(
          "skin.session.configuration_digest_mismatch",
          "Fresh gameplay skin configuration does not match the validated "
          "activation digest.",
          request.entry.packageRelativePath));
      result.diagnostics = std::move(decoded.diagnostics);
      return result;
    }
    const bool diagnosticsAreFatal =
        request.sourceFormat != GameplaySkinSourceFormat::Lr2 &&
        hasErrors(decoded.diagnostics);
    if (!decoded.header || !decoded.configuration ||
        !decoded.reconciledSettings || !decoded.model ||
        !skinTargetTraitForType(decoded.header->type) ||
        decoded.fatal || diagnosticsAreFatal) {
      result.diagnostics = std::move(decoded.diagnostics);
      if (result.diagnostics.empty()) {
        result.diagnostics.push_back(documentDiagnostic(
            "skin.document.incomplete",
            "Gameplay skin document did not produce a complete gameplay model.",
            request.entry.packageRelativePath));
      }
      return result;
    }

    std::optional<ValidatedBeatorajaSkinModel> admitted;
    if (decoded.header->type == 5 &&
        request.sourceFormat == GameplaySkinSourceFormat::Lua) {
      admitted = admitMusicSelectModel(std::move(*decoded.model));
    } else {
      SkinModelValidator validator;
      const std::optional<LuaCallbackLivenessView> callbacks =
          decoded.runtime
              ? std::optional<LuaCallbackLivenessView>{
                    decoded.runtime->callbackLiveness()}
              : std::nullopt;
      auto validated = validator.validate(
          std::move(*decoded.model),
          {.builtins = gameplaySkinBuiltinCatalog(), .callbacks = callbacks});
      const bool validationErrors = hasErrors(validated.diagnostics);
      appendMoved(decoded.diagnostics, validated.diagnostics);
      if (!validated.model || validationErrors) {
        result.diagnostics = std::move(decoded.diagnostics);
        return result;
      }
      admitted = std::move(validated.model);
    }

    result.document.emplace(LoadedGameplaySkinDocument{
        .header = std::move(*decoded.header),
        .configuration = std::move(*decoded.configuration),
        .reconciledSettings = std::move(*decoded.reconciledSettings),
        .model = std::move(*admitted),
        .luaRuntime = std::move(decoded.runtime),
        .diagnostics = std::move(decoded.diagnostics),
        .sourceFormat = request.sourceFormat,
        .entry = std::move(request.entry)});
  } catch (...) {
    result.diagnostics.push_back(documentDiagnostic(
        "skin.document.load_failed",
        "Gameplay skin document loading failed closed.",
        request.entry.packageRelativePath));
  }
  return result;
}

} // namespace skin
