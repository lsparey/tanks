# Run when the game is packaged: cmake -DGAME=<its folder> -DSOURCE=<this repository> -P ...
#   LICENCES.txt             every licence in the game in one file, opened by its credits page
#   licenses/agreement.txt   what the installer shows before it installs
set(LINE "\n\n================================================================================\n")
file(READ "${GAME}/LICENSE.md" OWN)
file(GLOB PARTS "${GAME}/licenses/*.txt")
list(FILTER PARTS EXCLUDE REGEX "/agreement\\.txt$")
list(SORT PARTS)

set(ALL "TANKS\n\n${OWN}")
foreach(PART ${PARTS})
    get_filename_component(NAME "${PART}" NAME_WE)
    string(TOUPPER "${NAME}" NAME)
    file(READ "${PART}" TEXT)
    string(APPEND ALL "${LINE}${NAME}\n\n${TEXT}")
endforeach()
file(WRITE "${GAME}/LICENCES.txt" "${ALL}")

file(WRITE "${GAME}/licenses/agreement.txt" "Tanks is free and its source is open. This is its licence.\n\nThe licences of everything else in the game are in LICENCES.txt, beside it.${LINE}\n${OWN}")
