# The lower screen on a taller second display

A second display taller than 4:3 (the AYN Thor's lower panel, 1240 x 1080) shows
the lower screen in the DS's shape with black bars above and below it, or, with
Settings > Video > Second Screen Aspect Ratio set to Fullscreen (the default),
as tall as the display (`host/screens/lower_layout.c`). Nothing is stretched: a
screen the port knows is laid out again in the taller picture; one it does not
know keeps the DS's shape and its bars. A second display wider than 4:3 (the
lower screen of other dual-screen handhelds, often 3:2) shows the DS's shape at
its height with bars beside it; the screens are laid out only on a taller one.

Settings > Video > Screens is shown there too, with a value of its own
(`[video] screens_second_display`, two by default, apart from `screens` on a
single display): One shows the game as one picture on the upper display, as on
a single display, and the lower display the logo; a screen that one picture
does not make shows on the two displays as with Two.

A list's next entry, shown under its frame from extra rows, takes a touch too (a second
touch there, the entry now selected, opens it, as a second touch on a row does): it
comes past the DS's 192 rows, and the game's list picks the row under its view (the
hook on `*_MissionListTouchRow`, `runtime/input/input.c khdays_input_touch_below`). Its HD
text comes from the canvases those rows show (`ui/text.c khdays_ui_text_lower_rows`).
The column widened is one among 8 plain ones, so no long name is split; a challenge's
list, told by its marks reaching columns 208-212, widens past them on every page, so
they stay put as it scrolls, its marks' rows before them, as far right as on the DS, a
name's long enough to reach them past them; a page of ranks close after long names widens in the
last gap before them. A list of crowns or ranks widens before them on every page (the
plain columns after them are never used; a name closing up to a rank, the gap between
them, however narrow), so they stay put. The list's last page has the
thumb on the track's end: the rows the track grows by go in above it, so it still ends the
track, and its extra rows show black, no entry being under it. Extra rows one colour
under the entries are nothing the game drew (the theater's list) and show black too.

The lower picture arrives at the display's width (`host/android/bottom_screen.c`).
Its DS pixels, read at their middles, tell the screen (`lower_screens.c` and
`lower_pages.c`, each by a few pixels that hold while the game dims it too).
For the screen and what was measured on it (a divider's row, a grid's width) a
map is made once: for each display pixel, the picture's pixel it shows. Each
frame is then a copy through the map, and a touch goes back through it to the
DS pixel it shows.

Rows and columns below are the DS's; the taller picture has `extra` rows more
(31 on the Thor).

| Screen | Told by | Laid out |
|---|---|---|
| The field's INFORMATION panel (Mission Mode, the story; the pause, dimmed) | row 23 one grey across, the panel's white at (30, 100), the header's black; or, while the header slides in as a mission starts, the panel's lilac top edge across row 30 and its white | the header and objective (rows 0-27) at the top, the mission's or day's bar (148-191) at the bottom; the panel grows: the target's box and the map's box taller, their pictures in their middles, the map box's inside continued from its edge rows; the emblem pattern beside it again every 48 rows |
| The save list (Load, its guest and slot dialogs) | row 14 one blue across, row 15 black | the header (0-15) at the top, everything from the row above the full-width grey divider at the bottom, the list between enlarged 1.17x both ways about column 130.5 |
| Mission Mode's character select | row 176 white across, no tab icons, the black band under the title (row 20) | the title (0-23) at the top, the help from row 175 at the bottom, the grid and PRESS START enlarged both ways by what leaves 4 columns free beside the grid (1.2x at most: 1.2x for the first roster, about 1.03x for every character), the striped backdrop above and below |
| The camp's status panel | the red panel at (30, 96) and (60, 100), the stats' grey at (150, 100) | not enlarged (both panels span the width): each panel's entries spaced out, a plain row repeated under each divider |
| A list of missions (Mission Mode's, the story's day by day) | the frame's edge (columns 9 and 10, at row 60, 100 or 140: the pointing hand covers it beside the chosen entry) and the scroll track's rounded end at (240, 173), their greys within 4 of 108 and 149 (the Thor draws the lists' 107 and 148, the tutorials' 109 and 150), no header bar across row 14 (the tutorials share the frame) | the list grows to the bottom: the rows under its frame (176 on) composed again without the frame's layer (BG1) and the sprites (`gfx_render.h` khdays_gfx_render_set_lower_rows), so the next entry the game drew under the frame shows; the frame's sides and the track below the DS's rows from a plain row of theirs (the one most rows share: not beside the hand or the chosen entry, not through the track's thumb); the track's rounded end at its new bottom; widened edge to edge (the left margin left out, a column between the names and the crowns repeated: 178, or the nearest plain from top to bottom, so that a challenge's three marks and a long name are never stretched); the L and R icons at their own place; the down arrow in the widened list's middle |
| The tutorials' list | row 14 one red across under the header, row 15 black, the frame's stripes (row 16) and its grey top edge (row 26) alike at columns 30 and 200 | the game draws only the entries it shows, so they are spaced apart: the rows between entries (48, 64, ... 160) repeated alike; the scroll track (from column 224) longer at a plain row of its own |
| Roxas's Diary's list | the backdrop's stripes (rows 0 and 2, again at 188) and its plain green (row 12, either side of the scroll arrows) each one colour across | the same: the rows between entries (32, 48, ... 160) repeated alike, the track (from column 232) longer at a plain row |
| The Panels page | the help box's white lines (rows 161 and 190) and the dark line over it, the board's grey frame at (4, 60), (4, 100), (4, 140), the stock's blue under its list | the board (columns 0-94) at its own size, its frame grown above and below its grid (rows 22 and 152); the stock's entries apart (each one's plain first row, 24 to 136, repeated); its track (from column 232) longer at a plain row; the help box at the bottom |
| The title (Story / Mission / Theater, New Game / Continue, Solo / Multiplayer) | the copyright line's grey band (rows 180-191) at its corners and middle, the picture's white above it | the DS's screen as it is at the top, the picture's own white (row 178 at the left edge) under the band (nothing enlarged, nothing left out) |
| A day's missions (the story's) | the day's red card at row 20 (columns 20, 100, 230), the frame's top line one grey across row 40 (but where the scroll arrow bobs over it), the scroll track grey | the card at its own size; the slots spaced apart, the rows above, between and below them (48, 80, ... 176) repeated alike; the track (from column 224) longer at a plain row of its own |
| The Moogle's shop (its menu, Buy, Sell, Synthesis) | the help box's brown border one colour across rows 160 and 191, its inside darker | everything above the help box enlarged both ways by the rows the display adds (about 1.19x; only the wall's pattern beside it left out); the lists' L and R icons at their own size in the corners; the help box at its own size at the bottom |
| A mission's review (Rewards, Items Collected) | the description box's white lines (rows 161 and 190), the plain dark row above it, the lists' grey rules at rows 55 and 71 | the header, the tabs and the description box at their own size; the lists' ruled rows apart (the plain row under each rule repeated alike); the scroll track (from column 236) longer at a plain row |
| New Game (Select a difficulty, and its Yes / No) | the header's red line across row 14 over a black row, the divider over the text box (rows 136-139) each one grey across, darker downward, black under it | the header (0-15) at the top and the text box with its divider (from row 136) at the bottom at their own size; the panel between enlarged both ways about its middle, 1.2x at most (and no more than the display has rows for), the striped backdrop again in the rows left |
| A mission's review under "Close the mission review?" | the review's description box and first rule (rows 161, 190, 55), dimmed; over the lists a box whose inside is one colour across row 60, lighter than the page, hiding the next rule, its shadow (row 135) darker | the page as the review lays it out, so nothing moves as the box opens; the box (columns 16-239, rows 56-135, its corners rounded) whole at its own size, lower by half the rows added; the lists' rows the box hides on the DS, shown beside it now, drawn as the rule over the box or the plain row over that |
| Multiplayer's groups (Select a group to join, Create a Group) | the characters' white line across row 176 and dark top, without their title's black band: the striped backdrop from the first row on (a column of it alike every 4 rows, two shades) | the help and its line (from row 176) at the bottom at their own size; all above enlarged both ways about the middle by the rows the display adds (about 1.18x on the Thor, 1.2x at most) |
| A picture on a plain backdrop (the boot logos on white) | its top and bottom 8 rows one colour, not black | the DS's shape in the middle, the bars that colour |
| One colour across (the fade to white at a game over) | every DS pixel within 2 of the first, not black | all of the display that colour, no bars |
| A mission's summary (and its Embark dialog) | the card's red edges at (12, 24) and (240, 24), row 176 a line across, the page's grey or white at (100, 120), each also dimmed under the dialog (the story's summary has no L and R icons) | the card, tabs and page enlarged 256/240 so they fill the width, the page one ruled line longer (its scroll track longer above its end); the scanline band, the white line and Embark / Back at their own size at the bottom; Mission Mode's L and R icons at their own size in the corners |

Every screen is told through the game's fades too (to black as a menu closes, to white as Load
starts a game): its tests compare its colours with one another, not with set values.

Rows the layout wants apart from the DS's (a list's next entry under its frame)
are asked of the renderer for the next frames (`gfx_render.c`: the lower engine's
rows composed again from a DS row on, some layers left out, `compose.h`
`KD_LAYERS_OFF`), sent under the lower picture (`gpu_present.c`) and read from
there; they are asked for all along while Fullscreen is chosen, so a list is laid out from its first frame.

Not laid out (the DS's shape): the tutorial pages shown during a mission, whose
black page the bars continue (the pointers from its text boxes to its pictures
cross every row between them, so none can be repeated).

## The port's own picture there

With the Menu Overhaul the Load list is the port's, drawn on the upper display; the game's own list runs
under it with the chosen file always in its slot 1. The lower display then shows a picture of the port's
instead: the LOAD band, the chosen file large (its world, day, level, difficulty, munny and time; "No data."
on an empty slot), the help and the keys, fading with the page (`overhaul_camp_screen.c`
khdays_overhaul_load_lower_draw). It is drawn into a texture as wide as the lower screen's rectangle and as
tall as the display (`gpu_present.c` khdays_present_lower_page), copied to the display as the lower screen is,
past the layouts above, and takes no touch (`bottom_screen.c` khdays_bottom_present_page).
