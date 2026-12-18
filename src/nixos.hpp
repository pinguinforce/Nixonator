#pragma once

#include <string>
#include <vector>

struct Generation {
    int number = 0;
    std::string date;
    std::string time;
    std::string current_version; // NixOS-versie + hash uit nixos-rebuild list-generations
    std::string kernel;
    bool current = false;
};

std::vector<Generation> load_generations(std::string& error_out);
std::string get_nixos_version();
