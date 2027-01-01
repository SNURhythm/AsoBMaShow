// Observe the two capture modes while both the referenced string and its owner live.
// No UIKit, document picker or asynchronous queue is needed.
#include <cstdio>
#include <string>

using Report = void (^)(void);
static Report deferredReport(const std::string &filePath) {
  const std::string ownedPath = filePath;
  return ^{
    std::printf("reference=%s value=%s\n", filePath.c_str(), ownedPath.c_str());
  };
}

int main() {
  std::string targetText = "first";
  const Report report = deferredReport(targetText);
  targetText = "second";
  report();
}
