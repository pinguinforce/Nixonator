#include "app_i18n.hpp"
#include "utils.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

namespace {

std::string trim_impl(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

} // namespace

std::string trim(const std::string& s) { return trim_impl(s); }

std::vector<std::string> split_ws(const std::string& s) {
    std::istringstream iss(s);
    std::vector<std::string> parts;
    std::string token;
    while (iss >> token) parts.push_back(token);
    return parts;
}

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

std::string shell_quote(const std::string& s) {
    if (s.empty()) return "''";
    bool safe = true;
    for (char c : s) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) ||
              c == '@' || c == '%' || c == '_' || c == '+' || c == '=' ||
              c == ':' || c == ',' || c == '.' || c == '/' || c == '#' || c == '-')) {
            safe = false;
            break;
        }
    }
    if (safe) return s;
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\"'\"'";
        else out += c;
    }
    out += "'";
    return out;
}

std::string join_command(const std::vector<std::string>& cmd) {
    std::ostringstream oss;
    for (size_t i = 0; i < cmd.size(); ++i) {
        if (i) oss << ' ';
        oss << shell_quote(cmd[i]);
    }
    return oss.str();
}

std::string find_program(const std::string& name) {
    const char* path_env = std::getenv("PATH");
    if (!path_env) return {};
    std::string path = path_env;
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find(':', start);
        if (end == std::string::npos) end = path.size();
        std::string dir = path.substr(start, end - start);
        if (dir.empty()) dir = ".";
        std::string candidate = dir + "/" + name;
        if (::access(candidate.c_str(), X_OK) == 0) return candidate;
        if (end == path.size()) break;
        start = end + 1;
    }
    return {};
}

CommandResult run_command_capture(const std::vector<std::string>& cmd) {
    CommandResult result;
    if (cmd.empty()) {
        result.exit_code = 127;
        result.error = "Leeg commando";
        return result;
    }

    std::vector<char*> argv;
    argv.reserve(cmd.size() + 1);
    for (const auto& s : cmd) argv.push_back(const_cast<char*>(s.c_str()));
    argv.push_back(nullptr);

    gchar* std_out = nullptr;
    gchar* std_err = nullptr;
    gint exit_status = 0;
    GError* error = nullptr;

    gboolean ok = g_spawn_sync(
        nullptr, argv.data(), nullptr,
        static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH),
        nullptr, nullptr, &std_out, &std_err, &exit_status, &error);

    if (!ok) {
        result.exit_code = 127;
        result.error = error ? error->message : "Kon commando niet starten";
        if (error) g_error_free(error);
        if (std_out) g_free(std_out);
        if (std_err) g_free(std_err);
        return result;
    }

    if (std_out) { result.output = std_out; g_free(std_out); }
    if (std_err) { result.error = std_err; g_free(std_err); }

    if (WIFEXITED(exit_status)) result.exit_code = WEXITSTATUS(exit_status);
    else if (WIFSIGNALED(exit_status)) result.exit_code = 128 + WTERMSIG(exit_status);
    else result.exit_code = exit_status;

    if (error) g_error_free(error);
    return result;
}

CommandResult run_command_capture_with_stdin(const std::vector<std::string>& cmd, const std::string& stdin_data) {
    CommandResult result;
    if (cmd.empty()) {
        result.exit_code = 127;
        result.error = "Leeg commando";
        return result;
    }

    std::vector<char*> argv;
    argv.reserve(cmd.size() + 1);
    for (const auto& s : cmd) argv.push_back(const_cast<char*>(s.c_str()));
    argv.push_back(nullptr);

    GError* error = nullptr;
    GPid pid = 0;
    gint stdin_fd = -1;
    gint stdout_fd = -1;
    gint stderr_fd = -1;

    gboolean ok = g_spawn_async_with_pipes(
        nullptr, argv.data(), nullptr,
        static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD),
        nullptr, nullptr, &pid, &stdin_fd, &stdout_fd, &stderr_fd, &error);

    if (!ok) {
        result.exit_code = 127;
        result.error = error ? error->message : "Kon commando niet starten";
        if (error) g_error_free(error);
        return result;
    }

    if (stdin_fd >= 0) {
        const char* data = stdin_data.data();
        ssize_t remaining = static_cast<ssize_t>(stdin_data.size());
        while (remaining > 0) {
            ssize_t written = ::write(stdin_fd, data, static_cast<size_t>(remaining));
            if (written < 0) {
                if (errno == EINTR) continue;
                break;
            }
            remaining -= written;
            data += written;
        }
        ::close(stdin_fd);
    }

    auto read_all_fd = [](int fd) -> std::string {
        if (fd < 0) return {};
        std::string out;
        char buf[4096];
        while (true) {
            ssize_t n = ::read(fd, buf, sizeof(buf));
            if (n > 0) out.append(buf, buf + n);
            else if (n < 0 && errno == EINTR) continue;
            else break;
        }
        ::close(fd);
        return out;
    };

    result.output = read_all_fd(stdout_fd);
    result.error = read_all_fd(stderr_fd);

    int status = 0;
    if (::waitpid(pid, &status, 0) < 0) {
        result.exit_code = 1;
        if (result.error.empty()) result.error = "waitpid faalde";
    } else if (WIFEXITED(status)) {
        result.exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.exit_code = 128 + WTERMSIG(status);
    } else {
        result.exit_code = status;
    }

    g_spawn_close_pid(pid);
    if (error) g_error_free(error);
    return result;
}

CommandResult run_command_with_optional_sudo_password(const std::vector<std::string>& cmd, const std::string& sudo_password) {
    if (sudo_password.empty()) return run_command_capture(cmd);
    std::string pw = sudo_password;
    if (pw.empty() || pw.back() != '\n') pw += "\n";
    return run_command_capture_with_stdin(cmd, pw);
}

std::string get_sudo_program() {
    auto p = find_program("sudo");
    if (!p.empty()) return p;
    if (::access("/run/wrappers/bin/sudo", X_OK) == 0) return "/run/wrappers/bin/sudo";
    return "sudo";
}

std::vector<std::string> wrap_sudo_cmd(const std::vector<std::string>& cmd, bool use_password_stdin, bool non_interactive) {
    std::vector<std::string> full;
    full.push_back(get_sudo_program());
    if (use_password_stdin) {
        full.push_back("-S");
        full.push_back("-p");
        full.push_back("");
    } else if (non_interactive) {
        full.push_back("-n");
    }
    for (const auto& p : cmd) full.push_back(p);
    return full;
}

bool sudo_password_needed() {
    if (::geteuid() == 0) return false;
    // Gebruik 'true' i.p.v. '-v': werkt breder (ook met sudo-rs/wrappers) en vereist geen timestamp-update.
    auto r = run_command_capture({get_sudo_program(), "-n", "true"});
    return r.exit_code != 0;
}

bool prompt_password_dialog(Gtk::Window& parent, std::string& password, const std::string& title) {
    Gtk::Dialog dialog(title, parent, true);
    dialog.add_button(tr("Annuleren", "Cancel"), Gtk::RESPONSE_CANCEL);
    dialog.add_button("OK", Gtk::RESPONSE_OK);
    dialog.set_default_response(Gtk::RESPONSE_OK);
    dialog.set_default_size(420, -1);

    auto* area = dialog.get_content_area();
    area->set_spacing(8);
    area->set_border_width(10);

    auto* label = Gtk::manage(new Gtk::Label(tr("Voer je sudo-wachtwoord in om door te gaan:", "Enter your sudo password to continue:")));
    label->set_xalign(0.0f);
    label->set_line_wrap(true);
    area->pack_start(*label, Gtk::PACK_SHRINK);

    Gtk::Entry entry;
    entry.set_visibility(false);
    entry.set_invisible_char('*');
    entry.set_activates_default(true);
    entry.set_placeholder_text(tr("Sudo-wachtwoord", "Sudo password"));
    area->pack_start(entry, Gtk::PACK_SHRINK);

    auto* note = Gtk::manage(new Gtk::Label(tr("Het wachtwoord wordt alleen via stdin aan sudo doorgegeven en niet gelogd.", "The password is only passed to sudo via stdin and is not logged.")));
    note->set_xalign(0.0f);
    note->set_line_wrap(true);
    note->get_style_context()->add_class("dim-label");
    area->pack_start(*note, Gtk::PACK_SHRINK);

    dialog.show_all_children();
    const int response = dialog.run();
    if (response != Gtk::RESPONSE_OK) return false;
    password = static_cast<std::string>(entry.get_text());
    return true;
}

std::string read_file_contents(const std::string& path, std::string& error) {
    std::ifstream in(path, std::ios::in | std::ios::binary);
    if (!in) {
        error = "Kon bestand niet openen: " + path;
        return {};
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (!in.good() && !in.eof()) {
        error = "Fout bij lezen van bestand: " + path;
        return {};
    }
    error.clear();
    return ss.str();
}
