"""Compile foreground input ownership and Intro cleanup with observed dependencies."""
import argparse
from pathlib import Path

from gameplay_terminal_scene_extract import extract


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    scene = (args.root / "src/scene/IntroScene.cpp").read_text()
    base = (args.root / "src/scene/Scene.h").read_text()
    fixture = (args.root / "tests/intro_scene_lifecycle_fixture.cpp").read_text()
    fixture = fixture.replace("BASE_METHODS", "\n".join(extract(base, signature) for signature in (
        "inline void cleanup()", "virtual ~Scene()", "void destroyOwnedViews()",
        "void clearPostedDeferred()")))
    fixture = fixture.replace("INTRO_METHODS", "\n".join(extract(scene, signature) for signature in (
        "IntroScene::~IntroScene()", "void IntroScene::cleanupScene()")))
    navigation = (args.root / "src/scene/SceneNavigation.cpp").read_text()
    fixture = fixture.replace("NAVIGATION_METHODS", "\n".join(extract(navigation, signature) for signature in (
        "SceneNavigation::~SceneNavigation()", "void SceneNavigation::syncBindings()",
        "void SceneNavigation::startInputListening()",
        "void SceneNavigation::stopInputListening()")))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(fixture)
    # The interaction test supplies only the Scene and application context.
    # All routing, physical bindings, focus, registry and widgets are real.
    args.output.with_name("scene_navigation.inc").write_text(
        "\n".join(line for line in navigation.splitlines() if not line.startswith("#include")))


if __name__ == "__main__":
    main()
