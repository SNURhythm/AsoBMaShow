@main
struct ReadmeTranslationOutputTests {
    static func main() {
        var segments = ReadmeTranslationInput("한🙂  https://example.com/a\n文")
        precondition(segments.next(2) == nil)
        precondition(segments.next(Int.min) == nil)
        precondition(segments.next(3) == "한🙂")
        precondition(segments.next(-24) == "  https://example.com/a\n")
        precondition(segments.next(1) == "文" && segments.complete)
        precondition(segments.next(1) == nil)

        var output = ReadmeTranslationOutput(maximumBytes: 8)
        precondition(output.append("한🙂"))
        precondition(!output.append("\n\n"))
        precondition(output.text == "한🙂")
        precondition(output.append("\n"))
        precondition(!output.append("a"))
    }
}
