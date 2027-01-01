#include "ReadmeTranslation.h"
#include "DocumentLinks.h"
#include <mutex>
#include <unordered_map>

namespace readme_translation {
namespace {
template <class Visit>
void visitLinkedParts(std::string_view text, Visit visit) {
  const auto links = document_links::find(text);
  if (links.empty()) return;
  const auto literal = [&](std::string_view value) {
    if (!value.empty()) visit(value, false);
  };
  const auto prose = [&](std::string_view value) {
    const auto trimmed = asobmashow::text::trimWhitespace(value);
    if (trimmed.find_first_not_of(" \t\r\n.,;:!?()[]{}<>\"'") == std::string_view::npos) {
      literal(value); return;
    }
    const auto first = static_cast<std::size_t>(trimmed.data() - value.data());
    literal(value.substr(0, first));
    visit(trimmed, true);
    literal(value.substr(first + trimmed.size()));
  };
  std::size_t position = 0;
  for (const auto &link : links) {
    prose(text.substr(position, link.begin - position));
    literal(text.substr(link.begin, link.end - link.begin));
    position = link.end;
  }
  prose(text.substr(position));
}
} // namespace

std::vector<Part> standardParts(std::string_view text) {
  std::vector<Part> parts;
  visitLinkedParts(text, [&](std::string_view value, bool translate) {
    if (!translate && !parts.empty() && !parts.back().translate) parts.back().text += value;
    else parts.push_back({std::string(value), translate});
  });
  if (parts.empty()) parts.push_back({std::string(text), true});
  return parts;
}

std::vector<int> standardTranslationUnits(std::string_view text) {
  std::vector<int> lengths;
  visitLinkedParts(text, [&](std::string_view value, bool translate) {
    int units = 0;
    for (const unsigned char byte : value) {
      if ((byte & 0xc0) != 0x80) units += byte >= 0xf0 ? 2 : 1;
    }
    if (!translate && !lengths.empty() && lengths.back() < 0) lengths.back() -= units;
    else lengths.push_back(translate ? units : -units);
  });
  return lengths;
}
struct Request::Mailbox { std::optional<Result> result; };
namespace {
std::mutex mutex;
std::uint64_t nextId = 0;
std::unordered_map<std::uint64_t, std::weak_ptr<Request::Mailbox>> requests;
}
Request::Request() : mailbox_(std::make_shared<Mailbox>()) {}
Request::~Request() { cancel(); }
std::uint64_t Request::begin() {
  std::lock_guard lock(mutex);
  requests.erase(id_);
  mailbox_->result.reset();
  id_ = ++nextId;
  requests[id_] = mailbox_;
  return id_;
}
void Request::cancel() {
  std::lock_guard lock(mutex);
  requests.erase(id_); id_ = 0; mailbox_->result.reset();
}
std::optional<Result> Request::take() {
  std::lock_guard lock(mutex);
  auto result = std::move(mailbox_->result); mailbox_->result.reset(); return result;
}
void deliver(std::uint64_t id, State state, std::string text) {
  std::lock_guard lock(mutex);
  const auto found = requests.find(id);
  if (found == requests.end()) return;
  if (state == State::Complete && text.size() > maximumOutputBytes) {
    state = State::Failed;
    text.clear();
  }
  if (auto box = found->second.lock()) box->result = Result{state, std::move(text)};
  if (state == State::Complete || state == State::Failed || state == State::Cancelled)
    requests.erase(found);
}
}
