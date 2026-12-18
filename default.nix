{ pkgs ? import <nixpkgs> {} }:

pkgs.stdenv.mkDerivation {
  pname = "nixonator";
  version = "0.5";
  src = ./.;

  nativeBuildInputs = [ pkgs.pkg-config ];
  buildInputs = [ pkgs.gtkmm3 ];

  buildPhase = ''
    runHook preBuild
    make
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall
    install -Dm755 nixonator $out/bin/nixonator
    runHook postInstall
  '';
}
