# The firmware's include folders, for the PC tests in tools/. Source it with
# PROJ set to the firmware folder: it sets FW_INC.
FW_INC="-I$PROJ -I$PROJ/clicks -I$PROJ/app -I$PROJ/screens"
for d in "$PROJ"/lib/*/; do FW_INC="$FW_INC -I${d%/}"; done
