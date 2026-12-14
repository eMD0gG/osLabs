#!/bin/sh
mkdir -p "$HOME/Downloads"
cd "$HOME/Downloads" || exit 1
/home/emd0gg/projects/osLabs/build/client "$1"
echo "Press enter to close the window"
read x