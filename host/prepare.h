// RecompLauncher's setup step: asura.exe --prepare (main.cpp) runs asura_setup.exe --prepare (setup.cpp), then builds the shader index.
#pragma once
constexpr int ASURA_PREPARE_NOTHING_TO_DO = 10;      // asura_setup.exe's exit code when the game was already unpacked
constexpr double ASURA_PREPARE_SETUP_SHARE = 0.55;   // how much of the progress bar the setup program's part takes
