/* settings.c: settings.txt, beside the saves: what somebody may want to set by hand and no game has in its menus. The engine
 * writes it if it is not there, reads it as the game starts, and never changes one that is. */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "engine.h"
#include "host.h"

static const char text[] =
    "# Settings to change by hand. The game reads this file when it starts.\n"
    "#\n"
    "# beam: whether Cathode draws the picture the way a TV's beam does, which needs a display at 120 Hz or more.\n"
    "#   auto   the game checks at every start whether this computer can do it\n"
    "#   on     always, without the check\n"
    "#   off    never\n"
    "beam=auto\n";

/* the word after `name` and a `=` in this line, small letters; 0 if it is some other line. Spaces do not matter */
static int value_of(const char *line, const char *name, char *out, size_t size)
{
    size_t n = strlen(name), k = 0;
    while (isspace((unsigned char)*line))
        line++;
    while (n && tolower((unsigned char)*line) == *name)
        line++, name++, n--;
    while (isspace((unsigned char)*line))
        line++;
    if (n || *line++ != '=')
        return 0;
    while (isspace((unsigned char)*line))
        line++;
    while (*line && !isspace((unsigned char)*line) && *line != '#' && k + 1 < size)
        out[k++] = (char)tolower((unsigned char)*line++);
    out[k] = 0;
    return 1;
}

eng_beam_asked eng_settings_beam(void)
{
    eng_beam_asked asked = ENG_BEAM_AUTO;
    char path[1400], line[256], value[16];
    FILE *f;
    snprintf(path, sizeof path, "%s/settings.txt", host_save_dir());
    if (!(f = fopen(path, "r"))) {
        if ((f = fopen(path, "wx"))) {          /* never over one that is there and cannot be read */
            fputs(text, f);
            fclose(f);
        }
        return asked;
    }
    while (fgets(line, sizeof line, f))
        if (value_of(line, "beam", value, sizeof value))
            asked = !strcmp(value, "on") ? ENG_BEAM_ON : !strcmp(value, "off") ? ENG_BEAM_OFF : ENG_BEAM_AUTO;
    fclose(f);
    return asked;
}
