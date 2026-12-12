#
# nix-shell script to download the build environment.
#

{ pkgs ? import <nixpkgs> {} }:

pkgs.mkShell {
  packages = with pkgs; [
    gnumake
    gcc
    pkg-config
    gtkmm3
    cmake
  ];
}
