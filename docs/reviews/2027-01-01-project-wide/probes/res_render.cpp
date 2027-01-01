#define ResultImageExporter ProbeResultImageExporter
#include "ResultImageExporter.cpp"
#undef ResultImageExporter
#include "ResultContracts.h"
#include "rendering/BgfxInitLimits.h"
#include "rendering/FrameSubmission.h"
#include "rendering/ShaderManager.h"
#include <iostream>

int main() {
  // Run in a temporary directory with the project's shaders/ linked in.
  if (!std::filesystem::exists("shaders/dx11/vs_simple.bin")) {
    std::cout << "need shaders/ for Noop\n";
    return 0;
  }
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = 1920;
  init.resolution.height = 1080;
  rendering::applyBgfxTransientBufferLimits(init.limits);
  if (!bgfx::init(init)) return 1;
  rendering::PosColorVertex::init();
  for (const int count : {100'000, 300'000}) {
    std::vector<float> samples(count, 50.0F);
    const bool valid = result_contract::validResultOutcome(
        {.maxScore = 200, .poor = 100, .finalGauge = 50, .gaugeHistory = samples}, 100);
    ResultGaugeSeries series;
    series.points.assign(samples.begin(), samples.end());
    const auto graph = result_gauge_history::graphFor(std::span(&series, 1), 0);
    if (!graph) return 2;
    rendering::SimpleBatchRenderer batch;
    const rendering::FrameSubmission submission;
    batch.begin();
    drawResultGaugeGraphPrimitive(batch, *graph, 0, 0, 1024, 288);
    batch.end();
    std::cout << "samples=" << count << " valid=" << valid
              << " submitted=" << submission.accepted()
              << " failures=" << rendering::detail::frameSubmissionFailures << '\n';
    bgfx::frame();
  }
  rendering::ShaderManager::getInstance().release();
  bgfx::shutdown();
}
