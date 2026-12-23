#define HEX_COLOR(hex)				\
	{ .red   = ((hex >> 24) & 0xff) * 257,	\
	  .green = ((hex >> 16) & 0xff) * 257,	\
	  .blue  = ((hex >> 8) & 0xff) * 257,	\
	  .alpha = (hex & 0xff) * 257 }

/* ---- Vanta defaults ----------------------------------------------- */

// use ipc functionality
static bool ipc = false;
// initially hide all bars
static bool hidden = false;
// side of the screen where the bars start
static enum position position = PosTop;
// hide vacant tags
static bool hide_vacant = false;
// vertical pixel padding above and below text
static uint32_t vertical_padding = 7;
// allow in-line color commands in status text
static bool status_commands = true;
// center title text (unused by the Vanta layout, kept for compatibility)
static bool center_title = false;
// use title space as status text element
static bool custom_title = false;
// title color use active colors
static bool active_color_title = false;
// integer buffer scale; 0 = follow the outputs (the biggest one)
static uint32_t buffer_scale = 0;
// font (second entry is the icon fallback)
static char *fontstr = "sans:size=11,Symbols Nerd Font:size=11";
// big centered text font ("" disables the center element)
static char *center_fontstr = "sans:size=14:weight=bold,Symbols Nerd Font:size=14";
// tag names
static char *tags_names[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9" };

// floating bar geometry (logical pixels)
static int32_t margin_top = 8;        // gap above the bar
static int32_t margin_side = 10;      // gap left/right of the bar
static uint32_t corner_radius = 12;   // bar corners
static uint32_t pill_radius = 7;      // active tag pill
static uint32_t side_padding = 6;     // inner padding at both ends
static uint32_t center_lines = 140;   // decorative lines around center text, 0 = off
static bool show_layout = false;      // layout symbol ([]=, ><> ...)
static bool draw_separator = true;    // thin line between tags and title
// without ipc: run "tag_cmd N" when tag N is clicked (NULL = nothing)
static char *tag_cmd = NULL;

// colors: 0xRRGGBBAA
static pixman_color_t bar_bg_color       = HEX_COLOR(0x13111ce6);
static pixman_color_t active_fg_color    = HEX_COLOR(0x17131fff);
static pixman_color_t active_bg_color    = HEX_COLOR(0xb4a2f0ff);
static pixman_color_t occupied_fg_color  = HEX_COLOR(0xe6e1f5ff);
static pixman_color_t occupied_bg_color  = HEX_COLOR(0x00000000);
static pixman_color_t inactive_fg_color  = HEX_COLOR(0x8f89a8ff);
static pixman_color_t inactive_bg_color  = HEX_COLOR(0x00000000);
static pixman_color_t urgent_fg_color    = HEX_COLOR(0x17131fff);
static pixman_color_t urgent_bg_color    = HEX_COLOR(0xf0a2b4ff);
static pixman_color_t middle_bg_color    = HEX_COLOR(0x00000000);
static pixman_color_t middle_bg_color_selected = HEX_COLOR(0x00000000);
static pixman_color_t title_fg_color     = HEX_COLOR(0xe6e1f5ff);
static pixman_color_t status_fg_color    = HEX_COLOR(0xe6e1f5ff);
static pixman_color_t center_fg_color    = HEX_COLOR(0xf2eefcff);
static pixman_color_t line_color         = HEX_COLOR(0x8f89a866);
