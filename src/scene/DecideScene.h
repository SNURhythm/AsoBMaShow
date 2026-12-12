#pragma once

#include <memory>

class ApplicationContext;
class Scene;
struct StartOptions;
namespace bms_parser { class Chart; }

// Only selector launches visit Decide. The caller retains the selector exactly
// as for a direct gameplay launch, including ownership of a borrowed chart.
[[nodiscard]] std::unique_ptr<Scene> makeSelectedGameplayScene(
    ApplicationContext &, std::unique_ptr<bms_parser::Chart>, StartOptions);
[[nodiscard]] std::unique_ptr<Scene> makeSelectedGameplayScene(
    ApplicationContext &, bms_parser::Chart *, StartOptions);
