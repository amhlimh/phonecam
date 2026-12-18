cmake_minimum_required(VERSION 3.20)
project(phonecam_receiver CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(phonecam_receiver src/main.cpp src/qrcodegen/qrcodegen.cpp)

if(WIN32)
    # FFmpeg from vcpkg (see vcpkg.json): pass -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
    find_package(FFMPEG REQUIRED)
    target_include_directories(phonecam_receiver PRIVATE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(phonecam_receiver PRIVATE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(phonecam_receiver PRIVATE ${FFMPEG_LIBRARIES} ws2_32 winmm)

    # softcam: build https://github.com/tshino/softcam (softcam.sln, Release x64) and
    # point SOFTCAM_DIR at its "dist" folder.
    set(SOFTCAM_DIR "${CMAKE_SOURCE_DIR}/../third_party/softcam/dist" CACHE PATH "softcam dist folder")
    target_include_directories(phonecam_receiver PRIVATE "${SOFTCAM_DIR}/include")
    target_link_libraries(phonecam_receiver PRIVATE "${SOFTCAM_DIR}/lib/x64/softcam.lib")
    add_custom_command(TARGET phonecam_receiver POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${SOFTCAM_DIR}/bin/x64/softcam.dll" $<TARGET_FILE_DIR:phonecam_receiver>)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavcodec libswscale libavutil)
    find_package(Threads REQUIRED)
    target_link_libraries(phonecam_receiver PRIVATE PkgConfig::FFMPEG Threads::Threads)
endif()
