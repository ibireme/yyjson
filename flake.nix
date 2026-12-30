#    
# SPDX-License-Identifier: zlib
# This file is licensed under the zlib/libpng License. 
# You may obtain a copy of the license at https://opensource.org/license/zlib
# added by hsmith@blacktriangles.com
#

{
  description = "yyjson development environment";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.05";

  outputs = { nixpkgs, ... }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in {
      devShells = forAllSystems (pkgs: {
        default = pkgs.mkShell {
          packages = [
            pkgs.cmake
            pkgs.gnumake
            pkgs.gcc
            pkgs.just
            pkgs.git
          ];

          shellHook = ''
            SHELL_PREFIX_COLOR="\[\\e[38;5;214m\]"
            SHELL_RESET="\[\\e[0m\]"
            PS1="$SHELL_PREFIX_COLOR[yyjson]$SHELL_RESET$PS1"
          '';
        };
      });
    };
}
