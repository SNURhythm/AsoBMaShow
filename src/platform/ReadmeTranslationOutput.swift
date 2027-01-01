import Foundation

struct ReadmeTranslationInput {
    private let source: NSString
    private var offset = 0
    init(_ text: String) { source = text as NSString }
    var complete: Bool { offset == source.length }

    mutating func next(_ units: Int) -> String? {
        guard units != 0, units != Int.min, abs(units) <= source.length - offset else { return nil }
        let end = offset + abs(units)
        if end < source.length && (0xdc00...0xdfff).contains(source.character(at: end)) { return nil }
        let value = source.substring(with: NSRange(location: offset, length: end - offset))
        offset = end
        return value
    }
}

// Every append, including untranslated text and whitespace, uses the same UTF-8 budget.
struct ReadmeTranslationOutput {
    let maximumBytes: Int
    private(set) var text = ""
    private var bytes = 0
    mutating func append(_ value: String) -> Bool {
        let size = value.utf8.count
        guard size <= maximumBytes - bytes else { return false }
        text += value
        bytes += size
        return true
    }
}
