cmake_minimum_required(VERSION 3.20)

project(DamCrackSHM LANGUAGES C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(WIN32)
    set(OpenCV_DIR "D:/opencv/build" CACHE PATH "Path to the OpenCV build" FORCE)
    set(OpenCV_ARCH "x64")
    set(OpenCV_RUNTIME "vc16")
endif()

find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs highgui videoio dnn)

add_executable(DamCrackSHM
    src/main.cpp
    src/HealthMonitor.cpp
    src/DatabaseManager.cpp
    third_party/sqlite3/sqlite3.c
)
target_include_directories(DamCrackSHM PRIVATE include third_party/sqlite3)
target_link_libraries(DamCrackSHM PRIVATE ${OpenCV_LIBS})

if(WIN32)
    set(OPENCV_WORLD_DLL
        "${OpenCV_DIR}/${OpenCV_ARCH}/${OpenCV_RUNTIME}/bin/opencv_world${OpenCV_VERSION_MAJOR}${OpenCV_VERSION_MINOR}${OpenCV_VERSION_PATCH}.dll")

    if(EXISTS "${OPENCV_WORLD_DLL}")
        add_custom_command(TARGET DamCrackSHM POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OPENCV_WORLD_DLL}"
                "$<TARGET_FILE_DIR:DamCrackSHM>"
            VERBATIM)
    else()
        message(FATAL_ERROR "Could not find the OpenCV runtime DLL: ${OPENCV_WORLD_DLL}")
    endif()

    set(OPENCV_VIDEOIO_FFMPEG_DLL
        "${OpenCV_DIR}/${OpenCV_ARCH}/${OpenCV_RUNTIME}/bin/opencv_videoio_ffmpeg${OpenCV_VERSION_MAJOR}${OpenCV_VERSION_MINOR}${OpenCV_VERSION_PATCH}_64.dll")
    if(EXISTS "${OPENCV_VIDEOIO_FFMPEG_DLL}")
        add_custom_command(TARGET DamCrackSHM POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OPENCV_VIDEOIO_FFMPEG_DLL}"
                "$<TARGET_FILE_DIR:DamCrackSHM>"
            VERBATIM)
    else()
        message(WARNING "OpenCV FFmpeg runtime not found; video-file decoding may require OpenCV bin on PATH: ${OPENCV_VIDEOIO_FFMPEG_DLL}")
    endif()
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(HealthMonitorTests
        tests/HealthMonitorTests.cpp
        src/HealthMonitor.cpp
    )
    target_include_directories(HealthMonitorTests PRIVATE include)
    target_link_libraries(HealthMonitorTests PRIVATE ${OpenCV_LIBS})
    if(WIN32)
        add_custom_command(TARGET HealthMonitorTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OPENCV_WORLD_DLL}"
                "$<TARGET_FILE_DIR:HealthMonitorTests>"
            VERBATIM)
    endif()
    add_test(NAME HealthMonitorTests COMMAND HealthMonitorTests)

    add_executable(DatabaseManagerTests
        tests/DatabaseManagerTests.cpp
        src/DatabaseManager.cpp
        third_party/sqlite3/sqlite3.c
    )
    target_include_directories(DatabaseManagerTests PRIVATE include third_party/sqlite3)
    target_link_libraries(DatabaseManagerTests PRIVATE ${OpenCV_LIBS})
    if(WIN32)
        add_custom_command(TARGET DatabaseManagerTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OPENCV_WORLD_DLL}"
                "$<TARGET_FILE_DIR:DatabaseManagerTests>"
            VERBATIM)
    endif()
    add_test(NAME DatabaseManagerTests COMMAND DatabaseManagerTests)
endif()
