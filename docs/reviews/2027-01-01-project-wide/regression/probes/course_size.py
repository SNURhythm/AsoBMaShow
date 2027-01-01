"""Reduce the JSON byte budget to check the boundary without a large allocation."""
from review_probe import ROOT, run_probe

unit = "tests/beatoraja_replay_codec_tests.cpp"
fixture = (ROOT / unit).read_text().split("int main() {")[0]
setup = fixture.split("void testJudgementTimelineRoundTripAndLimits() {")[1]
helpers = fixture[:fixture.index("void testPopnFiveKeyStockShuffleSurvivesChartApplication(")]
lr2 = setup[:setup.index("  const auto encoded = codec.encodeChart(")]
beatoraja = setup[setup.index("  auto beatoraja = chartDocument();"):setup.index("  const auto single =")]
mixed = setup[setup.index("  replay::ReplayCourseDocument course{"):setup.index("  auto limits =")]
driver = helpers + "\n}\nint main() {" + lr2 + beatoraja + mixed + r"""
  auto compact = course;
  for (auto &stage : compact.playback.stages) {
    stage.judgementTimeline.reset();
    for (auto &event : stage.input) {
      event.lr2UpdateIndex = 0;
      event.beatorajaInputDelayMicros = 0;
    }
  }
  const auto older = codec.encodeCourse(compact, 1, diagnostic);
  if (!older || !courseBytes) return 1;
  const auto small = outerJson(*older).dump().size();
  const auto large = outerJson(*courseBytes).dump().size();
  if (small >= large) return 2;
  auto limits = replay::kReplayLimits;
  limits.maxJsonBytes = (small + large) / 2;
  limits.maxCompressedBytes = limits.maxKeyInputBytes = limits.maxJsonBytes;
  if (!limits.valid()) return 3;
  replay::BeatorajaReplayCodec limited(limits);
  const auto plainCourse = limited.encodeCourse(compact, 1, diagnostic);
  const bool readable = plainCourse && limited.decode(*plainCourse, courseContext).course == compact;
  const auto current = limited.encodeCourse(course, 1, diagnostic);
  std::cout << "plain=" << small << " timed=" << large << " budget=" << limits.maxJsonBytes
            << " plainRoundTrip=" << readable << " timedEncoded=" << current.has_value()
            << " " << diagnostic << std::endl;
  return failures != 0 || !readable;
}
"""
run_probe("beatoraja_replay_codec_tests", unit, driver)
