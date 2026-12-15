#include "nixonator_window.hpp"

#include <gtkmm.h>

#include <unistd.h>

#include <iostream>

int main(int argc, char* argv[]) {
    // Speciaal voor eigenwijze idioten die het bovenste deel van de readme niet willen lezen
    // of gewoon blind willen negeren, deze app echt niet als root starten. Serieus niet pannekoek!
    if (geteuid() == 0 || getuid() == 0) {
        std::cerr << "Nixonator mag niet als root worden gestart. Start de applicatie als normale gebruiker; "
                     "gebruik sudo alleen via de GUI voor beheeracties.\n"
                  << "Nixonator must not be started as root. Start the application as a normal user; "
                     "use sudo only via the GUI for administrative actions.\n";
        return 1;
    }

    auto app = Gtk::Application::create("nl.nixonator.app");
    NixonatorWindow window;
    return app->run(window, argc, argv);
}
