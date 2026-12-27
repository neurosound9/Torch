#!/bin/sh
# Needs Xcode, CMake 3.22+ and Git.
set -e
cd "$(dirname "$0")"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel --target Torch TorchServer
echo "Done: build/Torch_artefacts/Release/Torch.app"
