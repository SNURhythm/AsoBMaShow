set(intro_scene_lifecycle_source
    ${CMAKE_CURRENT_BINARY_DIR}/generated/intro_scene_lifecycle_tests.cpp)
set(scene_navigation_source ${CMAKE_CURRENT_BINARY_DIR}/generated/scene_navigation.inc)
add_custom_command(
    OUTPUT ${intro_scene_lifecycle_source} ${scene_navigation_source}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/intro_scene_lifecycle_extract.py
            --root ${CMAKE_SOURCE_DIR} --output ${intro_scene_lifecycle_source}
    DEPENDS tests/intro_scene_lifecycle_extract.py tests/gameplay_terminal_scene_extract.py
            tests/intro_scene_lifecycle_fixture.cpp src/scene/IntroScene.cpp src/scene/Scene.h
            src/scene/SceneNavigation.cpp
    VERBATIM
)
add_executable(intro_scene_lifecycle_tests ${intro_scene_lifecycle_source})
target_link_libraries(intro_scene_lifecycle_tests PRIVATE input_registry_test_support)

add_executable(intro_scene_navigation_tests
    tests/intro_scene_navigation_tests.cpp
    ${scene_navigation_source}
    src/input/NavigationInput.cpp
    src/input/InputBindingResolver.cpp
    src/input/InputDefaults.cpp
    src/music_select/MusicSelectInputProcessor.cpp
    src/music_select/MusicSelectInputBindingAdapter.cpp
    src/view/FocusNavigation.cpp
    src/view/View.cpp
    src/view/Button.cpp
    src/view/ScrollView.cpp
    src/rendering/Color.cpp
    src/rendering/common.cpp
    src/rendering/UniformCache.cpp
)
target_include_directories(intro_scene_navigation_tests PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(intro_scene_navigation_tests PRIVATE input_registry_test_support ${COMMON_LIBS} bgfx yogacore)
