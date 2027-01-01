// The standalone probe includes the existing test allocator in a single TU.
#include "skin/beatoraja/SkinDecodeCache.h"
#include "skin/beatoraja/SkinDestinationEvaluator.h"
#include "skin/beatoraja/SkinModelValidator.h"
#include "tests/support/AllocationFailure.cpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>

using namespace skin;

template<class F> double medianMicros(F &&run) {
  std::array<double, 7> samples;
  run();
  for (auto &elapsed : samples) {
    const auto start = std::chrono::steady_clock::now();
    run();
    elapsed = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
  }
  std::ranges::sort(samples);
  return samples[3];
}

int main() {
  for (unsigned count : {0, 100, 1000, 4000}) {
    BeatorajaSkinModel model;
    model.header.type = 0;
    model.header.width = 1280;
    model.header.height = 720;
    for (unsigned i = 1; i <= count; ++i) model.integerProperties.push_back({.id={i}});
    std::size_t allocations, bytes;
    {
      test_support::AllocationSizeObserver watch;
      const auto checked = SkinModelValidator{}.validate(std::move(model), {});
      if (!checked.model) return 1;
      allocations = watch.count();
      bytes = watch.totalBytes();
    }
    std::cout << "integer bindings=" << count << " allocations=" << allocations << " bytes=" << bytes << '\n';
  }
  double checksum = 0;
  for (int count : {1, 16, 64, 256, 1024}) {
    SkinDestinationBody destination;
    for (int i = 0; i < count; ++i)
      destination.frames.push_back({.timeMillis=i*10, .x=double(i), .width=20, .height=20});
    const auto micros = medianMicros([&] {
      for (int i = 0; i < 1000; ++i)
        checksum += evaluateSkinDestinationAuthored(destination, {.nowMicros=5000}).geometry.value().rect.x;
    });
    std::cout << "frames=" << count << " 1000 evaluations us=" << micros << '\n';
  }
  for (int count : {64, 128, 256, 512}) {
    SkinDecodeCache cache;
    const std::string revision(64, 'b');
    std::vector<std::string> keys;
    for (int i = 0; i < count; ++i) {
      keys.push_back("images/frames/" + std::to_string(i) + ".png:" + std::string(64, 'a'));
      cache.storeSkinImage(revision, keys.back(), {.width=2, .height=1,
        .rgba=std::make_shared<std::vector<unsigned char>>(8)});
    }
    const auto lookup = [&](const auto &order) {
      std::size_t allocations;
      const double micros = medianMicros([&] {
        test_support::AllocationSizeObserver watch;
        for (const auto &key : order) checksum += cache.findSkinImage(revision, key).value().width;
        allocations = watch.count();
      });
      std::cout << "hits=" << count << " us=" << micros << " allocations=" << allocations << '\n';
    };
    lookup(keys);
    const auto repeated = medianMicros([&] {
      for (int i = 0; i < 1000; ++i) checksum += cache.findSkinImage(revision, keys.back()).value().width;
    });
    std::cout << "1000 repeats of newest us=" << repeated << '\n';
  }
  std::cout << "checksum=" << checksum << '\n';
}
