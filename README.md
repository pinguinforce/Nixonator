# Nixonator

Een eenvoudige C++/GTKmm 3 GUI voor NixOS.

## Functies

### Categorie: Systeem (tabbladen)
- **Generaties**
  - Toont de huidige NixOS-versie (`nixos-version`)
  - Leest systeemgeneraties via `nix-env --list-generations --profile /nix/var/nix/profiles/system`
  - Fallback: `nixos-rebuild list-generations`
  - Toont nummer, datum, tijd en markeert de huidige generatie
  - Selecteer een generatie en activeer die via `switch` of `boot` (via `nix-env --switch-generation ...` + `switch-to-configuration`)
- **Rebuild**
  - Acties: `switch` (nu activeren) of `boot` (activeren bij herstart)
  - Opties: `--upgrade`, `--show-trace`, optioneel `--flake <pad>`
  - Voert `nixos-rebuild` uit via `sudo` (wachtwoordprompt in GUI indien nodig)
  - Live uitvoer in de GUI + status/confirmatie/stopknop
- **Configuratie**
  - Pad naar NixOS-configuratie kiezen (standaard `/etc/nixos/configuration.nix`)
  - Configuratie bekijken of bewerken in een apart venster
  - Bewerken met nvim-achtige kleuren (syntax highlighting)
  - Opslaan vanuit het bewerkvenster (via `sudo`, wachtwoordprompt in GUI indien nodig)
- **Kanalen**
  - Huidige `nix-channel` kanalen bekijken
  - Geselecteerd kanaal updaten (`nix-channel --update <naam>`)
  - Kanaal-URL toevoegen/wijzigen en daarna updaten (handig voor upgrades)
  - Optioneel via `sudo` (voor systeemkanalen), met GUI-wachtwoordprompt indien nodig

### Categorie: Opschonen
- Garbage collection (`nix-collect-garbage`)
- Garbage collection + oude generaties verwijderen (`nix-collect-garbage -d`)
- Store optimaliseren (`nix-store --optimise`)
- Optioneel `--delete-older-than <periode>` (bijv. `7d`)
- Optioneel uitvoeren via `sudo` (standaard aan)

### Categorie: Info
- Applicatie-informatie
- Licentieknop (opent GNU GPL v3 in apart venster)

## Projectstructuur (modules)

- `src/main.cpp` - startpunt (`main`)
- `src/nixonator_window.hpp` - hoofdvenster/UI-logica (generaties, rebuild, kanalen, opschonen, info)
- `src/config_editor_window.hpp` - apart configuratie-bekijk/bewerkvenster (nvim-stijl highlighting)
- `src/nixos.hpp/.cpp` - NixOS-specifieke logica (generaties ophalen, versie)
- `src/utils.hpp/.cpp` - hulpfuncties (command execution, sudo helpers, string/file helpers)
- `src/gpl3.h` - ingebedde GPL v3-licentietekst

## Bouwen (aanbevolen op NixOS)

```bash
nix-shell -p gnumake gcc pkg-config gtkmm3 --run "make clean && make"
./nixonator
```

Of met CMake:

```bash
nix-shell -p cmake gnumake gcc pkg-config gtkmm3 --run "rm -rf build && cmake -S . -B build && cmake --build build"
./build/nixonator
```

## Opmerkingen

- `nixos-rebuild` en sommige systeem/cleanup-acties vereisen beheerdersrechten; Nixonator gebruikt hiervoor `sudo`.
- Sudo-wachtwoorden worden (indien nodig) via een GUI-venster gevraagd en via stdin aan `sudo` doorgegeven.
- Dit project is bedoeld voor NixOS.
