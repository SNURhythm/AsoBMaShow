// Build the anonymous-namespace writer as-is without colliding with main's public methods.
#define ResultImageExporter ProbeResultImageExporter
#include "ResultImageExporter.cpp"
#undef ResultImageExporter
#include <csignal>
#include <iostream>
#include <sys/resource.h>

int main() {
  using namespace std::filesystem;
  const auto dir = current_path() / "synthetic-png";
  if (!create_directory(dir)) return 1;
  const int width = 1920, height = 1080;
  const std::vector<unsigned char> pixels(width * height * 4, 255);
  std::string message;
  if (!writeBgraPng(dir / "full.png", pixels, width, height, message)) return 2;
  const auto full = file_size(dir / "full.png");
  std::cout << "full " << full << std::endl;
  auto original = std::signal(SIGXFSZ, SIG_IGN);
  rlimit limit;
  if (getrlimit(RLIMIT_FSIZE, &limit)) return 3;
  for (auto bytes : {full-1, full/2, std::uintmax_t{1}}) {
    auto partial = limit;
    partial.rlim_cur = bytes;
    if (setrlimit(RLIMIT_FSIZE, &partial)) return 4;
    message.clear();
    bool ok = writeBgraPng(dir / "limited.png", pixels, width, height, message);
    if (setrlimit(RLIMIT_FSIZE, &limit)) return 5;
    std::cout << "limit " << bytes << " wrote " << file_size(dir / "limited.png")
              << " ok " << ok << " msg=[" << message << "]\n";
  }
  std::signal(SIGXFSZ, original);
  std::vector<unsigned char> tiny{1,2,3,0,4,5,6,0};
  forceBgraOpaque(tiny);
  std::cout << "first blue before normalization " << (int)tiny.front();
  rendering::normalizeBgraReadback(tiny,1,2,true);
  std::cout << " after " << (int)tiny.front() << '\n';
  for (auto [w,h] : {std::pair{1920,1080}, std::pair{3840,2160}}) {
    const std::size_t size = (4*w+1)*h;
    std::cout << w << 'x' << h << " pixels+rgba+bound "
              << 4*w*h + size + mz_compressBound(size) << "\n";
  }
}
