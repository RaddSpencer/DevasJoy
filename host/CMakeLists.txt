cmake_minimum_required(VERSION 3.20)
project(asura_host CXX)
set(CMAKE_CXX_STANDARD 20)

# The recompiled game code is compiled straight into the exe so generated/import_stubs.cpp can override the weak import thunks.
file(GLOB PPC_SRC CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../ppc/*.cpp")
set(HOST_SRC main.cpp kernel.cpp kfile.cpp kstring.cpp xam.cpp gpu.cpp audio.cpp hooks.cpp achievements.cpp audio_out.cpp xma.cpp xenos.cpp xenos_glue.cpp options.cpp uescript.cpp shaderpack.cpp shaderindex.cpp funcprof.cpp video.cpp generated/import_stubs.cpp)
# libmspack's LZX decoder (LGPL 2.1, thirdparty\libmspack): unpacks the cooked packages for the shader index
set(MSPACK_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty/libmspack/mspack)
set(MSPACK_SRC ${MSPACK_DIR}/lzxd.c)
set_source_files_properties(${MSPACK_SRC} PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "/TC;/O2;/w" COMPILE_DEFINITIONS "_CRT_SECURE_NO_WARNINGS")   # C source, built by the C++ compiler in C mode (/TC)
# Recomp Achievements (thirdparty\recompachievements): RecompLauncher's library, with the rcheevos runtime and cJSON it uses
set(RLACH_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty/recompachievements)
file(GLOB RLACH_SRC CONFIGURE_DEPENDS ${RLACH_DIR}/src/*.c ${RLACH_DIR}/cjson/*.c ${RLACH_DIR}/rcheevos/src/runtime/*.c ${RLACH_DIR}/rcheevos/src/util/*.c)
set_source_files_properties(${RLACH_SRC} PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "/TC;/O2;/w;/I${RLACH_DIR}/include;/I${RLACH_DIR}/cjson;/I${RLACH_DIR}/rcheevos/include;/I${RLACH_DIR}/rcheevos/src;/I${RLACH_DIR}/rcheevos/src/runtime;/I${RLACH_DIR}/rcheevos/src/util" COMPILE_DEFINITIONS "_CRT_SECURE_NO_WARNINGS;RC_DISABLE_LUA")
add_executable(asura ${HOST_SRC} ${PPC_SRC} ${MSPACK_SRC} ${RLACH_SRC} version.rc app.manifest)
target_include_directories(asura PRIVATE
    ${MSPACK_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty/recompachievements/include
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../ppc
    ${CMAKE_CURRENT_SOURCE_DIR}/generated
    C:/dev/XenonRecomp/thirdparty/simde)
target_link_libraries(asura PRIVATE user32 gdi32 ole32 shell32 bcrypt xinput winmm d3d11 dxgi windowscodecs comdlg32 ole32)
target_link_options(asura PRIVATE /MAP:asura.map /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)   # a windowed program: no console window (main.cpp)
set(ASURA_GUEST_OPT "/O2" CACHE STRING "Optimisation flag for the recompiled game code")
# guest memory is shared between threads and read through byte-swapping macros, so strict aliasing stays off (as in BCR2)
set_source_files_properties(${PPC_SRC} PROPERTIES COMPILE_OPTIONS "${ASURA_GUEST_OPT};/w;-msse4.1;/clang:-fno-strict-aliasing")
# Profiling build (its own build folder): every game function counts its calls, see funcprof.h
option(ASURA_FUNCPROF "Count calls of every recompiled game function" OFF)
if (ASURA_FUNCPROF)
    target_compile_definitions(asura PRIVATE ASURA_FUNCPROF)
    set_property(SOURCE ${PPC_SRC} APPEND PROPERTY COMPILE_OPTIONS "/FI${CMAKE_CURRENT_SOURCE_DIR}/funcprof.h")
endif()
set_source_files_properties(${HOST_SRC} PROPERTIES COMPILE_DEFINITIONS "NOMINMAX;_CRT_SECURE_NO_WARNINGS" COMPILE_OPTIONS "/O2;-msse4.1;/clang:-fno-strict-aliasing;-Wno-unused-function;-Wno-unused-variable")

# FFmpeg (LGPL, shared): the XMA decoder. thirdparty\ffmpeg is the BtbN "lgpl-shared" Windows build; its DLLs go next to the exe.
set(FFMPEG_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty/ffmpeg)
target_include_directories(asura PRIVATE ${FFMPEG_DIR}/include)
target_link_directories(asura PRIVATE ${FFMPEG_DIR}/lib)
file(GLOB FFMPEG_DLLS ${FFMPEG_DIR}/bin/avcodec-*.dll ${FFMPEG_DIR}/bin/avutil-*.dll ${FFMPEG_DIR}/bin/swresample-*.dll)
add_custom_command(TARGET asura POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_DLLS} $<TARGET_FILE_DIR:asura>)

# The HLSL compiler: the Windows SDK's redistributable d3dcompiler_47.dll, beside the exe as asura_d3dcompiler_47.dll. Wine/Proton has a built-in
# d3dcompiler_47.dll that would be used instead of a file of that name; under its own name Microsoft's copy loads as is (load_compiler, xenos.cpp).
find_file(ASURA_D3DCOMPILER_REDIST d3dcompiler_47.dll
          PATHS "$ENV{WindowsSdkDir}Redist/D3D/x64" "C:/Program Files (x86)/Windows Kits/10/Redist/D3D/x64" NO_DEFAULT_PATH)
if (ASURA_D3DCOMPILER_REDIST)
    add_custom_command(TARGET asura POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ASURA_D3DCOMPILER_REDIST} $<TARGET_FILE_DIR:asura>/asura_d3dcompiler_47.dll)
else()
    message(WARNING "Windows SDK Redist\\D3D\\x64\\d3dcompiler_47.dll not found: asura.exe will use the system's d3dcompiler_47.dll")
endif()

# Launcher (launcher.cpp): the Options overlay's settings and the language in a window before the game, then Play (asura.exe) or setup.
add_executable(asura_launcher WIN32 launcher.cpp launcher.rc version.rc)   # launcher.rc: the Deva's Joy logo (docs/devas-joy-logo.png)
set_source_files_properties(launcher.cpp PROPERTIES COMPILE_DEFINITIONS "NOMINMAX;_CRT_SECURE_NO_WARNINGS;UNICODE;_UNICODE" COMPILE_OPTIONS "/O2")
set_source_files_properties(launcher.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../docs/devas-joy-logo.png)
target_link_libraries(asura_launcher PRIVATE user32 gdi32 shell32 comctl32 ole32 windowscodecs msimg32)

# Setup (setup.h): finds and verifies the player's game files. Its own small program, so it builds and runs without the recompiled code.
# It unpacks the game's program with XenonRecomp's XEX code (thirdparty/xexpatch, MIT) and makes the updated one from it (tudelta.h).
set_source_files_properties(setup.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tudelta.lzms)
set(XEXPATCH_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty/xexpatch)
set_source_files_properties(${XEXPATCH_DIR}/aes.c PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "/TC;/O2;/w")
set_source_files_properties(${XEXPATCH_DIR}/xex_patcher.cpp ${XEXPATCH_DIR}/memory_mapped_file.cpp PROPERTIES COMPILE_DEFINITIONS "NOMINMAX;_CRT_SECURE_NO_WARNINGS" COMPILE_OPTIONS "/O2;/w")
add_executable(asura_setup WIN32 setup.cpp setup.rc version.rc ${XEXPATCH_DIR}/xex_patcher.cpp ${XEXPATCH_DIR}/memory_mapped_file.cpp ${XEXPATCH_DIR}/aes.c ${MSPACK_SRC})
target_include_directories(asura_setup PRIVATE ${XEXPATCH_DIR} ${MSPACK_DIR})
set_source_files_properties(setup.cpp PROPERTIES COMPILE_DEFINITIONS "NOMINMAX;_CRT_SECURE_NO_WARNINGS;UNICODE;_UNICODE" COMPILE_OPTIONS "/O2")
target_link_libraries(asura_setup PRIVATE user32 gdi32 ole32 shell32 bcrypt comdlg32 comctl32 uuid cabinet)
target_link_options(asura_setup PRIVATE /ENTRY:wmainCRTStartup)
# The resource compiler reports no includes, so a new version stamp (make_release.ps1 touches version.h) has to be named here
if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/generated/build_version.h)
  file(WRITE ${CMAKE_CURRENT_SOURCE_DIR}/generated/build_version.h "// no version stamp\n")
endif()
set_source_files_properties(version.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/version.h)
# version.rc: which program, for its file description and name (1 asura, 2 launcher, 3 setup)
set_property(TARGET asura APPEND PROPERTY COMPILE_DEFINITIONS $<$<COMPILE_LANGUAGE:RC>:ASURA_FILE_KIND=1>)
set_property(TARGET asura_launcher APPEND PROPERTY COMPILE_DEFINITIONS $<$<COMPILE_LANGUAGE:RC>:ASURA_FILE_KIND=2>)
set_property(TARGET asura_setup APPEND PROPERTY COMPILE_DEFINITIONS $<$<COMPILE_LANGUAGE:RC>:ASURA_FILE_KIND=3>)
