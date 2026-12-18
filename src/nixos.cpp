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

        // nixos-rebuild list-generations formaat:
        //   Generation  Build-date  NixOS version  Kernel  Configuration Revision  Specialisation  Current
        //   3           2026-12-14  21:44:15       26.11... 7.3.8   Unknown               []              True
        // Let op: de "Build-date"-kolom bestaat uit twee tokens (datum + tijd), dus:
        //   [0]=nummer [1]=datum [2]=tijd [3]=NixOS versie+hash [4]=kernel ... [laatste]=Current True/False
        if (parts.size() >= 2) g.date = parts[1];
        if (parts.size() >= 3) g.time = parts[2];
        if (to_lower(g.time) == "current") g.time.clear();
        if (parts.size() >= 4) g.current_version = parts[3]; // versienummer + hash
        if (parts.size() >= 5 && to_lower(parts[4]) != "unknown") {
            g.kernel = parts[4];
        }

        // "Current" kolom (nieuw formaat): expliciete True/False token (laatste kolom).
        g.current = false;
        bool saw_bool = false;
        for (const auto& p : parts) {
            const std::string lp = to_lower(p);
            if (lp == "true") { g.current = true; saw_bool = true; break; }
            if (lp == "false") { g.current = false; saw_bool = true; break; }
        }
        // Oud formaat / andere markering.
        if (!saw_bool) {
            g.current = contains(lower, "(current)") || contains(lower, "(huidig)") || lower == "current";
        }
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
    const bool found = std::any_of(generations.begin(), generations.end(),
                                   [active](const Generation& g) { return g.number == *active; });
    if (!found) return;

    for (auto& g : generations) {
        g.current = (g.number == *active);
    }
}

static std::string detect_generation_kernel_version(int number, const std::string& profile) {
    // Probeer kernelversie uit de generatie-link te bepalen (best effort).
    const std::string gen_link = profile + "-" + std::to_string(number) + "-link";
    auto r = run_command_capture({"sh", "-c",
        "p=" + shell_quote(gen_link) + "; "
        "if [ -e \"$p/kernel-version\" ]; then tr -d '\\n' < \"$p/kernel-version\"; "
        "elif [ -e \"$p/kernel-modules/lib/modules\" ]; then ls -1 \"$p/kernel-modules/lib/modules\" 2>/dev/null | head -n1 | tr -d '\\n'; "
        "else bz=$(readlink -f \"$p/kernel\" 2>/dev/null || true); "
        "if [ -n \"$bz\" ]; then bn=$(basename \"$bz\"); echo \"${bn#*linux-}\" | sed 's/-bzImage.*$//' | tr -d '\\n'; fi; fi"});
    if (r.exit_code == 0) {
        std::string v = trim(r.output);
        // neem eerste regel
        auto nl = v.find('\n');
        if (nl != std::string::npos) v = trim(v.substr(0, nl));
        if (!v.empty()) return v;
    }
    return {};
}

static void apply_nixos_rebuild_metadata(std::vector<Generation>& generations,
                                         const std::vector<Generation>& meta) {
    if (meta.empty()) return;
    for (auto& g : generations) {
        for (const auto& m : meta) {
            if (m.number != g.number) continue;
            // NixOS-versie + hash (uit de "NixOS version"-kolom) voor de "Huidige"-kolom.
            if (!m.current_version.empty()) g.current_version = m.current_version;
            if (g.kernel.empty() && !m.kernel.empty() && to_lower(m.kernel) != "unknown") {
                g.kernel = m.kernel;
            }
            // Current-status: nixos-rebuild heeft een expliciete True/False-kolom en is leidend.
            g.current = m.current;
            break;
        }
    }
}

static void merge_nixos_rebuild_metadata(std::vector<Generation>& generations, const std::string& output) {
    // De build-date van nixos-rebuild kan afwijken van nix-env; daarom NIET als datumbron gebruiken.
    apply_nixos_rebuild_metadata(generations, parse_nixos_rebuild_generations(output));
}

static void merge_nixos_rebuild_metadata(std::vector<Generation>& generations) {
    // Haal optioneel extra metadata op uit `nixos-rebuild list-generations` (kernel/current-kolom).
    auto r = run_command_capture({"nixos-rebuild", "list-generations"});
    if (r.exit_code != 0) return;
    merge_nixos_rebuild_metadata(generations, r.output);
}

static void merge_nix_env_dates(std::vector<Generation>& generations, const std::string& profile) {
    // Gebruik nix-env datums als autoritatieve bouwdatumbron (komt overeen met wat gebruiker verwacht).
    // nixos-rebuild list-generations kan andere "Build-date" tonen.
    auto r = run_command_capture({"nix-env", "--list-generations", "--profile", profile});
    if (r.exit_code != 0) return;
    auto meta = parse_nix_env_generations(r.output);
    if (meta.empty()) return;
    for (auto& g : generations) {
        for (const auto& m : meta) {
            if (m.number != g.number) continue;
            std::string parsed = m.date;
            if (!m.date.empty() && !m.time.empty()) parsed = m.date + " " + m.time;
            else if (parsed.empty()) parsed = m.time;
            if (!parsed.empty()) {
                g.date = parsed;
                g.time.clear(); // datum bevat al tijd; voorkom dubbele tijd bij normalisatie
            }
            if (m.current) g.current = true;
            break;
        }
    }
}

static void enrich_generations(std::vector<Generation>& generations, const std::string& profile,
                               bool source_is_nixos_rebuild, const std::string* rebuild_output = nullptr) {
    // Optioneel kernel/current verrijken vanuit nixos-rebuild list-generations.
    // Bij de fallback-route is die uitvoer al opgehaald; herhaal de commando niet.
    if (rebuild_output) merge_nixos_rebuild_metadata(generations, *rebuild_output);
    else merge_nixos_rebuild_metadata(generations);
    // Als de lijst uit nixos-rebuild kwam, overschrijf build-date met nix-env datum (betrouwbaarder voor de gebruiker).
    if (source_is_nixos_rebuild) {
        merge_nix_env_dates(generations, profile);
    }

    for (auto& g : generations) {
        // Bouwdatum normaliseren (datum + tijd).
        std::string parsed = g.date;
        if (!g.date.empty() && !g.time.empty()) parsed = g.date + " " + g.time;
        else if (parsed.empty()) parsed = g.time;

        // Gebruik NIET de symlink-mtime als bouwdatum.
        g.date = parsed;
        g.time.clear();

        // Kernel: gebruik parser/merge-resultaat; val terug op detectie vanuit generatie-link.
        if (g.kernel.empty() || to_lower(g.kernel) == "unknown") {
            const std::string detected = detect_generation_kernel_version(g.number, profile);
            if (!detected.empty()) g.kernel = detected;
        }
        if (g.kernel.empty()) g.kernel = "Unknown"; // toon dezelfde waarde als nixos-rebuild wanneer onbekend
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
        enrich_generations(generations, profile, false);
        return generations;
    }

    auto r2 = run_command_capture({"nixos-rebuild", "list-generations"});
    if (r2.exit_code == 0) {
        error_out.clear();
        auto generations = parse_nixos_rebuild_generations(r2.output);
        bool has_current = false;
        for (const auto& g : generations) if (g.current) { has_current = true; break; }
        if (!has_current) mark_active_generation(generations, profile);
        enrich_generations(generations, profile, true, &r2.output);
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
