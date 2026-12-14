#!/bin/sh
mkdir -p "$HOME/Downloads"
cd "$HOME/Downloads" || exit 1
/home/eMD0gG/osLabs/client "$1"
echo "Press enter to close the window"
read x