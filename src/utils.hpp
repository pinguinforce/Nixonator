#pragma once

#include <gtkmm.h>

#include <string>
#include <vector>

// Zero's a string's buffer before clearing it (best effort).
void secure_clear_string(std::string& s);

struct CommandResult {
    int exit_code = -1;
    std::string output;
    std::string error;
};

std::string trim(const std::string& s);
std::vector<std::string> split_ws(const std::string& s);
std::string to_lower(std::string s);
bool contains(const std::string& haystack, const std::string& needle);
std::string shell_quote(const std::string& s);
std::string join_command(const std::vector<std::string>& cmd);
std::string find_program(const std::string& name);

CommandResult run_command_capture(const std::vector<std::string>& cmd);
CommandResult run_command_capture_with_stdin(const std::vector<std::string>& cmd, const std::string& stdin_data);
CommandResult run_command_with_optional_sudo_password(const std::vector<std::string>& cmd, const std::string& sudo_password);

std::string get_sudo_program();
std::vector<std::string> wrap_sudo_cmd(const std::vector<std::string>& cmd, bool use_password_stdin, bool non_interactive);
bool sudo_password_needed();
bool prompt_password_dialog(Gtk::Window& parent, std::string& password, const std::string& title = "Beheerderswachtwoord");

std::string read_file_contents(const std::string& path, std::string& error);
