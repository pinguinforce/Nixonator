# Nixonator compiler envoke script.

nix-shell -p cmake gnumake gcc pkg-config gtkmm3 --run "rm -rf build && cmake -S . -B build && cmake --build build"
./build/nixonator
