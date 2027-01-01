#include "library/DocumentLinks.h"
#include "library/ReadmeTranslation.h"
#include <iostream>
#include <string>

int main() {
  for (const std::string text : {"https://example.invalid/a　次の説明",
                                 "https://example.invalid/a 다음 설명",
                                 "https://example.invalid/a　https://example.invalid/b",
                                 "https://example.invalid/a 日本語",
                                 "https://example.invalid/日本語",
                                 "https://example.invalid/a。説明",
                                 "https://example.invalid/a。説明 https://example.invalid/b"}) {
    std::cout << text << '\n';
    for (const auto &link : document_links::find(text))
      std::cout << "  링크 [" << link.url << "]\n";
    for (const auto &part : readme_translation::standardParts(text))
      std::cout << (part.translate ? "  번역 [" : "  유지 [") << part.text << "]\n";
  }
}
