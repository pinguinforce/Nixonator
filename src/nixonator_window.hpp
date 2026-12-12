#pragma once

#include "app_i18n.hpp"
#include "config_editor_window.hpp"
#include "nixos.hpp"
#include "utils.hpp"

#include <gtkmm.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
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
        refresh_generations();
    }

    ~NixonatorWindow() override {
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
            add(time);
            add(status);
            add(weight);
        }
        Gtk::TreeModelColumn<int> number;
        Gtk::TreeModelColumn<Glib::ustring> date;
        Gtk::TreeModelColumn<Glib::ustring> time;
        Gtk::TreeModelColumn<Glib::ustring> status;
        Gtk::TreeModelColumn<int> weight;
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
    Gtk::Label* rebuild_options_title_ = nullptr;
    Gtk::Label* rebuild_cmd_title_ = nullptr;
    Gtk::Label* rebuild_output_title_ = nullptr;
    Gtk::Label* rebuild_note_label_ = nullptr;
    Gtk::Frame* rebuild_action_frame_ = nullptr;
    Gtk::Frame* rebuild_options_frame_ = nullptr;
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
    Gtk::Label* cleanup_action_title_ = nullptr;
    Gtk::Label* cleanup_options_title_ = nullptr;
    Gtk::Label* cleanup_cmd_title_ = nullptr;
    Gtk::Label* cleanup_output_title_ = nullptr;
    Gtk::Frame* cleanup_action_frame_ = nullptr;
    Gtk::Frame* cleanup_options_frame_ = nullptr;
    Gtk::Frame* cleanup_cmd_frame_ = nullptr;
    Gtk::Label* cleanup_output_label_ = nullptr;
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
    Gtk::Label* channels_current_title_ = nullptr;
    Gtk::Label* channels_name_label_ = nullptr;
    Gtk::Label* channels_url_label_ = nullptr;
    Gtk::Label* channels_cmd_title_ = nullptr;
    Gtk::Label* channels_output_title_ = nullptr;
    Gtk::Frame* channels_cmd_frame_ = nullptr;
    Gtk::Frame* channels_list_frame_ = nullptr;
    Gtk::Frame* channels_edit_frame_ = nullptr;
    Gtk::Frame* channels_output_frame_ = nullptr;
    Gtk::Label* channels_note_label_ = nullptr;
    Gtk::Button* channels_clear_button_ = nullptr;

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
    enum class ActiveTask { None, Rebuild, Cleanup, Channels };
    ActiveTask active_task_ = ActiveTask::None;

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

        // Category 1: Generaties bekijken + rebuild + configuratie (tabs)
        auto* system_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL));
        system_notebook_.set_border_width(0);
        system_notebook_.append_page(*build_generations_page(), "Generaties");
        system_notebook_.append_page(*build_rebuild_page(), "Rebuild");
        system_notebook_.append_page(*build_config_page(), "Configuratie");
        system_notebook_.append_page(*build_channels_page(), "Kanalen");
        system_box->pack_start(system_notebook_, Gtk::PACK_EXPAND_WIDGET);
        main_notebook_.append_page(*system_box, "Systeem");

        // Category 2: Cleanup
        main_notebook_.append_page(*build_cleanup_page(), "Opschonen");

        // Category 3: Instellingen
        main_notebook_.append_page(*build_settings_page(), "Instellingen");

        // Category 4: Applicatie-info
        main_notebook_.append_page(*build_info_page(), "Info");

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

        gen_tree_.append_column("Generatie", gen_columns_.number);
        gen_tree_.append_column("Datum", gen_columns_.date);
        gen_tree_.append_column("Tijd", gen_columns_.time);

        auto* status_col = Gtk::manage(new Gtk::TreeViewColumn("Status"));
        auto* status_renderer = Gtk::manage(new Gtk::CellRendererText());
        status_col->pack_start(*status_renderer, true);
        status_col->add_attribute(status_renderer->property_text(), gen_columns_.status);
        status_col->add_attribute(status_renderer->property_weight(), gen_columns_.weight);
        gen_tree_.append_column(*status_col);

        if (auto* c0 = gen_tree_.get_column(0)) { c0->set_min_width(100); c0->set_resizable(true); c0->set_sort_column(gen_columns_.number); }
        if (auto* c1 = gen_tree_.get_column(1)) { c1->set_min_width(150); c1->set_resizable(true); c1->set_sort_column(gen_columns_.date); }
        if (auto* c2 = gen_tree_.get_column(2)) { c2->set_min_width(120); c2->set_resizable(true); c2->set_sort_column(gen_columns_.time); }
        if (auto* c3 = gen_tree_.get_column(3)) { c3->set_min_width(140); c3->set_resizable(true); c3->set_sort_column(gen_columns_.status); }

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
        opt_upgrade_.signal_toggled().connect(update);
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

    void open_config_window(bool editable) {
        const std::string path = trim(config_path_entry_.get_text());
        if (path.empty()) {
            show_error(tr("Geen pad opgegeven", "No path provided"), tr("Vul een pad naar een NixOS-configuratiebestand in.", "Enter a path to a NixOS configuration file."));
            return;
        }

        std::string err;
        std::string content = read_file_contents(path, err);
        if (!err.empty()) {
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

    void show_license_window() {
        auto win = std::make_unique<Gtk::Window>();
        win->set_title(tr("GNU General Public License", "GNU General Public License"));
        win->set_transient_for(*this);
        win->set_default_size(900, 700);
        win->set_border_width(8);

        auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8));
        win->add(*box);

        auto* scrolled = Gtk::manage(new Gtk::ScrolledWindow());
        scrolled->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
        box->pack_start(*scrolled, Gtk::PACK_EXPAND_WIDGET);

        auto buffer = Gtk::TextBuffer::create();
        buffer->set_text(GPL3_TEXT);

        auto* view = Gtk::manage(new Gtk::TextView(buffer));
        view->set_editable(false);
        view->set_cursor_visible(false);
        view->set_monospace(true);
        view->set_wrap_mode(Gtk::WRAP_WORD_CHAR);
        view->set_left_margin(10);
        view->set_right_margin(10);
        view->set_top_margin(10);
        view->set_bottom_margin(10);
        scrolled->add(*view);

        auto* btn_box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
        box->pack_start(*btn_box, Gtk::PACK_SHRINK);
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
        ConfigEditorWindow::shared_font_size_pt() = 16;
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

    void save_app_config() const {
        const std::string dir = config_dir_path();
        const std::string path = config_file_path();
        if (dir.empty() || path.empty()) return;

        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) return;

        int width = saved_window_width_;
        int height = saved_window_height_;
        // If window is already realized, prefer current actual size.
        if (const_cast<NixonatorWindow*>(this)->get_realized()) {
            const_cast<NixonatorWindow*>(this)->get_size(width, height);
        }
        if (width < 640) width = 640;
        if (height < 480) height = 480;

        const std::string tmp = path + ".tmp";
        std::ofstream out(tmp, std::ios::out | std::ios::trunc);
        if (!out.good()) return;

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
        out.flush();
        if (!out.good()) {
            out.close();
            std::filesystem::remove(tmp, ec);
            return;
        }
        out.close();

        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            // Fallback: try direct write if rename failed (e.g. cross-device oddities)
            std::filesystem::remove(tmp, ec);
            std::ofstream out2(path, std::ios::out | std::ios::trunc);
            if (!out2.good()) return;
            out2 << "# Nixonator configuration\n";
            out2 << "language=" << app_language_code() << "\n";
            out2 << "theme=" << current_theme_mode() << "\n";
            out2 << "config_font_size=" << ConfigEditorWindow::shared_font_size_pt() << "\n";
            out2 << "config_font_family=" << ConfigEditorWindow::shared_font_family() << "\n";
            out2 << "ui_font_family=" << ui_font_family_ << "\n";
            out2 << "ui_font_size=" << ui_font_size_pt_ << "\n";
            out2 << "window_width=" << width << "\n";
            out2 << "window_height=" << height << "\n";
            out2 << "config_window_width=" << ConfigEditorWindow::shared_window_width() << "\n";
            out2 << "config_window_height=" << ConfigEditorWindow::shared_window_height() << "\n";
        }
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
        // Rebuild font lists to guarantee only installed fonts are shown.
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
        if (!theme_notify_conn_.connected()) {
            // Should not happen, but avoid issues.
        }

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
            main_notebook_.set_tab_label_text(*main_notebook_.get_nth_page(1), tr("Opschonen", "Cleanup"));
            main_notebook_.set_tab_label_text(*main_notebook_.get_nth_page(2), tr("Instellingen", "Settings"));
            main_notebook_.set_tab_label_text(*main_notebook_.get_nth_page(3), tr("Info", "Info"));
        }
        if (system_notebook_.get_n_pages() >= 4) {
            system_notebook_.set_tab_label_text(*system_notebook_.get_nth_page(0), tr("Generaties", "Generations"));
            system_notebook_.set_tab_label_text(*system_notebook_.get_nth_page(1), "Rebuild");
            system_notebook_.set_tab_label_text(*system_notebook_.get_nth_page(2), tr("Configuratie", "Configuration"));
            system_notebook_.set_tab_label_text(*system_notebook_.get_nth_page(3), tr("Kanalen", "Channels"));
        }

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
        if (auto* c1 = gen_tree_.get_column(1)) c1->set_title(tr("Datum", "Date"));
        if (auto* c2 = gen_tree_.get_column(2)) c2->set_title(tr("Tijd", "Time"));
        if (auto* c3 = gen_tree_.get_column(3)) c3->set_title(tr("Status", "Status"));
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
        if (config_note_label_) config_note_label_->set_text(tr("Bewerken gebruikt een apart venster met nvim-achtige kleuren. Opslaan schrijft het bestand terug via sudo (met GUI-wachtwoordprompt indien nodig).", "Editing uses a separate window with Neovim-like colors. Saving writes the file back via sudo (with a GUI password prompt if needed)."));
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
        if (info_version_label_) info_version_label_->set_markup(tr("<span size='18000'>Versie 1.1</span>", "<span size='18000'>Version 1.1</span>"));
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

        rebuild_language_list();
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
        info_version_label_->set_markup("<span size='18000'>Versie 1.1</span>");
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
        return output_view_;
    }

    Glib::RefPtr<Gtk::TextBuffer> active_output_buffer() {
        if (active_task_ == ActiveTask::Cleanup) return cleanup_output_buffer_;
        if (active_task_ == ActiveTask::Channels) return channels_output_buffer_;
        return output_buffer_;
    }

    void append_output(const Glib::ustring& text) {
        auto buf = active_output_buffer();
        if (!buf) return;
        buf->insert(buf->end(), text);
        auto mark = buf->create_mark(buf->end(), false);
        active_output_view().scroll_to(mark);
    }

    void clear_output() {
        if (output_buffer_) output_buffer_->set_text("");
        if (cleanup_output_buffer_) cleanup_output_buffer_->set_text("");
        if (channels_output_buffer_) channels_output_buffer_->set_text("");
    }

    void clear_active_output() {
        auto buf = active_output_buffer();
        if (buf) buf->set_text("");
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

    std::string sudo_program() const { return get_sudo_program(); }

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
            if (code == "nl") ss << " (actief: " << current << ")";
            else if (code == "en") ss << " (active: " << current << ")";
            else if (code == "de") ss << " (aktiv: " << current << ")";
            else if (code == "es") ss << " (activa: " << current << ")";
            else if (code == "it") ss << " (attiva: " << current << ")";
            else if (code == "fr") ss << " (active : " << current << ")";
            else if (code == "tr") ss << " (etkin: " << current << ")";
            else ss << " (active: " << current << ")";
        }
        gen_count_label_.set_text(ss.str());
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
            row[gen_columns_.date] = g.date;
            row[gen_columns_.time] = g.time;
            row[gen_columns_.status] = g.current ? tr("Actief", "Active") : tr("Opgeslagen", "Stored");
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

    std::vector<std::string> wrap_with_sudo(const std::vector<std::string>& cmd, bool use_password_stdin, bool non_interactive) const {
        return wrap_sudo_cmd(cmd, use_password_stdin, non_interactive);
    }

    void update_rebuild_command_preview() {
        auto cmd = build_rebuild_command();
        // Standaard preview: wachtwoord via GUI (sudo -S)
        cmd_preview_.set_text(join_command(wrap_with_sudo(cmd, true, false)));
    }

    void update_command_preview() { update_rebuild_command_preview(); }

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
        std::vector<std::string> full_cmd = wrap_with_sudo(base_cmd, needs_pw, !needs_pw);

        main_notebook_.set_current_page(0);
        system_notebook_.set_current_page(1); // toon uitvoer op Rebuild-tab
        start_command(full_cmd, tr("Generatie verwijderen (", "Delete generation (") + std::to_string(generation) + ")", ActiveTask::Rebuild, true, needs_pw, sudo_password);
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
        std::vector<std::string> full_cmd = wrap_with_sudo(base_cmd, needs_pw, !needs_pw);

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
        start_command(full_cmd, tr("Generatie ", "Generation ") + std::to_string(generation) + " (" + action + ")", ActiveTask::Rebuild, true, needs_pw, sudo_password);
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

        main_notebook_.set_current_page(1);
        start_command(full_cmd, tr("Garbage collection (-d)", "Garbage collection (-d)"), ActiveTask::Cleanup, true, needs_pw, sudo_password);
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
        std::vector<std::string> full_cmd = wrap_with_sudo(base_cmd, needs_pw, !needs_pw);

        main_notebook_.set_current_page(0);
        system_notebook_.set_current_page(1);
        prompt_cleanup_after_build_reset_ = true;
        start_command(full_cmd, tr("NixOS build-teller resetten", "Reset NixOS build counter"), ActiveTask::Rebuild, true, needs_pw, sudo_password);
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

        std::vector<std::string> full_cmd = wrap_with_sudo(base_cmd, needs_pw, !needs_pw);

        std::ostringstream confirm_msg;
        confirm_msg << tr("Actie: ", "Action: ") << action << "\n"
                    << tr("Uitvoering: via sudo (wachtwoord via GUI)\n\n", "Execution: via sudo (password via GUI)\n\n")
                    << tr("Commando:\n", "Command:\n") << join_command(full_cmd) << "\n\n"
                    << tr("Wil je doorgaan?", "Do you want to continue?");
        if (!confirm(tr("Systeem rebuild starten?", "Start system rebuild?"), confirm_msg.str())) {
            return;
        }

        start_command(full_cmd, tr("Rebuild (", "Rebuild (") + action + ")", ActiveTask::Rebuild, true, needs_pw, sudo_password);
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

        const ActiveTask finished_task = active_task_;
        if (exit_code == 0) {
            append_output("\n\n✓ " + task + tr(" succesvol afgerond.\n", " completed successfully.\n"));
            set_status(task + tr(" succesvol afgerond.", " completed successfully."));
            current_task_name_.clear();
            refresh_generations_after_task_ = false;
            prompt_cleanup_after_build_reset_ = false;
            active_task_ = ActiveTask::None;
            if (should_refresh) refresh_generations();
            if (finished_task == ActiveTask::Channels) refresh_channels();
            show_info(tr("Voltooid", "Completed"), task + tr(" is succesvol afgerond.", " completed successfully."));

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
        if (child_channel_) {
            try { child_channel_.reset(); } catch (...) {}
        }
        if (child_err_channel_) {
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
            return wrap_with_sudo(cmd, use_sudo_password_stdin, sudo_non_interactive);
        }
        return cmd;
    }

    std::vector<std::string> build_cleanup_command() const {
        return build_cleanup_command(false, false);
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
    }

    void set_controls_running(bool running) {
        rebuild_button_.set_sensitive(!running);
        build_reset_button_.set_sensitive(!running);
        cancel_button_.set_sensitive(running);
        action_switch_.set_sensitive(!running);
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
    }
};

