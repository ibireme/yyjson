#    
# SPDX-License-Identifier: zlib
# This file is licensed under the zlib/libpng License. 
# You may obtain a copy of the license at https://opensource.org/license/zlib
# added by hsmith@blacktriangles.com
#

build_dir := "build"
build_type := "Release"
jobs := "4"

default:
    @just --list

# Configure the library and tests; accepts additional CMake options.
configure *args:
    cmake -S . -B "{{build_dir}}" -DCMAKE_BUILD_TYPE="{{build_type}}" -DYYJSON_BUILD_TESTS=ON {{args}}

# Build the library, test executables, and C/C++ compatibility checks.
build: configure
    cmake --build "{{build_dir}}" --parallel "{{jobs}}"

# Build and run the complete test suite.
test: build
    ctest --test-dir "{{build_dir}}" --output-on-failure --parallel "{{jobs}}"

# Run the build and tests with Nix-provided tools; accepts CMake options.
qquick *args:
    nix shell nixpkgs#cmake nixpkgs#gnumake nixpkgs#gcc --command env -u LD_LIBRARY_PATH -u LD_PRELOAD just build_dir="{{build_dir}}" build_type="{{build_type}}" configure {{args}}
    nix shell nixpkgs#cmake nixpkgs#gnumake nixpkgs#gcc --command env -u LD_LIBRARY_PATH -u LD_PRELOAD just build_dir="{{build_dir}}" build_type="{{build_type}}" jobs="{{jobs}}" test
