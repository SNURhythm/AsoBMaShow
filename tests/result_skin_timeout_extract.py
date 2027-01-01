"""Exercise production result rendering and scene ownership with fake graphics."""
import argparse
from pathlib import Path

from gameplay_terminal_scene_extract import extract


def without_includes(source):
    return "\n".join(
        line for line in source.splitlines()
        if not line.startswith(("#include", "#pragma"))
    )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    fixture = (args.root / "tests/result_skin_timeout_fixture.cpp").read_text()
    fixture = f'#include "{(args.root / "src/ui/PresentationSchedule.h").as_posix()}"\n' + fixture
    fixture = f'#include "{(args.root / "src/kombo/KomboResultPresentation.h").as_posix()}"\n' + fixture
    fixture = f'#include "{(args.root / "src/goals/GoalResultPresentation.h").as_posix()}"\n' + fixture
    for marker, filename in (
        ("PRODUCTION_SCENE_HEADER", "src/scene/Scene.h"),
        ("PRODUCTION_MANAGER_HEADER", "src/scene/SceneManager.h"),
        ("PRODUCTION_MANAGER_METHODS", "src/scene/SceneManager.cpp"),
    ):
        fixture = fixture.replace(
            marker, without_includes((args.root / filename).read_text()))
    source = (args.root / "src/scene/ResultScene.cpp").read_text()
    layout = source.index("void ResultScene::buildResultView()")
    begin = source.index("  const bool selectedResultSkin =", layout)
    end = source.index("  if (local != nullptr) {", begin)
    fixture = fixture.replace("PRODUCTION_RESULT_LAYOUT", source[begin:end])
    fixture = fixture.replace("PRODUCTION_RESULT_RENDER", "\n".join(
        extract(source, signature) for signature in (
            "void ResultScene::queueResultSkinFallback()",
            "void ResultScene::refreshResultViewIfNeeded()",
            "bool ResultScene::resultModalOpen() const",
            "void ResultScene::beginResultModal()",
            "bool ResultScene::routeResultModalEvent(SDL_Event &event)",
            "long long ResultScene::resultTimerMicros()",
            "void ResultScene::updateCourseReplayTransition()",
            "void ResultScene::renderScene()",
        )))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(fixture)


if __name__ == "__main__":
    main()
