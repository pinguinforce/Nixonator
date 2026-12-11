#pragma once

#include <string>
#include <vector>

struct Generation {
    int number = 0;
    std::string date;
    std::string time;
    bool current = false;
    std::string raw;
};

std::vector<Generation> load_generations(std::string& error_out);
std::string get_nixos_version();
