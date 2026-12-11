#include "nixonator_window.hpp"

#include <gtkmm.h>

int main(int argc, char* argv[]) {
    auto app = Gtk::Application::create("nl.nixonator.app");
    NixonatorWindow window;
    return app->run(window, argc, argv);
}
