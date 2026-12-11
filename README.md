# Nixonator

Howto get a copy of Nixonator on your computer.

Find a suitable directory on your system to store the repository in and run 
the following commands:

nix-shell -p git              -> This will give you access to git in a temporary shell

git clone https://github.com/pinguinforce/Nixonator

exit                         -> This will exit the shell (Double check this!)


How to build it:

cd /your-directory-of-choice/Nixonator
chmod 0755 ./builder.sh
Start the builder script with ./builder.sh

Nixos will now download the proper build tools and build Nixonator.

After completion of the build the application should automaticaly start.

The end result can be found in /directory-of-your-choice/Nixonator/build/nixonator

