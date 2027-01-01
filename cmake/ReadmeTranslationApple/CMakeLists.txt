# Keep the Swift bridge outside directory-wide C/C++ flags and definitions.
set_directory_properties(PROPERTIES COMPILE_OPTIONS "" COMPILE_DEFINITIONS "" INCLUDE_DIRECTORIES "")

# Ninja passes the SDK to swiftc but can omit the deployment target. On a
# newer host Swift then requires the host OS while Clang caps its default at
# the SDK. Ask the C++ driver for its actual target without compiling a file.
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND CMAKE_GENERATOR MATCHES "^Ninja"
   AND CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" AND NOT CMAKE_OSX_ARCHITECTURES MATCHES ";"
   AND NOT CMAKE_Swift_COMPILER_TARGET AND NOT CMAKE_Swift_FLAGS MATCHES "(^| )-target[ =]")
    separate_arguments(bridge_flags NATIVE_COMMAND "${CMAKE_CXX_FLAGS}")
    if(CMAKE_CXX_COMPILER_TARGET)
        list(APPEND bridge_flags "--target=${CMAKE_CXX_COMPILER_TARGET}")
    endif()
    if(CMAKE_OSX_ARCHITECTURES)
        list(APPEND bridge_flags -arch "${CMAKE_OSX_ARCHITECTURES}")
    endif()
    if(CMAKE_OSX_SYSROOT)
        list(APPEND bridge_flags -isysroot "${CMAKE_OSX_SYSROOT}")
    endif()
    if(CMAKE_OSX_DEPLOYMENT_TARGET)
        list(APPEND bridge_flags "-mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}")
    endif()
    execute_process(COMMAND "${CMAKE_CXX_COMPILER}" ${bridge_flags} "-###" -x c++ -c /dev/null
        ERROR_VARIABLE bridge_command RESULT_VARIABLE bridge_result)
    if(bridge_result EQUAL 0 AND bridge_command MATCHES [["-triple" "([a-zA-Z0-9_]+-apple-macosx[0-9.]+)"]])
        add_compile_options(-target "${CMAKE_MATCH_1}")
    endif()
endif()

add_library(asobmashow_readme_translation STATIC
    ${PROJECT_SOURCE_DIR}/src/platform/ReadmeTranslationApple.swift
    ${PROJECT_SOURCE_DIR}/src/platform/ReadmeTranslationOutput.swift)
set_target_properties(asobmashow_readme_translation PROPERTIES Swift_LANGUAGE_VERSION 5)

if(ASOBMASHOW_BUILD_TESTS AND BUILD_TESTING)
    add_executable(readme_translation_apple_tests
        ${PROJECT_SOURCE_DIR}/tests/readme_translation_apple_tests.swift
        ${PROJECT_SOURCE_DIR}/src/platform/ReadmeTranslationOutput.swift)
    set_target_properties(readme_translation_apple_tests PROPERTIES Swift_LANGUAGE_VERSION 5)
    # Keep the debug module available when Swift skips unchanged sources during relinking.
    target_compile_options(readme_translation_apple_tests PRIVATE
        -emit-module-path "${CMAKE_CURRENT_BINARY_DIR}/readme_translation_apple_tests-$<CONFIG>.swiftmodule")
endif()
