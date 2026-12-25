# Nixonator builders instructions.

IMPORTANT NOTICE!

THIS PROGRAM IS MENT TO RUN AS NORMAL USER ONLY, MAKE SURE THAT THIS USER IS A MEMBER
OF THE WHEEL GROUP! DO NOT RUN THIS APPLICATION AS ADMINISTRATOR (ROOT) AS IT WILL MOST 
LIKELY DESTROY YOUR ENTIRE FILESYSTEM!!!!


Howto get a copy of Nixonator on your computer:


nix-shell -p git 

git clone https://github.com/pinguinforce/nixonator

exit


How to build it:

cd ./nixonator

chmod 0755 ./builder.sh

./builder.sh


This should make NixOS download the build environment and build the Nixonater executable.

Nixonator will automaticaly start after the build has completed.

This will also create a ~/.nix-defexpr directory in your home director you can close
it up with chmod 0700 if you like but it is a NixOS thing that needs to be there.

Copy the executable ./nixonator/build/nixonator to a directory on your system for
example ~/.local/bin/ run it from there or add it to your start menu.

KNOWN ISSUE:

In Some cases the executable loses it's links to requiered libraries, if this happens compile
the binary again with the ./nixonator/builder.sh command. Keeping the source code around for
this reason might be a good idea. :-)
