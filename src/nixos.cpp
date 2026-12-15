#include "nixos.hpp"

#include "utils.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <sstream>

std::vector<Generation> parse_nix_env_generations(const std::string& output) {
    std::vector<Generation> generations;
    std::istringstream iss(output);
    std::string line;
    while (std::getline(iss, line)) {
        std::string t = trim(line);
        if (t.empty()) continue;
        auto parts = split_ws(t);
        if (parts.empty()) continue;
        char* endptr = nullptr;
        long num = std::strtol(parts[0].c_str(), &endptr, 10);
        if (!endptr || *endptr != '\0') continue;

        Generation g;
        g.number = static_cast<int>(num);
        if (parts.size() >= 2) g.date = parts[1];
        if (parts.size() >= 3) g.time = parts[2];
        std::string lower = to_lower(t);
        g.current = contains(lower, "(current)") || contains(lower, "(huidig)");
        if (to_lower(g.time) == "current" || to_lower(g.time) == "(current)") g.time.clear();
        g.raw = t;
        generations.push_back(std::move(g));
    }
    std::sort(generations.begin(), generations.end(), [](const Generation& a, const Generation& b) {
        return a.number > b.number;
    });
    return generations;
}

std::vector<Generation> parse_nixos_rebuild_generations(const std::string& output) {
    std::vector<Generation> generations;
    std::istringstream iss(output);
    std::string line;
    while (std::getline(iss, line)) {
        std::string t = trim(line);
        if (t.empty()) continue;
        std::string lower = to_lower(t);
        if (lower.rfind("generation", 0) == 0 || lower.rfind("generatie", 0) == 0) continue;
        bool only_separators = !t.empty();
        for (char c : t) {
            if (c != '-' && c != ' ' && c != '\t') { only_separators = false; break; }
        }
        if (only_separators) continue;

        auto parts = split_ws(t);
        if (parts.empty()) continue;
        char* endptr = nullptr;
        long num = std::strtol(parts[0].c_str(), &endptr, 10);
        if (!endptr || *endptr != '\0') continue;

        Generation g;
        g.number = static_cast<int>(num);
        if (parts.size() >= 2) g.date = parts[1];
        if (parts.size() >= 3) g.time = parts[2];
        if (to_lower(g.time) == "current") g.time.clear();
        g.current = contains(lower, "current") || contains(lower, "huidig");
        g.raw = t;
        generations.push_back(std::move(g));
    }
    std::sort(generations.begin(), generations.end(), [](const Generation& a, const Generation& b) {
        return a.number > b.number;
    });
    return generations;
}

static std::optional<int> parse_generation_number_from_name(const std::string& name_in) {
    std::string name = name_in;
    // trim trailing slashes
    while (!name.empty() && name.back() == '/') name.pop_back();
    // take basename if a path was passed
    if (name.find('/') != std::string::npos) {
        name = std::filesystem::path(name).filename().string();
    }
    const std::string prefix = "system-";
    const std::string suffix = "-link";
    if (name.rfind(prefix, 0) == 0 && name.size() > prefix.size() + suffix.size() &&
        name.substr(name.size() - suffix.size()) == suffix) {
        auto mid = name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
        char* endptr = nullptr;
        long n = std::strtol(mid.c_str(), &endptr, 10);
        if (endptr && *endptr == '\0') return static_cast<int>(n);
    }
    return std::nullopt;
}

static std::string resolve_link_target(const std::string& path) {
    std::error_code ec;
    auto p = std::filesystem::weakly_canonical(std::filesystem::path(path), ec);
    if (!ec) return p.string();
    auto r = run_command_capture({"readlink", "-f", path});
    if (r.exit_code == 0) return trim(r.output);
    return {};
}

static std::optional<int> detect_active_generation_number(const std::string& profile,
                                                         const std::vector<Generation>& generations) {
    // /nix/var/nix/profiles/system is usually a symlink to system-<N>-link
    std::error_code ec;
    auto target = std::filesystem::read_symlink(profile, ec);
    if (!ec) {
        std::string name = target.filename().string();
        if (name.empty()) name = target.string();
        if (auto n = parse_generation_number_from_name(name)) return n;
        if (auto n2 = parse_generation_number_from_name(target.string())) return n2;
    }

    // Fallback: readlink without -f (keeps symlink name like system-123-link)
    auto r = run_command_capture({"readlink", profile});
    if (r.exit_code == 0) {
        if (auto n = parse_generation_number_from_name(trim(r.output))) return n;
    }

    // Terugval: Vergelijk resultaat van aangetroffen doel profiel en elke generatie link.
    const std::string profile_target = resolve_link_target(profile);
    if (!profile_target.empty()) {
        for (const auto& g : generations) {
            std::string candidate = profile + "-" + std::to_string(g.number) + "-link";
            if (!std::filesystem::exists(candidate)) continue;
            if (resolve_link_target(candidate) == profile_target) return g.number;
        }
    }

    return std::nullopt;
}

static void mark_active_generation(std::vector<Generation>& generations, const std::string& profile) {
    auto active = detect_active_generation_number(profile, generations);
    if (!active.has_value()) return;

    // Alleen overschrijven als er een actieve generatie in de lijst is aangetroffen.
    bool found = false;
    for (const auto& g : generations) {
        if (g.number == *active) { found = true; break; }
    }
    if (!found) return;

    for (auto& g : generations) {
        g.current = (g.number == *active);
    }
}

std::vector<Generation> load_generations(std::string& error_out) {
    const std::string profile = "/nix/var/nix/profiles/system";
    auto r = run_command_capture({"nix-env", "--list-generations", "--profile", profile});
    if (r.exit_code == 0) {
        error_out.clear();
        auto generations = parse_nix_env_generations(r.output);
        bool has_current = false;
        for (const auto& g : generations) if (g.current) { has_current = true; break; }
        // Gebruik profiel-symlink als fallback als parser de huidige generatie niet markeert.
        if (!has_current) mark_active_generation(generations, profile);
        return generations;
    }

    auto r2 = run_command_capture({"nixos-rebuild", "list-generations"});
    if (r2.exit_code == 0) {
        error_out.clear();
        auto generations = parse_nixos_rebuild_generations(r2.output);
        bool has_current = false;
        for (const auto& g : generations) if (g.current) { has_current = true; break; }
        if (!has_current) mark_active_generation(generations, profile);
        return generations;
    }

    error_out = trim(r.error);
    if (error_out.empty()) error_out = trim(r2.error);
    if (error_out.empty()) error_out = "Kon generaties niet ophalen.";
    return {};
}

std::string get_nixos_version() {
    auto r = run_command_capture({"nixos-version"});
    if (r.exit_code == 0) {
        std::string v = trim(r.output);
        if (!v.empty()) return v;
    }

    auto osr = run_command_capture({"sh", "-c", ". /etc/os-release 2>/dev/null && printf '%s' \"${PRETTY_NAME:-${NAME:-}} ${VERSION:-}\""});
    if (osr.exit_code == 0) {
        std::string v = trim(osr.output);
        if (!v.empty()) return v;
    }

    return "Onbekend (nixos-version niet gevonden)";
}
