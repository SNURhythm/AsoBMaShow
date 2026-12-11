# Run only while builds are idle. Preview with cmake -P <this file>, then
# pass -DAPPLY=ON before -P to remove unreferenced installations.
cmake_minimum_required(VERSION 3.22)
file(REAL_PATH "${CMAKE_CURRENT_LIST_DIR}/.." root)
set(cache "${root}/.cache/android-vcpkg")
if(IS_SYMLINK "${root}/.cache" OR IS_SYMLINK "${cache}")
    message(FATAL_ERROR "Refusing to prune through a linked cache directory")
endif()

# Inspect every retained configuration, including other build types and ABIs.
# Keep old paths still present in a generated graph after a failed configure.
file(GLOB metadata
    "${root}/android/app/.cxx/*/*/*/CMakeCache.txt"
    "${root}/android/app/.cxx/*/*/*/build.ninja"
    "${root}/cmake-build-*/CMakeCache.txt"
    "${root}/cmake-build-*/build.ninja")
file(GLOB entries "${cache}/*")
set(candidates)
foreach(entry IN LISTS entries)
    if(IS_SYMLINK "${entry}" OR IS_SYMLINK "${entry}/installed"
       OR IS_SYMLINK "${entry}/install.lock" OR IS_SYMLINK "${entry}/inputs.txt"
       OR NOT IS_DIRECTORY "${entry}/installed" OR NOT EXISTS "${entry}/inputs.txt")
        continue()
    endif()
    file(STRINGS "${entry}/inputs.txt" header LIMIT_COUNT 1)
    file(SHA256 "${entry}/inputs.txt" identity)
    if(header STREQUAL "android-dependency-cache-v1" AND entry STREQUAL "${cache}/${identity}")
        list(APPEND candidates "${identity}")
    endif()
endforeach()

set(found_install FALSE)
foreach(path IN LISTS metadata)
    if(NOT candidates)
        break()
    endif()
    file(READ "${path}" contents)
    foreach(identity IN LISTS candidates)
        string(FIND "${contents}" "${identity}" position)
        if(NOT position EQUAL -1)
            message(STATUS "Keep ${identity} (referenced by ${path})")
            list(REMOVE_ITEM candidates "${identity}")
            set(found_install TRUE)
        endif()
    endforeach()
endforeach()
if(candidates AND NOT found_install)
    message(FATAL_ERROR "No configured Android installation found. Build Android before pruning.")
endif()

foreach(identity IN LISTS candidates)
    set(entry "${cache}/${identity}")
    if(NOT APPLY)
        message(STATUS "Would remove ${entry}/installed")
        continue()
    endif()
    # Use the same lock as AndroidDependencies.cmake. Keep the lock and input
    # manifest so another configure can safely recreate this installation.
    file(LOCK "${entry}/install.lock" TIMEOUT 0 RESULT_VARIABLE result)
    if(NOT result STREQUAL "0")
        message(STATUS "Skipping busy installation ${identity}")
        continue()
    endif()
    file(REMOVE_RECURSE "${entry}/installed")
    if(EXISTS "${entry}/installed")
        message(FATAL_ERROR "Could not remove ${entry}/installed")
    endif()
    message(STATUS "Removed ${entry}/installed")
endforeach()
