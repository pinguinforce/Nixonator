#pragma once

#include "app_i18n.hpp"
#include "gpl3.h"
#include "utils.hpp"

#include <gtkmm.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <regex>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <vector>

class ConfigEditorWindow : public Gtk::Window {
public:
    static int& shared_font_size_pt() {
        static int size = 16;
        return size;
    }
    static std::string& shared_font_family() {
        static std::string family = "Monospace";
        return family;
    }
    static int& shared_window_width() {
        static int w = 1000;
        return w;
    }
    static int& shared_window_height() {
        static int h = 700;
        return h;
    }

    ConfigEditorWindow(Gtk::Window& parent, const std::string& path, const std::string& content, bool editable)
        : Gtk::Window(), parent_(parent), path_(path), editable_(editable) {
        set_title(std::string(editable_ ? tr("Bewerken: ", "Edit: ") : tr("Bekijken: ", "View: ")) + path_);
        set_transient_for(parent_);
        set_modal(false);
        set_default_size(shared_window_width(), shared_window_height());
        set_border_width(8);

        add(root_);
        root_.pack_start(toolbar_, Gtk::PACK_SHRINK);
        root_.pack_start(scrolled_, Gtk::PACK_EXPAND_WIDGET);
        root_.pack_start(status_, Gtk::PACK_SHRINK);

        auto* path_label = Gtk::manage(new Gtk::Label(path_));
        path_label->set_xalign(0.0f);
        path_label->set_ellipsize(Pango::ELLIPSIZE_MIDDLE);
        toolbar_.pack_start(*path_label, Gtk::PACK_EXPAND_WIDGET);

        save_button_.set_label(tr("Opslaan", "Save"));
        save_button_.get_style_context()->add_class("suggested-action");
        save_button_.set_sensitive(editable_);
        save_button_.signal_clicked().connect(sigc::mem_fun(*this, &ConfigEditorWindow::on_save));
        toolbar_.pack_start(save_button_, Gtk::PACK_SHRINK);

        auto* reload_button = Gtk::manage(new Gtk::Button(tr("Herladen", "Reload")));
        reload_button->signal_clicked().connect(sigc::mem_fun(*this, &ConfigEditorWindow::on_reload));
        toolbar_.pack_start(*reload_button, Gtk::PACK_SHRINK);

        auto* close_button = Gtk::manage(new Gtk::Button(tr("Sluiten", "Close")));
        close_button->signal_clicked().connect([this]() { hide(); });
        toolbar_.pack_start(*close_button, Gtk::PACK_SHRINK);

        buffer_ = Gtk::TextBuffer::create();
        view_.set_buffer(buffer_);
        view_.set_monospace(true);
        view_.set_editable(editable_);
        view_.set_cursor_visible(editable_);
        view_.set_wrap_mode(Gtk::WRAP_NONE);
        view_.set_left_margin(8);
        view_.set_right_margin(8);
        view_.set_top_margin(8);
        view_.set_bottom_margin(8);

        scrolled_.add(view_);
        scrolled_.set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);

        setup_nvim_style_tags();
        buffer_->set_text(content);
        apply_nix_highlighting();
        buffer_->set_modified(false);

        buffer_->signal_changed().connect([this]() {
            if (highlight_idle_.connected()) return;
            highlight_idle_ = Glib::signal_idle().connect([this]() {
                apply_nix_highlighting();
                highlight_idle_.disconnect();
                return false;
            });
            update_status();
        });

        status_.set_xalign(0.0f);
        apply_editor_font();
        update_status();
        signal_configure_event().connect(sigc::mem_fun(*this, &ConfigEditorWindow::on_configure), false);
        signal_hide().connect(sigc::mem_fun(*this, &ConfigEditorWindow::on_hide_window));
        show_all_children();
    }

    void apply_editor_font() {
        std::string family = shared_font_family();
        Pango::FontDescription font;
        if (!family.empty()) {
            font.set_family(family); // alleen door gebruiker gekozen/geïnstalleerd font
        }
        int size = shared_font_size_pt();
        if (size < 8) size = 8;
        if (size > 36) size = 36;
        font.set_size(size * Pango::SCALE);
        view_.override_font(font);
    }

    void load_content(const std::string& content) {
        buffer_->set_text(content);
        apply_nix_highlighting();
        buffer_->set_modified(false);
        update_status();
    }

private:
    Gtk::Window& parent_;
    std::string path_;
    bool editable_ = false;

    Gtk::Box root_{Gtk::ORIENTATION_VERTICAL, 6};
    Gtk::Box toolbar_{Gtk::ORIENTATION_HORIZONTAL, 6};
    Gtk::ScrolledWindow scrolled_;
    Gtk::TextView view_;
    Glib::RefPtr<Gtk::TextBuffer> buffer_;
    Gtk::Button save_button_;
    Gtk::Label status_;
    sigc::connection highlight_idle_;
    std::function<void(int,int)> on_window_size_changed_;

    bool on_configure(GdkEventConfigure*) {
        int w = 0, h = 0;
        get_size(w, h);
        if (w >= 500 && h >= 300) {
            shared_window_width() = w;
            shared_window_height() = h;
        }
        return false;
    }

    void on_hide_window() {
        int w = 0, h = 0;
        get_size(w, h);
        if (w >= 500 && h >= 300) {
            shared_window_width() = w;
            shared_window_height() = h;
        }
        if (on_window_size_changed_) on_window_size_changed_(shared_window_width(), shared_window_height());
    }

public:
    void set_window_size_save_callback(std::function<void(int,int)> cb) {
        on_window_size_changed_ = std::move(cb);
    }

private:
    void setup_nvim_style_tags() {
        // Neovim-ish dark palette
        Gdk::RGBA bg; bg.set("#1e1e2e");
        Gdk::RGBA fg; fg.set("#cdd6f4");
        view_.override_background_color(bg);
        view_.override_color(fg);

        auto make_tag = [&](const char* name, const char* fg_color, bool bold=false, bool italic=false) {
            auto tag = buffer_->create_tag(name);
            if (fg_color && *fg_color) tag->property_foreground() = fg_color;
            if (bold) tag->property_weight() = Pango::WEIGHT_BOLD;
            if (italic) tag->property_style() = Pango::STYLE_ITALIC;
            return tag;
        };

        make_tag("keyword", "#cba6f7", true, false);    // purple
        make_tag("string", "#a6e3a1", false, false);    // green
        make_tag("comment", "#6c7086", false, true);    // gray italic
        make_tag("number", "#fab387", false, false);    // orange
        make_tag("bool", "#89b4fa", true, false);       // blue
        make_tag("path", "#f9e2af", false, false);      // yellow
        make_tag("attribute", "#89dceb", false, false); // cyan
        make_tag("brace", "#f38ba8", true, false);      // red/pink
    }

    void clear_highlighting() {
        buffer_->remove_all_tags(buffer_->begin(), buffer_->end());
    }

    static int byte_offset_to_char_offset(const std::string& s, size_t byte_offset) {
        size_t b = std::min(byte_offset, s.size());
        int chars = 0;
        size_t i = 0;
        while (i < b) {
            unsigned char c = static_cast<unsigned char>(s[i]);
            size_t len = 1;
            if ((c & 0x80) == 0x00) len = 1;
            else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) len = 2;
            else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) len = 3;
            else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) len = 4;
            if (i + len > b) break;
            i += len;
            ++chars;
        }
        return chars;
    }

    void apply_tag(const std::string& text, const std::string& tag, size_t start_byte, size_t end_byte) {
        if (end_byte <= start_byte) return;
        const int start_char = byte_offset_to_char_offset(text, start_byte);
        const int end_char = byte_offset_to_char_offset(text, end_byte);
        auto it1 = buffer_->get_iter_at_offset(start_char);
        auto it2 = buffer_->get_iter_at_offset(end_char);
        if (it1 == it2) return;
        buffer_->apply_tag_by_name(tag, it1, it2);
    }

    void apply_regex_tag(const std::string& text, const std::string& tag, const std::string& pattern) {
        try {
            std::regex re(pattern, std::regex::ECMAScript);
            for (std::sregex_iterator it(text.begin(), text.end(), re), end; it != end; ++it) {
                auto m = *it;
                apply_tag(text, tag, static_cast<size_t>(m.position()), static_cast<size_t>(m.position() + m.length()));
            }
        } catch (...) {
            // ignore invalid regex
        }
    }

    void apply_nix_highlighting() {
        if (!buffer_) return;
        clear_highlighting();
        const std::string text = buffer_->get_text();

        // Order matters: comments/strings first-ish, then keywords/numbers/attrs.
        // Strings
        apply_regex_tag(text, "string", "\"([^\"\\\\]|\\\\.)*\"");
        apply_regex_tag(text, "string", "''([^']|'[^'])*''");
        // Comments
        apply_regex_tag(text, "comment", "#[^\\n]*");
        apply_regex_tag(text, "comment", "/\\*([\\s\\S]*?)\\*/");
        // Keywords (Nix)
        apply_regex_tag(text, "keyword", "\\b(let|in|if|then|else|inherit|import|with|rec|assert|or)\\b");
        apply_regex_tag(text, "bool", "\\b(true|false|null)\\b");
        // Numbers
        apply_regex_tag(text, "number", "\\b[0-9]+(\\.[0-9]+)?\\b");
        // Attributes (left side before = or ;)
        apply_regex_tag(text, "attribute", "\\b[A-Za-z_][A-Za-z0-9_\\-]*(?=\\s*=)");
        // Paths / URLs-ish / angle paths
        apply_regex_tag(text, "path", "<[^>\\n]+>");
        apply_regex_tag(text, "path", "(\\./|/)[A-Za-z0-9._\\-\\/]+");
        // Braces
        apply_regex_tag(text, "brace", "[\\{\\}\\[\\]\\(\\)]");
    }

    void update_status() {
        std::ostringstream ss;
        ss << (editable_ ? tr("Bewerken", "Edit") : tr("Alleen-lezen", "Read-only"));
        if (buffer_->get_modified()) ss << tr(" • niet opgeslagen", " • unsaved");
        ss << " • " << path_;
        status_.set_text(ss.str());
        save_button_.set_sensitive(editable_ && buffer_->get_modified());
    }

    void on_reload() {
        std::string err;
        std::string content = read_file_contents(path_, err);
        if (!err.empty()) {
            Gtk::MessageDialog dialog(*this, tr("Kon bestand niet laden", "Could not load file"), false, Gtk::MESSAGE_ERROR, Gtk::BUTTONS_OK, true);
            dialog.set_secondary_text(err);
            dialog.run();
            return;
        }
        load_content(content);
    }

    void on_save() {
        if (!editable_) return;
        const std::string content = buffer_->get_text();

        // Schrijf atomair naar een exclusief tijdelijk bestand (geen symlink-race).
        std::string tmp_path;
        int fd = -1;
        {
            const std::string tmpl = "/tmp/nixonator-config-XXXXXX";
            std::vector<char> pathbuf(tmpl.begin(), tmpl.end());
            pathbuf.push_back('\0');
            fd = ::mkstemp(pathbuf.data());
            if (fd < 0) {
                Gtk::MessageDialog dialog(*this, tr("Opslaan mislukt", "Save failed"), false, Gtk::MESSAGE_ERROR, Gtk::BUTTONS_OK, true);
                dialog.set_secondary_text(tr("Kon tijdelijk bestand niet aanmaken: ", "Could not create temporary file: ") + Glib::ustring(std::strerror(errno)));
                dialog.run();
                return;
            }
            tmp_path = pathbuf.data();
            (void)::fchmod(fd, 0600);

            const char* data = content.data();
            size_t remaining = content.size();
            bool write_ok = true;
            while (remaining > 0) {
                const ssize_t written = ::write(fd, data, remaining);
                if (written < 0) {
                    if (errno == EINTR) continue;
                    write_ok = false;
                    break;
                }
                data += static_cast<size_t>(written);
                remaining -= static_cast<size_t>(written);
            }
            if (write_ok && ::fsync(fd) != 0) write_ok = false;
            if (::close(fd) != 0) write_ok = false;
            fd = -1;
            if (!write_ok) {
                ::unlink(tmp_path.c_str());
                Gtk::MessageDialog dialog(*this, tr("Opslaan mislukt", "Save failed"), false, Gtk::MESSAGE_ERROR, Gtk::BUTTONS_OK, true);
                dialog.set_secondary_text(tr("Kon tijdelijk bestand niet volledig schrijven.", "Could not fully write temporary file."));
                dialog.run();
                return;
            }
        }

        std::string password;
        bool needs_pw = sudo_password_needed();
        if (needs_pw) {
            if (!prompt_password_dialog(*this, password, tr("Sudo-wachtwoord voor opslaan", "Sudo password to save"))) {
                ::unlink(tmp_path.c_str());
                secure_clear_string(password);
                return;
            }
        }

        // install -m 644 tmp target
        std::vector<std::string> base = {"/run/current-system/sw/bin/install", "-m", "644", tmp_path, path_};
        // fallback to plain install in PATH
        if (::access("/run/current-system/sw/bin/install", X_OK) != 0) {
            auto inst = find_program("install");
            base[0] = inst.empty() ? "install" : inst;
        }
        auto cmd = wrap_sudo_cmd(base, needs_pw, !needs_pw);
        auto result = run_command_with_optional_sudo_password(cmd, needs_pw ? password : "");
        secure_clear_string(password);

        ::unlink(tmp_path.c_str());

        if (result.exit_code != 0) {
            Gtk::MessageDialog dialog(*this, tr("Opslaan mislukt", "Save failed"), false, Gtk::MESSAGE_ERROR, Gtk::BUTTONS_OK, true);
            std::string msg = trim(result.error);
            if (msg.empty()) msg = trim(result.output);
            if (msg.empty()) msg = tr("Onbekende fout (exit code ", "Unknown error (exit code ") + std::to_string(result.exit_code) + ")";
            dialog.set_secondary_text(msg);
            dialog.run();
            return;
        }

        buffer_->set_modified(false);
        update_status();
        Gtk::MessageDialog ok(*this, tr("Opgeslagen", "Saved"), false, Gtk::MESSAGE_INFO, Gtk::BUTTONS_OK, true);
        ok.set_secondary_text(tr("Configuratie opgeslagen naar:\n", "Configuration saved to:\n") + path_);
        ok.run();
    }
};
