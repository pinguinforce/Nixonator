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
