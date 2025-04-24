{
  description = "An X11 minimap application";

  # Input: Get Nixpkgs library
  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable"; # Or choose a specific NixOS release branch
  };

  # Output: Define packages and development shells for different systems
  outputs = { self, nixpkgs }:
    let
      # List of systems supported. Use nixpkgs.lib.platforms.all for wider coverage if needed.
      supportedSystems = [ "x86_64-linux" "aarch64-linux" ];

      # Helper function to generate outputs for each system
      forAllSystems = nixpkgs.lib.genAttrs supportedSystems;

    in
    {
      # Provide outputs for each supported system
      packages = forAllSystems (system:
        let
          pkgs = import nixpkgs { inherit system; };
        in
        {
          # Default package for 'nix build'
          default = pkgs.stdenv.mkDerivation {
            pname = "x11-minimap";
            version = "0.1.0";

            # Source code is the current directory containing flake.nix and minimap.c
            src = ./.;

            # Dependencies needed AT BUILD TIME
            buildInputs = [
              pkgs.xorg.libX11 # Provides Xlib.h and libX11.so
              pkgs.xorg.libXutil # Provides Xutil.h
              # Add other Xorg libraries if needed (e.g., pkgs.xorg.libXext)
            ];

            # Build steps (simple C compilation)
            # Nix's stdenv sets up CFLAGS/LDFLAGS based on buildInputs
            buildPhase = ''
              runHook preBuild
              $CC minimap.c -o minimap $(pkg-config --cflags --libs x11 xext xutil) -lm
              # Alternative if pkg-config isn't perfect or for simplicity (stdenv often makes this work):
              # $CC minimap.c -o minimap -lX11 -lXutil -lm
              runHook postBuild
            '';

            # Installation step (copy executable to $out/bin)
            installPhase = ''
              runHook preInstall
              mkdir -p $out/bin
              cp minimap $out/bin/
              runHook postInstall
            '';

            # Optional metadata
            meta = with pkgs.lib; {
              description = "Minimap view of X11 windows";
              homepage = ""; # Add URL if available
              license = licenses.mit; # CHANGE AS APPROPRIATE
              maintainers = with maintainers; [ ]; # Add your handle
              platforms = platforms.linux;
            };
          };
        }
      );

      # Provide a development shell for 'nix develop'
      devShells = forAllSystems (system:
        let
          pkgs = import nixpkgs { inherit system; };
        in
        {
          default = pkgs.mkShell {
            # Packages needed IN THE DEVELOPMENT ENVIRONMENT
            packages = [
              pkgs.gcc          # C Compiler
              pkgs.gdb          # Debugger (optional)
              pkgs.pkg-config   # Tool to query library flags
              pkgs.xorg.libX11  # X11 libraries for linking/running
              pkgs.xorg.libXutil
              # Add development headers if needed directly in shell (usually covered by buildInputs)
              # pkgs.xorg.libX11.dev
              # pkgs.xorg.libXutil.dev
            ];

            # Environment variables or commands to run when entering shell (optional)
            # shellHook = ''
            #   echo "Entered X11 Minimap development shell."
            # '';
          };
        }
      );

    };
}