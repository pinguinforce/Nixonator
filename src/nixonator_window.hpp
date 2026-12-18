#pragma once

#include "app_i18n.hpp"
#include "config_editor_window.hpp"
#include "gpl3.h"
#include "nixos.hpp"
#include "utils.hpp"

#include <gtkmm.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <sys/stat.h>

#include <chrono>
#include <climits>
#include <signal.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <atomic>
#include <mutex>
#include <unistd.h>

class NixonatorWindow : public Gtk::ApplicationWindow {
public:
    NixonatorWindow() {
        set_title("Nixonator");
        set_default_size(980, 700);
        set_border_width(10);

        auto settings = Gtk::Settings::get_default();
        if (settings) {
            system_prefers_dark_ = settings->property_gtk_application_prefer_dark_theme().get_value();
            theme_notify_conn_ = settings->property_gtk_application_prefer_dark_theme().signal_changed().connect(
                sigc::mem_fun(*this, &NixonatorWindow::on_system_theme_changed));
        }

        build_ui();
        load_app_config();
        apply_settings_to_ui();
        suppress_settings_save_ = false;
        ensure_app_config_exists();
        update_rebuild_command_preview();
        update_cleanup_command_preview();
        apply_theme_mode();
        stats_dispatcher_.connect(sigc::mem_fun(*this, &NixonatorWindow::apply_statistics_snapshot));
        refresh_generations();
    }

    ~NixonatorWindow() override {
        stats_shutting_down_.store(true);
        if (stats_thread_.joinable()) stats_thread_.join();
        // Bewaar actuele venstergrootte bij afsluiten (zonder foutmeldingen).
        int w = 0, h = 0;
        get_size(w, h);
        if (w >= 640 && h >= 480) {
            saved_window_width_ = w;
            saved_window_height_ = h;
        }
        save_app_config();
        stop_running_process();
    }

private:
    class GenerationsColumns : public Gtk::TreeModel::ColumnRecord {
    public:
        GenerationsColumns() {
            add(number);
            add(date);
            add(current_version);
            add(kernel);
            add(status);
            add(weight);
        }
        Gtk::TreeModelColumn<int> number;
        Gtk::TreeModelColumn<Glib::ustring> date;            // Bouwdatum (nix-env)
        Gtk::TreeModelColumn<Glib::ustring> current_version; // Huidige (versie + hash uit nixos-rebuild)
        Gtk::TreeModelColumn<Glib::ustring> kernel;          // Kernelversie
        Gtk::TreeModelColumn<Glib::ustring> status;          // Actief / Opgeslagen
        Gtk::TreeModelColumn<int> weight;
    };

    // Zelfgetekende grafieken: geen icon-thema-afhankelijkheid.
    class StatChart : public Gtk::DrawingArea {
    public:
        enum class Kind { Storage, Bars, Gauge, Clock };

        explicit StatChart(Kind kind, double accent_r = 0.21, double accent_g = 0.52, double accent_b = 0.88)
            : kind_(kind), accent_r_(accent_r), accent_g_(accent_g), accent_b_(accent_b) {
            set_hexpand(true);
            set_vexpand(true);
            set_size_request(140, 90);
            signal_draw().connect(sigc::mem_fun(*this, &StatChart::on_draw));
        }

        void set_fraction(double value) {
            fraction_ = std::max(0.0, std::min(1.0, value));
            queue_draw();
        }

        void set_count(int count) {
            count_ = std::max(0, count);
            queue_draw();
        }

        void set_show_percent(bool show) {
            show_percent_ = show;
            queue_draw();
        }

        void set_time_text(const Glib::ustring& text) {
            int h = 0, m = 0, s = 0;
            char colon1 = 0, colon2 = 0;
            std::string time_part(text.c_str());
            const auto space = time_part.find_last_of(' ');
            if (space != std::string::npos) time_part = time_part.substr(space + 1);
            std::istringstream ss(time_part);
            if (ss >> h >> colon1 >> m >> colon2 >> s) {
                hour_ = std::max(0, std::min(23, h));
                minute_ = std::max(0, std::min(59, m));
                second_ = std::max(0, std::min(59, s));
            } else {
                hour_ = minute_ = second_ = 0;
            }
            queue_draw();
        }

    private:
        bool on_draw(const Cairo::RefPtr<Cairo::Context>& cr) {
            const int w = get_allocated_width();
            const int h = get_allocated_height();
            if (w <= 0 || h <= 0) return false;

            const Gdk::RGBA fg = get_style_context()->get_color();
            const double br = fg.get_red(), bg = fg.get_green(), bb = fg.get_blue();
            switch (kind_) {
                case Kind::Storage: draw_storage(cr, w, h, br, bg, bb); break;
                case Kind::Bars: draw_bars(cr, w, h, br, bg, bb); break;
                case Kind::Gauge: draw_gauge(cr, w, h, br, bg, bb); break;
                case Kind::Clock: draw_clock(cr, w, h, br, bg, bb); break;
            }
            return false;
        }

        void draw_gauge(const Cairo::RefPtr<Cairo::Context>& cr, int w, int h, double br, double bg, double bb) {
            const double kPi = 3.14159265358979323846;
            const double cx = w / 2.0, cy = h / 2.0;
            const double radius = std::min(w, h) * 0.34;
            const double line = std::max(6.0, radius * 0.22);
            cr->save();
            cr->set_line_width(line);
            cr->set_line_cap(Cairo::LINE_CAP_ROUND);
            cr->set_source_rgba(br, bg, bb, 0.14);
            cr->arc(cx, cy, radius, -kPi / 2.0, 1.5 * kPi);
            cr->stroke();
            cr->set_source_rgba(accent_r_, accent_g_, accent_b_, 0.95);
            cr->arc(cx, cy, radius, -kPi / 2.0, -kPi / 2.0 + 2.0 * kPi * fraction_);
            cr->stroke();

            if (show_percent_) {
                std::ostringstream os;
                os << std::fixed << std::setprecision(0) << (fraction_ * 100.0) << "%";
                const std::string text = os.str();
                cr->set_source_rgba(br, bg, bb, 0.95);
                cr->select_font_face("Sans", Cairo::FONT_SLANT_NORMAL, Cairo::FONT_WEIGHT_BOLD);
                cr->set_font_size(std::max(10.0, radius * 0.42));
                Cairo::TextExtents extents;
                cr->get_text_extents(text, extents);
                cr->move_to(cx - extents.width / 2.0 - extents.x_bearing,
                            cy - extents.height / 2.0 - extents.y_bearing);
                cr->show_text(text);
            }
            cr->restore();
        }

        void draw_bars(const Cairo::RefPtr<Cairo::Context>& cr, int w, int h, double br, double bg, double bb) {
            const int bars = 8;
            const double gap = std::max(3.0, w * 0.012);
            const double bar_w = (w - gap * (bars - 1)) / bars;
            const int active = std::min(bars, count_);
            cr->save();
            for (int i = 0; i < bars; ++i) {
                const double frac = static_cast<double>(i + 1) / static_cast<double>(bars);
                const double bar_h = (h - 8.0) * frac;
                const bool on = i < active;
                cr->set_source_rgba(on ? accent_r_ : br, on ? accent_g_ : bg, on ? accent_b_ : bb, on ? 0.95 : 0.14);
                cr->rectangle(gap / 2.0 + i * (bar_w + gap), h - 4.0 - bar_h, bar_w, bar_h);
                cr->fill();
            }
            cr->restore();
        }

        void draw_storage(const Cairo::RefPtr<Cairo::Context>& cr, int w, int h, double br, double bg, double bb) {
            cr->save();
            for (int i = 0; i < 3; ++i) {
                const double bar_w = w * 0.72 * (1.0 - i * 0.16);
                const double bar_h = std::max(6.0, h * 0.09);
                const double y = h * 0.16 + i * (h * 0.18);
                cr->set_source_rgba(accent_r_, accent_g_, accent_b_, 0.30 + i * 0.20);
                cr->rectangle((w - bar_w) / 2.0, y, bar_w, bar_h);
                cr->fill();
            }
            const double bar_h = std::max(4.0, h * 0.055);
            const double y = h * 0.76;
            cr->set_source_rgba(br, bg, bb, 0.14);
            cr->rectangle(w * 0.10, y, w * 0.80, bar_h);
            cr->fill();
            cr->set_source_rgba(accent_r_, accent_g_, accent_b_, 0.95);
            cr->rectangle(w * 0.10, y, w * 0.80 * fraction_, bar_h);
            cr->fill();
            cr->restore();
        }

        void draw_clock(const Cairo::RefPtr<Cairo::Context>& cr, int w, int h, double br, double bg, double bb) {
            const double kPi = 3.14159265358979323846;
            const double cx = w / 2.0, cy = h / 2.0;
            const double radius = std::min(w, h) * 0.36;
            cr->save();
            cr->set_source_rgba(accent_r_, accent_g_, accent_b_, 0.16);
            cr->arc(cx, cy, radius, 0.0, 2.0 * kPi);
            cr->fill();
            cr->set_source_rgba(br, bg, bb, 0.30);
            cr->set_line_width(2.0);
            cr->arc(cx, cy, radius, 0.0, 2.0 * kPi);
            cr->stroke();

            for (int i = 0; i < 12; ++i) {
                const double angle = i * kPi / 6.0 - kPi / 2.0;
                cr->set_source_rgba(br, bg, bb, 0.35);
                cr->set_line_width(1.5);
                cr->move_to(cx + std::cos(angle) * radius * 0.76, cy + std::sin(angle) * radius * 0.76);
                cr->line_to(cx + std::cos(angle) * radius * 0.90, cy + std::sin(angle) * radius * 0.90);
                cr->stroke();
            }

            const double hour_angle = ((hour_ % 12) + minute_ / 60.0) * kPi / 6.0 - kPi / 2.0;
            const double minute_angle = (minute_ + second_ / 60.0) * kPi / 30.0 - kPi / 2.0;
            cr->set_line_cap(Cairo::LINE_CAP_ROUND);
            cr->set_source_rgba(accent_r_, accent_g_, accent_b_, 0.95);
            cr->set_line_width(3.0);
            cr->move_to(cx, cy);
            cr->line_to(cx + std::cos(hour_angle) * radius * 0.45, cy + std::sin(hour_angle) * radius * 0.45);
            cr->stroke();
            cr->set_line_width(2.0);
            cr->move_to(cx, cy);
            cr->line_to(cx + std::cos(minute_angle) * radius * 0.65, cy + std::sin(minute_angle) * radius * 0.65);
            cr->stroke();
            cr->restore();
        }

        Kind kind_;
        double accent_r_, accent_g_, accent_b_;
        double fraction_ = 0.0;
        bool show_percent_ = false;
        int count_ = 0;
        int hour_ = 0, minute_ = 0, second_ = 0;
    };

    // UI
    Gtk::Box root_{Gtk::ORIENTATION_VERTICAL, 8};
    Gtk::Notebook main_notebook_;
    Gtk::Notebook system_notebook_;
    Gtk::HeaderBar* header_ = nullptr;
    Gtk::Button* header_refresh_btn_ = nullptr;

    // Settings tab
    Gtk::RadioButton theme_system_{"Meegaan met systeeminstellingen"};
    Gtk::RadioButton theme_light_{"Licht weergeven"};
    Gtk::RadioButton theme_dark_{"Donker weergeven"};
    bool system_prefers_dark_ = false;
    sigc::connection theme_notify_conn_;
    Gtk::ComboBoxText ui_font_combo_;
    Gtk::ComboBoxText ui_font_size_combo_;
    Gtk::ComboBoxText config_font_family_combo_;
    Gtk::ComboBoxText config_font_combo_;
    Gtk::Label config_font_size_label_;
    struct LanguageColumns : public Gtk::TreeModel::ColumnRecord {
        Gtk::TreeModelColumn<Glib::ustring> name;
        Gtk::TreeModelColumn<Glib::ustring> code;
        LanguageColumns() { add(name); add(code); }
    } language_columns_;
    Glib::RefPtr<Gtk::ListStore> language_store_;
    Gtk::TreeView language_tree_;
    Gtk::ScrolledWindow language_scroll_;
    Gtk::Label* settings_title_label_ = nullptr;
    Gtk::Frame* appearance_frame_ = nullptr;
    Gtk::Frame* font_frame_ = nullptr;
    Gtk::Frame* language_frame_ = nullptr;
    Gtk::Label* theme_hint_label_ = nullptr;
    Gtk::Label* language_hint_label_ = nullptr;
    Gtk::Label* font_current_label_ = nullptr;
    Gtk::Label* ui_font_label_ = nullptr;
    Gtk::Label* config_font_label_ = nullptr;
    Gtk::Button* apply_font_button_ = nullptr;
    Gtk::Button* apply_ui_font_button_ = nullptr;
    Gtk::Button* apply_language_button_ = nullptr;
    bool suppress_settings_save_ = true;
    int saved_window_width_ = 980;
    int saved_window_height_ = 700;
    std::string ui_font_family_ = "Sans";
    int ui_font_size_pt_ = 10;

    // Generations tab
    GenerationsColumns gen_columns_;
    Glib::RefPtr<Gtk::ListStore> gen_store_;
    Gtk::TreeView gen_tree_;
    Gtk::Label gen_count_label_;
    Gtk::Label current_version_label_;
    Gtk::Button generation_switch_button_{"Geselecteerde generatie switchen"};
    Gtk::Button generation_boot_button_{"Geselecteerde generatie booten"};
    Gtk::Button generation_delete_button_{"Geselecteerde generatie verwijderen"};
    Gtk::Label* generations_info_label_ = nullptr;
    Gtk::Label* generations_version_title_label_ = nullptr;
    Gtk::Button* generations_refresh_button_ = nullptr;
    Gtk::Label* generations_note_label_ = nullptr;

    // Statistics tab
    Gtk::Label* stats_title_label_ = nullptr;
    Gtk::Label* stats_subtitle_label_ = nullptr;
    std::vector<Gtk::Label*> stats_card_title_labels_;
    Gtk::Label* stats_nix_space_label_ = nullptr;
    Gtk::Label* stats_generation_count_label_ = nullptr;
    Gtk::Label* stats_memory_label_ = nullptr;
    Gtk::Label* stats_cpu_label_ = nullptr;
    Gtk::Label* stats_disk_label_ = nullptr;
    Gtk::Label* stats_updated_label_ = nullptr;
    StatChart* stats_nix_chart_ = nullptr;
    StatChart* stats_generation_chart_ = nullptr;
    StatChart* stats_memory_chart_ = nullptr;
    StatChart* stats_cpu_chart_ = nullptr;
    StatChart* stats_disk_chart_ = nullptr;
    StatChart* stats_updated_chart_ = nullptr;
    Gtk::Button* stats_refresh_button_ = nullptr;
    bool stats_loaded_ = false;
    Glib::Dispatcher stats_dispatcher_;
    std::atomic<bool> stats_refresh_running_{false};
    std::atomic<bool> stats_shutting_down_{false};
    std::thread stats_thread_;
    std::mutex stats_mutex_;
    struct StatisticsSnapshot {
        bool ok = false;
        size_t generation_count = 0;
        std::string nix_size;
        double nix_fraction = 0.0;
        bool memory_ok = false;
        unsigned long long mem_used_kib = 0;
        unsigned long long mem_total_kib = 0;
        double cpu_percent = -1.0;
        bool disk_ok = false;
        double disk_total = 0.0;
        double disk_used = 0.0;
        std::string updated_date;
        std::string updated_time;
    };
    StatisticsSnapshot stats_snapshot_;

    // Rebuild tab
    Gtk::RadioButton action_switch_{"switch (nu activeren)"};
    Gtk::RadioButton action_boot_{"boot (activeren bij herstart)"};
    Gtk::CheckButton opt_upgrade_{"--upgrade (kanalen/upstream bijwerken)"};
    Gtk::CheckButton opt_show_trace_{"--show-trace (meer foutdetails)"};
    Gtk::CheckButton opt_flake_{"Gebruik flake:"};
    Gtk::Entry flake_entry_;
    Gtk::Label cmd_preview_;
    Gtk::Button rebuild_button_{"Rebuild starten"};
    Gtk::Button build_reset_button_{"NixOS build-teller resetten"};
    Gtk::Button cancel_button_{"Stoppen"};
    Gtk::TextView output_view_;
    Glib::RefPtr<Gtk::TextBuffer> output_buffer_;
    Gtk::Label* rebuild_action_title_ = nullptr;
    Gtk::Frame* rebuild_options_frame_ = nullptr;
    Gtk::Label* rebuild_cmd_title_ = nullptr;
    Gtk::Label* rebuild_note_label_ = nullptr;
    Gtk::Frame* rebuild_cmd_frame_ = nullptr;
    Gtk::Label* rebuild_output_label_ = nullptr;
    Gtk::Frame* rebuild_output_frame_ = nullptr;
    Gtk::Button* rebuild_clear_button_ = nullptr;
    Gtk::Label* rebuild_bottom_note_label_ = nullptr;

    // Cleanup tab
    Gtk::RadioButton cleanup_gc_{"Garbage collection (ongebruikte store-paden opruimen)"};
    Gtk::RadioButton cleanup_gc_d_{"Garbage collection + oude generaties verwijderen (nix-collect-garbage -d)"};
    Gtk::RadioButton cleanup_optimise_{"Store optimaliseren (nix-store --optimise)"};
    Gtk::CheckButton cleanup_older_than_{"Alleen ouder dan verwijderen:"};
    Gtk::Entry cleanup_older_than_entry_;
    Gtk::CheckButton cleanup_use_sudo_{"Als root uitvoeren (sudo)"};
    Gtk::Label cleanup_cmd_preview_;
    Gtk::Button cleanup_button_{"Opschonen starten"};
    Gtk::Button cleanup_cancel_button_{"Stoppen"};
    Gtk::TextView cleanup_output_view_;
    Glib::RefPtr<Gtk::TextBuffer> cleanup_output_buffer_;
    Gtk::Label* cleanup_desc_label_ = nullptr;
    Gtk::Frame* cleanup_action_frame_ = nullptr;
    Gtk::Label* cleanup_cmd_title_ = nullptr;
    Gtk::Frame* cleanup_output_frame_ = nullptr;
    Gtk::Button* cleanup_clear_button_ = nullptr;
    Gtk::Label* cleanup_note_label_ = nullptr;

    // Config tab
    Gtk::Entry config_path_entry_;
    std::vector<std::unique_ptr<ConfigEditorWindow>> config_windows_;
    std::vector<std::unique_ptr<Gtk::Window>> info_windows_;
    Gtk::Label* config_desc_label_ = nullptr;
    Gtk::Label* config_path_label_ = nullptr;
    Gtk::Button* config_browse_button_ = nullptr;
    Gtk::Button* config_view_button_ = nullptr;
    Gtk::Button* config_edit_button_ = nullptr;
    Gtk::Button* config_new_button_ = nullptr;
    Gtk::Label* config_note_label_ = nullptr;

    // Info tab
    Gtk::Label* info_version_label_ = nullptr;
    Gtk::Label* info_author_label_ = nullptr;
    Gtk::Label* info_year_label_ = nullptr;
    Gtk::Label* info_email_label_ = nullptr;
    Gtk::Button* info_license_button_ = nullptr;
    Gtk::Frame* config_file_frame_ = nullptr;
    Gtk::Label* config_tip_label_ = nullptr;

    // Channels tab
    class ChannelsColumns : public Gtk::TreeModel::ColumnRecord {
    public:
        ChannelsColumns() { add(name); add(url); add(current); }
        Gtk::TreeModelColumn<Glib::ustring> name;
        Gtk::TreeModelColumn<Glib::ustring> url;
        Gtk::TreeModelColumn<Glib::ustring> current;
    };
    ChannelsColumns channels_columns_;
    Glib::RefPtr<Gtk::ListStore> channels_store_;
    Gtk::TreeView channels_tree_;
    Gtk::Entry channel_name_entry_;
    Gtk::Entry channel_url_entry_;
    Gtk::CheckButton channel_use_sudo_{"Als root uitvoeren (sudo) voor nix-channel (systeemkanalen)"};
    Gtk::Label channels_cmd_preview_;
    Gtk::Button channel_update_button_{"Kanaal updaten"};
    Gtk::Button channel_add_update_button_{"Toevoegen/wijzigen + updaten"};
    Gtk::Button channels_refresh_button_{"Lijst vernieuwen"};
    Gtk::Button channel_cancel_button_{"Stoppen"};
    Gtk::TextView channels_output_view_;
    Glib::RefPtr<Gtk::TextBuffer> channels_output_buffer_;
    Gtk::Label* channels_desc_label_ = nullptr;
    Gtk::Label* channels_name_label_ = nullptr;
    Gtk::Label* channels_url_label_ = nullptr;
    Gtk::Label* channels_cmd_title_ = nullptr;
    Gtk::Frame* channels_list_frame_ = nullptr;
    Gtk::Frame* channels_edit_frame_ = nullptr;
    Gtk::Frame* channels_output_frame_ = nullptr;
    Gtk::Label* channels_note_label_ = nullptr;
    Gtk::Button* channels_clear_button_ = nullptr;

    // Firewall tab
    Gtk::ComboBoxText firewall_protocol_combo_;
    Gtk::ComboBoxText firewall_icmp_type_combo_;
    Gtk::Entry firewall_port_entry_;
    Gtk::Entry firewall_ip_entry_;
    Gtk::Entry firewall_dst_ip_entry_;
    Gtk::CheckButton firewall_stateful_{"Stateful regel"};
    Gtk::ComboBoxText firewall_ctstate_combo_;
    Gtk::Button firewall_ctstate_add_button_{"Toevoegen"};
    Gtk::Button firewall_ctstate_clear_button_{"Wissen"};
    Gtk::Label firewall_ctstate_selected_label_;
    std::vector<std::string> firewall_selected_ctstates_;
    Gtk::CheckButton firewall_use_sudo_{"Als root uitvoeren (sudo)"};
    Gtk::Label firewall_cmd_preview_;
    Gtk::Button firewall_open_button_{"Poort openen"};
    Gtk::Button firewall_reset_button_{"Firewall resetten"};
    Gtk::Button firewall_help_button_{"Help"};
    Gtk::Button firewall_show_button_{"Regels tonen"};
    Gtk::Button firewall_apply_saved_button_{"Opgeslagen regels toepassen"};
    Gtk::Button firewall_cancel_button_{"Stoppen"};
    Gtk::TextView firewall_output_view_;
    Glib::RefPtr<Gtk::TextBuffer> firewall_output_buffer_;
    Gtk::Label* firewall_desc_label_ = nullptr;
    Gtk::Frame* firewall_action_frame_ = nullptr;
    Gtk::Label* firewall_protocol_label_ = nullptr;
    Gtk::Label* firewall_icmp_type_label_ = nullptr;
    Gtk::Label* firewall_port_label_ = nullptr;
    Gtk::Label* firewall_ip_label_ = nullptr;
    Gtk::Label* firewall_dst_ip_label_ = nullptr;
    Gtk::Label* firewall_ctstate_label_ = nullptr;
    Gtk::Label* firewall_cmd_title_ = nullptr;
    Gtk::Frame* firewall_output_frame_ = nullptr;
    Gtk::Label* firewall_note_label_ = nullptr;
    Gtk::Button* firewall_clear_button_ = nullptr;

    struct FirewallUserRule {
        std::string proto;   // tcp/udp/icmp
        std::string port;    // 1-65535 (tcp/udp only)
        std::string ip;      // optional source IP/CIDR
        std::string dst_ip;  // optional destination IP/CIDR
        bool stateful = false;
        std::string ctstate; // optional conntrack state(s), e.g. NEW,ESTABLISHED
        std::string icmp_type; // optional ICMP type/state (icmp only)
    };
    // Firewall user-added rules (persisted in config).
    std::vector<FirewallUserRule> firewall_user_rules_;

    // Process state
    GPid child_pid_ = 0;
    Glib::RefPtr<Glib::IOChannel> child_channel_;
    Glib::RefPtr<Glib::IOChannel> child_err_channel_;
    sigc::connection io_connection_;
    sigc::connection io_err_connection_;
    sigc::connection child_watch_connection_;
    bool command_running_ = false;
    std::string current_task_name_;
    bool refresh_generations_after_task_ = false;
    bool prompt_cleanup_after_build_reset_ = false;
    bool prompt_reboot_after_boot_ = false;
    enum class ActiveTask { None, Rebuild, Cleanup, Channels, Firewall };
    ActiveTask active_task_ = ActiveTask::None;
    std::string pending_firewall_action_;
    std::string pending_firewall_proto_;
    std::string pending_firewall_port_;
    std::string pending_firewall_ip_;
    std::string pending_firewall_dst_ip_;
    bool pending_firewall_stateful_ = false;
    std::string pending_firewall_ctstate_;
    std::string pending_firewall_icmp_type_;

    void build_ui() {
        add(root_);

        header_ = Gtk::manage(new Gtk::HeaderBar());
        header_->set_show_close_button(true);
        header_->set_title("Nixonator");
        header_->set_subtitle("NixOS systeembeheer");
        set_titlebar(*header_);

        header_refresh_btn_ = Gtk::manage(new Gtk::Button());
        header_refresh_btn_->set_image_from_icon_name("view-refresh-symbolic", Gtk::ICON_SIZE_BUTTON);
        header_refresh_btn_->set_tooltip_text("Generaties vernieuwen");
        header_refresh_btn_->signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::refresh_generations));
        header_->pack_start(*header_refresh_btn_);

        root_.pack_start(main_notebook_, Gtk::PACK_EXPAND_WIDGET);

        // Category 1: Generaties bekijken + rebuild + opruimen + configuratie (tabs)
        auto* system_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL));
        system_notebook_.set_border_width(0);
        system_notebook_.append_page(*build_generations_page(), "Generaties");
        system_notebook_.append_page(*build_rebuild_page(), "Rebuild");
        system_notebook_.append_page(*build_cleanup_page(), "Opschonen");
        system_notebook_.append_page(*build_config_page(), "Configuratie");
        system_notebook_.append_page(*build_channels_page(), "Kanalen");
        system_notebook_.append_page(*build_firewall_page(), "Firewall");
        system_box->pack_start(system_notebook_, Gtk::PACK_EXPAND_WIDGET);
        main_notebook_.append_page(*system_box, "Systeem");

        // Category 2: Statistieken
        main_notebook_.append_page(*build_statistics_page(), "Statistieken");

        // Category 3: Instellingen
        main_notebook_.append_page(*build_settings_page(), "Instellingen");

        // Category 4: Applicatie-info
        main_notebook_.append_page(*build_info_page(), "Info");

        main_notebook_.signal_switch_page().connect([this](Gtk::Widget*, guint page_num) {
            if (page_num == 1) schedule_statistics_refresh();
        });

        apply_language();
        signal_configure_event().connect(sigc::mem_fun(*this, &NixonatorWindow::on_main_window_configure), false);
        signal_hide().connect(sigc::mem_fun(*this, &NixonatorWindow::on_main_window_hide));
        show_all_children();
    }

    Gtk::Widget* build_generations_page() {
        auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8));
        box->set_border_width(10);

        generations_info_label_ = Gtk::manage(new Gtk::Label("Overzicht van systeemgeneraties uit /nix/var/nix/profiles/system."));
        generations_info_label_->set_xalign(0.0f);
        generations_info_label_->set_line_wrap(true);
        box->pack_start(*generations_info_label_, Gtk::PACK_SHRINK);

        auto* version_row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        box->pack_start(*version_row, Gtk::PACK_SHRINK);
        generations_version_title_label_ = Gtk::manage(new Gtk::Label("Huidige NixOS-versie:"));
        generations_version_title_label_->set_xalign(0.0f);
        generations_version_title_label_->get_style_context()->add_class("dim-label");
        version_row->pack_start(*generations_version_title_label_, Gtk::PACK_SHRINK);
        current_version_label_.set_xalign(0.0f);
        current_version_label_.set_selectable(true);
        current_version_label_.set_line_wrap(true);
        version_row->pack_start(current_version_label_, Gtk::PACK_EXPAND_WIDGET);

        gen_store_ = Gtk::ListStore::create(gen_columns_);
        gen_tree_.set_model(gen_store_);
        gen_tree_.set_headers_visible(true);

        gen_tree_.append_column(tr("Generatie", "Generation"), gen_columns_.number);
        gen_tree_.append_column(tr("Bouwdatum", "Build date"), gen_columns_.date);

        auto* current_col = Gtk::manage(new Gtk::TreeViewColumn(tr("Huidige", "Current version")));
        auto* current_renderer = Gtk::manage(new Gtk::CellRendererText());
        current_col->pack_start(*current_renderer, true);
        current_col->add_attribute(current_renderer->property_text(), gen_columns_.current_version);
        current_col->add_attribute(current_renderer->property_weight(), gen_columns_.weight);
        gen_tree_.append_column(*current_col);

        gen_tree_.append_column(tr("Kernelversie", "Kernel version"), gen_columns_.kernel);

        auto* status_col = Gtk::manage(new Gtk::TreeViewColumn(tr("Status", "Status")));
        auto* status_renderer = Gtk::manage(new Gtk::CellRendererText());
        status_col->pack_start(*status_renderer, true);
        status_col->add_attribute(status_renderer->property_text(), gen_columns_.status);
        status_col->add_attribute(status_renderer->property_weight(), gen_columns_.weight);
        gen_tree_.append_column(*status_col);

        if (auto* c0 = gen_tree_.get_column(0)) { c0->set_min_width(90); c0->set_resizable(true); c0->set_sort_column(gen_columns_.number); }
        if (auto* c1 = gen_tree_.get_column(1)) { c1->set_min_width(180); c1->set_resizable(true); c1->set_sort_column(gen_columns_.date); }
        if (auto* c2 = gen_tree_.get_column(2)) { c2->set_min_width(230); c2->set_resizable(true); c2->set_sort_column(gen_columns_.current_version); }
        if (auto* c3 = gen_tree_.get_column(3)) { c3->set_min_width(120); c3->set_resizable(true); c3->set_sort_column(gen_columns_.kernel); }
        if (auto* c4 = gen_tree_.get_column(4)) { c4->set_min_width(110); c4->set_resizable(true); c4->set_sort_column(gen_columns_.status); }

        auto* scrolled = Gtk::manage(new Gtk::ScrolledWindow());
        scrolled->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
        scrolled->add(gen_tree_);
        box->pack_start(*scrolled, Gtk::PACK_EXPAND_WIDGET);

        auto* bottom = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        box->pack_start(*bottom, Gtk::PACK_SHRINK);

        generations_refresh_button_ = Gtk::manage(new Gtk::Button("Vernieuwen"));
        generations_refresh_button_->signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::refresh_generations));
        bottom->pack_start(*generations_refresh_button_, Gtk::PACK_SHRINK);

        generation_switch_button_.signal_clicked().connect([this]() { on_activate_selected_generation("switch"); });
        generation_boot_button_.signal_clicked().connect([this]() { on_activate_selected_generation("boot"); });
        generation_delete_button_.signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::on_delete_selected_generation));
        bottom->pack_start(generation_switch_button_, Gtk::PACK_SHRINK);
        bottom->pack_start(generation_boot_button_, Gtk::PACK_SHRINK);
        bottom->pack_start(generation_delete_button_, Gtk::PACK_SHRINK);

        gen_count_label_.set_xalign(1.0f);
        bottom->pack_end(gen_count_label_, Gtk::PACK_SHRINK);

        generations_note_label_ = Gtk::manage(new Gtk::Label(
            "Selecteer een generatie in de lijst en kies daarna 'switch' (nu activeren) of 'boot' (bij volgende herstart)."));
        generations_note_label_->set_xalign(0.0f);
        generations_note_label_->set_line_wrap(true);
        generations_note_label_->get_style_context()->add_class("dim-label");
        box->pack_start(*generations_note_label_, Gtk::PACK_SHRINK);

        return box;
    }

    void ensure_statistics_css() {
        static bool added = false;
        if (added) return;
        auto provider = Gtk::CssProvider::create();
        try {
            provider->load_from_data(
                ".stat-card { padding: 4px; }"
                ".stat-card-title { font-weight: bold; }"
                ".stat-value { font-size: 18px; font-weight: bold; }");
            const auto screen = Gdk::Screen::get_default();
            if (screen) {
                Gtk::StyleContext::add_provider_for_screen(screen, provider, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
                added = true;
            }
        } catch (...) {
            // CSS is optioneel; zonder provider blijft de pagina bruikbaar.
        }
    }

    Gtk::Widget* make_stat_card(const Glib::ustring& title,
                                StatChart::Kind kind,
                                double accent_r,
                                double accent_g,
                                double accent_b,
                                Gtk::Label*& value_label,
                                StatChart*& chart) {
        auto* frame = Gtk::manage(new Gtk::Frame());
        frame->set_shadow_type(Gtk::SHADOW_ETCHED_IN);
        frame->set_hexpand(true);
        frame->set_vexpand(true);
        frame->set_margin_left(4);
        frame->set_margin_right(4);
        frame->set_margin_top(4);
        frame->set_margin_bottom(4);
        frame->get_style_context()->add_class("stat-card");

        auto* inner = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8));
        inner->set_border_width(12);
        inner->set_hexpand(true);
        inner->set_vexpand(true);

        chart = Gtk::manage(new StatChart(kind, accent_r, accent_g, accent_b));
        inner->pack_start(*chart, Gtk::PACK_EXPAND_WIDGET);

        auto* title_label = Gtk::manage(new Gtk::Label());
        title_label->set_xalign(0.0f);
        title_label->set_line_wrap(true);
        title_label->get_style_context()->add_class("stat-card-title");
        title_label->set_markup(Glib::ustring("<b>") + Glib::Markup::escape_text(title) + "</b>");
        stats_card_title_labels_.push_back(title_label);
        inner->pack_start(*title_label, Gtk::PACK_SHRINK);

        value_label = Gtk::manage(new Gtk::Label("..."));
        value_label->set_xalign(0.0f);
        value_label->set_line_wrap(true);
        value_label->set_selectable(true);
        value_label->set_hexpand(true);
        value_label->get_style_context()->add_class("stat-value");
        inner->pack_start(*value_label, Gtk::PACK_SHRINK);

        frame->add(*inner);
        return frame;
    }

    Gtk::Widget* build_statistics_page() {
        ensure_statistics_css();

        auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 12));
        box->set_border_width(12);
        box->set_hexpand(true);
        box->set_vexpand(true);

        auto* header = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 12));
        auto* header_text = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 2));
        stats_title_label_ = Gtk::manage(new Gtk::Label());
        stats_title_label_->set_xalign(0.0f);
        stats_title_label_->set_markup(tr("<span size='15000' weight='bold'>Systeemstatistieken</span>", "<span size='15000' weight='bold'>System statistics</span>"));
        stats_subtitle_label_ = Gtk::manage(new Gtk::Label(
            tr("Overzicht van schijf-, geheugen- en processorgebruik", "Overview of disk, memory and CPU usage")));
        stats_subtitle_label_->set_xalign(0.0f);
        stats_subtitle_label_->get_style_context()->add_class("dim-label");
        header_text->pack_start(*stats_title_label_, Gtk::PACK_SHRINK);
        header_text->pack_start(*stats_subtitle_label_, Gtk::PACK_SHRINK);
        header->pack_start(*header_text, Gtk::PACK_EXPAND_WIDGET);

        stats_refresh_button_ = Gtk::manage(new Gtk::Button(tr("Vernieuwen", "Refresh")));
        stats_refresh_button_->signal_clicked().connect([this]() { schedule_statistics_refresh(); });
        header->pack_end(*stats_refresh_button_, Gtk::PACK_SHRINK);
        box->pack_start(*header, Gtk::PACK_SHRINK);

        auto* grid = Gtk::manage(new Gtk::Grid());
        grid->set_hexpand(true);
        grid->set_vexpand(true);
        grid->set_row_homogeneous(true);
        grid->set_column_homogeneous(true);
        grid->set_row_spacing(10);
        grid->set_column_spacing(10);

        grid->attach(*make_stat_card(tr("Gebruikte ruimte voor generaties", "Used space for generations"),
                                     StatChart::Kind::Storage, 0.85, 0.55, 0.15,
                                     stats_nix_space_label_, stats_nix_chart_), 0, 0, 1, 1);
        grid->attach(*make_stat_card(tr("Generaties", "Generations"),
                                     StatChart::Kind::Bars, 0.60, 0.35, 0.80,
                                     stats_generation_count_label_, stats_generation_chart_), 1, 0, 1, 1);
        grid->attach(*make_stat_card(tr("Geheugen", "Memory"),
                                     StatChart::Kind::Gauge, 0.20, 0.52, 0.90,
                                     stats_memory_label_, stats_memory_chart_), 0, 1, 1, 1);
        grid->attach(*make_stat_card(tr("Processor", "Processor"),
                                     StatChart::Kind::Gauge, 0.20, 0.70, 0.45,
                                     stats_cpu_label_, stats_cpu_chart_), 1, 1, 1, 1);
        grid->attach(*make_stat_card(tr("Systeemschijf", "System disk"),
                                     StatChart::Kind::Gauge, 0.15, 0.65, 0.70,
                                     stats_disk_label_, stats_disk_chart_), 0, 2, 1, 1);
        grid->attach(*make_stat_card(tr("Laatst bijgewerkt", "Last updated"),
                                     StatChart::Kind::Clock, 0.45, 0.50, 0.60,
                                     stats_updated_label_, stats_updated_chart_), 1, 2, 1, 1);
        box->pack_start(*grid, Gtk::PACK_EXPAND_WIDGET);

        return box;
    }

    Gtk::Widget* build_rebuild_page() {
        auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 10));
        box->set_border_width(10);

        rebuild_note_label_ = Gtk::manage(new Gtk::Label(
            "Voer een systeemrebuild uit. Kies 'switch' om direct te activeren, of 'boot' om alleen bij de volgende herstart te activeren."));
        rebuild_note_label_->set_xalign(0.0f);
        rebuild_note_label_->set_line_wrap(true);
        box->pack_start(*rebuild_note_label_, Gtk::PACK_SHRINK);

        rebuild_options_frame_ = Gtk::manage(new Gtk::Frame("Opties"));
        box->pack_start(*rebuild_options_frame_, Gtk::PACK_SHRINK);

        auto* opt_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8));
        opt_box->set_border_width(10);
        rebuild_options_frame_->add(*opt_box);

        auto* action_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 12));
        opt_box->pack_start(*action_box, Gtk::PACK_SHRINK);

        rebuild_action_title_ = Gtk::manage(new Gtk::Label("Actie:"));
        rebuild_action_title_->set_xalign(0.0f);
        action_box->pack_start(*rebuild_action_title_, Gtk::PACK_SHRINK);

        action_boot_.join_group(action_switch_);
        action_switch_.set_active(true);
        action_box->pack_start(action_switch_, Gtk::PACK_SHRINK);
        action_box->pack_start(action_boot_, Gtk::PACK_SHRINK);

        opt_box->pack_start(opt_upgrade_, Gtk::PACK_SHRINK);
        opt_box->pack_start(opt_show_trace_, Gtk::PACK_SHRINK);

        auto* flake_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        opt_box->pack_start(*flake_box, Gtk::PACK_SHRINK);
        flake_box->pack_start(opt_flake_, Gtk::PACK_SHRINK);
        flake_entry_.set_placeholder_text("/pad/naar/flake#host (optioneel)");
        flake_entry_.set_sensitive(false);
        flake_entry_.set_hexpand(true);
        flake_box->pack_start(flake_entry_, Gtk::PACK_EXPAND_WIDGET);

        rebuild_cmd_frame_ = Gtk::manage(new Gtk::Frame("Commando-preview"));
        box->pack_start(*rebuild_cmd_frame_, Gtk::PACK_SHRINK);
        auto* preview_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        preview_box->set_border_width(8);
        rebuild_cmd_frame_->add(*preview_box);
        rebuild_cmd_title_ = Gtk::manage(new Gtk::Label("Commando:"));
        rebuild_cmd_title_->set_xalign(0.0f);
        preview_box->pack_start(*rebuild_cmd_title_, Gtk::PACK_SHRINK);
        cmd_preview_.set_xalign(0.0f);
        cmd_preview_.set_selectable(true);
        cmd_preview_.set_ellipsize(Pango::ELLIPSIZE_END);
        preview_box->pack_start(cmd_preview_, Gtk::PACK_EXPAND_WIDGET);

        auto update = sigc::mem_fun(*this, &NixonatorWindow::update_rebuild_command_preview);
        action_switch_.signal_toggled().connect(update);
        action_boot_.signal_toggled().connect(update);
        opt_upgrade_.signal_toggled().connect([this, update]() {
            if (opt_upgrade_.get_active()) {
                // --upgrade should not be combined with an immediate switch.
                action_boot_.set_active(true);
                action_switch_.set_sensitive(false);
            } else {
                action_switch_.set_sensitive(!command_running_);
            }
            update();
        });
        opt_show_trace_.signal_toggled().connect(update);
        opt_flake_.signal_toggled().connect([this]() {
            flake_entry_.set_sensitive(opt_flake_.get_active() && !command_running_);
            update_rebuild_command_preview();
        });
        flake_entry_.signal_changed().connect(update);

        auto* btn_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        box->pack_start(*btn_box, Gtk::PACK_SHRINK);

        rebuild_button_.get_style_context()->add_class("suggested-action");
        rebuild_button_.signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::on_rebuild_clicked));
        btn_box->pack_start(rebuild_button_, Gtk::PACK_SHRINK);

        build_reset_button_.get_style_context()->add_class("destructive-action");
        build_reset_button_.signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::on_build_reset_clicked));
        btn_box->pack_start(build_reset_button_, Gtk::PACK_SHRINK);

        cancel_button_.set_sensitive(false);
        cancel_button_.signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::on_cancel_clicked));
        btn_box->pack_start(cancel_button_, Gtk::PACK_SHRINK);

        rebuild_clear_button_ = Gtk::manage(new Gtk::Button("Uitvoer wissen"));
        rebuild_clear_button_->signal_clicked().connect([this]() { if (output_buffer_) output_buffer_->set_text(""); });
        btn_box->pack_end(*rebuild_clear_button_, Gtk::PACK_SHRINK);

        rebuild_output_frame_ = Gtk::manage(new Gtk::Frame("Uitvoer"));
        box->pack_start(*rebuild_output_frame_, Gtk::PACK_EXPAND_WIDGET);

        auto* scrolled = Gtk::manage(new Gtk::ScrolledWindow());
        scrolled->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
        rebuild_output_frame_->add(*scrolled);

        output_buffer_ = Gtk::TextBuffer::create();
        output_view_.set_buffer(output_buffer_);
        output_view_.set_editable(false);
        output_view_.set_monospace(true);
        output_view_.set_wrap_mode(Gtk::WRAP_WORD_CHAR);
        output_view_.set_left_margin(6);
        output_view_.set_right_margin(6);
        output_view_.set_top_margin(6);
        output_view_.set_bottom_margin(6);
        scrolled->add(output_view_);

        rebuild_bottom_note_label_ = Gtk::manage(new Gtk::Label(
            "Let op: een rebuild heeft beheerdersrechten nodig. Nixonator gebruikt sudo en vraagt (indien nodig) je wachtwoord in een GUI-venster. "
            "Zorg dat nixos-rebuild op NixOS aanwezig is."));
        rebuild_bottom_note_label_->set_xalign(0.0f);
        rebuild_bottom_note_label_->set_line_wrap(true);
        rebuild_bottom_note_label_->get_style_context()->add_class("dim-label");
        box->pack_start(*rebuild_bottom_note_label_, Gtk::PACK_SHRINK);

        return box;
    }

    Gtk::Widget* build_config_page() {
        auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 10));
        box->set_border_width(10);

        config_desc_label_ = Gtk::manage(new Gtk::Label(
            "Bekijk of bewerk het NixOS-configuratiebestand. De weergave/bewerking opent in een apart venster."));
        config_desc_label_->set_xalign(0.0f);
        config_desc_label_->set_line_wrap(true);
        box->pack_start(*config_desc_label_, Gtk::PACK_SHRINK);

        config_file_frame_ = Gtk::manage(new Gtk::Frame("Configuratiebestand"));
        box->pack_start(*config_file_frame_, Gtk::PACK_SHRINK);
        auto* inner = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8));
        inner->set_border_width(10);
        config_file_frame_->add(*inner);

        auto* row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        inner->pack_start(*row, Gtk::PACK_SHRINK);

        config_path_label_ = Gtk::manage(new Gtk::Label("Pad:"));
        row->pack_start(*config_path_label_, Gtk::PACK_SHRINK);

        config_path_entry_.set_text("/etc/nixos/configuration.nix");
        config_path_entry_.set_hexpand(true);
        config_path_entry_.set_placeholder_text("/etc/nixos/configuration.nix");
        row->pack_start(config_path_entry_, Gtk::PACK_EXPAND_WIDGET);

        config_browse_button_ = Gtk::manage(new Gtk::Button("Bladeren..."));
        config_browse_button_->signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::on_browse_config));
        row->pack_start(*config_browse_button_, Gtk::PACK_SHRINK);

        auto* btn_row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        inner->pack_start(*btn_row, Gtk::PACK_SHRINK);

        config_view_button_ = Gtk::manage(new Gtk::Button("Bekijken"));
        config_view_button_->signal_clicked().connect([this]() { open_config_window(false); });
        btn_row->pack_start(*config_view_button_, Gtk::PACK_SHRINK);

        config_edit_button_ = Gtk::manage(new Gtk::Button("Bewerken"));
        config_edit_button_->get_style_context()->add_class("suggested-action");
        config_edit_button_->signal_clicked().connect([this]() { open_config_window(true); });
        btn_row->pack_start(*config_edit_button_, Gtk::PACK_SHRINK);

        config_new_button_ = Gtk::manage(new Gtk::Button("Nieuw bestand..."));
        config_new_button_->signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::on_new_config_file));
        btn_row->pack_start(*config_new_button_, Gtk::PACK_SHRINK);

        config_note_label_ = Gtk::manage(new Gtk::Label(
            "Bewerken gebruikt een apart venster met nvim-achtige kleuren. Opslaan schrijft het bestand terug via sudo (met GUI-wachtwoordprompt indien nodig)."));
        config_note_label_->set_xalign(0.0f);
        config_note_label_->set_line_wrap(true);
        config_note_label_->get_style_context()->add_class("dim-label");
        inner->pack_start(*config_note_label_, Gtk::PACK_SHRINK);

        config_tip_label_ = Gtk::manage(new Gtk::Label(
            "Tip: op flake-systemen kan je configuratie ook elders staan (bijv. /etc/nixos/flake.nix of een repo-pad)."));
        config_tip_label_->set_xalign(0.0f);
        config_tip_label_->set_line_wrap(true);
        config_tip_label_->get_style_context()->add_class("dim-label");
        box->pack_start(*config_tip_label_, Gtk::PACK_SHRINK);

        return box;
    }

    Gtk::Widget* build_channels_page() {
        auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 10));
        box->set_border_width(10);

        channels_desc_label_ = Gtk::manage(new Gtk::Label(
            "Beheer Nix-kanalen. Je kunt een kanaal updaten of het kanaal-URL wijzigen/toevoegen en daarna updaten (handig voor upgrades)."));
        channels_desc_label_->set_xalign(0.0f);
        channels_desc_label_->set_line_wrap(true);
        box->pack_start(*channels_desc_label_, Gtk::PACK_SHRINK);

        auto* list_frame = Gtk::manage(new Gtk::Frame("Huidige kanalen"));
        channels_list_frame_ = list_frame;
        box->pack_start(*list_frame, Gtk::PACK_EXPAND_WIDGET);
        auto* list_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8));
        list_box->set_border_width(8);
        list_frame->add(*list_box);

        channels_store_ = Gtk::ListStore::create(channels_columns_);
        channels_tree_.set_model(channels_store_);
        channels_tree_.append_column("Naam", channels_columns_.name);
        channels_tree_.append_column("URL", channels_columns_.url);
        channels_tree_.append_column("Status", channels_columns_.current);
        if (auto* c0 = channels_tree_.get_column(0)) { c0->set_min_width(160); c0->set_resizable(true); }
        if (auto* c1 = channels_tree_.get_column(1)) { c1->set_min_width(420); c1->set_resizable(true); }
        if (auto* c2 = channels_tree_.get_column(2)) { c2->set_min_width(100); c2->set_resizable(true); }

        auto* scrolled = Gtk::manage(new Gtk::ScrolledWindow());
        scrolled->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
        scrolled->add(channels_tree_);
        list_box->pack_start(*scrolled, Gtk::PACK_EXPAND_WIDGET);

        auto* list_btns = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        list_box->pack_start(*list_btns, Gtk::PACK_SHRINK);
        channels_refresh_button_.signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::refresh_channels));
        list_btns->pack_start(channels_refresh_button_, Gtk::PACK_SHRINK);

        channel_use_sudo_.set_active(true);
        channel_use_sudo_.signal_toggled().connect([this]() {
            update_channels_command_preview();
            refresh_channels();
        });
        list_btns->pack_start(channel_use_sudo_, Gtk::PACK_SHRINK);

        // Fill fields when selecting a row
        channels_tree_.get_selection()->signal_changed().connect([this]() {
            auto sel = channels_tree_.get_selection();
            if (!sel) return;
            auto it = sel->get_selected();
            if (!it) return;
            auto row = *it;
            channel_name_entry_.set_text(Glib::ustring(row[channels_columns_.name]));
            channel_url_entry_.set_text(Glib::ustring(row[channels_columns_.url]));
            update_channels_command_preview();
        });

        channels_edit_frame_ = Gtk::manage(new Gtk::Frame("Kanaal wijzigen / updaten"));
        box->pack_start(*channels_edit_frame_, Gtk::PACK_SHRINK);
        auto* edit = Gtk::manage(new Gtk::Grid());
        edit->set_row_spacing(8);
        edit->set_column_spacing(8);
        edit->set_border_width(8);
        channels_edit_frame_->add(*edit);

        channels_name_label_ = Gtk::manage(new Gtk::Label("Naam:"));
        channels_name_label_->set_xalign(0.0f);
        edit->attach(*channels_name_label_, 0, 0, 1, 1);
        channel_name_entry_.set_placeholder_text("bijv. nixos");
        channel_name_entry_.set_hexpand(true);
        edit->attach(channel_name_entry_, 1, 0, 1, 1);

        channels_url_label_ = Gtk::manage(new Gtk::Label("URL:"));
        channels_url_label_->set_xalign(0.0f);
        edit->attach(*channels_url_label_, 0, 1, 1, 1);
        channel_url_entry_.set_placeholder_text("https://nixos.org/channels/nixos-24.11");
        channel_url_entry_.set_hexpand(true);
        edit->attach(channel_url_entry_, 1, 1, 1, 1);

        auto* preview_row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        box->pack_start(*preview_row, Gtk::PACK_SHRINK);
        channels_cmd_title_ = Gtk::manage(new Gtk::Label("Commando:"));
        preview_row->pack_start(*channels_cmd_title_, Gtk::PACK_SHRINK);
        channels_cmd_preview_.set_xalign(0.0f);
        channels_cmd_preview_.set_selectable(true);
        channels_cmd_preview_.set_ellipsize(Pango::ELLIPSIZE_END);
        preview_row->pack_start(channels_cmd_preview_, Gtk::PACK_EXPAND_WIDGET);

        channel_name_entry_.signal_changed().connect(sigc::mem_fun(*this, &NixonatorWindow::update_channels_command_preview));
        channel_url_entry_.signal_changed().connect(sigc::mem_fun(*this, &NixonatorWindow::update_channels_command_preview));

        auto* actions = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        box->pack_start(*actions, Gtk::PACK_SHRINK);
        channel_update_button_.signal_clicked().connect([this]() { on_channel_update_clicked(false); });
        channel_add_update_button_.get_style_context()->add_class("suggested-action");
        channel_add_update_button_.signal_clicked().connect([this]() { on_channel_update_clicked(true); });
        actions->pack_start(channel_update_button_, Gtk::PACK_SHRINK);
        actions->pack_start(channel_add_update_button_, Gtk::PACK_SHRINK);

        channel_cancel_button_.set_sensitive(false);
        channel_cancel_button_.signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::on_cancel_clicked));
        actions->pack_start(channel_cancel_button_, Gtk::PACK_SHRINK);

        channels_clear_button_ = Gtk::manage(new Gtk::Button("Uitvoer wissen"));
        channels_clear_button_->signal_clicked().connect([this]() { if (channels_output_buffer_) channels_output_buffer_->set_text(""); });
        actions->pack_end(*channels_clear_button_, Gtk::PACK_SHRINK);

        channels_output_frame_ = Gtk::manage(new Gtk::Frame("Uitvoer"));
        box->pack_start(*channels_output_frame_, Gtk::PACK_EXPAND_WIDGET);
        auto* out_scroll = Gtk::manage(new Gtk::ScrolledWindow());
        out_scroll->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
        channels_output_frame_->add(*out_scroll);
        channels_output_buffer_ = Gtk::TextBuffer::create();
        channels_output_view_.set_buffer(channels_output_buffer_);
        channels_output_view_.set_editable(false);
        channels_output_view_.set_monospace(true);
        channels_output_view_.set_wrap_mode(Gtk::WRAP_WORD_CHAR);
        out_scroll->add(channels_output_view_);

        channels_note_label_ = Gtk::manage(new Gtk::Label(
            "Let op: voor systeemkanalen is meestal sudo nodig. Na kanaal wijzigen/updaten doe je normaal een rebuild voor de upgrade."));
        channels_note_label_->set_xalign(0.0f);
        channels_note_label_->set_line_wrap(true);
        channels_note_label_->get_style_context()->add_class("dim-label");
        box->pack_start(*channels_note_label_, Gtk::PACK_SHRINK);

        update_channels_command_preview();
        return box;
    }

    std::vector<std::string> build_channel_command(bool add_or_change, bool use_sudo_password_stdin, bool sudo_non_interactive) const {
        const std::string name = trim(channel_name_entry_.get_text());
        const std::string url = trim(channel_url_entry_.get_text());
        std::vector<std::string> base;
        if (add_or_change) {
            // Use shell to do add/remove+add? nix-channel --add updates existing name too.
            base = {"nix-channel", "--add", url, name};
        } else {
            base = {"nix-channel", "--update", name};
        }
        if (channel_use_sudo_.get_active()) {
            return wrap_sudo_cmd(base, use_sudo_password_stdin, sudo_non_interactive);
        }
        return base;
    }

    void update_channels_command_preview() {
        const std::string name = trim(channel_name_entry_.get_text());
        const std::string url = trim(channel_url_entry_.get_text());
        std::string preview;
        if (name.empty()) {
            preview = tr("Voer een kanaalnaam in.", "Enter a channel name.");
        } else {
            auto cmd_update = build_channel_command(false, channel_use_sudo_.get_active(), false);
            if (!url.empty()) {
                auto cmd_add = build_channel_command(true, channel_use_sudo_.get_active(), false);
                preview = join_command(cmd_add) + "   &&   " + join_command(cmd_update);
            } else {
                preview = join_command(cmd_update);
            }
        }
        channels_cmd_preview_.set_text(preview);
    }

    void on_channel_update_clicked(bool add_or_change_first) {
        if (command_running_) return;
        const std::string name = trim(channel_name_entry_.get_text());
        const std::string url = trim(channel_url_entry_.get_text());
        if (name.empty()) {
            show_error(tr("Ontbrekende kanaalnaam", "Missing channel name"), tr("Vul een kanaalnaam in (bijv. nixos).", "Enter a channel name (e.g. nixos)."));
            return;
        }
        if (add_or_change_first && url.empty()) {
            show_error(tr("Ontbrekende URL", "Missing URL"), tr("Vul een kanaal-URL in om het kanaal toe te voegen of te wijzigen.", "Enter a channel URL to add or change the channel."));
            return;
        }

        std::string sudo_password;
        bool needs_pw = channel_use_sudo_.get_active() && sudo_needs_password();
        if (needs_pw) {
            if (!prompt_sudo_password(sudo_password)) {
                set_status(tr("Geannuleerd.", "Cancelled."));
                return;
            }
        }

        std::vector<std::string> cmd;
        std::string task_name;
        if (add_or_change_first) {
            // Build one shell command so sudo is only needed once when password is provided.
            const std::string inner = join_command({"nix-channel", "--add", url, name}) + " && " +
                                      join_command({"nix-channel", "--update", name});
            std::vector<std::string> base = {"/bin/sh", "-c", inner};
            cmd = channel_use_sudo_.get_active() ? wrap_sudo_cmd(base, needs_pw, !needs_pw) : base;
            task_name = "Kanaal wijzigen en updaten (" + name + ")";
        } else {
            std::vector<std::string> base_update = {"nix-channel", "--update", name};
            cmd = channel_use_sudo_.get_active() ? wrap_sudo_cmd(base_update, needs_pw, !needs_pw) : base_update;
            task_name = "Kanaal updaten (" + name + ")";
        }

        std::ostringstream confirm_msg;
        confirm_msg << "Kanaal: " << name << "\n";
        if (add_or_change_first) confirm_msg << "Nieuwe URL: " << url << "\n";
        if (channel_use_sudo_.get_active()) confirm_msg << "Uitvoering: via sudo (wachtwoord via GUI)\n";
        confirm_msg << "\nCommando:\n" << join_command(cmd) << "\n\nWil je doorgaan?";
        if (!confirm(tr("Kanaalactie starten?", "Start channel action?"), confirm_msg.str())) return;

        start_command(cmd, task_name, ActiveTask::Channels, false, needs_pw, sudo_password);
        secure_clear_string(sudo_password);
    }

    void on_browse_config() {
        // 1) Probeer externe bestandskiezer (vermijdt GTK filechooser-segfaults op sommige systemen).
        try {
            const std::string zenity = find_program("zenity");
            const std::string kdialog = find_program("kdialog");
            std::string start_dir = "/etc/nixos";
            std::error_code ec;
            if (!std::filesystem::is_directory(start_dir, ec)) {
                const char* home = std::getenv("HOME");
                start_dir = (home && *home && std::filesystem::is_directory(home, ec)) ? std::string(home) : std::string("/");
            }

            if (!zenity.empty()) {
                std::vector<std::string> cmd;
                cmd.push_back(zenity);
                cmd.push_back("--file-selection");
                cmd.push_back(std::string("--title=") + tr("Selecteer configuratiebestand", "Select configuration file"));
                cmd.push_back(std::string("--filename=") + (start_dir.back() == '/' ? start_dir : start_dir + "/"));
                cmd.push_back(std::string("--file-filter=") + tr("Nix-bestanden (*.nix)", "Nix files (*.nix)") + " | *.nix");
                cmd.push_back(std::string("--file-filter=") + tr("Alle bestanden", "All files") + " | *");
                auto r = run_command_capture(cmd);
                if (r.exit_code == 0) {
                    const std::string filename = trim(r.output);
                    if (!filename.empty()) config_path_entry_.set_text(filename);
                }
                return; // annuleren/fout van extern programma: stil terug
            }

            if (!kdialog.empty()) {
                auto r = run_command_capture({kdialog, "--getopenfilename", start_dir, "*.nix"});
                if (r.exit_code == 0) {
                    const std::string filename = trim(r.output);
                    if (!filename.empty()) config_path_entry_.set_text(filename);
                }
                return;
            }
        } catch (...) {
            // val terug op ingebouwde chooser
        }

        // 2) Ingebouwde eenvoudige chooser (geen GtkFileChooser -> vermijdt bekende crashes).
        try {
            Gtk::Dialog dialog(tr("Selecteer configuratiebestand", "Select configuration file"), *this, true);
            dialog.add_button(tr("Annuleren", "Cancel"), Gtk::RESPONSE_CANCEL);
            dialog.add_button(tr("Openen", "Open"), Gtk::RESPONSE_OK);
            dialog.set_default_response(Gtk::RESPONSE_OK);
            dialog.set_default_size(760, 520);

            auto* area = dialog.get_content_area();
            area->set_border_width(8);
            area->set_spacing(8);

            auto* path_row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 6));
            auto* up_btn = Gtk::manage(new Gtk::Button(tr("Omhoog", "Up")));
            auto* path_entry = Gtk::manage(new Gtk::Entry());
            path_row->pack_start(*up_btn, Gtk::PACK_SHRINK);
            path_row->pack_start(*path_entry, Gtk::PACK_EXPAND_WIDGET);
            area->pack_start(*path_row, Gtk::PACK_SHRINK);

            struct Cols : public Gtk::TreeModel::ColumnRecord {
                Gtk::TreeModelColumn<Glib::ustring> name;
                Gtk::TreeModelColumn<std::string> full_path;
                Gtk::TreeModelColumn<bool> is_dir;
                Cols() { add(name); add(full_path); add(is_dir); }
            } cols;
            auto store = Gtk::ListStore::create(cols);
            Gtk::TreeView view(store);
            view.append_column(tr("Naam", "Name"), cols.name);
            view.set_headers_visible(true);

            auto* scrolled = Gtk::manage(new Gtk::ScrolledWindow());
            scrolled->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
            scrolled->add(view);
            area->pack_start(*scrolled, Gtk::PACK_EXPAND_WIDGET);

            auto* filter_check = Gtk::manage(new Gtk::CheckButton(tr("Alleen .nix-bestanden tonen", "Show only .nix files")));
            filter_check->set_active(true);
            area->pack_start(*filter_check, Gtk::PACK_SHRINK);

            std::string current_dir = "/etc/nixos";
            std::error_code ec;
            if (!std::filesystem::is_directory(current_dir, ec)) {
                const char* home = std::getenv("HOME");
                current_dir = (home && *home && std::filesystem::is_directory(home, ec)) ? std::string(home) : std::string("/");
            }
            // Als huidig pad in entry een bestaande map is, gebruik die.
            {
                const std::string existing = trim(config_path_entry_.get_text());
                if (!existing.empty()) {
                    std::error_code ec2;
                    if (std::filesystem::is_directory(existing, ec2)) current_dir = existing;
                    else if (std::filesystem::is_regular_file(existing, ec2)) current_dir = std::filesystem::path(existing).parent_path().string();
                }
            }

            std::function<void(const std::string&)> populate = [&](const std::string& dir) {
                store->clear();
                path_entry->set_text(dir);
                std::error_code ec2;
                std::filesystem::path p(dir);
                if (!std::filesystem::exists(p, ec2) || !std::filesystem::is_directory(p, ec2)) return;

                std::vector<std::pair<std::string,bool>> entries;
                for (const auto& ent : std::filesystem::directory_iterator(p, ec2)) {
                    if (ec2) break;
                    std::error_code ec3;
                    const bool is_dir = ent.is_directory(ec3);
                    const bool is_file = ent.is_regular_file(ec3);
                    if (!is_dir && !is_file) continue;
                    const std::string name = ent.path().filename().string();
                    if (name.empty() || name[0] == '.') continue;
                    if (!is_dir && filter_check->get_active()) {
                        if (name.size() < 4 || name.substr(name.size() - 4) != ".nix") continue;
                    }
                    entries.push_back({name, is_dir});
                }
                std::sort(entries.begin(), entries.end(), [](auto& a, auto& b) {
                    if (a.second != b.second) return a.second > b.second; // dirs first
                    return Glib::ustring(a.first).lowercase() < Glib::ustring(b.first).lowercase();
                });
                for (const auto& e : entries) {
                    auto row = *store->append();
                    row[cols.name] = (e.second ? "[DIR] " : "") + e.first;
                    row[cols.full_path] = (std::filesystem::path(dir) / e.first).string();
                    row[cols.is_dir] = e.second;
                }
            };

            up_btn->signal_clicked().connect([&]() {
                std::filesystem::path p(path_entry->get_text());
                if (p.has_parent_path()) {
                    current_dir = p.parent_path().string();
                    populate(current_dir);
                }
            });
            filter_check->signal_toggled().connect([&]() { populate(path_entry->get_text()); });
            path_entry->signal_activate().connect([&]() {
                std::error_code ec2;
                std::string p = trim(path_entry->get_text());
                if (std::filesystem::is_directory(p, ec2)) {
                    current_dir = p;
                    populate(current_dir);
                }
            });

            view.signal_row_activated().connect([&](const Gtk::TreeModel::Path& mpath, Gtk::TreeViewColumn*) {
                auto it = store->get_iter(mpath);
                if (!it) return;
                auto row = *it;
                const bool is_dir = row[cols.is_dir];
                const std::string fp = row[cols.full_path];
                if (is_dir) {
                    current_dir = fp;
                    populate(current_dir);
                } else {
                    path_entry->set_text(fp);
                    dialog.response(Gtk::RESPONSE_OK);
                }
            });

            populate(current_dir);
            dialog.show_all_children();
            const int response = dialog.run();
            if (response == Gtk::RESPONSE_OK) {
                // Gebruik geselecteerde rij of handmatig ingevuld pad.
                std::string chosen;
                auto sel = view.get_selection();
                if (sel) {
                    auto it = sel->get_selected();
                    if (it) {
                        auto row = *it;
                        if (!static_cast<bool>(row[cols.is_dir])) chosen = row[cols.full_path];
                    }
                }
                if (chosen.empty()) chosen = trim(path_entry->get_text());
                std::error_code ec3;
                if (!chosen.empty() && std::filesystem::is_regular_file(chosen, ec3)) {
                    config_path_entry_.set_text(chosen);
                } else if (!chosen.empty() && std::filesystem::is_directory(chosen, ec3)) {
                    // gebruiker selecteerde map; negeren
                } else if (!chosen.empty()) {
                    config_path_entry_.set_text(chosen);
                }
            }
        } catch (const std::exception& e) {
            show_error(tr("Kon bestandskiezer niet openen", "Could not open file chooser"),
                       Glib::ustring(e.what()));
        } catch (...) {
            show_error(tr("Kon bestandskiezer niet openen", "Could not open file chooser"),
                       tr("Onbekende fout bij openen van bestandskiezer.", "Unknown error while opening file chooser."));
        }
    }

    void refresh_config_editor_fonts() {
        for (auto& w : config_windows_) {
            if (w) w->apply_editor_font();
        }
        update_config_font_label();
    }

    void update_config_font_label() {
        const std::string s = std::to_string(ConfigEditorWindow::shared_font_size_pt());
        const std::string fam = ConfigEditorWindow::shared_font_family();
        config_font_size_label_.set_text((fam.empty() ? std::string("-") : fam) + " " + s + " pt");
        // Houd comboboxen in sync, maar voeg NOOIT niet-geïnstalleerde fonts toe.
        if (!fam.empty() && config_font_family_combo_.get_active_id() != fam) {
            config_font_family_combo_.set_active_id(fam);
        }
        if (config_font_combo_.get_active_id() != s) {
            config_font_combo_.set_active_id(s);
        }
    }

    bool on_main_window_configure(GdkEventConfigure*) {
        int w = 0, h = 0;
        get_size(w, h);
        if (w >= 640 && h >= 480) {
            saved_window_width_ = w;
            saved_window_height_ = h;
        }
        return false;
    }

    void on_main_window_hide() {
        int w = 0, h = 0;
        get_size(w, h);
        if (w >= 640 && h >= 480) {
            saved_window_width_ = w;
            saved_window_height_ = h;
        }
        save_app_config();
    }

    void apply_selected_ui_font() {
        const auto family = ui_font_combo_.get_active_id();
        const auto size_id = ui_font_size_combo_.get_active_id();
        if (family.empty() || size_id.empty()) return;
        try {
            const auto installed = get_installed_font_families();
            if (!font_family_installed(installed, family)) {
                show_error(tr("Ongeldig lettertype", "Invalid font"),
                           tr("Het geselecteerde lettertype is niet geïnstalleerd op dit systeem.", "The selected font is not installed on this system."));
                return;
            }
            int size = std::stoi(size_id);
            if (size < 8) size = 8;
            if (size > 32) size = 32;
            ui_font_family_ = family;
            ui_font_size_pt_ = size;
            apply_ui_font();
            save_app_config();
        } catch (...) {
            show_error(tr("Ongeldige lettergrootte", "Invalid font size"), tr("Kon de geselecteerde lettergrootte niet toepassen.", "Could not apply the selected font size."));
        }
    }

    void apply_selected_config_font() {
        const auto family = config_font_family_combo_.get_active_id();
        const auto id = config_font_combo_.get_active_id();
        if (family.empty() || id.empty()) return;
        try {
            const auto installed = get_installed_font_families();
            if (!font_family_installed(installed, family)) {
                show_error(tr("Ongeldig lettertype", "Invalid font"),
                           tr("Het geselecteerde lettertype is niet geïnstalleerd op dit systeem.", "The selected font is not installed on this system."));
                apply_settings_to_ui();
                return;
            }
            int size = std::stoi(id);
            if (size < 8) size = 8;
            if (size > 36) size = 36;
            ConfigEditorWindow::shared_font_family() = family;
            ConfigEditorWindow::shared_font_size_pt() = size;
            refresh_config_editor_fonts();
            save_app_config();
        } catch (...) {
            show_error(tr("Ongeldige lettergrootte", "Invalid font size"), tr("Kon de geselecteerde lettergrootte niet toepassen.", "Could not apply the selected font size."));
        }
    }

    static std::string default_nixos_config_skeleton() {
        return
R"NIX({ config, pkgs, ... }:

{
}
)NIX";
    }

    static std::string default_nixos_flake_skeleton() {
        return
R"NIX({
  inputs = {
  };

  outputs = { ... }: {
  };
}
)NIX";
    }

    void open_config_window(bool editable, const std::string& initial_content_if_missing = "") {
        const std::string path = trim(config_path_entry_.get_text());
        if (path.empty()) {
            show_error(tr("Geen pad opgegeven", "No path provided"), tr("Vul een pad naar een NixOS-configuratiebestand in.", "Enter a path to a NixOS configuration file."));
            return;
        }

        std::string err;
        std::string content = read_file_contents(path, err);
        if (!err.empty()) {
            std::error_code ec;
            const bool missing = !std::filesystem::exists(path, ec);
            if (missing && editable) {
                // Nieuw/bestaan-nog-niet bestand: open editor met optioneel skelet; opslaan maakt het bestand aan.
                content = initial_content_if_missing;
                err.clear();
            } else {
                // Try reading via sudo cat (some setups restrict permissions)
                if (sudo_needs_password()) {
                    // Can't prompt here without user intent? ask password
                    std::string pw;
                    if (!prompt_sudo_password(pw)) {
                        show_error(tr("Kan bestand niet lezen", "Could not read file"), err);
                        return;
                    }
                    auto cmd = wrap_sudo_cmd({"/bin/sh", "-c", "cat -- " + shell_quote(path)}, true, false);
                    auto r = run_command_with_optional_sudo_password(cmd, pw);
                    secure_clear_string(pw);
                    if (r.exit_code != 0) {
                        show_error(tr("Kan bestand niet lezen", "Could not read file"), trim(r.error).empty() ? err : trim(r.error));
                        return;
                    }
                    content = r.output;
                } else {
                    auto cmd = wrap_sudo_cmd({"/bin/sh", "-c", "cat -- " + shell_quote(path)}, false, true);
                    auto r = run_command_capture(cmd);
                    if (r.exit_code != 0) {
                        show_error(tr("Kan bestand niet lezen", "Could not read file"), trim(r.error).empty() ? err : trim(r.error));
                        return;
                    }
                    content = r.output;
                }
            }
        }

        for (auto& w : config_windows_) {
            if (!w || !w->get_visible()) continue;
            const std::string title = w->get_title();
            const bool same_path = title.find(path) != std::string::npos;
            const bool same_mode = editable
                ? (title.rfind("Bewerken:", 0) == 0 || title.rfind("Edit:", 0) == 0)
                : (title.rfind("Bekijken:", 0) == 0 || title.rfind("View:", 0) == 0);
            if (same_path && same_mode) {
                w->present();
                return;
            }
        }
        auto win = std::make_unique<ConfigEditorWindow>(*this, path, content, editable);
        win->set_window_size_save_callback([this](int, int) {
            save_app_config();
        });
        win->signal_hide().connect([this]() {
            // cleanup closed windows lazily
            for (auto it = config_windows_.begin(); it != config_windows_.end(); ) {
                if (!(*it)->get_visible()) it = config_windows_.erase(it);
                else ++it;
            }
        });
        win->show();
        config_windows_.push_back(std::move(win));
    }

    void on_new_config_file() {
        try {
            Gtk::Dialog dialog(tr("Nieuw configuratiebestand", "New configuration file"), *this, true);
            dialog.add_button(tr("Annuleren", "Cancel"), Gtk::RESPONSE_CANCEL);
            dialog.add_button(tr("Aanmaken en openen", "Create and open"), Gtk::RESPONSE_OK);
            dialog.set_default_response(Gtk::RESPONSE_OK);
            dialog.set_border_width(10);

            auto* area = dialog.get_content_area();
            area->set_spacing(8);

            auto* info = Gtk::manage(new Gtk::Label(tr("Kies een map en bestandsnaam voor een nieuw .nix of .flake bestand.", "Choose a folder and filename for a new .nix or .flake file.")));
            info->set_xalign(0.0f);
            info->set_line_wrap(true);
            area->pack_start(*info, Gtk::PACK_SHRINK);

            auto* folder_row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
            auto* folder_label = Gtk::manage(new Gtk::Label(tr("Map:", "Folder:")));
            folder_label->set_xalign(0.0f);
            folder_row->pack_start(*folder_label, Gtk::PACK_SHRINK);
            auto* folder_entry = Gtk::manage(new Gtk::Entry());
            folder_entry->set_hexpand(true);
            std::string start_dir = "/etc/nixos";
            std::error_code ec;
            if (!std::filesystem::is_directory(start_dir, ec)) {
                const char* home = std::getenv("HOME");
                start_dir = (home && *home && std::filesystem::is_directory(home, ec)) ? std::string(home) : std::string("/");
            }
            // Gebruik map van huidig pad als dat bruikbaar is
            {
                const std::string cur = trim(config_path_entry_.get_text());
                std::error_code ec2;
                if (!cur.empty()) {
                    std::filesystem::path cp(cur);
                    std::filesystem::path d = std::filesystem::is_directory(cp, ec2) ? cp : cp.parent_path();
                    if (!d.empty() && std::filesystem::is_directory(d, ec2)) start_dir = d.string();
                }
            }
            folder_entry->set_text(start_dir);
            folder_row->pack_start(*folder_entry, Gtk::PACK_EXPAND_WIDGET);
            area->pack_start(*folder_row, Gtk::PACK_SHRINK);

            auto* name_row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
            auto* name_label = Gtk::manage(new Gtk::Label(tr("Bestandsnaam:", "Filename:")));
            name_label->set_xalign(0.0f);
            name_row->pack_start(*name_label, Gtk::PACK_SHRINK);
            auto* name_entry = Gtk::manage(new Gtk::Entry());
            name_entry->set_hexpand(true);
            name_entry->set_text("new-config.nix");
            name_row->pack_start(*name_entry, Gtk::PACK_EXPAND_WIDGET);
            area->pack_start(*name_row, Gtk::PACK_SHRINK);

            auto* type_row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
            auto* type_label = Gtk::manage(new Gtk::Label(tr("Type:", "Type:")));
            type_label->set_xalign(0.0f);
            type_row->pack_start(*type_label, Gtk::PACK_SHRINK);
            Gtk::ComboBoxText type_combo;
            type_combo.append("nix", ".nix");
            type_combo.append("flake", ".flake");
            type_combo.set_active_id("nix");
            type_row->pack_start(type_combo, Gtk::PACK_SHRINK);
            area->pack_start(*type_row, Gtk::PACK_SHRINK);

            auto* hint = Gtk::manage(new Gtk::Label(tr("Het bestand wordt nog niet op schijf aangemaakt totdat je in de editor op Opslaan klikt.", "The file is not created on disk until you click Save in the editor.")));
            hint->set_xalign(0.0f);
            hint->set_line_wrap(true);
            hint->get_style_context()->add_class("dim-label");
            area->pack_start(*hint, Gtk::PACK_SHRINK);

            // Auto-adjust extension when type changes (only for simple names)
            type_combo.signal_changed().connect([&]() {
                std::string name = trim(name_entry->get_text());
                if (name.empty()) name = "new-config";
                std::filesystem::path p(name);
                std::string ext = type_combo.get_active_id() == "flake" ? ".flake" : ".nix";
                std::string stem = p.stem().string();
                if (stem.empty()) stem = "new-config";
                // If user typed path fragments, keep basename only
                name_entry->set_text(stem + ext);
            });

            dialog.show_all_children();
            if (dialog.run() != Gtk::RESPONSE_OK) return;

            std::string folder = trim(folder_entry->get_text());
            std::string name = trim(name_entry->get_text());
            const std::string ext = type_combo.get_active_id() == "flake" ? ".flake" : ".nix";
            if (folder.empty()) folder = start_dir;
            if (name.empty()) name = std::string("new-config") + ext;

            // sanitize: only filename, no slashes
            if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) {
                show_error(tr("Ongeldige bestandsnaam", "Invalid filename"),
                           tr("Gebruik alleen een bestandsnaam, geen pad.", "Use only a filename, not a path."));
                return;
            }

            // Ensure extension
            if (ext == ".nix") {
                if (!(name.size() >= 4 && name.substr(name.size() - 4) == ".nix")) name += ".nix";
            } else {
                if (!(name.size() >= 6 && name.substr(name.size() - 6) == ".flake")) name += ".flake";
            }

            std::filesystem::path full = std::filesystem::path(folder) / name;
            std::error_code ec3;
            if (std::filesystem::exists(full, ec3)) {
                if (!confirm(tr("Bestand bestaat al", "File already exists"),
                             tr("Dit bestand bestaat al. Wil je het openen in de editor?", "This file already exists. Do you want to open it in the editor?"))) {
                    return;
                }
                config_path_entry_.set_text(full.string());
                open_config_window(true);
                return;
            }

            config_path_entry_.set_text(full.string());
            // Open editor met standaard skelet; daadwerkelijke creatie gebeurt bij Opslaan (met sudo indien nodig).
            const std::string skeleton = (ext == ".flake") ? default_nixos_flake_skeleton() : default_nixos_config_skeleton();
            open_config_window(true, skeleton);
        } catch (const std::exception& e) {
            show_error(tr("Kon nieuw bestand niet voorbereiden", "Could not prepare new file"), Glib::ustring(e.what()));
        } catch (...) {
            show_error(tr("Kon nieuw bestand niet voorbereiden", "Could not prepare new file"),
                       tr("Onbekende fout.", "Unknown error."));
        }
    }

    void show_firewall_rules_window() {
        if (command_running_) return;

        std::string sudo_password;
        bool needs_pw = firewall_use_sudo_.get_active() && sudo_needs_password();
        if (needs_pw) {
            if (!prompt_sudo_password(sudo_password)) {
                set_status(tr("Geannuleerd.", "Cancelled."));
                return;
            }
        }

        auto run_show = [this](const std::string& pw) -> CommandResult {
            std::string tool = find_program("nixos-firewall-tool");
            if (tool.empty()) tool = "nixos-firewall-tool";
            std::vector<std::string> base = {tool, "show"};
            bool needs_pw = firewall_use_sudo_.get_active() && !pw.empty();
            auto cmd = firewall_use_sudo_.get_active() ? wrap_sudo_cmd(base, needs_pw, !needs_pw) : base;
            return run_command_with_optional_sudo_password(cmd, pw);
        };

        auto format_result = [](const CommandResult& result) -> std::string {
            std::string text = result.output;
            std::string err = trim(result.error);
            if (result.exit_code != 0 && !err.empty()) {
                if (!text.empty() && text.back() != '\n') text += "\n";
                text += "\n[stderr]\n" + err + "\n";
            }
            if (trim(text).empty()) {
                if (result.exit_code != 0 && !err.empty()) {
                    text = err;
                } else {
                    text = tr("(Geen uitvoer ontvangen van nixos-firewall-tool show)", "(No output received from nixos-firewall-tool show)");
                }
                if (result.exit_code != 0) {
                    text += std::string("\n") + tr("Exit code: ", "Exit code: ") + std::to_string(result.exit_code);
                }
            }
            return text;
        };

        auto result = run_show(needs_pw ? sudo_password : "");
        secure_clear_string(sudo_password);
        const std::string text = format_result(result);

        auto win = std::make_unique<Gtk::Window>();
        win->set_title(tr("Firewall-regels", "Firewall rules"));
        win->set_transient_for(*this);
        win->set_default_size(900, 700);
        win->set_border_width(8);

        auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8));
        win->add(*box);

        auto* header_row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        box->pack_start(*header_row, Gtk::PACK_SHRINK);
        auto* title = Gtk::manage(new Gtk::Label(tr("Uitvoer van: nixos-firewall-tool show", "Output of: nixos-firewall-tool show")));
        title->set_xalign(0.0f);
        header_row->pack_start(*title, Gtk::PACK_EXPAND_WIDGET);

        auto* paned = Gtk::manage(new Gtk::Paned(Gtk::ORIENTATION_VERTICAL));
        box->pack_start(*paned, Gtk::PACK_EXPAND_WIDGET);

        // Boven: ruwe uitvoer
        auto* scrolled = Gtk::manage(new Gtk::ScrolledWindow());
        scrolled->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
        auto buffer = Gtk::TextBuffer::create();
        buffer->set_text(text);
        auto* view = Gtk::manage(new Gtk::TextView(buffer));
        view->set_editable(false);
        view->set_cursor_visible(false);
        view->set_monospace(true);
        view->set_wrap_mode(Gtk::WRAP_NONE);
        view->set_left_margin(10);
        view->set_right_margin(10);
        view->set_top_margin(10);
        view->set_bottom_margin(10);
        scrolled->add(*view);
        paned->pack1(*scrolled, true, false);

        // Onder: door gebruiker toegevoegde regels uit Nixonator-config (alleen overzicht)
        auto* bottom = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 6));
        paned->pack2(*bottom, false, false);

        auto* detected_label = Gtk::manage(new Gtk::Label(
            tr("Door jou via Nixonator toegevoegde poortregels (opgeslagen in configuratie):", "Port rules you added via Nixonator (saved in configuration):")));
        detected_label->set_xalign(0.0f);
        bottom->pack_start(*detected_label, Gtk::PACK_SHRINK);

        auto* detected_hint = Gtk::manage(new Gtk::Label(
            tr("Deze lijst toont regels die in de Nixonator-config zijn opgeslagen. Voeg regels toe via 'Poort openen' in het Firewall-tabblad. Selecteer een regel en gebruik 'Verwijder regel' om hem uit de actieve firewall én uit de Nixonator-config te verwijderen. Na een reboot/firewall-reload kun je opgeslagen regels opnieuw toepassen met 'Opgeslagen regels opnieuw toepassen'.",
               "This list shows rules saved in the Nixonator config. Add rules via 'Open port' in the Firewall tab. Select a rule and use 'Remove rule' to remove it from the active firewall and from the Nixonator config. After a reboot/firewall reload you can reapply saved rules with 'Reapply saved rules'.")));
        detected_hint->set_xalign(0.0f);
        detected_hint->set_line_wrap(true);
        detected_hint->get_style_context()->add_class("dim-label");
        bottom->pack_start(*detected_hint, Gtk::PACK_SHRINK);

        struct RuleCols : public Gtk::TreeModel::ColumnRecord {
            Gtk::TreeModelColumn<Glib::ustring> proto;
            Gtk::TreeModelColumn<Glib::ustring> port;
            Gtk::TreeModelColumn<Glib::ustring> icmp_type;
            Gtk::TreeModelColumn<Glib::ustring> ip;
            Gtk::TreeModelColumn<Glib::ustring> dst_ip;
            Gtk::TreeModelColumn<Glib::ustring> stateful;
            Gtk::TreeModelColumn<bool> stateful_bool;
            Gtk::TreeModelColumn<Glib::ustring> ctstate;
            Gtk::TreeModelColumn<Glib::ustring> source;
            RuleCols() { add(proto); add(port); add(icmp_type); add(ip); add(dst_ip); add(stateful); add(stateful_bool); add(ctstate); add(source); }
        };
        auto cols = std::make_shared<RuleCols>();
        auto store = Gtk::ListStore::create(*cols);
        auto* tree = Gtk::manage(new Gtk::TreeView(store));
        tree->append_column(tr("Protocol", "Protocol"), cols->proto);
        tree->append_column(tr("Poort", "Port"), cols->port);
        tree->append_column(tr("ICMP-type", "ICMP type"), cols->icmp_type);
        tree->append_column(tr("Bron-IP", "Source IP"), cols->ip);
        tree->append_column(tr("Doel-IP", "Destination IP"), cols->dst_ip);
        tree->append_column(tr("Stateful", "Stateful"), cols->stateful);
        tree->append_column(tr("CT state", "CT state"), cols->ctstate);
        tree->append_column(tr("Regel/bron", "Rule/source"), cols->source);
        tree->get_selection()->set_mode(Gtk::SELECTION_SINGLE);
        if (auto* c0 = tree->get_column(0)) { c0->set_min_width(90); c0->set_resizable(true); }
        if (auto* c1 = tree->get_column(1)) { c1->set_min_width(90); c1->set_resizable(true); }
        if (auto* c2 = tree->get_column(2)) { c2->set_min_width(140); c2->set_resizable(true); }
        if (auto* c3 = tree->get_column(3)) { c3->set_min_width(180); c3->set_resizable(true); }
        if (auto* c4 = tree->get_column(4)) { c4->set_min_width(180); c4->set_resizable(true); }

        auto* rules_scroll = Gtk::manage(new Gtk::ScrolledWindow());
        rules_scroll->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
        rules_scroll->set_min_content_height(140);
        rules_scroll->add(*tree);
        bottom->pack_start(*rules_scroll, Gtk::PACK_EXPAND_WIDGET);

        auto parse_rules = [this, cols, store]() {
            store->clear();
            for (const auto& r : firewall_user_rules_) {
                auto row = *store->append();
                row[cols->proto] = r.proto;
                row[cols->port] = r.port;
                row[cols->icmp_type] = r.icmp_type;
                row[cols->ip] = r.ip;
                row[cols->dst_ip] = r.dst_ip;
                row[cols->stateful] = r.stateful ? tr("ja", "yes") : tr("nee", "no");
                row[cols->stateful_bool] = r.stateful;
                row[cols->ctstate] = r.ctstate;
                row[cols->source] = tr("Opgeslagen in Nixonator-config", "Saved in Nixonator config");
            }
        };
        parse_rules();

        auto* btn_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        box->pack_start(*btn_box, Gtk::PACK_SHRINK);

        auto* refresh_btn = Gtk::manage(new Gtk::Button(tr("Vernieuwen", "Refresh")));
        refresh_btn->signal_clicked().connect([this, buffer, parse_rules, run_show, format_result]() {
            std::string pw;
            bool needs_pw_now = firewall_use_sudo_.get_active() && sudo_needs_password();
            if (needs_pw_now && !prompt_sudo_password(pw)) return;
            auto res = run_show(needs_pw_now ? pw : "");
            secure_clear_string(pw);
            std::string t = format_result(res);
            buffer->set_text(t);
            parse_rules();
        });
        btn_box->pack_start(*refresh_btn, Gtk::PACK_SHRINK);

        auto* remove_btn = Gtk::manage(new Gtk::Button(tr("Verwijder regel", "Remove rule")));
        remove_btn->get_style_context()->add_class("destructive-action");
        remove_btn->signal_clicked().connect([this, tree, cols, buffer, parse_rules, run_show, format_result]() {
            auto sel = tree->get_selection();
            if (!sel) return;
            auto it = sel->get_selected();
            if (!it) {
                show_error(tr("Geen regel geselecteerd", "No rule selected"),
                           tr("Selecteer eerst een regel uit de lijst.", "Select a rule from the list first."));
                return;
            }
            auto row = *it;
            FirewallUserRule rule;
            rule.proto = normalize_firewall_proto(Glib::ustring(row[cols->proto]));
            rule.port = normalize_firewall_port(Glib::ustring(row[cols->port]));
            rule.ip = normalize_firewall_ip(Glib::ustring(row[cols->ip]));
            rule.dst_ip = normalize_firewall_ip(Glib::ustring(row[cols->dst_ip]));
            rule.stateful = static_cast<bool>(row[cols->stateful_bool]);
            rule.ctstate = rule.stateful ? normalize_firewall_ctstate(Glib::ustring(row[cols->ctstate])) : "";
            rule.icmp_type = rule.proto == "icmp" ? normalize_firewall_icmp_type(Glib::ustring(row[cols->icmp_type])) : "";
            if (rule.proto == "icmp") rule.port.clear();

            std::ostringstream msg;
            msg << tr("Deze regel verwijderen uit de actieve firewall en uit de Nixonator-config?", "Remove this rule from the active firewall and from the Nixonator config?") << "\n\n";
            msg << tr("Protocol: ", "Protocol: ") << rule.proto << "\n";
            if (!rule.port.empty()) msg << tr("Poort: ", "Port: ") << rule.port << "\n";
            if (!rule.icmp_type.empty()) msg << tr("ICMP-type: ", "ICMP type: ") << rule.icmp_type << "\n";
            if (!rule.ip.empty()) msg << tr("Bron-IP: ", "Source IP: ") << rule.ip << "\n";
            if (!rule.dst_ip.empty()) msg << tr("Doel-IP: ", "Destination IP: ") << rule.dst_ip << "\n";
            if (rule.stateful) {
                msg << tr("Stateful: ja", "Stateful: yes") << "\n";
                if (!rule.ctstate.empty()) msg << tr("CT state: ", "CT state: ") << rule.ctstate << "\n";
            }
            if (!confirm(tr("Regel verwijderen?", "Remove rule?"), msg.str())) return;

            std::string sudo_password;
            bool needs_pw = firewall_use_sudo_.get_active() && sudo_needs_password();
            if (needs_pw) {
                if (!prompt_sudo_password(sudo_password)) {
                    set_status(tr("Geannuleerd.", "Cancelled."));
                    return;
                }
            }

            auto base = firewall_command_for_rule("remove", rule.proto, rule.port, rule.ip, rule.dst_ip,
                                                  rule.stateful, rule.ctstate, rule.icmp_type);
            auto cmd = firewall_use_sudo_.get_active() ? wrap_sudo_cmd(base, needs_pw, !needs_pw) : base;
            auto result = run_command_with_optional_sudo_password(cmd, needs_pw ? sudo_password : "");

            // Refresh the "show" output pane so the user can see current state.
            auto show_res = run_show(needs_pw ? sudo_password : "");
            secure_clear_string(sudo_password);
            buffer->set_text(format_result(show_res));

            if (result.exit_code != 0) {
                std::string err = trim(result.error);
                if (err.empty()) err = trim(result.output);
                if (err.empty()) err = tr("Onbekende fout.", "Unknown error.");
                show_error(tr("Regel verwijderen mislukt", "Failed to remove rule"), err);
                parse_rules();
                return;
            }

            remove_firewall_user_rule(rule);
            save_app_config();
            parse_rules();
            set_status(tr("Regel verwijderd uit firewall en configuratie.", "Rule removed from firewall and configuration."));
        });
        btn_box->pack_start(*remove_btn, Gtk::PACK_SHRINK);

        auto* close_btn = Gtk::manage(new Gtk::Button(tr("Sluiten", "Close")));
        close_btn->signal_clicked().connect([w = win.get()]() { w->hide(); });
        btn_box->pack_end(*close_btn, Gtk::PACK_SHRINK);

        win->signal_hide().connect([this]() {
            for (auto it = info_windows_.begin(); it != info_windows_.end(); ) {
                if (!(*it)->get_visible()) it = info_windows_.erase(it);
                else ++it;
            }
        });

        win->show_all();
        info_windows_.push_back(std::move(win));
    }

    static std::string config_dir_path() {
        const char* home = std::getenv("HOME");
        if (!home || !*home) return {};
        return std::string(home) + "/.config";
    }

    static std::string config_file_path() {
        const auto dir = config_dir_path();
        if (dir.empty()) return {};
        return dir + "/nixonator.conf";
    }

    std::string current_theme_mode() const {
        if (theme_dark_.get_active()) return "dark";
        if (theme_light_.get_active()) return "light";
        return "system";
    }

    void set_theme_mode(const std::string& mode) {
        if (mode == "dark") theme_dark_.set_active(true);
        else if (mode == "light") theme_light_.set_active(true);
        else theme_system_.set_active(true);
    }

    static std::vector<std::string> get_installed_font_families() {
        std::vector<std::string> names;

        // Probeer geïnstalleerde fontfamilies op te halen via fontconfig.
        auto r = run_command_capture({"/bin/sh", "-c", "fc-list : family 2>/dev/null | tr ',' '\\n' | sed 's/^[ \\t]*//;s/[ \\t]*$//' | sed '/^$/d' | sort -u"});
        if (r.exit_code == 0 && !r.output.empty()) {
            std::istringstream iss(r.output);
            std::string line;
            while (std::getline(iss, line)) {
                line = trim(line);
                if (line.empty() || line.front() == '.') continue;
                names.push_back(line);
            }
        }

        // Fallback zodat de dropdowns bruikbaar blijven (ook als fc-list ontbreekt).
        if (names.empty()) {
            names = {"Sans", "Serif", "Monospace"};
        }

        std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
            return Glib::ustring(a).lowercase() < Glib::ustring(b).lowercase();
        });
        names.erase(std::unique(names.begin(), names.end()), names.end());
        return names;
    }

    static bool font_family_installed(const std::vector<std::string>& installed, const std::string& family) {
        for (const auto& n : installed) {
            if (n == family) return true;
        }
        return false;
    }

    static std::string choose_installed_font(const std::vector<std::string>& installed,
                                             const std::string& preferred,
                                             const std::vector<std::string>& fallbacks) {
        if (!preferred.empty() && font_family_installed(installed, preferred)) return preferred;
        for (const auto& f : fallbacks) {
            if (font_family_installed(installed, f)) return f;
        }
        if (!installed.empty()) return installed.front();
        return preferred.empty() ? "Sans" : preferred;
    }

    void apply_ui_font() {
        auto settings = Gtk::Settings::get_default();
        if (!settings) return;
        if (ui_font_family_.empty()) return; // alleen expliciet gekozen/geïnstalleerd font toepassen
        std::string family = ui_font_family_;
        int size = ui_font_size_pt_;
        if (size < 8) size = 8;
        if (size > 32) size = 32;
        settings->property_gtk_font_name() = family + " " + std::to_string(size);
    }

    void load_app_config() {
        // Defaults (used on first start or missing config)
        set_app_language(AppLanguage::English);
        ConfigEditorWindow::shared_font_size_pt() = 10;
        ConfigEditorWindow::shared_font_family() = "Monospace";
        set_theme_mode("system");
        saved_window_width_ = 980;
        saved_window_height_ = 700;
        ConfigEditorWindow::shared_window_width() = 1000;
        ConfigEditorWindow::shared_window_height() = 700;
        ui_font_family_ = "Sans";
        ui_font_size_pt_ = 10;

        const std::string path = config_file_path();
        if (!path.empty()) {
            std::ifstream in(path);
            if (in.good()) {
                std::string line;
                while (std::getline(in, line)) {
                    line = trim(line);
                    if (line.empty() || line[0] == '#') continue;
                    const auto eq = line.find('=');
                    if (eq == std::string::npos) continue;
                    std::string key = trim(line.substr(0, eq));
                    std::string value = trim(line.substr(eq + 1));

                    if (key == "language") {
                        set_app_language(app_language_from_code(value));
                    } else if (key == "theme") {
                        set_theme_mode(value);
                    } else if (key == "config_font_size") {
                        try {
                            int size = std::stoi(value);
                            if (size < 8) size = 8;
                            if (size > 36) size = 36;
                            ConfigEditorWindow::shared_font_size_pt() = size;
                        } catch (...) {
                            // ignore invalid value, keep default
                        }
                    } else if (key == "config_font_family") {
                        if (!value.empty()) ConfigEditorWindow::shared_font_family() = value;
                    } else if (key == "window_width") {
                        try {
                            int w = std::stoi(value);
                            if (w >= 640 && w <= 4000) saved_window_width_ = w;
                        } catch (...) {}
                    } else if (key == "window_height") {
                        try {
                            int h = std::stoi(value);
                            if (h >= 480 && h <= 3000) saved_window_height_ = h;
                        } catch (...) {}
                    } else if (key == "config_window_width") {
                        try {
                            int w = std::stoi(value);
                            if (w >= 500 && w <= 4000) ConfigEditorWindow::shared_window_width() = w;
                        } catch (...) {}
                    } else if (key == "config_window_height") {
                        try {
                            int h = std::stoi(value);
                            if (h >= 300 && h <= 3000) ConfigEditorWindow::shared_window_height() = h;
                        } catch (...) {}
                    } else if (key == "ui_font_family") {
                        if (!value.empty()) ui_font_family_ = value;
                    } else if (key == "ui_font_size") {
                        try {
                            int fs = std::stoi(value);
                            if (fs >= 8 && fs <= 32) ui_font_size_pt_ = fs;
                        } catch (...) {}
                    } else if (key == "firewall_user_rules") {
                        load_firewall_user_rules_from_string(value);
                    }
                }
            }
        }

        // Alleen geïnstalleerde fonts toestaan (voorkomt ongeldige/niet-geïnstalleerde keuzes).
        const auto installed = get_installed_font_families();
        if (!installed.empty()) {
            ui_font_family_ = choose_installed_font(installed, ui_font_family_,
                {"Sans", "DejaVu Sans", "Noto Sans", "Ubuntu", "Cantarell"});
            ConfigEditorWindow::shared_font_family() = choose_installed_font(installed, ConfigEditorWindow::shared_font_family(),
                {"Monospace", "DejaVu Sans Mono", "Noto Sans Mono", "Liberation Mono", "JetBrains Mono"});
        } else {
            // Geen betrouwbare detectie: niet blind een mogelijk niet-geïnstalleerd font toepassen.
            ui_font_family_.clear();
            ConfigEditorWindow::shared_font_family().clear();
        }
    }

    static bool write_private_file(const std::string& path, const std::string& content) {
        const std::string dir = std::filesystem::path(path).parent_path().string();
        std::string tmpl = (dir.empty() ? std::string(".") : dir) + "/.nixonator-tmp-XXXXXX";
        std::vector<char> pathbuf(tmpl.begin(), tmpl.end());
        pathbuf.push_back('\0');
        const int fd = ::mkstemp(pathbuf.data());
        if (fd < 0) return false;
        const std::string tmp = pathbuf.data();
        (void)::fchmod(fd, 0600);
        const char* data = content.data();
        size_t remaining = content.size();
        bool ok = true;
        while (remaining > 0) {
            const ssize_t written = ::write(fd, data, remaining);
            if (written < 0) {
                if (errno == EINTR) continue;
                ok = false;
                break;
            }
            data += static_cast<size_t>(written);
            remaining -= static_cast<size_t>(written);
        }
        if (ok && ::fsync(fd) != 0) ok = false;
        if (::close(fd) != 0) ok = false;
        if (!ok) {
            ::unlink(tmp.c_str());
            return false;
        }
        if (::rename(tmp.c_str(), path.c_str()) != 0) {
            ::unlink(tmp.c_str());
            return false;
        }
        (void)::chmod(path.c_str(), 0600);
        return true;
    }

    void save_app_config() const {
        const std::string dir = config_dir_path();
        const std::string path = config_file_path();
        if (dir.empty() || path.empty()) return;

        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) return;

        int width = saved_window_width_;
        int height = saved_window_height_;
        // Bij reeds voor gedefineerde vensters heeft de standaard afmeting de voorkeur.
        if (const_cast<NixonatorWindow*>(this)->get_realized()) {
            const_cast<NixonatorWindow*>(this)->get_size(width, height);
        }
        if (width < 640) width = 640;
        if (height < 480) height = 480;

        std::ostringstream out;
        out << "# Nixonator configuration\n";
        out << "language=" << app_language_code() << "\n";
        out << "theme=" << current_theme_mode() << "\n";
        out << "config_font_size=" << ConfigEditorWindow::shared_font_size_pt() << "\n";
        out << "config_font_family=" << ConfigEditorWindow::shared_font_family() << "\n";
        out << "ui_font_family=" << ui_font_family_ << "\n";
        out << "ui_font_size=" << ui_font_size_pt_ << "\n";
        out << "window_width=" << width << "\n";
        out << "window_height=" << height << "\n";
        out << "config_window_width=" << ConfigEditorWindow::shared_window_width() << "\n";
        out << "config_window_height=" << ConfigEditorWindow::shared_window_height() << "\n";
        out << "firewall_user_rules=" << serialize_firewall_user_rules() << "\n";

        (void)write_private_file(path, out.str());
    }

    void ensure_app_config_exists() {
        const std::string path = config_file_path();
        if (path.empty()) return;
        std::error_code ec;
        if (std::filesystem::exists(path, ec)) return;
        save_app_config();
    }

    void apply_settings_to_ui() {
        set_default_size(saved_window_width_, saved_window_height_);
        resize(saved_window_width_, saved_window_height_);
        set_theme_mode(current_theme_mode());

        const auto installed_fonts = get_installed_font_families();
        // Herbouw lettertypes om alleen geinstalleerde fonts te garanderen.
        ui_font_combo_.remove_all();
        config_font_family_combo_.remove_all();
        for (const auto& name : installed_fonts) {
            ui_font_combo_.append(name, name);
            config_font_family_combo_.append(name, name);
        }

        // Gebruik altijd de gedetecteerde lijst (met veilige fallback) zodat dropdowns niet leeg/disabled worden.
        ui_font_family_ = choose_installed_font(installed_fonts, ui_font_family_, {"Sans", "DejaVu Sans", "Noto Sans", "Ubuntu", "Cantarell"});
        ui_font_combo_.set_active_id(ui_font_family_);
        ConfigEditorWindow::shared_font_family() = choose_installed_font(installed_fonts, ConfigEditorWindow::shared_font_family(),
            {"Monospace", "DejaVu Sans Mono", "Noto Sans Mono", "Liberation Mono", "JetBrains Mono"});
        config_font_family_combo_.set_active_id(ConfigEditorWindow::shared_font_family());
        config_font_combo_.set_active_id(std::to_string(ConfigEditorWindow::shared_font_size_pt()));

        apply_language();
        update_config_font_label();
        if (!installed_fonts.empty()) {
            apply_ui_font();
            refresh_config_editor_fonts();
        }
    }

    void on_theme_option_changed() {
        apply_theme_mode();
        if (!suppress_settings_save_) save_app_config();
    }

    void on_system_theme_changed() {
        auto settings = Gtk::Settings::get_default();
        if (!settings) return;
        // Deze handler wordt geblokkeerd tijdens onze eigen apply_theme_mode()-wijzigingen.
        // Ontvangen signalen komen dus van buitenaf; cache altijd de systeemvoorkeur.
        system_prefers_dark_ = settings->property_gtk_application_prefer_dark_theme().get_value();
        if (theme_system_.get_active()) {
            // Houd de weergave in sync als we systeemmodus volgen.
            apply_theme_mode();
        }
    }

    void apply_theme_mode() {
        auto settings = Gtk::Settings::get_default();
        if (!settings) return;
        if (theme_notify_conn_.connected()) theme_notify_conn_.block(true);
        if (theme_dark_.get_active()) {
            settings->property_gtk_application_prefer_dark_theme() = true;
        } else if (theme_light_.get_active()) {
            settings->property_gtk_application_prefer_dark_theme() = false;
        } else {
            // "Systeeminstellingen": herstel de laatst bekende systeemvoorkeur.
            settings->property_gtk_application_prefer_dark_theme() = system_prefers_dark_;
        }
        if (theme_notify_conn_.connected()) theme_notify_conn_.block(false);
    }

    void rebuild_language_list() {
        if (!language_store_) {
            language_store_ = Gtk::ListStore::create(language_columns_);
            language_tree_.set_model(language_store_);
        }
        language_store_->clear();
        struct LangItem { const char* code; const char* name; };
        const LangItem langs[] = {
            {"nl", "Nederlands"},
            {"en", "English"},
            {"de", "Deutsch"},
            {"es", "Español"},
            {"it", "Italiano"},
            {"fr", "Français"},
            {"tr", "Türkçe"},
            {"pt", "Português"},
            {"fi", "Suomi"},
            {"da", "Dansk"},
            {"sv", "Svenska"},
            {"no", "Norsk"}
        };
        const std::string current = app_language_code();
        Gtk::TreeModel::iterator active_it;
        for (const auto& l : langs) {
            auto row = *(language_store_->append());
            row[language_columns_.name] = l.name;
            row[language_columns_.code] = l.code;
            if (l.code == current) active_it = row;
        }
        auto sel = language_tree_.get_selection();
        if (sel) {
            if (active_it) {
                sel->select(active_it);
                // scroll to selected row
                auto path = language_store_->get_path(active_it);
                language_tree_.scroll_to_row(path);
            } else if (language_store_->children().size() > 0) {
                sel->select(language_store_->children().begin());
            }
        }
    }

    void apply_selected_language() {
        std::string code;
        if (language_store_) {
            auto sel = language_tree_.get_selection();
            if (sel) {
                auto it = sel->get_selected();
                if (it) code = Glib::ustring((*it)[language_columns_.code]);
            }
        }
        if (code.empty()) code = app_language_code();
        set_app_language(app_language_from_code(code));
        apply_language();
        save_app_config();
    }

    void apply_language() {
        set_title("Nixonator");
        if (header_) {
            header_->set_title("Nixonator");
            header_->set_subtitle(tr("NixOS systeembeheer", "NixOS system management"));
        }
        if (header_refresh_btn_) header_refresh_btn_->set_tooltip_text(tr("Generaties vernieuwen", "Refresh generations"));

        // Notebook tabs
        if (main_notebook_.get_n_pages() >= 4) {
            main_notebook_.set_tab_label_text(*main_notebook_.get_nth_page(0), tr("Systeem", "System"));
            main_notebook_.set_tab_label_text(*main_notebook_.get_nth_page(1), tr("Statistieken", "Statistics"));
            main_notebook_.set_tab_label_text(*main_notebook_.get_nth_page(2), tr("Instellingen", "Settings"));
            main_notebook_.set_tab_label_text(*main_notebook_.get_nth_page(3), tr("Info", "Info"));
        }
        if (system_notebook_.get_n_pages() >= 6) {
            system_notebook_.set_tab_label_text(*system_notebook_.get_nth_page(0), tr("Generaties", "Generations"));
            system_notebook_.set_tab_label_text(*system_notebook_.get_nth_page(1), "Rebuild");
            system_notebook_.set_tab_label_text(*system_notebook_.get_nth_page(2), tr("Opschonen", "Cleanup"));
            system_notebook_.set_tab_label_text(*system_notebook_.get_nth_page(3), tr("Configuratie", "Configuration"));
            system_notebook_.set_tab_label_text(*system_notebook_.get_nth_page(4), tr("Kanalen", "Channels"));
            system_notebook_.set_tab_label_text(*system_notebook_.get_nth_page(5), tr("Firewall", "Firewall"));
        }
        if (stats_title_label_) {
            stats_title_label_->set_markup(tr("<span size='15000' weight='bold'>Systeemstatistieken</span>", "<span size='15000' weight='bold'>System statistics</span>"));
        }
        if (stats_subtitle_label_) {
            stats_subtitle_label_->set_text(tr("Overzicht van schijf-, geheugen- en processorgebruik", "Overview of disk, memory and CPU usage"));
        }
        const Glib::ustring stat_titles[] = {
            tr("Gebruikte ruimte voor generaties", "Used space for generations"),
            tr("Generaties", "Generations"),
            tr("Geheugen", "Memory"),
            tr("Processor", "Processor"),
            tr("Systeemschijf", "System disk"),
            tr("Laatst bijgewerkt", "Last updated")
        };
        for (size_t i = 0; i < stats_card_title_labels_.size() && i < sizeof(stat_titles) / sizeof(stat_titles[0]); ++i) {
            stats_card_title_labels_[i]->set_markup(Glib::ustring("<b>") + Glib::Markup::escape_text(stat_titles[i]) + "</b>");
        }
        if (stats_refresh_button_) stats_refresh_button_->set_label(tr("Vernieuwen", "Refresh"));
        if (stats_loaded_) schedule_statistics_refresh();

        // Settings
        if (settings_title_label_) settings_title_label_->set_markup(tr("<span size='16000' weight='bold'>Instellingen</span>", "<span size='16000' weight='bold'>Settings</span>"));
        if (appearance_frame_) appearance_frame_->set_label(tr("Applicatie-interface", "Application interface"));
        theme_system_.set_label(tr("Meegaan met systeeminstellingen", "Follow system settings"));
        theme_light_.set_label(tr("Licht weergeven", "Light mode"));
        theme_dark_.set_label(tr("Donker weergeven", "Dark mode"));
        if (theme_hint_label_) theme_hint_label_->set_text(tr("Kies hoe Nixonator wordt weergegeven.", "Choose how Nixonator is displayed."));
        if (font_frame_) font_frame_->set_label(tr("Font instellen", "Set font"));
        if (ui_font_label_) ui_font_label_->set_text(tr("Systeemlettertype:", "System font:"));
        if (config_font_label_) config_font_label_->set_text(tr("Lettertype configuratievenster:", "Config window font:"));
        if (apply_ui_font_button_) apply_ui_font_button_->set_label(tr("Toepassen", "Apply"));
        if (apply_font_button_) apply_font_button_->set_label(tr("Toepassen", "Apply"));
        if (font_current_label_) font_current_label_->set_text(tr("Huidig:", "Current:"));
        if (language_frame_) language_frame_->set_label(tr("Taal", "Language"));
        if (apply_language_button_) apply_language_button_->set_label(tr("Toepassen", "Apply"));
        if (language_hint_label_) language_hint_label_->set_text(tr("Kies de taal van de applicatie.", "Choose the application language."));
        rebuild_language_list();

        // Generations
        if (generations_info_label_) generations_info_label_->set_text(tr("Overzicht van systeemgeneraties uit /nix/var/nix/profiles/system.", "Overview of system generations from /nix/var/nix/profiles/system."));
        if (generations_version_title_label_) generations_version_title_label_->set_text(tr("Huidige NixOS-versie:", "Current NixOS version:"));
        if (generations_refresh_button_) generations_refresh_button_->set_label(tr("Vernieuwen", "Refresh"));
        generation_switch_button_.set_label(tr("Geselecteerde generatie switchen", "Switch selected generation"));
        generation_boot_button_.set_label(tr("Geselecteerde generatie booten", "Boot selected generation"));
        generation_delete_button_.set_label(tr("Geselecteerde generatie verwijderen", "Delete selected generation"));
        if (generations_note_label_) generations_note_label_->set_text(tr("Selecteer een generatie in de lijst en kies daarna 'switch' (nu activeren) of 'boot' (bij volgende herstart).", "Select a generation in the list, then choose 'switch' (activate now) or 'boot' (activate on next reboot)."));
        if (auto* c0 = gen_tree_.get_column(0)) c0->set_title(tr("Generatie", "Generation"));
        if (auto* c1 = gen_tree_.get_column(1)) c1->set_title(tr("Bouwdatum", "Build date"));
        if (auto* c2 = gen_tree_.get_column(2)) c2->set_title(tr("Huidige", "Current version"));
        if (auto* c3 = gen_tree_.get_column(3)) c3->set_title(tr("Kernelversie", "Kernel version"));
        if (auto* c4 = gen_tree_.get_column(4)) c4->set_title(tr("Status", "Status"));
        refresh_generation_status_labels();

        // Rebuild
        if (rebuild_action_title_) rebuild_action_title_->set_text(tr("Actie:", "Action:"));
        action_switch_.set_label(tr("switch (nu activeren)", "switch (activate now)"));
        action_boot_.set_label(tr("boot (activeren bij herstart)", "boot (activate on reboot)"));
        if (rebuild_options_frame_) rebuild_options_frame_->set_label(tr("Opties", "Options"));
        opt_upgrade_.set_label(tr("--upgrade (kanalen/upstream bijwerken)", "--upgrade (update channels/upstream)"));
        opt_show_trace_.set_label(tr("--show-trace (meer foutdetails)", "--show-trace (more error details)"));
        opt_flake_.set_label(tr("Gebruik flake:", "Use flake:"));
        flake_entry_.set_placeholder_text(tr("bijv. /etc/nixos#hostname", "e.g. /etc/nixos#hostname"));
        if (rebuild_cmd_title_) rebuild_cmd_title_->set_text(tr("Commando:", "Command:"));
        if (rebuild_output_label_) rebuild_output_label_->set_text(tr("Uitvoer", "Output"));
        if (rebuild_cmd_frame_) rebuild_cmd_frame_->set_label(tr("Commando-preview", "Command preview"));
        if (rebuild_clear_button_) rebuild_clear_button_->set_label(tr("Uitvoer wissen", "Clear output"));
        if (rebuild_output_frame_) rebuild_output_frame_->set_label(tr("Uitvoer", "Output"));
        rebuild_button_.set_label(tr("Rebuild starten", "Start rebuild"));
        build_reset_button_.set_label(tr("NixOS build-teller resetten", "Reset NixOS build counter"));
        cancel_button_.set_label(tr("Stoppen", "Stop"));
        if (rebuild_note_label_) rebuild_note_label_->set_text(tr(
            "Voer een systeemrebuild uit. Kies 'switch' om direct te activeren, of 'boot' om alleen bij de volgende herstart te activeren.",
            "Run a system rebuild. Choose 'switch' to activate now, or 'boot' to activate only on the next reboot."));
        if (rebuild_bottom_note_label_) rebuild_bottom_note_label_->set_text(tr(
            "Let op: een rebuild heeft beheerdersrechten nodig. Nixonator gebruikt sudo en vraagt (indien nodig) je wachtwoord in een GUI-venster. Zorg dat nixos-rebuild op NixOS aanwezig is.",
            "Note: a rebuild requires administrator privileges. Nixonator uses sudo and asks for your password in a GUI window if needed. Make sure nixos-rebuild is available on NixOS."));

        // Config
        if (config_desc_label_) config_desc_label_->set_text(tr("Bekijk of bewerk het NixOS-configuratiebestand. De weergave/bewerking opent in een apart venster.", "View or edit the NixOS configuration file. Viewing/editing opens in a separate window."));
        if (config_file_frame_) config_file_frame_->set_label(tr("Configuratiebestand", "Configuration file"));
        if (config_path_label_) config_path_label_->set_text(tr("Pad:", "Path:"));
        if (config_browse_button_) config_browse_button_->set_label(tr("Bladeren...", "Browse..."));
        if (config_view_button_) config_view_button_->set_label(tr("Bekijken", "View"));
        if (config_edit_button_) config_edit_button_->set_label(tr("Bewerken", "Edit"));
        if (config_new_button_) config_new_button_->set_label(tr("Nieuw bestand...", "New file..."));
        if (config_note_label_) config_note_label_->set_text(tr("Bewerken gebruikt een apart venster met nvim-achtige kleuren. Opslaan schrijft het bestand terug via sudo (met GUI-wachtwoordprompt indien nodig).", "Editing uses a separate window with Neovim-like colors. Saving writes the file back via sudo (with a GUI password prompt if needed)."));

        // Firewall
        if (firewall_desc_label_) firewall_desc_label_->set_text(tr("Open firewallpoorten via de actieve NixOS-firewall (iptables/nixos-fw). Aangepaste regels worden in de Nixonator-config opgeslagen en kunnen na een herstart/firewall-reload opnieuw worden toegepast.", "Open firewall ports via the active NixOS firewall (iptables/nixos-fw). Custom rules are saved in the Nixonator config and can be reapplied after a restart/firewall reload."));
        if (firewall_action_frame_) firewall_action_frame_->set_label(tr("Firewall-actie", "Firewall action"));
        if (firewall_protocol_label_) firewall_protocol_label_->set_text(tr("Protocol:", "Protocol:"));
        if (firewall_icmp_type_label_) firewall_icmp_type_label_->set_text(tr("ICMP-type:", "ICMP type:"));
        rebuild_firewall_icmp_type_combo();
        if (firewall_port_label_) firewall_port_label_->set_text(tr("Poort:", "Port:"));
        if (firewall_ip_label_) firewall_ip_label_->set_text(tr("Bron-IP (optioneel):", "Source IP (optional):"));
        if (firewall_dst_ip_label_) firewall_dst_ip_label_->set_text(tr("Doel-IP (optioneel):", "Destination IP (optional):"));
        if (firewall_ctstate_label_) firewall_ctstate_label_->set_text(tr("CT state(s) (optioneel):", "CT state(s) (optional):"));
        firewall_port_entry_.set_placeholder_text(tr("bijv. 443", "e.g. 443"));
        firewall_ip_entry_.set_placeholder_text(tr("bijv. 192.168.1.10 of 10.0.0.0/24", "e.g. 192.168.1.10 or 10.0.0.0/24"));
        firewall_dst_ip_entry_.set_placeholder_text(tr("bijv. 10.0.0.5 of 10.0.0.0/24", "e.g. 10.0.0.5 or 10.0.0.0/24"));
        firewall_ctstate_add_button_.set_label(tr("Toevoegen", "Add"));
        firewall_ctstate_clear_button_.set_label(tr("Wissen", "Clear"));
        firewall_ctstate_selected_label_.set_tooltip_text(tr("Geselecteerde CT states voor deze regel", "Selected CT states for this rule"));
        refresh_firewall_ctstate_selected_label();
        firewall_stateful_.set_label(tr("Stateful regel", "Stateful rule"));
        firewall_use_sudo_.set_label(tr("Als root uitvoeren (sudo)", "Run as root (sudo)"));
        if (firewall_cmd_title_) firewall_cmd_title_->set_text(tr("Commando:", "Command:"));
        firewall_open_button_.set_label(tr("Poort openen", "Open port"));
        firewall_reset_button_.set_label(tr("Firewall resetten", "Reset firewall"));
        firewall_help_button_.set_label(tr("Help", "Help"));
        firewall_show_button_.set_label(tr("Regels tonen", "Show rules"));
        firewall_apply_saved_button_.set_label(tr("Opgeslagen regels opnieuw toepassen", "Reapply saved rules"));
        firewall_cancel_button_.set_label(tr("Stoppen", "Stop"));
        if (firewall_clear_button_) firewall_clear_button_->set_label(tr("Uitvoer wissen", "Clear output"));
        if (firewall_output_frame_) firewall_output_frame_->set_label(tr("Uitvoer", "Output"));
        if (firewall_note_label_) firewall_note_label_->set_text(tr("Regels worden toegepast via iptables/nftables op de NixOS-firewall (nixos-fw). Aangepaste regels die je via Nixonator toevoegt worden opgeslagen in de Nixonator-config; gebruik 'Opgeslagen regels opnieuw toepassen' na een reboot of firewall-reload. Voor blijvende regels kun je ze ook in configuration.nix opnemen. Sommige acties vereisen sudo.", "Rules are applied via iptables/nftables to the NixOS firewall (nixos-fw). Custom rules you add via Nixonator are saved in the Nixonator config; use 'Reapply saved rules' after a reboot or firewall reload. For permanent rules, also add them to configuration.nix. Some actions require sudo."));
        if (config_tip_label_) config_tip_label_->set_text(tr("Tip: op flake-systemen kan je configuratie ook elders staan (bijv. /etc/nixos/flake.nix of een repo-pad).", "Tip: on flake-based systems your configuration may be elsewhere (e.g. /etc/nixos/flake.nix or a repo path)."));

        // Channels
        if (channels_desc_label_) channels_desc_label_->set_text(tr("Beheer Nix-kanalen. Je kunt een kanaal updaten of het kanaal-URL wijzigen/toevoegen en daarna updaten (handig voor upgrades).", "Manage Nix channels. You can update a channel or add/change its URL and then update it (useful for upgrades)."));
        if (channels_list_frame_) channels_list_frame_->set_label(tr("Huidige kanalen", "Current channels"));
        if (auto* cc0 = channels_tree_.get_column(0)) cc0->set_title(tr("Naam", "Name"));
        if (auto* cc1 = channels_tree_.get_column(1)) cc1->set_title("URL");
        if (auto* cc2 = channels_tree_.get_column(2)) cc2->set_title(tr("Status", "Status"));
        channels_refresh_button_.set_label(tr("Lijst vernieuwen", "Refresh list"));
        channel_use_sudo_.set_label(tr("Als root uitvoeren (sudo) voor nix-channel (systeemkanalen)", "Run as root (sudo) for nix-channel (system channels)"));
        if (channels_edit_frame_) channels_edit_frame_->set_label(tr("Kanaal wijzigen / updaten", "Change / update channel"));
        if (channels_name_label_) channels_name_label_->set_text(tr("Naam:", "Name:"));
        channel_name_entry_.set_placeholder_text(tr("bijv. nixos", "e.g. nixos"));
        if (channels_url_label_) channels_url_label_->set_text(tr("URL:", "URL:"));
        channel_url_entry_.set_placeholder_text("https://nixos.org/channels/nixos-24.11");
        if (channels_cmd_title_) channels_cmd_title_->set_text(tr("Commando:", "Command:"));
        channel_update_button_.set_label(tr("Kanaal updaten", "Update channel"));
        channel_add_update_button_.set_label(tr("Toevoegen/wijzigen + updaten", "Add/change + update"));
        channel_cancel_button_.set_label(tr("Stoppen", "Stop"));
        if (channels_clear_button_) channels_clear_button_->set_label(tr("Uitvoer wissen", "Clear output"));
        if (channels_output_frame_) channels_output_frame_->set_label(tr("Uitvoer", "Output"));
        if (channels_note_label_) channels_note_label_->set_text(tr("Let op: voor systeemkanalen is meestal sudo nodig. Na kanaal wijzigen/updaten doe je normaal een rebuild voor de upgrade.", "Note: system channels usually require sudo. After changing/updating a channel, you normally run a rebuild for the upgrade."));

        // Cleanup
        if (cleanup_desc_label_) cleanup_desc_label_->set_text(tr("Ruim NixOS/Nix-opslag op. Kies een actie en voer deze uit. Sommige acties vragen om sudo.", "Clean up NixOS/Nix storage. Choose an action and run it. Some actions require sudo."));
        if (cleanup_action_frame_) cleanup_action_frame_->set_label(tr("Opruimacties", "Cleanup actions"));
        cleanup_gc_.set_label(tr("Garbage collection (ongebruikte store-paden opruimen)", "Garbage collection (remove unused store paths)"));
        cleanup_gc_d_.set_label(tr("Garbage collection + oude generaties verwijderen (nix-collect-garbage -d)", "Garbage collection + remove old generations (nix-collect-garbage -d)"));
        cleanup_optimise_.set_label(tr("Store optimaliseren (nix-store --optimise)", "Optimise store (nix-store --optimise)"));
        cleanup_older_than_.set_label(tr("Alleen ouder dan verwijderen:", "Only delete older than:"));
        cleanup_older_than_entry_.set_placeholder_text(tr("bijv. 7d, 30d, 2w", "e.g. 7d, 30d, 2w"));
        cleanup_use_sudo_.set_label(tr("Als root uitvoeren (sudo)", "Run as root (sudo)"));
        if (cleanup_cmd_title_) cleanup_cmd_title_->set_text(tr("Commando:", "Command:"));
        cleanup_button_.set_label(tr("Opschonen starten", "Start cleanup"));
        cleanup_cancel_button_.set_label(tr("Stoppen", "Stop"));
        if (cleanup_clear_button_) cleanup_clear_button_->set_label(tr("Uitvoer wissen", "Clear output"));
        if (cleanup_output_frame_) cleanup_output_frame_->set_label(tr("Uitvoer", "Output"));
        if (cleanup_note_label_) cleanup_note_label_->set_text(tr(
            "Tip: 'nix-collect-garbage -d' verwijdert ook oude generaties (behalve waar nog naar verwezen wordt). Als sudo nodig is, vraagt Nixonator om je wachtwoord in een GUI-venster.",
            "Tip: 'nix-collect-garbage -d' also removes old generations (except those still referenced). If sudo is needed, Nixonator will ask for your password in a GUI window."));

        // Info
        if (info_version_label_) info_version_label_->set_markup(tr("<span size='18000'>Versie 0.5</span>", "<span size='18000'>Version 0.5</span>"));
        if (info_author_label_) info_author_label_->set_markup(tr("<span size='16000'>Gemaakt door Nix-Coder.</span>", "<span size='16000'>Made by Nix-Coder.</span>"));
        if (info_year_label_) info_year_label_->set_markup(tr("<span size='15000'>Copyright (c) 2026 - 2027</span>", "<span size='15000'>Copyright (c) 2026 - 2027</span>"));
        if (info_email_label_) info_email_label_->set_markup("<span size='14000'>pinguin_force@hotmail.com</span>");
        if (info_license_button_) info_license_button_->set_label(tr("Licentie", "License"));
    }

    Gtk::Widget* build_settings_page() {
        auto* outer = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 12));
        outer->set_border_width(16);

        settings_title_label_ = Gtk::manage(new Gtk::Label());
        settings_title_label_->set_markup("<span size='16000' weight='bold'>Instellingen</span>");
        settings_title_label_->set_xalign(0.0f);
        outer->pack_start(*settings_title_label_, Gtk::PACK_SHRINK);

        appearance_frame_ = Gtk::manage(new Gtk::Frame("Applicatie-interface"));
        outer->pack_start(*appearance_frame_, Gtk::PACK_SHRINK);

        auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8));
        box->set_border_width(12);
        appearance_frame_->add(*box);

        theme_light_.join_group(theme_system_);
        theme_dark_.join_group(theme_system_);
        theme_system_.set_active(true);

        theme_system_.signal_toggled().connect(sigc::mem_fun(*this, &NixonatorWindow::on_theme_option_changed));
        theme_light_.signal_toggled().connect(sigc::mem_fun(*this, &NixonatorWindow::on_theme_option_changed));
        theme_dark_.signal_toggled().connect(sigc::mem_fun(*this, &NixonatorWindow::on_theme_option_changed));

        box->pack_start(theme_system_, Gtk::PACK_SHRINK);
        box->pack_start(theme_light_, Gtk::PACK_SHRINK);
        box->pack_start(theme_dark_, Gtk::PACK_SHRINK);

        theme_hint_label_ = Gtk::manage(new Gtk::Label("Kies hoe Nixonator wordt weergegeven."));
        theme_hint_label_->set_xalign(0.0f);
        theme_hint_label_->get_style_context()->add_class("dim-label");
        theme_hint_label_->set_margin_top(6);
        box->pack_start(*theme_hint_label_, Gtk::PACK_SHRINK);

        font_frame_ = Gtk::manage(new Gtk::Frame("Font instellen"));
        outer->pack_start(*font_frame_, Gtk::PACK_SHRINK);

        auto* font_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8));
        font_box->set_border_width(12);
        font_frame_->add(*font_box);

        auto* font_grid = Gtk::manage(new Gtk::Grid());
        font_grid->set_row_spacing(8);
        font_grid->set_column_spacing(8);
        font_box->pack_start(*font_grid, Gtk::PACK_SHRINK);

        // System/UI font
        ui_font_label_ = Gtk::manage(new Gtk::Label("Systeemlettertype:"));
        ui_font_label_->set_xalign(0.0f);
        ui_font_label_->set_halign(Gtk::ALIGN_START);
        font_grid->attach(*ui_font_label_, 0, 0, 1, 1);

        ui_font_combo_.remove_all();
        const auto installed_ui_fonts = get_installed_font_families();
        for (const auto& name : installed_ui_fonts) {
            ui_font_combo_.append(name, name);
        }
        ui_font_family_ = choose_installed_font(installed_ui_fonts, ui_font_family_,
            {"Sans", "DejaVu Sans", "Noto Sans", "Ubuntu", "Cantarell"});
        ui_font_combo_.set_active_id(ui_font_family_);
        ui_font_combo_.set_hexpand(true);
        ui_font_combo_.set_halign(Gtk::ALIGN_FILL);
        font_grid->attach(ui_font_combo_, 1, 0, 1, 1);

        ui_font_size_combo_.remove_all();
        for (int size = 8; size <= 32; ++size) {
            const std::string s = std::to_string(size);
            ui_font_size_combo_.append(s, s + " pt");
        }
        ui_font_size_combo_.set_active_id(std::to_string(ui_font_size_pt_));
        ui_font_size_combo_.set_size_request(90, -1);
        font_grid->attach(ui_font_size_combo_, 2, 0, 1, 1);

        apply_ui_font_button_ = Gtk::manage(new Gtk::Button("Toepassen"));
        apply_ui_font_button_->signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::apply_selected_ui_font));
        font_grid->attach(*apply_ui_font_button_, 3, 0, 1, 1);

        // Config editor font (family + size)
        config_font_label_ = Gtk::manage(new Gtk::Label("Lettertype configuratievenster:"));
        config_font_label_->set_xalign(0.0f);
        config_font_label_->set_halign(Gtk::ALIGN_START);
        font_grid->attach(*config_font_label_, 0, 1, 1, 1);

        config_font_family_combo_.remove_all();
        const auto installed_cfg_fonts = get_installed_font_families();
        for (const auto& name : installed_cfg_fonts) {
            config_font_family_combo_.append(name, name);
        }
        ConfigEditorWindow::shared_font_family() = choose_installed_font(installed_cfg_fonts, ConfigEditorWindow::shared_font_family(),
            {"Monospace", "DejaVu Sans Mono", "Noto Sans Mono", "Liberation Mono", "JetBrains Mono"});
        config_font_family_combo_.set_active_id(ConfigEditorWindow::shared_font_family());
        config_font_family_combo_.set_hexpand(true);
        config_font_family_combo_.set_halign(Gtk::ALIGN_FILL);
        font_grid->attach(config_font_family_combo_, 1, 1, 1, 1);

        config_font_combo_.remove_all();
        for (int size = 8; size <= 36; ++size) {
            std::string s = std::to_string(size);
            config_font_combo_.append(s, s + " pt");
        }
        config_font_combo_.set_active_id(std::to_string(ConfigEditorWindow::shared_font_size_pt()));
        config_font_combo_.set_size_request(90, -1);
        font_grid->attach(config_font_combo_, 2, 1, 1, 1);

        apply_font_button_ = Gtk::manage(new Gtk::Button("Toepassen"));
        apply_font_button_->signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::apply_selected_config_font));
        font_grid->attach(*apply_font_button_, 3, 1, 1, 1);

        auto* current_row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 6));
        font_box->pack_start(*current_row, Gtk::PACK_SHRINK);
        font_current_label_ = Gtk::manage(new Gtk::Label("Huidig:"));
        font_current_label_->get_style_context()->add_class("dim-label");
        font_current_label_->set_xalign(0.0f);
        current_row->pack_start(*font_current_label_, Gtk::PACK_SHRINK);

        update_config_font_label();
        config_font_size_label_.set_xalign(0.0f);
        config_font_size_label_.get_style_context()->add_class("dim-label");
        current_row->pack_start(config_font_size_label_, Gtk::PACK_SHRINK);

        language_frame_ = Gtk::manage(new Gtk::Frame("Taal"));
        outer->pack_start(*language_frame_, Gtk::PACK_SHRINK);

        auto* lang_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8));
        lang_box->set_border_width(12);
        language_frame_->add(*lang_box);

        auto* lang_row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        lang_box->pack_start(*lang_row, Gtk::PACK_SHRINK);

        language_store_ = Gtk::ListStore::create(language_columns_);
        language_tree_.set_model(language_store_);
        language_tree_.append_column("Taal", language_columns_.name);
        language_tree_.set_headers_visible(false);
        language_tree_.get_selection()->set_mode(Gtk::SELECTION_SINGLE);
        language_tree_.signal_row_activated().connect([this](const Gtk::TreeModel::Path&, Gtk::TreeViewColumn*) {
            apply_selected_language();
        });
        language_scroll_.set_policy(Gtk::POLICY_NEVER, Gtk::POLICY_AUTOMATIC);
        language_scroll_.set_min_content_height(150); // ~5 items zichtbaar
        language_scroll_.set_propagate_natural_width(true);
        language_scroll_.add(language_tree_);
        lang_row->pack_start(language_scroll_, Gtk::PACK_SHRINK);

        apply_language_button_ = Gtk::manage(new Gtk::Button("Toepassen"));
        apply_language_button_->set_valign(Gtk::ALIGN_START);
        apply_language_button_->signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::apply_selected_language));
        lang_row->pack_start(*apply_language_button_, Gtk::PACK_SHRINK);

        language_hint_label_ = Gtk::manage(new Gtk::Label("Kies de taal van de applicatie."));
        language_hint_label_->set_xalign(0.0f);
        language_hint_label_->get_style_context()->add_class("dim-label");
        lang_box->pack_start(*language_hint_label_, Gtk::PACK_SHRINK);

        return outer;
    }

    Gtk::Widget* build_info_page() {
        auto* outer = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL));
        outer->set_border_width(40);

        auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 14));
        box->set_valign(Gtk::ALIGN_CENTER);
        box->set_halign(Gtk::ALIGN_CENTER);
        box->set_vexpand(true);
        outer->pack_start(*box, Gtk::PACK_EXPAND_WIDGET);

        auto* title = Gtk::manage(new Gtk::Label());
        title->set_markup("<span size='36000' weight='bold'>Nixonator</span>");
        title->set_xalign(0.5f);
        title->set_justify(Gtk::JUSTIFY_CENTER);
        box->pack_start(*title, Gtk::PACK_SHRINK);

        info_version_label_ = Gtk::manage(new Gtk::Label());
        info_version_label_->set_markup("<span size='18000'>Versie 0.5</span>");
        info_version_label_->set_xalign(0.5f);
        info_version_label_->set_justify(Gtk::JUSTIFY_CENTER);
        box->pack_start(*info_version_label_, Gtk::PACK_SHRINK);

        info_author_label_ = Gtk::manage(new Gtk::Label());
        info_author_label_->set_markup("<span size='16000'>Gemaakt door Nix-Coder.</span>");
        info_author_label_->set_xalign(0.5f);
        info_author_label_->set_justify(Gtk::JUSTIFY_CENTER);
        box->pack_start(*info_author_label_, Gtk::PACK_SHRINK);

        info_year_label_ = Gtk::manage(new Gtk::Label());
        info_year_label_->set_markup("<span size='15000'>Copyright (c) 2026 - 2027</span>");
        info_year_label_->set_xalign(0.5f);
        info_year_label_->set_justify(Gtk::JUSTIFY_CENTER);
        box->pack_start(*info_year_label_, Gtk::PACK_SHRINK);

        info_email_label_ = Gtk::manage(new Gtk::Label());
        info_email_label_->set_markup("<span size='14000'>pinguin_force@hotmail.com</span>");
        info_email_label_->set_xalign(0.5f);
        info_email_label_->set_justify(Gtk::JUSTIFY_CENTER);
        info_email_label_->set_selectable(true);
        box->pack_start(*info_email_label_, Gtk::PACK_SHRINK);

        info_license_button_ = Gtk::manage(new Gtk::Button("Licentie"));
        info_license_button_->set_halign(Gtk::ALIGN_CENTER);
        info_license_button_->set_margin_top(8);
        info_license_button_->signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::show_license_window));
        box->pack_start(*info_license_button_, Gtk::PACK_SHRINK);

        return outer;
    }

    void show_license_window() {
        const Glib::ustring license_text = (GPL3_TEXT && *GPL3_TEXT)
            ? Glib::ustring(GPL3_TEXT)
            : Glib::ustring("GNU General Public License v3 (GPLv3)\n\nLicense text could not be loaded.");

        auto win = std::make_unique<Gtk::Window>();
        win->set_title(tr("Licentie (GPLv3)", "License (GPLv3)"));
        win->set_transient_for(*this);
        win->set_modal(false);
        win->set_default_size(900, 700);

        auto* outer = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8));
        outer->set_border_width(10);
        win->add(*outer);

        auto* info = Gtk::manage(new Gtk::Label(tr("Nixonator is gelicenseerd onder GNU GPL v3 (of later).", "Nixonator is licensed under GNU GPL v3 (or later).")));
        info->set_xalign(0.0f);
        info->set_line_wrap(true);
        outer->pack_start(*info, Gtk::PACK_SHRINK);

        auto* scrolled = Gtk::manage(new Gtk::ScrolledWindow());
        scrolled->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
        outer->pack_start(*scrolled, Gtk::PACK_EXPAND_WIDGET);

        auto* view = Gtk::manage(new Gtk::TextView());
        view->set_editable(false);
        view->set_cursor_visible(false);
        view->set_monospace(true);
        view->set_wrap_mode(Gtk::WRAP_WORD_CHAR);
        view->set_left_margin(10);
        view->set_right_margin(10);
        view->set_top_margin(10);
        view->set_bottom_margin(10);
        view->get_buffer()->set_text(license_text);
        scrolled->add(*view);

        auto* btn_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        outer->pack_start(*btn_box, Gtk::PACK_SHRINK);
        btn_box->pack_end(*Gtk::manage(new Gtk::Label("")), Gtk::PACK_EXPAND_WIDGET);
        auto* close_btn = Gtk::manage(new Gtk::Button(tr("Sluiten", "Close")));
        close_btn->signal_clicked().connect([w = win.get()]() { w->hide(); });
        btn_box->pack_start(*close_btn, Gtk::PACK_SHRINK);

        win->signal_hide().connect([this]() {
            for (auto it = info_windows_.begin(); it != info_windows_.end(); ) {
                if (!(*it)->get_visible()) it = info_windows_.erase(it);
                else ++it;
            }
        });

        win->show_all();
        info_windows_.push_back(std::move(win));
    }

    Gtk::Widget* build_cleanup_page() {
        auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 10));
        box->set_border_width(10);

        cleanup_desc_label_ = Gtk::manage(new Gtk::Label(
            "Ruim NixOS/Nix-opslag op. Kies een actie en voer deze uit. Sommige acties vragen om sudo."));
        cleanup_desc_label_->set_xalign(0.0f);
        cleanup_desc_label_->set_line_wrap(true);
        box->pack_start(*cleanup_desc_label_, Gtk::PACK_SHRINK);

        cleanup_action_frame_ = Gtk::manage(new Gtk::Frame("Opruimacties"));
        box->pack_start(*cleanup_action_frame_, Gtk::PACK_SHRINK);
        auto* inner = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8));
        inner->set_border_width(10);
        cleanup_action_frame_->add(*inner);

        cleanup_gc_d_.join_group(cleanup_gc_);
        cleanup_optimise_.join_group(cleanup_gc_);
        cleanup_gc_.set_active(true);

        inner->pack_start(cleanup_gc_, Gtk::PACK_SHRINK);
        inner->pack_start(cleanup_gc_d_, Gtk::PACK_SHRINK);
        inner->pack_start(cleanup_optimise_, Gtk::PACK_SHRINK);

        auto* older_row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        inner->pack_start(*older_row, Gtk::PACK_SHRINK);
        older_row->pack_start(cleanup_older_than_, Gtk::PACK_SHRINK);
        cleanup_older_than_entry_.set_placeholder_text("bijv. 7d, 30d, 2w");
        cleanup_older_than_entry_.set_hexpand(true);
        cleanup_older_than_entry_.set_sensitive(false);
        older_row->pack_start(cleanup_older_than_entry_, Gtk::PACK_EXPAND_WIDGET);

        cleanup_use_sudo_.set_active(true);
        inner->pack_start(cleanup_use_sudo_, Gtk::PACK_SHRINK);

        auto* preview_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        box->pack_start(*preview_box, Gtk::PACK_SHRINK);
        cleanup_cmd_title_ = Gtk::manage(new Gtk::Label("Commando:"));
        cleanup_cmd_title_->set_xalign(0.0f);
        preview_box->pack_start(*cleanup_cmd_title_, Gtk::PACK_SHRINK);
        cleanup_cmd_preview_.set_xalign(0.0f);
        cleanup_cmd_preview_.set_selectable(true);
        cleanup_cmd_preview_.set_ellipsize(Pango::ELLIPSIZE_END);
        preview_box->pack_start(cleanup_cmd_preview_, Gtk::PACK_EXPAND_WIDGET);

        auto update = sigc::mem_fun(*this, &NixonatorWindow::update_cleanup_command_preview);
        cleanup_gc_.signal_toggled().connect(update);
        cleanup_gc_d_.signal_toggled().connect(update);
        cleanup_optimise_.signal_toggled().connect(update);
        cleanup_use_sudo_.signal_toggled().connect(update);
        cleanup_older_than_.signal_toggled().connect([this]() {
            cleanup_older_than_entry_.set_sensitive(cleanup_older_than_.get_active() && !command_running_);
            update_cleanup_command_preview();
        });
        cleanup_older_than_entry_.signal_changed().connect(update);

        auto* btn_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        box->pack_start(*btn_box, Gtk::PACK_SHRINK);
        cleanup_button_.get_style_context()->add_class("destructive-action");
        cleanup_button_.signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::on_cleanup_clicked));
        btn_box->pack_start(cleanup_button_, Gtk::PACK_SHRINK);
        cleanup_cancel_button_.set_sensitive(false);
        cleanup_cancel_button_.signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::on_cancel_clicked));
        btn_box->pack_start(cleanup_cancel_button_, Gtk::PACK_SHRINK);

        cleanup_clear_button_ = Gtk::manage(new Gtk::Button("Uitvoer wissen"));
        cleanup_clear_button_->signal_clicked().connect([this]() { if (cleanup_output_buffer_) cleanup_output_buffer_->set_text(""); });
        btn_box->pack_end(*cleanup_clear_button_, Gtk::PACK_SHRINK);

        cleanup_output_frame_ = Gtk::manage(new Gtk::Frame("Uitvoer"));
        box->pack_start(*cleanup_output_frame_, Gtk::PACK_EXPAND_WIDGET);
        auto* scrolled = Gtk::manage(new Gtk::ScrolledWindow());
        scrolled->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
        cleanup_output_frame_->add(*scrolled);
        cleanup_output_buffer_ = Gtk::TextBuffer::create();
        cleanup_output_view_.set_buffer(cleanup_output_buffer_);
        cleanup_output_view_.set_editable(false);
        cleanup_output_view_.set_monospace(true);
        cleanup_output_view_.set_wrap_mode(Gtk::WRAP_WORD_CHAR);
        cleanup_output_view_.set_left_margin(6);
        cleanup_output_view_.set_right_margin(6);
        cleanup_output_view_.set_top_margin(6);
        cleanup_output_view_.set_bottom_margin(6);
        scrolled->add(cleanup_output_view_);

        cleanup_note_label_ = Gtk::manage(new Gtk::Label(
            "Tip: 'nix-collect-garbage -d' verwijdert ook oude generaties (behalve waar nog naar verwezen wordt). "
            "Als sudo nodig is, vraagt Nixonator om je wachtwoord in een GUI-venster."));
        cleanup_note_label_->set_xalign(0.0f);
        cleanup_note_label_->set_line_wrap(true);
        cleanup_note_label_->get_style_context()->add_class("dim-label");
        box->pack_start(*cleanup_note_label_, Gtk::PACK_SHRINK);

        return box;
    }

    void set_status(const std::string&) {
        // Statusbalk onderaan venster bewust verwijderd.
    }

    Gtk::TextView& active_output_view() {
        if (active_task_ == ActiveTask::Cleanup) return cleanup_output_view_;
        if (active_task_ == ActiveTask::Channels) return channels_output_view_;
        if (active_task_ == ActiveTask::Firewall) return firewall_output_view_;
        return output_view_;
    }

    Glib::RefPtr<Gtk::TextBuffer> active_output_buffer() {
        if (active_task_ == ActiveTask::Cleanup) return cleanup_output_buffer_;
        if (active_task_ == ActiveTask::Channels) return channels_output_buffer_;
        if (active_task_ == ActiveTask::Firewall) return firewall_output_buffer_;
        return output_buffer_;
    }

    void append_output(const Glib::ustring& text) {
        auto buf = active_output_buffer();
        if (!buf) return;
        buf->insert(buf->end(), text);
        auto mark = buf->create_mark(buf->end(), false);
        active_output_view().scroll_to(mark);
    }

    void clear_active_output() {
        auto buf = active_output_buffer();
        if (buf) buf->set_text("");
    }

    Gtk::Widget* build_firewall_page() {
        auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 10));
        box->set_border_width(10);

        firewall_desc_label_ = Gtk::manage(new Gtk::Label(
            "Open firewallpoorten via de actieve NixOS-firewall (iptables/nixos-fw). Aangepaste regels worden in de Nixonator-config opgeslagen en kunnen na een herstart/firewall-reload opnieuw worden toegepast."));
        firewall_desc_label_->set_xalign(0.0f);
        firewall_desc_label_->set_line_wrap(true);
        box->pack_start(*firewall_desc_label_, Gtk::PACK_SHRINK);

        firewall_action_frame_ = Gtk::manage(new Gtk::Frame("Firewall-actie"));
        box->pack_start(*firewall_action_frame_, Gtk::PACK_SHRINK);
        auto* grid = Gtk::manage(new Gtk::Grid());
        grid->set_row_spacing(8);
        grid->set_column_spacing(8);
        grid->set_border_width(8);
        firewall_action_frame_->add(*grid);

        firewall_protocol_label_ = Gtk::manage(new Gtk::Label("Protocol:"));
        firewall_protocol_label_->set_xalign(0.0f);
        grid->attach(*firewall_protocol_label_, 0, 0, 1, 1);

        firewall_protocol_combo_.remove_all();
        firewall_protocol_combo_.append("tcp", "TCP");
        firewall_protocol_combo_.append("udp", "UDP");
        firewall_protocol_combo_.append("icmp", "ICMP");
        firewall_protocol_combo_.set_active_id("tcp");
        firewall_protocol_combo_.signal_changed().connect([this]() {
            update_firewall_protocol_controls();
            update_firewall_command_preview();
        });
        grid->attach(firewall_protocol_combo_, 1, 0, 1, 1);

        firewall_icmp_type_label_ = Gtk::manage(new Gtk::Label("ICMP-type:"));
        firewall_icmp_type_label_->set_xalign(0.0f);
        firewall_icmp_type_label_->set_no_show_all(true);
        grid->attach(*firewall_icmp_type_label_, 2, 0, 1, 1);

        firewall_icmp_type_combo_.set_no_show_all(true);
        rebuild_firewall_icmp_type_combo();
        firewall_icmp_type_combo_.signal_changed().connect(sigc::mem_fun(*this, &NixonatorWindow::update_firewall_command_preview));
        grid->attach(firewall_icmp_type_combo_, 3, 0, 1, 1);

        firewall_port_label_ = Gtk::manage(new Gtk::Label("Poort:"));
        firewall_port_label_->set_xalign(0.0f);
        firewall_port_label_->set_no_show_all(true);
        grid->attach(*firewall_port_label_, 0, 1, 1, 1);

        firewall_port_entry_.set_placeholder_text("bijv. 443");
        firewall_port_entry_.set_input_purpose(Gtk::INPUT_PURPOSE_DIGITS);
        firewall_port_entry_.set_no_show_all(true);
        firewall_port_entry_.signal_changed().connect(sigc::mem_fun(*this, &NixonatorWindow::update_firewall_command_preview));
        grid->attach(firewall_port_entry_, 1, 1, 1, 1);

        firewall_ip_label_ = Gtk::manage(new Gtk::Label("Bron-IP (optioneel):"));
        firewall_ip_label_->set_xalign(0.0f);
        grid->attach(*firewall_ip_label_, 0, 2, 1, 1);
        firewall_ip_entry_.set_placeholder_text("bijv. 192.168.1.10 of 10.0.0.0/24");
        firewall_ip_entry_.signal_changed().connect(sigc::mem_fun(*this, &NixonatorWindow::update_firewall_command_preview));
        grid->attach(firewall_ip_entry_, 1, 2, 1, 1);

        firewall_dst_ip_label_ = Gtk::manage(new Gtk::Label("Doel-IP (optioneel):"));
        firewall_dst_ip_label_->set_xalign(0.0f);
        grid->attach(*firewall_dst_ip_label_, 0, 3, 1, 1);
        firewall_dst_ip_entry_.set_placeholder_text("bijv. 10.0.0.5 of 10.0.0.0/24");
        firewall_dst_ip_entry_.signal_changed().connect(sigc::mem_fun(*this, &NixonatorWindow::update_firewall_command_preview));
        grid->attach(firewall_dst_ip_entry_, 1, 3, 1, 1);

        firewall_stateful_.set_active(false);
        firewall_stateful_.signal_toggled().connect([this]() {
            update_firewall_ctstate_controls();
            update_firewall_command_preview();
        });
        grid->attach(firewall_stateful_, 0, 4, 1, 1);

        firewall_ctstate_label_ = Gtk::manage(new Gtk::Label("CT state(s) (optioneel):"));
        firewall_ctstate_label_->set_xalign(0.0f);
        grid->attach(*firewall_ctstate_label_, 0, 5, 1, 1);

        auto* ct_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 6));
        grid->attach(*ct_box, 1, 5, 1, 1);
        firewall_ctstate_combo_.remove_all();
        for (const auto& st : supported_firewall_ctstates()) {
            firewall_ctstate_combo_.append(st, st);
        }
        firewall_ctstate_combo_.set_active_id("NEW");
        ct_box->pack_start(firewall_ctstate_combo_, Gtk::PACK_SHRINK);
        firewall_ctstate_add_button_.signal_clicked().connect([this]() {
            add_selected_firewall_ctstate();
            update_firewall_ctstate_controls();
        });
        ct_box->pack_start(firewall_ctstate_add_button_, Gtk::PACK_SHRINK);
        firewall_ctstate_clear_button_.signal_clicked().connect([this]() {
            clear_selected_firewall_ctstates();
            update_firewall_ctstate_controls();
        });
        ct_box->pack_start(firewall_ctstate_clear_button_, Gtk::PACK_SHRINK);
        firewall_ctstate_selected_label_.set_xalign(0.0f);
        firewall_ctstate_selected_label_.set_ellipsize(Pango::ELLIPSIZE_END);
        firewall_ctstate_selected_label_.set_selectable(true);
        firewall_ctstate_selected_label_.set_tooltip_text(tr("Geselecteerde CT states voor deze regel", "Selected CT states for this rule"));
        ct_box->pack_start(firewall_ctstate_selected_label_, Gtk::PACK_EXPAND_WIDGET);
        refresh_firewall_ctstate_selected_label();
        update_firewall_ctstate_controls();

        firewall_use_sudo_.set_active(true);
        firewall_use_sudo_.signal_toggled().connect(sigc::mem_fun(*this, &NixonatorWindow::update_firewall_command_preview));
        grid->attach(firewall_use_sudo_, 0, 6, 2, 1);

        auto* preview_row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        box->pack_start(*preview_row, Gtk::PACK_SHRINK);
        firewall_cmd_title_ = Gtk::manage(new Gtk::Label("Commando:"));
        preview_row->pack_start(*firewall_cmd_title_, Gtk::PACK_SHRINK);
        firewall_cmd_preview_.set_xalign(0.0f);
        firewall_cmd_preview_.set_selectable(true);
        firewall_cmd_preview_.set_ellipsize(Pango::ELLIPSIZE_END);
        preview_row->pack_start(firewall_cmd_preview_, Gtk::PACK_EXPAND_WIDGET);

        auto* actions = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        box->pack_start(*actions, Gtk::PACK_SHRINK);

        firewall_open_button_.get_style_context()->add_class("suggested-action");
        firewall_open_button_.signal_clicked().connect([this]() { on_firewall_action("open"); });
        actions->pack_start(firewall_open_button_, Gtk::PACK_SHRINK);

        firewall_reset_button_.get_style_context()->add_class("destructive-action");
        firewall_reset_button_.signal_clicked().connect([this]() { on_firewall_action("reset"); });
        actions->pack_start(firewall_reset_button_, Gtk::PACK_SHRINK);

        firewall_help_button_.signal_clicked().connect([this]() { on_firewall_action("help"); });
        actions->pack_start(firewall_help_button_, Gtk::PACK_SHRINK);

        firewall_show_button_.signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::show_firewall_rules_window));
        actions->pack_start(firewall_show_button_, Gtk::PACK_SHRINK);

        firewall_apply_saved_button_.signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::on_apply_saved_firewall_rules));
        actions->pack_start(firewall_apply_saved_button_, Gtk::PACK_SHRINK);

        firewall_cancel_button_.set_sensitive(false);
        firewall_cancel_button_.signal_clicked().connect(sigc::mem_fun(*this, &NixonatorWindow::on_cancel_clicked));
        actions->pack_start(firewall_cancel_button_, Gtk::PACK_SHRINK);

        firewall_clear_button_ = Gtk::manage(new Gtk::Button("Uitvoer wissen"));
        firewall_clear_button_->signal_clicked().connect([this]() { if (firewall_output_buffer_) firewall_output_buffer_->set_text(""); });
        actions->pack_end(*firewall_clear_button_, Gtk::PACK_SHRINK);

        firewall_output_frame_ = Gtk::manage(new Gtk::Frame("Uitvoer"));
        box->pack_start(*firewall_output_frame_, Gtk::PACK_EXPAND_WIDGET);
        auto* scrolled = Gtk::manage(new Gtk::ScrolledWindow());
        scrolled->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
        firewall_output_frame_->add(*scrolled);

        firewall_output_buffer_ = Gtk::TextBuffer::create();
        firewall_output_view_.set_buffer(firewall_output_buffer_);
        firewall_output_view_.set_editable(false);
        firewall_output_view_.set_monospace(true);
        firewall_output_view_.set_wrap_mode(Gtk::WRAP_WORD_CHAR);
        firewall_output_view_.set_left_margin(6);
        firewall_output_view_.set_right_margin(6);
        firewall_output_view_.set_top_margin(6);
        firewall_output_view_.set_bottom_margin(6);
        scrolled->add(firewall_output_view_);

        firewall_note_label_ = Gtk::manage(new Gtk::Label(
            "Regels worden toegepast via iptables/nftables op de NixOS-firewall (nixos-fw). Aangepaste regels die je via Nixonator toevoegt worden opgeslagen in de Nixonator-config; gebruik 'Opgeslagen regels opnieuw toepassen' na een reboot of firewall-reload. Voor blijvende regels kun je ze ook in configuration.nix opnemen. Sommige acties vereisen sudo."));
        firewall_note_label_->set_xalign(0.0f);
        firewall_note_label_->set_line_wrap(true);
        firewall_note_label_->get_style_context()->add_class("dim-label");
        box->pack_start(*firewall_note_label_, Gtk::PACK_SHRINK);

        update_firewall_protocol_controls();
        update_firewall_command_preview();
        return box;
    }

    static bool firewall_path_exists(const std::string& p) {
        std::error_code ec;
        return std::filesystem::exists(p, ec);
    }

    static std::string firewall_backend_name() {
        // Same detection as nixos-firewall-tool itself.
        if (firewall_path_exists("/etc/systemd/system/firewall.service")) return "iptables";
        if (firewall_path_exists("/etc/systemd/system/nftables.service")) return "nftables";
        return "iptables";
    }

    static bool firewall_ip_is_ipv6(const std::string& ip) {
        return ip.find(':') != std::string::npos;
    }

    static bool firewall_ip_family_mismatch(const std::string& src, const std::string& dst) {
        return !src.empty() && !dst.empty() &&
               firewall_ip_is_ipv6(src) != firewall_ip_is_ipv6(dst);
    }

    struct FirewallIcmpTypeInfo {
        const char* name;
        bool ipv4;
        bool ipv6;
    };

    static const std::vector<FirewallIcmpTypeInfo>& supported_firewall_icmp_types() {
        static const std::vector<FirewallIcmpTypeInfo> types = {
            {"echo-request", true, true},
            {"echo-reply", true, true},
            {"destination-unreachable", true, true},
            {"time-exceeded", true, true},
            {"parameter-problem", true, true},
            {"redirect", true, true},
            {"source-quench", true, false},
            {"timestamp-request", true, false},
            {"timestamp-reply", true, false},
            {"address-mask-request", true, false},
            {"address-mask-reply", true, false},
            {"router-advertisement", true, true},
            {"router-solicitation", true, true},
            {"packet-too-big", false, true},
            {"neighbour-solicitation", false, true},
            {"neighbour-advertisement", false, true},
            {"router-renumbering", false, true},
        };
        return types;
    }

    static std::string normalize_firewall_icmp_type(std::string type) {
        type = to_lower(trim(type));
        if (type.empty()) return "";
        for (const auto& t : supported_firewall_icmp_types()) {
            if (type == t.name) return type;
        }
        return "";
    }

    static bool firewall_icmp_type_supported(const std::string& type, bool ipv6) {
        if (type.empty()) return true;
        for (const auto& t : supported_firewall_icmp_types()) {
            if (type == t.name) return ipv6 ? t.ipv6 : t.ipv4;
        }
        return false;
    }

    static bool firewall_proto_uses_port(const std::string& proto) {
        return proto != "icmp";
    }

    static bool firewall_ip_family_is_ipv6(const std::string& ip, const std::string& dst_ip) {
        if (!ip.empty()) return firewall_ip_is_ipv6(ip);
        return firewall_ip_is_ipv6(dst_ip);
    }

    static void firewall_family_plan(const std::string& ip, const std::string& dst_ip,
                                     const std::string& icmp_type, bool& use_ipv4,
                                     bool& use_ipv6) {
        const bool has_address = !ip.empty() || !dst_ip.empty();
        if (has_address) {
            const bool v6 = firewall_ip_family_is_ipv6(ip, dst_ip);
            use_ipv4 = !v6;
            use_ipv6 = v6;
        } else {
            use_ipv4 = true;
            use_ipv6 = true;
        }
        if (!icmp_type.empty()) {
            use_ipv4 = use_ipv4 && firewall_icmp_type_supported(icmp_type, false);
            use_ipv6 = use_ipv6 && firewall_icmp_type_supported(icmp_type, true);
        }
    }

    static bool firewall_icmp_family_mismatch(const std::string& ip, const std::string& dst_ip,
                                              const std::string& icmp_type) {
        if (icmp_type.empty()) return false;
        if (ip.empty() && dst_ip.empty()) return false;
        return !firewall_icmp_type_supported(icmp_type, firewall_ip_family_is_ipv6(ip, dst_ip));
    }

    static std::string firewall_ctstate_for_command(const std::string& ctstate) {
        return ctstate.empty() ? std::string("NEW,ESTABLISHED,RELATED") : ctstate;
    }

    static std::string firewall_xtables_rule_for_family(const std::string& action,
                                                        const std::string& proto,
                                                        const std::string& port,
                                                        const std::string& ip,
                                                        const std::string& dst_ip,
                                                        bool stateful,
                                                        const std::string& ctstate,
                                                        const std::string& icmp_type,
                                                        bool ipv6) {
        const std::string op = (action == "check") ? "-C" : ((action == "delete") ? "-D" : "-I");
        std::string rule = "-p ";
        if (proto == "icmp") rule += ipv6 ? "ipv6-icmp" : "icmp";
        else rule += proto;
        if (!ip.empty()) rule += " -s " + ip;
        if (!dst_ip.empty()) rule += " -d " + dst_ip;
        if (stateful) rule += " -m conntrack --ctstate " + firewall_ctstate_for_command(ctstate);
        if (proto == "icmp") {
            if (!icmp_type.empty()) {
                rule += ipv6 ? " --icmpv6-type " : " --icmp-type ";
                rule += icmp_type;
            }
        } else {
            // Include the protocol match module (-m tcp/udp) so the rule spec matches
            // what iptables stores/expects.
            rule += " -m " + proto;
            rule += " --dport " + port;
        }
        rule += " -j nixos-fw-accept";
        return op + " nixos-fw " + rule;
    }

    // Apply/remove rules via iptables/ip6tables in the NixOS firewall chain (nixos-fw).
    // This works alongside the NixOS firewall (iptables backend). "open" is idempotent
    // (safe to reapply saved rules after reboot/firewall reload). "remove" is tolerant:
    // if the rule is not present it succeeds so stale config entries can be cleaned up.
    static std::string firewall_xtables_script(const std::string& action, const std::string& proto,
                                               const std::string& port, const std::string& ip,
                                               const std::string& dst_ip, bool stateful,
                                               const std::string& ctstate,
                                               const std::string& icmp_type) {
        std::string ipt = find_program("iptables");
        if (ipt.empty()) ipt = "iptables";
        std::string ip6 = find_program("ip6tables");
        if (ip6.empty()) ip6 = "ip6tables";
        const std::string ipt_cmd = shell_quote(ipt);
        const std::string ip6_cmd = shell_quote(ip6);

        bool use_ipv4 = false;
        bool use_ipv6 = false;
        firewall_family_plan(ip, dst_ip, icmp_type, use_ipv4, use_ipv6);

        auto make_open_cmd = [&](const std::string& bin, bool ipv6) -> std::string {
            const std::string rule = firewall_xtables_rule_for_family("open", proto, port, ip, dst_ip,
                                                                       stateful, ctstate, icmp_type, ipv6);
            const std::string full = bin + " -w " + rule;
            // Idempotent open: only insert if not already present. This makes
            // "reapply saved rules" safe and avoids duplicate iptables rules.
            const std::string check_rule = firewall_xtables_rule_for_family("check", proto, port, ip, dst_ip,
                                                                             stateful, ctstate, icmp_type, ipv6);
            return bin + " -w " + check_rule + " >/dev/null 2>&1 || " + full;
        };

        auto make_remove_cmd = [&](const std::string& bin, bool ipv6) -> std::string {
            const std::string del_rule = firewall_xtables_rule_for_family("delete", proto, port, ip, dst_ip,
                                                                           stateful, ctstate, icmp_type, ipv6);
            const std::string full = bin + " -w " + del_rule;
            // Tolerate missing rule (already removed / reboot / different params) so
            // the saved config entry can still be removed.
            std::string cmd = "err=$(" + full + " 2>&1) || { "
                              "if [ -n \"$err\" ]; then "
                              "case \"$err\" in "
                              "*'Bad rule'*|*'does a matching rule exist'*|*'No chain/target/match by that name'*|*'No chain/target/match'*) "
                              "echo 'nixonator: rule not found in active firewall (already removed).'; exit 0 ;; "
                              "*) printf '%s\\n' \"$err\" >&2; exit 1 ;; "
                              "esac; "
                              "fi; }";
            return cmd;
        };

        if (action != "open" && action != "remove") {
            return "echo 'nixonator: unsupported firewall action' >&2; exit 1";
        }

        std::vector<std::string> commands;
        if (use_ipv4) commands.push_back((action == "open") ? make_open_cmd(ipt_cmd, false) : make_remove_cmd(ipt_cmd, false));
        if (use_ipv6) commands.push_back((action == "open") ? make_open_cmd(ip6_cmd, true) : make_remove_cmd(ip6_cmd, true));
        if (commands.empty()) {
            return "echo 'nixonator: no applicable address family for this rule' >&2; exit 1";
        }
        std::string script;
        for (size_t i = 0; i < commands.size(); ++i) {
            if (i) script += " && ";
            script += commands[i];
        }
        return script;
    }

    static std::string firewall_key_hash(const std::string& s) {
        unsigned long long h = 1469598103934665603ULL;
        for (unsigned char c : s) {
            h ^= static_cast<unsigned long long>(c);
            h *= 1099511628211ULL;
        }
        std::ostringstream os;
        os << std::hex << h;
        return os.str();
    }

    static std::string firewall_nft_comment_key(const std::string& proto, const std::string& port,
                                                const std::string& ip, const std::string& dst_ip,
                                                bool stateful, const std::string& ctstate,
                                                const std::string& icmp_type) {
        std::string key = "nixonator-" + proto;
        if (!port.empty()) key += "-" + port;
        std::string ipkey = ip;
        for (char& c : ipkey) {
            if (c == ':' || c == '/' || c == '.') c = '_';
        }
        if (!ipkey.empty()) key += "-" + ipkey;
        std::string dstkey = dst_ip;
        for (char& c : dstkey) {
            if (c == ':' || c == '/' || c == '.') c = '_';
        }
        if (!dstkey.empty()) key += "-d-" + dstkey;
        if (proto == "icmp" && !icmp_type.empty()) key += "-icmp-" + icmp_type;
        if (stateful) {
            std::string st = firewall_ctstate_for_command(ctstate);
            for (char& c : st) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (c == ',') c = '_';
            }
            key += "-ct-" + st;
        }
        // nft comments are length-limited; fall back to a stable hash for long
        // (typically IPv6 + conntrack) rule descriptions.
        if (key.size() > 120) {
            const std::string eff_ct = stateful ? firewall_ctstate_for_command(ctstate) : "";
            const std::string qual = proto + "|" + port + "|" + ip + "|" + dst_ip + "|" +
                                     (stateful ? "1" : "0") + "|" + eff_ct + "|" + icmp_type;
            key = "nixonator-" + proto + "-h-" + firewall_key_hash(qual);
        }
        return key;
    }

    static std::string firewall_nft_rule_expr(const std::string& proto, const std::string& port,
                                              const std::string& ip, const std::string& dst_ip,
                                              bool stateful, const std::string& ctstate,
                                              const std::string& icmp_type, const std::string& key,
                                              bool ipv6) {
        std::string expr;
        if (!ip.empty()) {
            expr += std::string(ipv6 ? "ip6" : "ip") + " saddr " + ip + " ";
        }
        if (!dst_ip.empty()) {
            expr += std::string(ipv6 ? "ip6" : "ip") + " daddr " + dst_ip + " ";
        }
        if (proto == "icmp") {
            if (!icmp_type.empty()) {
                expr += std::string(ipv6 ? "icmpv6" : "icmp") + " type " + icmp_type + " ";
            } else {
                expr += std::string("meta l4proto ") + (ipv6 ? "ipv6-icmp" : "icmp") + " ";
            }
        } else {
            expr += proto + " dport " + port + " ";
        }
        if (stateful) {
            std::string st = firewall_ctstate_for_command(ctstate);
            for (char& c : st) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            std::string list;
            std::stringstream ss(st);
            std::string cur;
            while (std::getline(ss, cur, ',')) {
                cur = trim(cur);
                if (cur.empty()) continue;
                if (!list.empty()) list += ", ";
                list += cur;
            }
            expr += "ct state { " + list + " } ";
        }
        expr += "accept comment \"" + key + "\"";
        return expr;
    }

    std::vector<std::string> firewall_command_for_rule(const std::string& action,
                                                       const std::string& proto_in,
                                                       const std::string& port_in,
                                                       const std::string& ip_in,
                                                       const std::string& dst_ip_in,
                                                       bool stateful,
                                                       const std::string& ctstate_in,
                                                       const std::string& icmp_type_in) const {
        std::string tool = find_program("nixos-firewall-tool");
        if (tool.empty()) tool = "nixos-firewall-tool";
        std::string nft = find_program("nft");
        if (nft.empty()) nft = "nft";
        const std::string nft_cmd = shell_quote(nft);
        const std::string proto = normalize_firewall_proto(proto_in.empty() ? "tcp" : proto_in);
        const std::string port = normalize_firewall_port(port_in);
        const std::string ip = normalize_firewall_ip(ip_in);
        const std::string dst_ip = normalize_firewall_ip(dst_ip_in);
        const std::string ctstate = stateful ? normalize_firewall_ctstate(ctstate_in) : "";
        const std::string icmp_type = proto == "icmp" ? normalize_firewall_icmp_type(icmp_type_in) : "";

        if (action == "help") return {tool, "--help"};

        if (action == "reset") {
            if (firewall_backend_name() == "nftables") {
                // nixos-firewall-tool only flushes its temporary port set, so also
                // remove the advanced rules we inserted into the input chain.
                std::string script = shell_quote(tool) + " reset || true; ";
                script += "while :; do ";
                script += "h=$(" + nft_cmd + " -a list chain inet nixos-fw input 2>/dev/null | awk '/comment \"nixonator-/ {print $NF; exit}'); ";
                script += "[ -z \"$h\" ] && break; ";
                script += nft_cmd + " delete rule inet nixos-fw input handle \"$h\" || break; ";
                script += "done";
                return {"sh", "-c", script};
            }
            return {tool, "reset"};
        }

        if (action != "open" && action != "remove") return {tool, "--help"};

        // Use direct backend commands (iptables/nftables) so rules integrate
        // predictably with the active NixOS firewall backend and can be
        // re-applied from Nixonator's saved config.

        bool use_ipv4 = false;
        bool use_ipv6 = false;
        firewall_family_plan(ip, dst_ip, icmp_type, use_ipv4, use_ipv6);

        if (firewall_backend_name() == "nftables") {
            const std::string key = firewall_nft_comment_key(proto, port, ip, dst_ip, stateful, ctstate, icmp_type);
            if (action == "open") {
                std::vector<std::string> commands;
                if (use_ipv4) {
                    const std::string expr = firewall_nft_rule_expr(proto, port, ip, dst_ip, stateful,
                                                                    ctstate, icmp_type, key, false);
                    // Skip insert if an identical Nixonator-tagged rule already exists (idempotent reapply).
                    commands.push_back(
                        "if " + nft_cmd + " -a list chain inet nixos-fw input 2>/dev/null | grep -Fq 'comment \"" + key + "\"'; then "
                        "echo 'nixonator: rule already present (" + key + ")'; "
                        "else " + nft_cmd + " insert rule inet nixos-fw input " + expr + "; fi");
                }
                if (use_ipv6) {
                    const std::string expr = firewall_nft_rule_expr(proto, port, ip, dst_ip, stateful,
                                                                    ctstate, icmp_type, key, true);
                    commands.push_back(
                        "if " + nft_cmd + " -a list chain inet nixos-fw input 2>/dev/null | grep -Fq 'comment \"" + key + "\"'; then "
                        "echo 'nixonator: rule already present (" + key + ")'; "
                        "else " + nft_cmd + " insert rule inet nixos-fw input " + expr + "; fi");
                }
                if (commands.empty()) {
                    return {"sh", "-c", "echo 'nixonator: no applicable address family for this rule' >&2; exit 1"};
                }
                std::string script;
                for (size_t i = 0; i < commands.size(); ++i) {
                    if (i) script += " && ";
                    script += commands[i];
                }
                return {"sh", "-c", script};
            }

            // remove: delete matching tagged rule(s); tolerate "not found" so config can be cleaned.
            std::string script;
            script += "count=0; ";
            script += "while :; do ";
            script += "h=$(" + nft_cmd + " -a list chain inet nixos-fw input 2>/dev/null | awk '/comment \"" + key + "\"/ {print $NF; exit}'); ";
            script += "[ -z \"$h\" ] && break; ";
            script += nft_cmd + " delete rule inet nixos-fw input handle \"$h\" || exit 1; ";
            script += "count=$((count+1)); ";
            script += "done; ";
            script += "if [ \"$count\" -eq 0 ]; then echo 'nixonator: rule not found in active firewall (already removed).'; else echo \"nixonator: removed $count rule(s) from active firewall.\"; fi";
            return {"sh", "-c", script};
        }

        return {"sh", "-c", firewall_xtables_script(action, proto, port, ip, dst_ip, stateful, ctstate, icmp_type)};
    }

    std::vector<std::string> build_firewall_command(const std::string& action, bool use_sudo_password_stdin, bool sudo_non_interactive) const {
        const std::string proto = normalize_firewall_proto(firewall_protocol_combo_.get_active_id().empty() ? "tcp" : firewall_protocol_combo_.get_active_id());
        const std::string port = normalize_firewall_port(firewall_port_entry_.get_text());
        const std::string ip = normalize_firewall_ip(firewall_ip_entry_.get_text());
        const std::string dst_ip = normalize_firewall_ip(firewall_dst_ip_entry_.get_text());
        const bool stateful = firewall_stateful_.get_active();
        const std::string ctstate = stateful ? normalize_firewall_ctstate(selected_firewall_ctstate_string()) : "";
        const std::string icmp_type = proto == "icmp"
            ? normalize_firewall_icmp_type(firewall_icmp_type_combo_.get_active_id())
            : "";

        auto base = firewall_command_for_rule(action, proto, port, ip, dst_ip, stateful, ctstate, icmp_type);
        if (firewall_use_sudo_.get_active() && action != "help") {
            return wrap_sudo_cmd(base, use_sudo_password_stdin, sudo_non_interactive);
        }
        return base;
    }

    static std::vector<std::string> supported_firewall_ctstates() {
        return {"NEW", "ESTABLISHED", "RELATED", "INVALID", "UNTRACKED"};
    }

    static std::string join_firewall_ctstates(const std::vector<std::string>& states) {
        std::string out;
        for (size_t i = 0; i < states.size(); ++i) {
            if (i) out += ",";
            out += states[i];
        }
        return out;
    }

    static std::vector<std::string> parse_firewall_ctstates(const std::string& s) {
        std::vector<std::string> out;
        std::string norm = normalize_firewall_ctstate(s);
        if (norm.empty()) return out;
        std::stringstream ss(norm);
        std::string cur;
        while (std::getline(ss, cur, ',')) {
            cur = trim(cur);
            if (cur.empty()) continue;
            if (std::find(out.begin(), out.end(), cur) == out.end()) out.push_back(cur);
        }
        return out;
    }

    void refresh_firewall_ctstate_selected_label() {
        if (firewall_selected_ctstates_.empty()) {
            firewall_ctstate_selected_label_.set_text(tr("(geen)", "(none)"));
        } else {
            firewall_ctstate_selected_label_.set_text(join_firewall_ctstates(firewall_selected_ctstates_));
        }
    }

    std::string selected_firewall_ctstate_string() const {
        return join_firewall_ctstates(firewall_selected_ctstates_);
    }

    void add_selected_firewall_ctstate() {
        const std::string v = normalize_firewall_ctstate(firewall_ctstate_combo_.get_active_id().empty()
                                                         ? firewall_ctstate_combo_.get_active_text()
                                                         : firewall_ctstate_combo_.get_active_id());
        if (v.empty()) return;
        for (const auto& e : firewall_selected_ctstates_) if (e == v) return;
        firewall_selected_ctstates_.push_back(v);
        refresh_firewall_ctstate_selected_label();
        update_firewall_command_preview();
    }

    void clear_selected_firewall_ctstates() {
        firewall_selected_ctstates_.clear();
        refresh_firewall_ctstate_selected_label();
        update_firewall_command_preview();
    }

    void update_firewall_ctstate_controls() {
        const bool on = firewall_stateful_.get_active() && !command_running_;
        firewall_ctstate_combo_.set_sensitive(on);
        firewall_ctstate_add_button_.set_sensitive(on);
        firewall_ctstate_clear_button_.set_sensitive(on && !firewall_selected_ctstates_.empty());
        if (!firewall_stateful_.get_active()) {
            firewall_selected_ctstates_.clear();
            refresh_firewall_ctstate_selected_label();
        }
    }

    std::string selected_firewall_icmp_type() const {
        return normalize_firewall_icmp_type(firewall_icmp_type_combo_.get_active_id());
    }

    void rebuild_firewall_icmp_type_combo() {
        // Normalize first: the "any type" entry has no stable id (its id is the
        // localized label), so it must fall back to index 0 after a rebuild
        // (e.g. after a language switch) instead of leaving the combo blank.
        const std::string current = normalize_firewall_icmp_type(firewall_icmp_type_combo_.get_active_id());
        firewall_icmp_type_combo_.remove_all();
        firewall_icmp_type_combo_.append(tr("Alle ICMP-typen", "Any ICMP type"));
        for (const auto& t : supported_firewall_icmp_types()) {
            firewall_icmp_type_combo_.append(t.name, t.name);
        }
        if (current.empty()) firewall_icmp_type_combo_.set_active(0);
        else firewall_icmp_type_combo_.set_active_id(current);
        if (firewall_icmp_type_combo_.get_active_id().empty()) {
            firewall_icmp_type_combo_.set_active(0);
        }
    }

    void update_firewall_protocol_controls() {
        const std::string proto = normalize_firewall_proto(
            firewall_protocol_combo_.get_active_id().empty() ? "tcp"
                                                             : firewall_protocol_combo_.get_active_id());
        const bool icmp = (proto == "icmp");
        if (firewall_port_label_) {
            firewall_port_label_->set_visible(!icmp);
            firewall_port_label_->set_sensitive(!command_running_);
        }
        firewall_port_entry_.set_visible(!icmp);
        firewall_port_entry_.set_sensitive(!command_running_ && !icmp);
        if (firewall_icmp_type_label_) {
            firewall_icmp_type_label_->set_visible(icmp);
            firewall_icmp_type_label_->set_sensitive(icmp && !command_running_);
        }
        firewall_icmp_type_combo_.set_visible(icmp);
        firewall_icmp_type_combo_.set_sensitive(icmp && !command_running_);
    }

    void update_firewall_command_preview() {
        const std::string proto = normalize_firewall_proto(
            firewall_protocol_combo_.get_active_id().empty() ? "tcp"
                                                             : firewall_protocol_combo_.get_active_id());
        // Preview default to "open" when a port or ICMP is selected, else "help".
        const std::string port = normalize_firewall_port(firewall_port_entry_.get_text());
        const std::string action = (proto == "icmp" || !port.empty()) ? "open" : "help";
        auto cmd = build_firewall_command(action, firewall_use_sudo_.get_active(), false);
        firewall_cmd_preview_.set_text(join_command(cmd));
    }

    void on_apply_saved_firewall_rules() {
        if (command_running_) return;
        if (firewall_user_rules_.empty()) {
            show_info(tr("Geen opgeslagen regels", "No saved rules"),
                      tr("Er zijn geen door Nixonator opgeslagen firewallregels om toe te passen.",
                         "There are no Nixonator-saved firewall rules to apply."));
            return;
        }

        // Build a single script that (re)applies every saved rule. Open is
        // idempotent (iptables -C check / nft comment check), so this is safe to
        // run after reboot or a firewall reload.
        std::string script;
        script += "applied=0; failed=0; ";
        for (const auto& r : firewall_user_rules_) {
            auto cmd = firewall_command_for_rule("open", r.proto, r.port, r.ip, r.dst_ip, r.stateful, r.ctstate, r.icmp_type);
            std::string one;
            if (cmd.size() == 3 && cmd[0] == "sh" && cmd[1] == "-c") {
                one = cmd[2];
            } else {
                one = join_command(cmd);
            }
            // Human-readable label for logs (kept simple/safe).
            std::string label = r.proto;
            if (!r.port.empty()) label += " " + r.port;
            if (!r.ip.empty()) label += " src=" + r.ip;
            if (!r.dst_ip.empty()) label += " dst=" + r.dst_ip;
            if (r.proto == "icmp" && !r.icmp_type.empty()) label += " type=" + r.icmp_type;
            if (r.stateful) {
                label += " ctstate=" + (r.ctstate.empty() ? std::string("NEW,ESTABLISHED,RELATED") : r.ctstate);
            }
            script += "if ( " + one + " ); then applied=$((applied+1)); "
                      "else echo " + shell_quote("nixonator: failed to apply rule: " + label) + " >&2; failed=$((failed+1)); fi; ";
        }
        script += "echo \"nixonator: applied $applied saved rule(s), $failed failed\"; ";
        script += "[ \"$failed\" -eq 0 ]";

        std::vector<std::string> base = {"sh", "-c", script};

        std::string sudo_password;
        bool needs_pw = firewall_use_sudo_.get_active() && sudo_needs_password();
        if (needs_pw) {
            if (!prompt_sudo_password(sudo_password)) {
                set_status(tr("Geannuleerd.", "Cancelled."));
                return;
            }
        }
        auto cmd = firewall_use_sudo_.get_active() ? wrap_sudo_cmd(base, needs_pw, !needs_pw) : base;

        std::ostringstream confirm_msg;
        confirm_msg << tr("Actie: ", "Action: ") << tr("Opgeslagen firewallregels opnieuw toepassen", "Reapply saved firewall rules") << "\n";
        confirm_msg << tr("Aantal regels: ", "Number of rules: ") << firewall_user_rules_.size() << "\n";
        if (firewall_use_sudo_.get_active()) {
            confirm_msg << tr("Uitvoering: via sudo (wachtwoord via GUI)\n", "Execution: via sudo (password via GUI)\n");
        }
        confirm_msg << "\n" << tr("Commando:\n", "Command:\n") << join_command(cmd) << "\n\n" << tr("Wil je doorgaan?", "Do you want to continue?");
        if (!confirm(tr("Firewall-actie starten?", "Start firewall action?"), confirm_msg.str())) return;

        pending_firewall_action_ = "apply_saved";
        pending_firewall_proto_.clear();
        pending_firewall_port_.clear();
        pending_firewall_ip_.clear();
        pending_firewall_dst_ip_.clear();
        pending_firewall_stateful_ = false;
        pending_firewall_ctstate_.clear();
        pending_firewall_icmp_type_.clear();
        active_task_ = ActiveTask::Firewall;
        start_command(cmd, tr("Opgeslagen firewallregels opnieuw toepassen", "Reapply saved firewall rules"), ActiveTask::Firewall, false, needs_pw, sudo_password);
        secure_clear_string(sudo_password);
    }

    void on_firewall_action(const std::string& action) {
        if (command_running_) return;

        const std::string proto = normalize_firewall_proto(
            firewall_protocol_combo_.get_active_id().empty() ? "tcp"
                                                             : firewall_protocol_combo_.get_active_id());
        const bool icmp = (proto == "icmp");
        const std::string port_raw = trim(firewall_port_entry_.get_text());
        const std::string port = normalize_firewall_port(port_raw);
        const std::string ip_raw = trim(firewall_ip_entry_.get_text());
        const std::string ip = normalize_firewall_ip(ip_raw);
        const std::string dst_raw = trim(firewall_dst_ip_entry_.get_text());
        const std::string dst_ip = normalize_firewall_ip(dst_raw);
        const std::string icmp_type = icmp ? selected_firewall_icmp_type() : "";
        const bool stateful = firewall_stateful_.get_active();
        const std::string ctstate_raw = trim(selected_firewall_ctstate_string());
        const std::string ctstate = stateful ? normalize_firewall_ctstate(ctstate_raw) : "";

        if (action == "open") {
            if (!icmp && port.empty()) {
                show_error(tr("Ongeldige poort", "Invalid port"), tr("Gebruik een geldig poortnummer (1-65535).", "Use a valid port number (1-65535)."));
                return;
            }
            if (!ip_raw.empty() && ip.empty()) {
                show_error(tr("Ongeldig IP-adres", "Invalid IP address"),
                           tr("Gebruik een geldig IP-adres of CIDR (bijv. 192.168.1.10 of 10.0.0.0/24), of laat het veld leeg.",
                              "Use a valid IP address or CIDR (e.g. 192.168.1.10 or 10.0.0.0/24), or leave the field empty."));
                return;
            }
            if (!dst_raw.empty() && dst_ip.empty()) {
                show_error(tr("Ongeldig IP-adres", "Invalid IP address"),
                           tr("Gebruik een geldig doel-IP of CIDR, of laat het veld leeg.",
                              "Use a valid IP address or CIDR, or leave empty."));
                return;
            }
            if (firewall_ip_family_mismatch(ip, dst_ip)) {
                show_error(tr("IP-familie komt niet overeen", "IP family mismatch"),
                           tr("Bron- en doel-IP moeten dezelfde adresfamilie gebruiken (IPv4 of IPv6).",
                              "Source and destination IP must use the same address family (IPv4 or IPv6)."));
                return;
            }
            if (firewall_icmp_family_mismatch(ip, dst_ip, icmp_type)) {
                show_error(tr("ICMP-type komt niet overeen met IP-familie", "ICMP type does not match the IP family"),
                           tr("Het gekozen ICMP-type is niet beschikbaar voor de adresfamilie van het IP-adres (IPv4 of IPv6).",
                              "The selected ICMP type is not available for the address family of the IP address (IPv4 or IPv6)."));
                return;
            }
            if (stateful && !ctstate_raw.empty() && ctstate.empty()) {
                show_error(tr("Ongeldige CT state", "Invalid CT state"),
                           tr("Gebruik geldige conntrack states, bijvoorbeeld NEW,ESTABLISHED,RELATED (of laat leeg).",
                              "Use valid conntrack states, for example NEW,ESTABLISHED,RELATED (or leave empty)."));
                return;
            }
        }

        std::string task_name;
        if (action == "open") {
            task_name = std::string("Firewall open ") + proto;
            if (!icmp && !port.empty()) task_name += " " + port;
            if (icmp && !icmp_type.empty()) task_name += " type " + icmp_type;
        } else if (action == "reset") {
            task_name = "Firewall reset";
        } else {
            task_name = "Firewall help";
        }
        if (action == "open" && !ip.empty()) task_name += " " + ip;
        if (action == "open" && !dst_ip.empty()) task_name += " -> " + dst_ip;
        if (action == "open" && stateful) {
            task_name += " (stateful";
            if (!ctstate.empty()) task_name += ", ctstate=" + ctstate;
            task_name += ")";
        }

        std::string sudo_password;
        bool needs_pw = firewall_use_sudo_.get_active() && action != "help" && sudo_needs_password();
        if (needs_pw) {
            if (!prompt_sudo_password(sudo_password)) {
                set_status(tr("Geannuleerd.", "Cancelled."));
                return;
            }
        }

        auto cmd = build_firewall_command(action, needs_pw, firewall_use_sudo_.get_active() && action != "help" && !needs_pw);

        std::ostringstream confirm_msg;
        confirm_msg << tr("Actie: ", "Action: ") << task_name << "\n";
        if (firewall_use_sudo_.get_active() && action != "help") {
            confirm_msg << tr("Uitvoering: via sudo (wachtwoord via GUI)\n", "Execution: via sudo (password via GUI)\n");
        }
        confirm_msg << "\n" << tr("Commando:\n", "Command:\n") << join_command(cmd) << "\n\n" << tr("Wil je doorgaan?", "Do you want to continue?");
        if (!confirm(tr("Firewall-actie starten?", "Start firewall action?"), confirm_msg.str())) return;

        pending_firewall_action_ = action;
        pending_firewall_proto_ = proto;
        pending_firewall_port_ = port;
        pending_firewall_ip_ = ip;
        pending_firewall_dst_ip_ = dst_ip;
        pending_firewall_stateful_ = stateful;
        pending_firewall_ctstate_ = ctstate;
        pending_firewall_icmp_type_ = icmp_type;
        active_task_ = ActiveTask::Firewall;
        start_command(cmd, task_name, ActiveTask::Firewall, false, needs_pw, sudo_password);
        secure_clear_string(sudo_password);
    }

    void show_error(const Glib::ustring& title, const Glib::ustring& message) {
        Gtk::MessageDialog dialog(*this, title, false, Gtk::MESSAGE_ERROR, Gtk::BUTTONS_OK, true);
        dialog.set_secondary_text(message);
        dialog.run();
    }

    void show_info(const Glib::ustring& title, const Glib::ustring& message) {
        Gtk::MessageDialog dialog(*this, title, false, Gtk::MESSAGE_INFO, Gtk::BUTTONS_OK, true);
        dialog.set_secondary_text(message);
        dialog.run();
    }

    bool confirm(const Glib::ustring& title, const Glib::ustring& message) {
        Gtk::MessageDialog dialog(*this, title, false, Gtk::MESSAGE_QUESTION, Gtk::BUTTONS_OK_CANCEL, true);
        dialog.set_secondary_text(message);
        return dialog.run() == Gtk::RESPONSE_OK;
    }

    bool prompt_sudo_password(std::string& password) {
        return prompt_password_dialog(*this, password, tr("Beheerderswachtwoord", "Administrator password"));
    }

    bool sudo_needs_password() const {
        return sudo_password_needed();
    }

    void refresh_channels() {
        if (!channels_store_) return;
        channels_store_->clear();

        auto parse_channels_output = [](const std::string& out) {
            std::vector<std::pair<std::string,std::string>> items;
            std::istringstream iss(out);
            std::string line;
            while (std::getline(iss, line)) {
                line = trim(line);
                if (line.empty()) continue;
                auto parts = split_ws(line);
                if (parts.empty()) continue;
                std::string name = parts[0];
                std::string url;
                if (parts.size() > 1) {
                    for (size_t i = 1; i < parts.size(); ++i) {
                        if (i > 1) url += " ";
                        url += parts[i];
                    }
                }
                if (name == "manifest.nix" || name == "binary-caches") continue;
                items.push_back({name, url});
            }
            // de-dup by name
            std::vector<std::pair<std::string,std::string>> uniq;
            for (auto &it : items) {
                bool seen = false;
                for (auto &u : uniq) if (u.first == it.first) { seen = true; if (u.second.empty()) u.second = it.second; }
                if (!seen) uniq.push_back(it);
            }
            return uniq;
        };

        CommandResult r;
        if (channel_use_sudo_.get_active()) {
            // 1) sudo -n nix-channel --list (cached sudo)
            r = run_command_capture(wrap_sudo_cmd({"nix-channel", "--list"}, false, true));
            // 2) sudo -n cat /root/.nix-channels (has name + URL)
            if (r.exit_code != 0 || trim(r.output).empty()) {
                auto r2 = run_command_capture(wrap_sudo_cmd({"sh", "-c", "cat /root/.nix-channels 2>/dev/null || true"}, false, true));
                if (r2.exit_code == 0 && !trim(r2.output).empty()) r = r2;
            }
            // 3) plain nix-channel --list (user channels; better than nothing)
            if (r.exit_code != 0 || trim(r.output).empty()) {
                auto r2 = run_command_capture({"nix-channel", "--list"});
                if (r2.exit_code == 0 && !trim(r2.output).empty()) r = r2;
            }
            // 4) filesystem fallback (shows channel names; URL may be store path)
            if (r.exit_code != 0 || trim(r.output).empty()) {
                r = run_command_capture({"sh", "-c",
                    "found=0; "
                    "for d in /nix/var/nix/profiles/per-user/root/channels; do "
                    "  if [ -d \"$d\" ]; then "
                    "    for p in \"$d\"/*; do "
                    "      [ -e \"$p\" ] || continue; "
                    "      n=$(basename \"$p\"); "
                    "      [ \"$n\" = \"manifest.nix\" ] && continue; "
                    "      [ \"$n\" = \"binary-caches\" ] && continue; "
                    "      t=$(readlink -f \"$p\" 2>/dev/null || true); "
                    "      echo \"$n $t\"; found=1; "
                    "    done; "
                    "  fi; "
                    "done; "
                    "exit 0"});
            }
        } else {
            r = run_command_capture({"nix-channel", "--list"});
            if (r.exit_code != 0 || trim(r.output).empty()) {
                r = run_command_capture({"sh", "-c",
                    "found=0; "
                    "for d in \"$HOME/.nix-defexpr/channels\" \"$HOME/.local/state/nix/profiles/channels\"; do "
                    "  if [ -d \"$d\" ]; then "
                    "    for p in \"$d\"/*; do "
                    "      [ -e \"$p\" ] || continue; "
                    "      n=$(basename \"$p\"); "
                    "      [ \"$n\" = \"manifest.nix\" ] && continue; "
                    "      [ \"$n\" = \"binary-caches\" ] && continue; "
                    "      t=$(readlink -f \"$p\" 2>/dev/null || true); "
                    "      echo \"$n $t\"; found=1; "
                    "    done; "
                    "  fi; "
                    "done; "
                    "[ -f \"$HOME/.nix-channels\" ] && cat \"$HOME/.nix-channels\"; "
                    "exit 0"});
            }
        }

        std::vector<std::pair<std::string,std::string>> items;
        if (r.exit_code == 0) items = parse_channels_output(r.output);

        // Determine active/current channel name.
        std::string active_name;
        if (items.size() == 1) {
            active_name = items[0].first;
        } else {
            for (auto &it : items) {
                if (it.first == "nixos") { active_name = "nixos"; break; }
            }
            if (active_name.empty()) {
                for (auto &it : items) {
                    if (it.first.find("nixos") != std::string::npos) { active_name = it.first; break; }
                }
            }
        }

        for (const auto& it : items) {
            auto row = *channels_store_->append();
            row[channels_columns_.name] = it.first;
            row[channels_columns_.url] = it.second;
            row[channels_columns_.current] = (!active_name.empty() && it.first == active_name) ? tr("huidig", "current") : "";
        }

        if (items.empty()) {
            auto row = *channels_store_->append();
            row[channels_columns_.name] = "(geen kanalen gevonden)";
            row[channels_columns_.url] = channel_use_sudo_.get_active()
                ? "Geen systeemkanalen gevonden of sudo-rechten nodig voor lijst"
                : "Geen gebruikerskanalen gevonden";
            row[channels_columns_.current] = "";
            set_status(tr("Geen kanalen gevonden.", "No channels found."));
        } else {
            set_status(tr("Kanalen geladen.", "Channels loaded."));
        }
    }

    void refresh_generation_status_labels() {
        if (!gen_store_) return;
        int current = -1;
        size_t count = 0;
        for (auto it = gen_store_->children().begin(); it != gen_store_->children().end(); ++it) {
            auto row = *it;
            ++count;
            const int number = row[gen_columns_.number];
            const bool is_current = (row[gen_columns_.weight] == 700);
            row[gen_columns_.status] = is_current ? tr("Actief", "Active") : tr("Opgeslagen", "Stored");
            if (is_current) current = number;
        }

        std::ostringstream ss;
        ss << count << " ";
        const auto code = app_language_code();
        if (code == "nl") ss << (count == 1 ? "generatie" : "generatie(s)");
        else if (code == "en") ss << (count == 1 ? "generation" : "generations");
        else if (code == "de") ss << (count == 1 ? "Generation" : "Generationen");
        else if (code == "es") ss << (count == 1 ? "generación" : "generaciones");
        else if (code == "it") ss << (count == 1 ? "generazione" : "generazioni");
        else if (code == "fr") ss << (count == 1 ? "génération" : "générations");
        else if (code == "tr") ss << (count == 1 ? "nesil" : "nesil");
        else ss << (count == 1 ? "generation" : "generations");
        if (current >= 0) {
            if (code == "nl") ss << " (Huidige Actief: " << current << ")";
            else if (code == "en") ss << " (Current Active: " << current << ")";
            else if (code == "de") ss << " (Aktuelle Aktiv: " << current << ")";
            else if (code == "es") ss << " (Activa Actual: " << current << ")";
            else if (code == "it") ss << " (Attiva Attuale: " << current << ")";
            else if (code == "fr") ss << " (Actif Actuel : " << current << ")";
            else if (code == "tr") ss << " (Şu An Etkin: " << current << ")";
            else ss << " (Current Active: " << current << ")";
        }
        gen_count_label_.set_text(ss.str());
    }

    static std::string human_bytes(double bytes) {
        static const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
        size_t i = 0;
        while (bytes >= 1024.0 && i + 1 < sizeof(units) / sizeof(units[0])) {
            bytes /= 1024.0;
            ++i;
        }
        std::ostringstream os;
        os << std::fixed << std::setprecision(bytes >= 100.0 ? 0 : (bytes >= 10.0 ? 1 : 2)) << bytes << " " << units[i];
        return os.str();
    }

    static bool read_statvfs_total_used(const std::string& path, double& total, double& used) {
        struct statvfs st {};
        if (::statvfs(path.c_str(), &st) != 0) return false;
        const double block_size = static_cast<double>(st.f_frsize ? st.f_frsize : st.f_bsize);
        total = block_size * static_cast<double>(st.f_blocks);
        const double free_space = block_size * static_cast<double>(st.f_bfree);
        used = total - free_space;
        return true;
    }

    static bool read_memory_usage_kib(unsigned long long& used_kib, unsigned long long& total_kib) {
        std::ifstream in("/proc/meminfo");
        if (!in.good()) return false;
        std::string key;
        unsigned long long value = 0;
        std::string unit;
        unsigned long long mem_total = 0, mem_available = 0;
        while (in >> key >> value >> unit) {
            if (key == "MemTotal:") mem_total = value;
            else if (key == "MemAvailable:") mem_available = value;
        }
        if (mem_total == 0) return false;
        total_kib = mem_total;
        used_kib = (mem_available <= mem_total) ? (mem_total - mem_available) : 0;
        return true;
    }

    static bool read_cpu_totals(unsigned long long& idle, unsigned long long& total) {
        std::ifstream in("/proc/stat");
        if (!in.good()) return false;
        std::string cpu;
        in >> cpu;
        if (cpu != "cpu") return false;
        unsigned long long user = 0, nice = 0, system = 0, iowait = 0, irq = 0, softirq = 0, steal = 0, guest = 0, guest_nice = 0;
        if (!(in >> user >> nice >> system >> idle >> iowait >> irq >> softirq >> steal >> guest >> guest_nice)) return false;
        idle += iowait;
        total = user + nice + system + idle + irq + softirq + steal + guest + guest_nice;
        return true;
    }

    static double cpu_usage_percent() {
        unsigned long long idle1 = 0, total1 = 0;
        if (!read_cpu_totals(idle1, total1)) return -1.0;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        unsigned long long idle2 = 0, total2 = 0;
        if (!read_cpu_totals(idle2, total2)) return -1.0;
        const unsigned long long total_delta = total2 - total1;
        const unsigned long long idle_delta = idle2 - idle1;
        if (total_delta == 0) return -1.0;
        const double usage = 100.0 * (1.0 - static_cast<double>(idle_delta) / static_cast<double>(total_delta));
        return std::max(0.0, std::min(100.0, usage));
    }

    static std::string du_sh_nix_output() {
        const std::string du = find_program("du");
        const std::vector<std::string> cmd = {du.empty() ? "du" : du, "-sh", "/nix"};
        const CommandResult result = run_command_capture(cmd);
        const std::string output = trim(result.output);
        // du kan met waarschuwingen eindigen (exitcode != 0) maar toch een bruikbare totaalregel geven.
        return output.empty() ? std::string{} : output;
    }

    static std::string du_size_value(const std::string& output) {
        std::string line = output;
        const auto newline = line.find('\n');
        if (newline != std::string::npos) line = line.substr(0, newline);
        const auto space = std::find_if(line.begin(), line.end(), [](unsigned char c) { return std::isspace(c); });
        return trim(std::string(line.begin(), space));
    }

    static double human_size_to_bytes(const std::string& value) {
        std::istringstream ss(trim(value));
        double number = 0.0;
        char unit = 0;
        if (!(ss >> number)) return 0.0;
        if (!(ss >> unit)) unit = 'B';
        unit = static_cast<char>(std::toupper(static_cast<unsigned char>(unit)));
        double multiplier = 1.0;
        if (unit == 'K') multiplier = 1024.0;
        else if (unit == 'M') multiplier = 1024.0 * 1024.0;
        else if (unit == 'G') multiplier = 1024.0 * 1024.0 * 1024.0;
        else if (unit == 'T') multiplier = 1024.0 * 1024.0 * 1024.0 * 1024.0;
        else if (unit == 'P') multiplier = 1024.0 * 1024.0 * 1024.0 * 1024.0 * 1024.0;
        return std::max(0.0, number * multiplier);
    }

    static double clamp_fraction(double value) {
        return std::max(0.0, std::min(1.0, value));
    }

    void schedule_statistics_refresh() {
        if (stats_shutting_down_.load()) return;
        if (stats_refresh_running_.load()) return;
        stats_refresh_running_.store(true);
        stats_loaded_ = false;

        const std::string measuring = tr("Bezig met meten...", "Measuring...");
        if (stats_nix_space_label_) stats_nix_space_label_->set_text(measuring);
        if (stats_generation_count_label_) stats_generation_count_label_->set_text("...");
        if (stats_memory_label_) stats_memory_label_->set_text(measuring);
        if (stats_cpu_label_) stats_cpu_label_->set_text(measuring);
        if (stats_disk_label_) stats_disk_label_->set_text(measuring);
        if (stats_updated_label_) stats_updated_label_->set_text("...");
        if (stats_nix_chart_) stats_nix_chart_->set_fraction(0.0);
        if (stats_generation_chart_) stats_generation_chart_->set_count(0);
        if (stats_memory_chart_) {
            stats_memory_chart_->set_fraction(0.0);
            stats_memory_chart_->set_show_percent(false);
        }
        if (stats_cpu_chart_) stats_cpu_chart_->set_fraction(0.0);
        if (stats_disk_chart_) stats_disk_chart_->set_fraction(0.0);
        if (stats_disk_chart_) stats_disk_chart_->set_show_percent(false);

        // Zware metingen (du -sh /nix, CPU-sample, generatie-opsomming) draaien op een
        // achtergrondthread zodat de GTK-UI niet blokkeert.
        if (stats_thread_.joinable()) stats_thread_.join();
        stats_thread_ = std::thread([this]() {
            StatisticsSnapshot snap;

            // Snelle generatie-telling (geen kernel-detectie / extra nixos-rebuild calls).
            size_t generation_count = 0;
            {
                std::error_code ec;
                for (const auto& e : std::filesystem::directory_iterator("/nix/var/nix/profiles", ec)) {
                    if (ec) break;
                    const std::string name = e.path().filename().string();
                    // match system-<N>-link
                    if (name.rfind("system-", 0) == 0 && name.size() > 12 && name.rfind("-link") == name.size() - 5) {
                        const std::string mid = name.substr(7, name.size() - 12);
                        bool numeric = !mid.empty();
                        for (char c : mid) { if (c < '0' || c > '9') { numeric = false; break; } }
                        if (numeric) ++generation_count;
                    }
                }
            }
            // Fallback als profielmap niet leesbaar is.
            if (generation_count == 0) {
                std::string gen_error;
                const auto generations = load_generations(gen_error);
                generation_count = generations.size();
            }
            snap.generation_count = generation_count;

            snap.nix_size = du_size_value(du_sh_nix_output());
            if (!snap.nix_size.empty()) {
                double nix_total = 0.0, unused = 0.0;
                if (read_statvfs_total_used("/nix", nix_total, unused) && nix_total > 0.0) {
                    const double used_bytes = human_size_to_bytes(snap.nix_size);
                    snap.nix_fraction = clamp_fraction(used_bytes / nix_total);
                }
            }

            snap.memory_ok = read_memory_usage_kib(snap.mem_used_kib, snap.mem_total_kib);
            snap.cpu_percent = cpu_usage_percent();

            snap.disk_ok = read_statvfs_total_used("/", snap.disk_total, snap.disk_used);

            {
                std::time_t tt = std::time(nullptr);
                std::tm tm{};
#if defined(_WIN32)
                localtime_s(&tm, &tt);
#else
                localtime_r(&tt, &tm);
#endif
                char dbuf[32] = {0};
                char tbuf[32] = {0};
                std::strftime(dbuf, sizeof(dbuf), "%d-%m-%Y", &tm);
                std::strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &tm);
                snap.updated_date = dbuf;
                snap.updated_time = tbuf;
            }
            snap.ok = true;

            {
                std::lock_guard<std::mutex> lock(stats_mutex_);
                stats_snapshot_ = std::move(snap);
            }
            if (!stats_shutting_down_.load()) {
                stats_dispatcher_.emit();
            } else {
                stats_refresh_running_.store(false);
            }
        });
    }

    void apply_statistics_snapshot() {
        StatisticsSnapshot snap;
        {
            std::lock_guard<std::mutex> lock(stats_mutex_);
            snap = stats_snapshot_;
        }
        stats_refresh_running_.store(false);
        if (!snap.ok) return;

        stats_generation_count_label_->set_text(std::to_string(snap.generation_count));
        if (stats_generation_chart_) stats_generation_chart_->set_count(static_cast<int>(std::min<size_t>(snap.generation_count, INT_MAX)));

        if (snap.nix_size.empty()) {
            stats_nix_space_label_->set_text(tr("Niet beschikbaar", "Unavailable"));
            if (stats_nix_chart_) stats_nix_chart_->set_fraction(0.0);
        } else {
            std::ostringstream os;
            os << snap.nix_size << " (" << tr("Generaties", "Generations") << " " << snap.generation_count << ")";
            stats_nix_space_label_->set_text(os.str());
            if (stats_nix_chart_) stats_nix_chart_->set_fraction(snap.nix_size.empty() ? 0.0 : snap.nix_fraction);
        }

        if (snap.memory_ok) {
            std::ostringstream os;
            os << human_bytes(static_cast<double>(snap.mem_used_kib) * 1024.0)
               << tr(" van ", " of ") << human_bytes(static_cast<double>(snap.mem_total_kib) * 1024.0);
            stats_memory_label_->set_text(os.str());
            if (stats_memory_chart_) {
                stats_memory_chart_->set_fraction(snap.mem_total_kib ? clamp_fraction(static_cast<double>(snap.mem_used_kib) / static_cast<double>(snap.mem_total_kib)) : 0.0);
                stats_memory_chart_->set_show_percent(snap.mem_total_kib > 0);
            }
        } else {
            stats_memory_label_->set_text(tr("Niet beschikbaar", "Unavailable"));
            if (stats_memory_chart_) {
                stats_memory_chart_->set_fraction(0.0);
                stats_memory_chart_->set_show_percent(false);
            }
        }

        if (snap.cpu_percent >= 0.0) {
            std::ostringstream os;
            os << std::fixed << std::setprecision(1) << snap.cpu_percent << " %";
            stats_cpu_label_->set_text(os.str());
            if (stats_cpu_chart_) stats_cpu_chart_->set_fraction(clamp_fraction(snap.cpu_percent / 100.0));
        } else {
            stats_cpu_label_->set_text(tr("Niet beschikbaar", "Unavailable"));
            if (stats_cpu_chart_) stats_cpu_chart_->set_fraction(0.0);
        }

        if (snap.disk_ok) {
            std::ostringstream os;
            os << tr("totaal ", "total ") << human_bytes(snap.disk_total)
               << tr(", in gebruik ", ", used ") << human_bytes(snap.disk_used);
            stats_disk_label_->set_text(os.str());
            if (stats_disk_chart_) {
                stats_disk_chart_->set_fraction(snap.disk_total > 0.0 ? clamp_fraction(snap.disk_used / snap.disk_total) : 0.0);
                stats_disk_chart_->set_show_percent(snap.disk_total > 0.0);
            }
        } else {
            stats_disk_label_->set_text(tr("Niet beschikbaar", "Unavailable"));
            if (stats_disk_chart_) {
                stats_disk_chart_->set_fraction(0.0);
                stats_disk_chart_->set_show_percent(false);
            }
        }

        stats_updated_label_->set_text(Glib::ustring(snap.updated_date) + " (" + Glib::ustring(snap.updated_time) + ")");
        if (stats_updated_chart_) stats_updated_chart_->set_time_text(snap.updated_time);
        stats_loaded_ = true;
    }

    void refresh_generations() {
        set_status(tr("Generaties laden...", "Loading generations..."));
        current_version_label_.set_text(get_nixos_version());

        std::string error;
        auto generations = load_generations(error);

        gen_store_->clear();
        if (!error.empty()) {
            gen_count_label_.set_text("");
            set_status(tr("Fout bij laden van generaties.", "Error loading generations."));
            show_error(tr("Kon generaties niet laden", "Could not load generations"), error);
            return;
        }

        for (const auto& g : generations) {
            auto row = *gen_store_->append();
            row[gen_columns_.number] = g.number;
            row[gen_columns_.date] = g.date; // Bouwdatum (nix-env)
            row[gen_columns_.current_version] = g.current_version; // "Huidige": versienummer + hash
            row[gen_columns_.kernel] = g.kernel;
            // Status wordt ingesteld door refresh_generation_status_labels() (weight is leidend).
            row[gen_columns_.weight] = g.current ? 700 : 400;
        }

        refresh_generation_status_labels();
    }

    std::string selected_action() const {
        return action_switch_.get_active() ? "switch" : "boot";
    }

    std::vector<std::string> build_rebuild_command() const {
        std::vector<std::string> cmd;
        cmd.push_back("nixos-rebuild");
        cmd.push_back(selected_action());
        if (opt_upgrade_.get_active()) cmd.push_back("--upgrade");
        if (opt_show_trace_.get_active()) cmd.push_back("--show-trace");
        if (opt_flake_.get_active()) {
            std::string flake = trim(flake_entry_.get_text());
            if (!flake.empty()) {
                cmd.push_back("--flake");
                cmd.push_back(flake);
            }
        }
        return cmd;
    }

    void update_rebuild_command_preview() {
        auto cmd = build_rebuild_command();
        // Standaard preview: wachtwoord via GUI (sudo -S)
        cmd_preview_.set_text(join_command(wrap_sudo_cmd(cmd, true, false)));
    }

    static std::string normalize_firewall_proto(std::string proto) {
        proto = to_lower(trim(proto));
        if (proto != "tcp" && proto != "udp" && proto != "icmp") return "";
        return proto;
    }

    static std::string normalize_firewall_port(std::string port) {
        port = trim(port);
        if (port.empty()) return "";
        for (char c : port) if (c < '0' || c > '9') return "";
        try {
            int p = std::stoi(port);
            if (p < 1 || p > 65535) return "";
            return std::to_string(p);
        } catch (...) {
            return "";
        }
    }

    static std::string normalize_firewall_ip(std::string ip) {
        ip = trim(ip);
        if (ip.empty()) return "";
        // Strikte validatie: alleen IPv4/IPv6-adres of CIDR. Voorkomt argument-injectie (bv. leidende '-').
        if (ip.front() == '-') return "";
        for (unsigned char c : ip) {
            const bool ok = std::isalnum(c) || c == '.' || c == ':' || c == '/';
            if (!ok) return "";
        }

        std::string addr = ip;
        std::string prefix;
        const auto slash = ip.find('/');
        if (slash != std::string::npos) {
            if (ip.find('/', slash + 1) != std::string::npos) return "";
            addr = ip.substr(0, slash);
            prefix = ip.substr(slash + 1);
            if (addr.empty() || prefix.empty()) return "";
            for (unsigned char c : prefix) {
                if (c < '0' || c > '9') return "";
            }
            if (prefix.size() > 3) return "";
        }
        if (addr.empty()) return "";

        unsigned char buf[sizeof(struct in6_addr)] = {};
        if (::inet_pton(AF_INET, addr.c_str(), buf) == 1) {
            if (!prefix.empty()) {
                try {
                    const int p = std::stoi(prefix);
                    if (p < 0 || p > 32) return "";
                } catch (...) {
                    return "";
                }
            }
            return ip;
        }
        if (::inet_pton(AF_INET6, addr.c_str(), buf) == 1) {
            if (!prefix.empty()) {
                try {
                    const int p = std::stoi(prefix);
                    if (p < 0 || p > 128) return "";
                } catch (...) {
                    return "";
                }
            }
            return ip;
        }
        return "";
    }

    static std::string normalize_firewall_ctstate(std::string s) {
        s = trim(s);
        if (s.empty()) return "";
        // Allow comma/space/semicolon separated states; normalize to comma-separated uppercase tokens.
        for (char& c : s) {
            if (c == ';' || c == '|' || c == '+') c = ',';
            if (std::isspace(static_cast<unsigned char>(c))) c = ',';
        }
        std::vector<std::string> parts;
        std::string cur;
        std::stringstream ss(s);
        while (std::getline(ss, cur, ',')) {
            cur = trim(cur);
            if (cur.empty()) continue;
            for (char& c : cur) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            bool ok = !cur.empty();
            for (unsigned char c : cur) {
                if (!(std::isupper(c) || std::isdigit(c) || c == '_' || c == '-')) { ok = false; break; }
            }
            if (!ok) return "";
            if (std::find(parts.begin(), parts.end(), cur) == parts.end()) parts.push_back(cur);
        }
        // Deterministic order so persisted rules and removal always match.
        std::sort(parts.begin(), parts.end());
        std::string out;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i) out += ",";
            out += parts[i];
        }
        return out;
    }

    static std::string serialize_firewall_ctstate(const std::string& ctstate) {
        // Store with '+' separator because ',' is used as top-level rule separator in config.
        std::string s = ctstate;
        for (char& c : s) if (c == ',') c = '+';
        return s;
    }

    static std::string deserialize_firewall_ctstate(std::string s) {
        for (char& c : s) if (c == '+' || c == ';') c = ',';
        return normalize_firewall_ctstate(s);
    }

    static bool same_firewall_rule(const FirewallUserRule& a, const FirewallUserRule& b) {
        return a.proto == b.proto && a.port == b.port && a.ip == b.ip &&
               a.dst_ip == b.dst_ip && a.stateful == b.stateful && a.ctstate == b.ctstate &&
               a.icmp_type == b.icmp_type;
    }

    void add_firewall_user_rule(const std::string& proto_in, const std::string& port_in,
                                const std::string& ip_in = "", bool stateful = false,
                                const std::string& ctstate_in = "",
                                const std::string& dst_ip_in = "",
                                const std::string& icmp_type_in = "") {
        FirewallUserRule rule;
        rule.proto = normalize_firewall_proto(proto_in);
        rule.port = normalize_firewall_port(port_in);
        rule.ip = normalize_firewall_ip(ip_in);
        rule.dst_ip = normalize_firewall_ip(dst_ip_in);
        rule.stateful = stateful;
        rule.ctstate = rule.stateful ? normalize_firewall_ctstate(ctstate_in) : "";
        rule.icmp_type = rule.proto == "icmp" ? normalize_firewall_icmp_type(icmp_type_in) : "";
        if (rule.proto == "icmp") rule.port.clear();
        if (rule.proto.empty()) return;
        if (firewall_proto_uses_port(rule.proto) && rule.port.empty()) return;
        for (const auto& r : firewall_user_rules_) {
            if (same_firewall_rule(r, rule)) return;
        }
        firewall_user_rules_.push_back(rule);
        std::sort(firewall_user_rules_.begin(), firewall_user_rules_.end(),
                  [](const auto& a, const auto& b) {
                      if (a.proto != b.proto) return a.proto < b.proto;
                      const int pa = a.port.empty() ? 0 : std::stoi(a.port);
                      const int pb = b.port.empty() ? 0 : std::stoi(b.port);
                      if (pa != pb) return pa < pb;
                      if (a.ip != b.ip) return a.ip < b.ip;
                      if (a.dst_ip != b.dst_ip) return a.dst_ip < b.dst_ip;
                      if (a.icmp_type != b.icmp_type) return a.icmp_type < b.icmp_type;
                      if (a.stateful != b.stateful) return (a.stateful ? 1 : 0) < (b.stateful ? 1 : 0);
                      return a.ctstate < b.ctstate;
                  });
    }

    void remove_firewall_user_rule(const FirewallUserRule& rule_in) {
        firewall_user_rules_.erase(
            std::remove_if(firewall_user_rules_.begin(), firewall_user_rules_.end(),
                           [&](const auto& r) { return same_firewall_rule(r, rule_in); }),
            firewall_user_rules_.end());
    }


    std::string serialize_firewall_user_rules() const {
        std::string out;
        for (size_t i = 0; i < firewall_user_rules_.size(); ++i) {
            if (i) out += ",";
            const auto& r = firewall_user_rules_[i];
            // proto|port|ip|stateful|ctstate|dst_ip|icmp_type
            // (ctstate uses '+' internally in serialized form; newer fields are
            // appended so older configs still load correctly.)
            out += r.proto + "|" + r.port + "|" + r.ip + "|" + (r.stateful ? "1" : "0") + "|" +
                   serialize_firewall_ctstate(r.ctstate) + "|" + r.dst_ip + "|" + r.icmp_type;
        }
        return out;
    }

    void load_firewall_user_rules_from_string(const std::string& value) {
        firewall_user_rules_.clear();
        std::string token;
        std::stringstream ss(value);
        while (std::getline(ss, token, ',')) {
            token = trim(token);
            if (token.empty()) continue;

            // Current format: proto|port|ip|stateful|ctstate|dst_ip|icmp_type
            if (token.find('|') != std::string::npos) {
                std::vector<std::string> parts;
                std::string cur;
                std::stringstream ts(token);
                while (std::getline(ts, cur, '|')) parts.push_back(cur);
                bool stateful = false;
                if (parts.size() > 3) {
                    const std::string flag = to_lower(trim(parts[3]));
                    stateful = (flag == "1" || flag == "true" || flag == "yes");
                }
                if (parts.size() >= 7) {
                    add_firewall_user_rule(parts[0], parts[1], parts[2], stateful, deserialize_firewall_ctstate(parts[4]), parts[5], parts[6]);
                } else if (parts.size() == 6) {
                    add_firewall_user_rule(parts[0], parts[1], parts[2], stateful, deserialize_firewall_ctstate(parts[4]), parts[5]);
                } else if (parts.size() == 5) {
                    add_firewall_user_rule(parts[0], parts[1], parts[2], stateful, deserialize_firewall_ctstate(parts[4]));
                } else if (parts.size() == 4) {
                    add_firewall_user_rule(parts[0], parts[1], parts[2], stateful, "");
                } else if (parts.size() == 3) {
                    add_firewall_user_rule(parts[0], parts[1], parts[2], false, "");
                } else if (parts.size() == 2) {
                    add_firewall_user_rule(parts[0], parts[1], "", false, "");
                }
                continue;
            }

            // Backward compat: proto/port
            {
                std::vector<std::string> parts;
                std::string cur;
                std::stringstream ts(token);
                while (std::getline(ts, cur, '/')) parts.push_back(cur);
                if (parts.size() == 2) {
                    add_firewall_user_rule(parts[0], parts[1], "", false, "");
                    continue;
                }
            }

            // Very old fallback: "tcp 80"
            auto space = token.find(' ');
            if (space != std::string::npos) {
                add_firewall_user_rule(token.substr(0, space), token.substr(space + 1), "", false, "");
            }
        }
    }

    bool get_selected_generation(int& generation, std::string& error) {
        auto selection = gen_tree_.get_selection();
        if (!selection) {
            error = tr("Geen selectie beschikbaar.", "No selection available.");
            return false;
        }
        auto iter = selection->get_selected();
        if (!iter) {
            error = tr("Selecteer eerst een generatie in de lijst.", "Select a generation from the list first.");
            return false;
        }
        auto row = *iter;
        generation = row[gen_columns_.number];
        if (generation <= 0) {
            error = tr("Ongeldige generatie geselecteerd.", "Invalid generation selected.");
            return false;
        }
        return true;
    }

    void on_delete_selected_generation() {
        if (command_running_) return;

        int generation = 0;
        std::string sel_error;
        if (!get_selected_generation(generation, sel_error)) {
            show_error(tr("Geen generatie geselecteerd", "No generation selected"), sel_error);
            return;
        }

        // Voorkom verwijderen van de actieve generatie.
        int active_generation = -1;
        for (auto it = gen_store_->children().begin(); it != gen_store_->children().end(); ++it) {
            auto row = *it;
            if (row[gen_columns_.weight] == 700) {
                active_generation = row[gen_columns_.number];
                break;
            }
        }
        if (active_generation == generation) {
            show_error(tr("Actieve generatie kan niet verwijderd worden", "Active generation cannot be deleted"),
                       tr("De geselecteerde generatie is momenteel actief. Schakel eerst naar een andere generatie of start daarvan op.",
                          "The selected generation is currently active. Switch to another generation or boot it first."));
            return;
        }

        const std::string nix_env = find_program("nix-env");
        if (nix_env.empty()) {
            show_error(tr("nix-env niet gevonden", "nix-env not found"),
                       tr("Het commando 'nix-env' is niet gevonden. Kan de geselecteerde generatie niet verwijderen.",
                          "The command 'nix-env' was not found. Cannot delete the selected generation."));
            return;
        }

        std::ostringstream confirm_msg;
        confirm_msg << tr("Generatie: ", "Generation: ") << generation << "\n\n"
                    << tr("Dit verwijdert alleen de geselecteerde systeemgeneratie uit het Nix-profiel.\n", "This only deletes the selected system generation from the Nix profile.\n")
                    << tr("Wil je doorgaan?", "Do you want to continue?");
        if (!confirm(tr("Geselecteerde generatie verwijderen?", "Delete selected generation?"), confirm_msg.str())) {
            return;
        }
        if (!confirm(tr("Weet je het zeker?", "Are you sure?"),
                     tr("Deze actie kan niet ongedaan worden gemaakt. De geselecteerde generatie wordt verwijderd.\n\nWeet je zeker dat je wilt doorgaan?",
                        "This action cannot be undone. The selected generation will be deleted.\n\nAre you sure you want to continue?"))) {
            return;
        }

        std::string sudo_password;
        bool needs_pw = sudo_needs_password();
        if (needs_pw) {
            if (!prompt_sudo_password(sudo_password)) {
                set_status(tr("Geannuleerd.", "Cancelled."));
                return;
            }
        }

        // Verwijder specifieke generatie uit het systeemprofiel.
        std::vector<std::string> base_cmd = {nix_env, "--delete-generations", std::to_string(generation), "-p", "/nix/var/nix/profiles/system"};
        std::vector<std::string> full_cmd = wrap_sudo_cmd(base_cmd, needs_pw, !needs_pw);

        main_notebook_.set_current_page(0);
        system_notebook_.set_current_page(1); // toon uitvoer op Rebuild-tab
        start_command(full_cmd, tr("Generatie verwijderen (", "Delete generation (") + std::to_string(generation) + ")", ActiveTask::Rebuild, true, needs_pw, sudo_password);
        secure_clear_string(sudo_password);
    }

    void on_activate_selected_generation(const std::string& action) {
        if (command_running_) return;

        int generation = 0;
        std::string sel_error;
        if (!get_selected_generation(generation, sel_error)) {
            show_error(tr("Geen generatie geselecteerd", "No generation selected"), sel_error);
            return;
        }

        const std::string nix_env = find_program("nix-env");
        if (nix_env.empty()) {
            show_error(tr("nix-env niet gevonden", "nix-env not found"),
                       tr("Het commando 'nix-env' is niet gevonden. Kan de geselecteerde generatie niet activeren.",
                          "The command 'nix-env' was not found. Cannot activate the selected generation."));
            return;
        }

        const std::string profile = "/nix/var/nix/profiles/system";
        const std::string switch_bin = profile + "/bin/switch-to-configuration";
        std::ostringstream inner;
        inner << "set -e; "
              << shell_quote(nix_env) << " --switch-generation " << generation << " -p " << shell_quote(profile) << "; "
              << shell_quote(switch_bin) << " " << shell_quote(action);
        const std::string inner_cmd = inner.str();

        std::string sudo_password;
        bool needs_pw = sudo_needs_password();
        if (needs_pw) {
            if (!prompt_sudo_password(sudo_password)) {
                set_status(tr("Geannuleerd.", "Cancelled."));
                return;
            }
        }

        std::vector<std::string> base_cmd = {"/bin/sh", "-c", inner_cmd};
        std::vector<std::string> full_cmd = wrap_sudo_cmd(base_cmd, needs_pw, !needs_pw);

        std::ostringstream confirm_msg;
        confirm_msg << tr("Generatie: ", "Generation: ") << generation << "\n"
                    << tr("Actie: ", "Action: ") << action << "\n"
                    << tr("Uitvoering: via sudo (wachtwoord via GUI)\n\n", "Execution: via sudo (password via GUI)\n\n")
                    << tr("Commando:\n", "Command:\n") << join_command(full_cmd) << "\n\n"
                    << tr("Wil je deze generatie activeren?", "Do you want to activate this generation?");
        if (!confirm(tr("Geselecteerde generatie activeren?", "Activate selected generation?"), confirm_msg.str())) {
            return;
        }

        // Toon uitvoer in het Rebuild-tabblad (zelfde uitvoerpaneel voor systeemacties).
        main_notebook_.set_current_page(0);
        system_notebook_.set_current_page(1);
        prompt_reboot_after_boot_ = (action == "boot");
        start_command(full_cmd, tr("Generatie ", "Generation ") + std::to_string(generation) + " (" + action + ")", ActiveTask::Rebuild, true, needs_pw, sudo_password);
        secure_clear_string(sudo_password);
    }

    void start_cleanup_gc_d_after_reset() {
        if (command_running_) return;

        std::string sudo_password;
        bool needs_pw = sudo_needs_password();
        if (needs_pw) {
            // Gebruik dezelfde GUI-sudo flow. (Na rebuild is sudo vaak nog cached, maar vraag indien nodig.)
            if (!prompt_sudo_password(sudo_password)) {
                set_status(tr("Systeemopruiming overgeslagen.", "System cleanup skipped."));
                show_info(tr("Later zelf opruimen", "Clean up later"),
                          tr("Je hebt de opruiming nu niet gestart. Voer dit later alsnog uit met:\n"
                             "nix-collect-garbage -d\n\n"
                             "Je kunt dit doen via het tabblad Opschonen.",
                             "You did not start the cleanup now. Run this later with:\n"
                             "nix-collect-garbage -d\n\n"
                             "You can do this from the Cleanup tab."));
                return;
            }
        }

        std::vector<std::string> base = {"nix-collect-garbage", "-d"};
        std::vector<std::string> full_cmd = wrap_sudo_cmd(base, needs_pw, !needs_pw);

        main_notebook_.set_current_page(0);
        system_notebook_.set_current_page(2); // toon uitvoer op Opschonen-tab
        start_command(full_cmd, tr("Garbage collection (-d)", "Garbage collection (-d)"), ActiveTask::Cleanup, true, needs_pw, sudo_password);
        secure_clear_string(sudo_password);
    }

    void on_build_reset_clicked() {
        if (command_running_) return;

        const std::string nixos_rebuild = find_program("nixos-rebuild");
        if (nixos_rebuild.empty()) {
            show_error(tr("nixos-rebuild niet gevonden", "nixos-rebuild not found"),
                       tr("Het commando 'nixos-rebuild' is niet gevonden op dit systeem. Nixonator is bedoeld voor NixOS.",
                          "The command 'nixos-rebuild' was not found on this system. Nixonator is intended for NixOS."));
            return;
        }

        std::ostringstream confirm_msg;
        confirm_msg << tr("Deze actie zet de NixOS build-teller opnieuw in:\n\n", "This action resets the NixOS build counter:\n\n")
                    << "rm -fr /nix/var/nix/profiles/system*\n"
                    << nixos_rebuild << " switch\n\n"
                    << tr("Daarna wordt direct automatisch een nixos-rebuild switch uitgevoerd.\n", "After that, a nixos-rebuild switch will be started automatically right away.\n")
                    << tr("Na deze reset begint NixOS opnieuw te tellen vanaf build/generatie 1.\n\n", "After this reset, NixOS starts counting builds/generations from 1 again.\n\n")
                    << tr("Wil je doorgaan?", "Do you want to continue?");
        if (!confirm(tr("NixOS build-teller resetten?", "Reset NixOS build counter?"), confirm_msg.str())) {
            return;
        }
        if (!confirm(tr("Weet je het zeker?", "Are you sure?"),
                     tr("Dit verwijdert systeemprofiel-koppelingen (/nix/var/nix/profiles/system*) en start daarna direct een rebuild switch. Deze actie kan je systeem beschadigen als deze mislukt.\n\nWeet je zeker dat je wilt doorgaan?",
                        "This removes system profile links (/nix/var/nix/profiles/system*) and then immediately starts a rebuild switch. This action can break your system if it fails.\n\nAre you sure you want to continue?"))) {
            return;
        }

        std::string sudo_password;
        bool needs_pw = sudo_needs_password();
        if (needs_pw) {
            if (!prompt_sudo_password(sudo_password)) {
                set_status(tr("Geannuleerd.", "Cancelled."));
                return;
            }
        }

        const std::string inner_cmd = "set -e; rm -fr /nix/var/nix/profiles/system*; " + shell_quote(nixos_rebuild) + " switch";
        std::vector<std::string> base_cmd = {"/bin/sh", "-c", inner_cmd};
        std::vector<std::string> full_cmd = wrap_sudo_cmd(base_cmd, needs_pw, !needs_pw);

        main_notebook_.set_current_page(0);
        system_notebook_.set_current_page(1);
        prompt_cleanup_after_build_reset_ = true;
        prompt_reboot_after_boot_ = false;
        start_command(full_cmd, tr("NixOS build-teller resetten", "Reset NixOS build counter"), ActiveTask::Rebuild, true, needs_pw, sudo_password);
        secure_clear_string(sudo_password);
    }

    void on_rebuild_clicked() {
        if (command_running_) return;

        const std::string action = selected_action();
        auto cmd = build_rebuild_command();

        if (opt_flake_.get_active() && trim(flake_entry_.get_text()).empty()) {
            show_error(tr("Ontbrekende flake", "Missing flake"), tr("Vul een flake-pad in of schakel de flake-optie uit.", "Enter a flake path or disable the flake option."));
            return;
        }

        const std::string nixos_rebuild = find_program("nixos-rebuild");
        if (nixos_rebuild.empty()) {
            show_error(tr("nixos-rebuild niet gevonden", "nixos-rebuild not found"),
                       tr("Het commando 'nixos-rebuild' is niet gevonden op dit systeem. Nixonator is bedoeld voor NixOS.",
                          "The command 'nixos-rebuild' was not found on this system. Nixonator is intended for NixOS."));
            return;
        }

        std::vector<std::string> base_cmd;
        base_cmd.push_back(nixos_rebuild);
        for (size_t i = 1; i < cmd.size(); ++i) base_cmd.push_back(cmd[i]);

        std::string sudo_password;
        bool needs_pw = sudo_needs_password();
        if (needs_pw) {
            if (!prompt_sudo_password(sudo_password)) {
                set_status(tr("Geannuleerd.", "Cancelled."));
                return;
            }
        }

        std::vector<std::string> full_cmd = wrap_sudo_cmd(base_cmd, needs_pw, !needs_pw);

        std::ostringstream confirm_msg;
        confirm_msg << tr("Actie: ", "Action: ") << action << "\n"
                    << tr("Uitvoering: via sudo (wachtwoord via GUI)\n\n", "Execution: via sudo (password via GUI)\n\n")
                    << tr("Commando:\n", "Command:\n") << join_command(full_cmd) << "\n\n"
                    << tr("Wil je doorgaan?", "Do you want to continue?");
        if (!confirm(tr("Systeem rebuild starten?", "Start system rebuild?"), confirm_msg.str())) {
            return;
        }

        prompt_reboot_after_boot_ = (action == "boot");
        start_command(full_cmd, tr("Rebuild (", "Rebuild (") + action + ")", ActiveTask::Rebuild, true, needs_pw, sudo_password);
        secure_clear_string(sudo_password);
    }

    void start_command(const std::vector<std::string>& cmd, const std::string& task_name, ActiveTask task, bool refresh_after, bool provide_sudo_password = false, const std::string& sudo_password = "") {
        active_task_ = task;
        clear_active_output();
        append_output("$ " + join_command(cmd) + "\n\n");
        set_status(task_name + tr(" wordt uitgevoerd...", " is running..."));
        current_task_name_ = task_name;
        refresh_generations_after_task_ = refresh_after;

        // Voer direct uit (geen extra /bin/sh wrapper). Dit voorkomt quoting-/shell issues
        // en laat sudo -S betrouwbaar het wachtwoord via stdin lezen.
        std::vector<char*> argv;
        argv.reserve(cmd.size() + 1);
        for (const auto& part : cmd) argv.push_back(const_cast<char*>(part.c_str()));
        argv.push_back(nullptr);

        GError* error = nullptr;
        gint std_in_fd = -1;
        gint std_out_fd = -1;
        gint std_err_fd = -1;
        GPid pid = 0;

        gboolean ok = g_spawn_async_with_pipes(
            nullptr,
            argv.data(),
            nullptr,
            static_cast<GSpawnFlags>(G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_SEARCH_PATH),
            nullptr,
            nullptr,
            &pid,
            &std_in_fd,
            &std_out_fd,
            &std_err_fd,
            &error
        );

        if (!ok) {
            std::string msg = error ? error->message : tr("Onbekende fout bij starten van proces.", "Unknown error while starting process.");
            if (error) g_error_free(error);
            append_output(std::string("\n[") + tr("Fout", "Error") + "] " + tr("Kon commando niet starten: ", "Could not start command: ") + msg + "\n");
            set_status(tr("Kon commando niet starten.", "Could not start command."));
            show_error(tr("Commando kon niet worden gestart", "Could not start command"), msg);
            active_task_ = ActiveTask::None;
            current_task_name_.clear();
            refresh_generations_after_task_ = false;
            return;
        }

        child_pid_ = pid;
        command_running_ = true;
        set_controls_running(true);

        // Als sudo -S gebruikt wordt, stuur het wachtwoord via stdin en sluit stdin daarna.
        if (std_in_fd >= 0) {
            if (provide_sudo_password) {
                std::string pw = sudo_password;
                pw += "\n";
                const char* data = pw.c_str();
                ssize_t remaining = static_cast<ssize_t>(pw.size());
                while (remaining > 0) {
                    ssize_t written = ::write(std_in_fd, data, static_cast<size_t>(remaining));
                    if (written < 0) {
                        if (errno == EINTR) continue;
                        break;
                    }
                    data += written;
                    remaining -= written;
                }
                secure_clear_string(pw);
            }
            ::close(std_in_fd);
            std_in_fd = -1;
        }

        // Merge stderr into stdout stream by reading both fds into the same output buffer.
        if (std_out_fd >= 0) {
            child_channel_ = Glib::IOChannel::create_from_fd(std_out_fd);
            child_channel_->set_encoding(); // binary
            child_channel_->set_buffered(false);
            io_connection_ = Glib::signal_io().connect(
                sigc::mem_fun(*this, &NixonatorWindow::on_child_output),
                child_channel_,
                Glib::IO_IN | Glib::IO_HUP | Glib::IO_ERR
            );
        }
        if (std_err_fd >= 0) {
            child_err_channel_ = Glib::IOChannel::create_from_fd(std_err_fd);
            child_err_channel_->set_encoding(); // binary
            child_err_channel_->set_buffered(false);
            io_err_connection_ = Glib::signal_io().connect(
                sigc::mem_fun(*this, &NixonatorWindow::on_child_error_output),
                child_err_channel_,
                Glib::IO_IN | Glib::IO_HUP | Glib::IO_ERR
            );
        }

        child_watch_connection_ = Glib::signal_child_watch().connect(
            sigc::mem_fun(*this, &NixonatorWindow::on_child_exit),
            child_pid_
        );
    }

    bool on_child_output(Glib::IOCondition cond) {
        if (!child_channel_) return false;

        if (cond & (Glib::IO_IN | Glib::IO_HUP | Glib::IO_ERR)) {
            gchar buf[4096];
            gsize bytes_read = 0;
            GError* error = nullptr;
            GIOStatus status = g_io_channel_read_chars(child_channel_->gobj(), buf, sizeof(buf) - 1, &bytes_read, &error);
            if (bytes_read > 0) {
                buf[bytes_read] = '\0';
                append_output(Glib::ustring(buf, buf + bytes_read));
            }
            if (status == G_IO_STATUS_ERROR) {
                if (error) {
                    append_output(Glib::ustring("\n[Leesfout: ") + error->message + "]\n");
                    g_error_free(error);
                }
                return false;
            }
            if (status == G_IO_STATUS_EOF) {
                return false;
            }
            if (error) g_error_free(error);
            return true;
        }

        return true;
    }

    bool on_child_error_output(Glib::IOCondition cond) {
        if (!child_err_channel_) return false;

        if (cond & (Glib::IO_IN | Glib::IO_HUP | Glib::IO_ERR)) {
            gchar buf[4096];
            gsize bytes_read = 0;
            GError* error = nullptr;
            GIOStatus status = g_io_channel_read_chars(child_err_channel_->gobj(), buf, sizeof(buf) - 1, &bytes_read, &error);
            if (bytes_read > 0) {
                buf[bytes_read] = '\0';
                append_output(Glib::ustring(buf, buf + bytes_read));
            }
            if (status == G_IO_STATUS_ERROR) {
                if (error) {
                    append_output(Glib::ustring("\n[Leesfout stderr: ") + error->message + "]\n");
                    g_error_free(error);
                }
                return false;
            }
            if (status == G_IO_STATUS_EOF) {
                return false;
            }
            if (error) g_error_free(error);
            return true;
        }
        return true;
    }

    void on_child_exit(GPid pid, int status) {
        if (pid != child_pid_) return;

        drain_child_output();
        cleanup_child_io();

        int exit_code = -1;
        if (WIFEXITED(status)) {
            exit_code = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            exit_code = 128 + WTERMSIG(status);
        } else {
            exit_code = status;
        }

        g_spawn_close_pid(pid);
        child_pid_ = 0;
        command_running_ = false;
        set_controls_running(false);

        const std::string task = current_task_name_.empty() ? tr("Taak", "Task") : current_task_name_;
        const bool should_refresh = refresh_generations_after_task_;
        const bool was_build_reset = prompt_cleanup_after_build_reset_;
        const bool was_boot_action = prompt_reboot_after_boot_;

        const ActiveTask finished_task = active_task_;
        if (exit_code == 0) {
            if (finished_task == ActiveTask::Firewall) {
                if (pending_firewall_action_ == "open") {
                    add_firewall_user_rule(pending_firewall_proto_, pending_firewall_port_, pending_firewall_ip_, pending_firewall_stateful_, pending_firewall_ctstate_, pending_firewall_dst_ip_, pending_firewall_icmp_type_);
                    save_app_config();
                } else if (pending_firewall_action_ == "reset") {
                    firewall_user_rules_.clear();
                    save_app_config();
                }
            }

            append_output("\n\n✓ " + task + tr(" succesvol afgerond.\n", " completed successfully.\n"));
            set_status(task + tr(" succesvol afgerond.", " completed successfully."));
            current_task_name_.clear();
            refresh_generations_after_task_ = false;
            prompt_cleanup_after_build_reset_ = false;
            prompt_reboot_after_boot_ = false;
            pending_firewall_action_.clear();
            pending_firewall_proto_.clear();
            pending_firewall_port_.clear();
            pending_firewall_ip_.clear();
            pending_firewall_dst_ip_.clear();
            pending_firewall_stateful_ = false;
            pending_firewall_ctstate_.clear();
            pending_firewall_icmp_type_.clear();
            active_task_ = ActiveTask::None;
            if (should_refresh) refresh_generations();
            if (finished_task == ActiveTask::Channels) refresh_channels();

            // Na een succesvolle 'boot' (rebuild of generatie-activatie) moet opnieuw opstarten gebeuren.
            if (was_boot_action && finished_task == ActiveTask::Rebuild) {
                Gtk::MessageDialog reboot_dialog(*this, tr("Opnieuw opstarten?", "Reboot now?"), false, Gtk::MESSAGE_QUESTION, Gtk::BUTTONS_NONE, true);
                reboot_dialog.set_secondary_text(tr(
                    "De 'boot'-actie is voltooid. Start het systeem opnieuw op om de wijzigingen door te voeren.\n\nWil je het systeem nu opnieuw opstarten?",
                    "The 'boot' action has completed. Reboot the system to apply the changes.\n\nDo you want to reboot the system now?"));
                reboot_dialog.add_button(tr("Nee", "No"), Gtk::RESPONSE_NO);
                reboot_dialog.add_button(tr("Ja", "Yes"), Gtk::RESPONSE_YES);
                reboot_dialog.set_default_response(Gtk::RESPONSE_YES);
                const bool do_reboot = (reboot_dialog.run() == Gtk::RESPONSE_YES);
                if (do_reboot) {
                    std::string sudo_password;
                    bool needs_pw = sudo_needs_password();
                    if (needs_pw) {
                        if (!prompt_sudo_password(sudo_password)) {
                            show_info(tr("Herstart uitgesteld", "Reboot postponed"),
                                      tr("Herstart is geannuleerd. Start het systeem later opnieuw op om de wijzigingen door te voeren.",
                                         "Reboot was cancelled. Reboot later to apply the changes."));
                            set_status(tr("Herstart uitgesteld. Start het systeem later opnieuw op om de wijzigingen door te voeren.", "Reboot postponed. Reboot later to apply the changes."));
                            return;
                        }
                    }
                    std::vector<std::string> base = {"/run/current-system/sw/bin/systemctl", "reboot"};
                    const std::string systemctl = find_program("systemctl");
                    if (!systemctl.empty()) base = {systemctl, "reboot"};
                    auto cmd = wrap_sudo_cmd(base, needs_pw, !needs_pw);
                    start_command(cmd, tr("Systeem opnieuw opstarten", "Reboot system"), ActiveTask::Rebuild, false, needs_pw, sudo_password);
                    secure_clear_string(sudo_password);
                    return;
                }
                show_info(tr("Voltooid", "Completed"),
                          task + tr(" is succesvol afgerond.\n\nStart het systeem later opnieuw op om de wijzigingen door te voeren.",
                                    " completed successfully.\n\nReboot later to apply the changes."));
                set_status(tr("Herstart uitgesteld. Start het systeem later opnieuw op om de wijzigingen door te voeren.", "Reboot postponed. Reboot later to apply the changes."));
            } else {
                show_info(tr("Voltooid", "Completed"), task + tr(" is succesvol afgerond.", " completed successfully."));
            }

            // Na een succesvolle build-teller reset vragen of de gebruiker direct wil opruimen.
            if (was_build_reset && finished_task == ActiveTask::Rebuild) {
                const bool do_cleanup = confirm(
                    tr("Systeem nu opruimen?", "Clean up system now?"),
                    tr("De NixOS build-teller reset is afgerond.\n\nWil je nu direct het systeem opruimen met:\n"
                       "nix-collect-garbage -d\n\n"
                       "Let op: als je dit nu niet doet, moet je dit later alsnog zelf doen (bijv. via het tabblad Opschonen) om oude generaties/store-paden op te ruimen.",
                       "The NixOS build counter reset has completed.\n\nDo you want to clean up the system now with:\n"
                       "nix-collect-garbage -d\n\n"
                       "Note: if you don't do this now, you will need to do it later yourself (for example via the Cleanup tab) to remove old generations/store paths."));
                if (do_cleanup) {
                    start_cleanup_gc_d_after_reset();
                } else {
                    show_info(tr("Later zelf opruimen", "Clean up later"),
                              tr("Je hebt gekozen om nu niet op te ruimen. Let op: voer dit later alsnog uit met:\n"
                                 "nix-collect-garbage -d\n\n"
                                 "Je kunt dit doen via het tabblad Opschonen.",
                                 "You chose not to clean up now. Note: run this later with:\n"
                                 "nix-collect-garbage -d\n\n"
                                 "You can do this from the Cleanup tab."));
                }
            }
        } else {
            append_output("\n\n✗ " + task + tr(" mislukt (exit code ", " failed (exit code ") + std::to_string(exit_code) + ").\n");
            set_status(task + tr(" mislukt (exit code ", " failed (exit code ") + std::to_string(exit_code) + ").");
            current_task_name_.clear();
            refresh_generations_after_task_ = false;
            prompt_cleanup_after_build_reset_ = false;
            prompt_reboot_after_boot_ = false;
            pending_firewall_action_.clear();
            pending_firewall_proto_.clear();
            pending_firewall_port_.clear();
            pending_firewall_ip_.clear();
            pending_firewall_dst_ip_.clear();
            pending_firewall_stateful_ = false;
            pending_firewall_ctstate_.clear();
            pending_firewall_icmp_type_.clear();
            active_task_ = ActiveTask::None;
            show_error(tr("Mislukt", "Failed"),
                       task + tr(" is mislukt met exit code ", " failed with exit code ") + std::to_string(exit_code) + tr(".\nBekijk de uitvoer voor details.", ".\nSee the output for details."));
        }
    }

    void drain_child_output() {
        auto drain_one = [this](Glib::RefPtr<Glib::IOChannel>& ch) {
            if (!ch) return;
            while (true) {
                gchar buf[4096];
                gsize bytes_read = 0;
                GError* error = nullptr;
                GIOStatus st = g_io_channel_read_chars(ch->gobj(), buf, sizeof(buf) - 1, &bytes_read, &error);
                if (bytes_read > 0) {
                    buf[bytes_read] = '\0';
                    append_output(Glib::ustring(buf, buf + bytes_read));
                }
                if (error) g_error_free(error);
                if (st == G_IO_STATUS_EOF || st == G_IO_STATUS_ERROR || bytes_read == 0) {
                    break;
                }
            }
        };
        drain_one(child_channel_);
        drain_one(child_err_channel_);
    }

    void cleanup_child_io() {
        if (io_connection_.connected()) {
            io_connection_.disconnect();
        }
        if (io_err_connection_.connected()) {
            io_err_connection_.disconnect();
        }
        if (child_watch_connection_.connected()) {
            child_watch_connection_.disconnect();
        }
        if (child_channel_) {
            try { child_channel_->close(); } catch (...) {}
            try { child_channel_.reset(); } catch (...) {}
        }
        if (child_err_channel_) {
            try { child_err_channel_->close(); } catch (...) {}
            try { child_err_channel_.reset(); } catch (...) {}
        }
    }

    void stop_running_process() {
        if (child_pid_ > 0) {
            ::kill(child_pid_, SIGTERM);
        }
    }

    void on_cancel_clicked() {
        if (!command_running_ || child_pid_ <= 0) return;
        append_output(std::string("\n\n[") + tr("Proces wordt gestopt...", "Stopping process...") + "]\n");
        set_status(tr("Proces wordt gestopt...", "Stopping process..."));
        stop_running_process();
    }

    std::vector<std::string> build_cleanup_command(bool use_sudo_password_stdin, bool sudo_non_interactive) const {
        std::vector<std::string> cmd;
        if (cleanup_optimise_.get_active()) {
            std::string p = find_program("nix-store");
            cmd.push_back(p.empty() ? "nix-store" : p);
            cmd.push_back("--optimise");
        } else {
            std::string p = find_program("nix-collect-garbage");
            cmd.push_back(p.empty() ? "nix-collect-garbage" : p);
            if (cleanup_gc_d_.get_active()) {
                cmd.push_back("-d");
            } else if (cleanup_older_than_.get_active()) {
                std::string older = trim(cleanup_older_than_entry_.get_text());
                if (!older.empty()) {
                    cmd.push_back("--delete-older-than");
                    cmd.push_back(older);
                }
            }
        }

        if (cleanup_use_sudo_.get_active()) {
            return wrap_sudo_cmd(cmd, use_sudo_password_stdin, sudo_non_interactive);
        }
        return cmd;
    }

    void update_cleanup_command_preview() {
        const bool can_use_older = cleanup_gc_.get_active();
        cleanup_older_than_.set_sensitive(can_use_older && !command_running_);
        cleanup_older_than_entry_.set_sensitive(can_use_older && cleanup_older_than_.get_active() && !command_running_);

        auto cmd = build_cleanup_command(cleanup_use_sudo_.get_active(), false);
        cleanup_cmd_preview_.set_text(join_command(cmd));
    }

    void on_cleanup_clicked() {
        if (command_running_) return;

        if (cleanup_gc_.get_active() && cleanup_older_than_.get_active() && trim(cleanup_older_than_entry_.get_text()).empty()) {
            show_error(tr("Ontbrekende waarde", "Missing value"), tr("Vul een waarde in voor '--delete-older-than' (bijv. 7d) of schakel de optie uit.", "Enter a value for '--delete-older-than' (e.g. 7d) or disable the option."));
            return;
        }

        std::string sudo_password;
        bool needs_pw = cleanup_use_sudo_.get_active() && sudo_needs_password();
        if (needs_pw) {
            if (!prompt_sudo_password(sudo_password)) {
                set_status(tr("Geannuleerd.", "Cancelled."));
                return;
            }
        }

        auto cmd = build_cleanup_command(needs_pw, cleanup_use_sudo_.get_active() && !needs_pw);
        if (cmd.empty()) return;

        std::string task_name = tr("Opschonen", "Cleanup");
        if (cleanup_optimise_.get_active()) task_name = tr("Nix store optimaliseren", "Optimise Nix store");
        else if (cleanup_gc_d_.get_active()) task_name = tr("Garbage collection (-d)", "Garbage collection (-d)");
        else task_name = tr("Garbage collection", "Garbage collection");

        std::ostringstream confirm_msg;
        confirm_msg << tr("Actie: ", "Action: ") << task_name << "\n";
        if (cleanup_use_sudo_.get_active()) {
            confirm_msg << tr("Uitvoering: via sudo (wachtwoord via GUI)\n", "Execution: via sudo (password via GUI)\n");
        }
        confirm_msg << "\n" << tr("Commando:\n", "Command:\n") << join_command(cmd) << "\n\n"
                    << tr("Wil je doorgaan?", "Do you want to continue?");
        if (!confirm(tr("Opschonen starten?", "Start cleanup?"), confirm_msg.str())) {
            return;
        }

        // Show output in cleanup tab context
        active_task_ = ActiveTask::Cleanup;
        start_command(cmd, task_name, ActiveTask::Cleanup, true, needs_pw, sudo_password);
        secure_clear_string(sudo_password);
    }

    void set_controls_running(bool running) {
        rebuild_button_.set_sensitive(!running);
        build_reset_button_.set_sensitive(!running);
        cancel_button_.set_sensitive(running);
        action_switch_.set_sensitive(!running && !opt_upgrade_.get_active());
        action_boot_.set_sensitive(!running);
        opt_upgrade_.set_sensitive(!running);
        opt_show_trace_.set_sensitive(!running);
        opt_flake_.set_sensitive(!running);
        flake_entry_.set_sensitive((!running) && opt_flake_.get_active());
        generation_switch_button_.set_sensitive(!running);
        generation_boot_button_.set_sensitive(!running);
        generation_delete_button_.set_sensitive(!running);

        cleanup_button_.set_sensitive(!running);
        cleanup_cancel_button_.set_sensitive(running);
        cleanup_gc_.set_sensitive(!running);
        cleanup_gc_d_.set_sensitive(!running);
        cleanup_optimise_.set_sensitive(!running);
        cleanup_use_sudo_.set_sensitive(!running);

        const bool can_use_older = cleanup_gc_.get_active();
        cleanup_older_than_.set_sensitive((!running) && can_use_older);
        cleanup_older_than_entry_.set_sensitive((!running) && can_use_older && cleanup_older_than_.get_active());

        channel_update_button_.set_sensitive(!running);
        channel_add_update_button_.set_sensitive(!running);
        channels_refresh_button_.set_sensitive(!running);
        channel_cancel_button_.set_sensitive(running);
        channel_name_entry_.set_sensitive(!running);
        channel_url_entry_.set_sensitive(!running);
        channel_use_sudo_.set_sensitive(!running);

        firewall_open_button_.set_sensitive(!running);
        firewall_reset_button_.set_sensitive(!running);
        firewall_help_button_.set_sensitive(!running);
        firewall_show_button_.set_sensitive(!running);
        firewall_apply_saved_button_.set_sensitive(!running);
        firewall_cancel_button_.set_sensitive(running);
        firewall_protocol_combo_.set_sensitive(!running);
        firewall_port_entry_.set_sensitive(!running);
        firewall_ip_entry_.set_sensitive(!running);
        firewall_dst_ip_entry_.set_sensitive(!running);
        firewall_stateful_.set_sensitive(!running);
        firewall_use_sudo_.set_sensitive(!running);
        update_firewall_protocol_controls();
        update_firewall_ctstate_controls();
    }
};

