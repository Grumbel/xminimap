{
  description = "A Nix flake for building an X11 application with CMake";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-24.11";
    flake-utils.url = "github:numtide/flake-utils";
  };

  outputs = { self, nixpkgs, flake-utils }:
    flake-utils.lib.eachDefaultSystem (system:
      let
        pkgs = nixpkgs.legacyPackages.${system};
      in
      {
        packages.default = pkgs.stdenv.mkDerivation {
          pname = "x11minimap";
          version = "0.1.0";

          src = ./.;  # Use the current directory as the source

          nativeBuildInputs = with pkgs; [
            cmake
            pkg-config
          ];

          buildInputs = with pkgs; [
            xorg.libX11
          ];

          cmakeFlags = [
            # Add any custom CMake flags here if needed
            # "-DCMAKE_BUILD_TYPE=Release"
          ];

          meta = with pkgs.lib; {
            description = "An X11 application built with CMake";
            license = licenses.mit;  # Change to match your license
            platforms = platforms.linux;
          };
        };
      }
    );
}
