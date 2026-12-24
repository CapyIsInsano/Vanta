/* Glifo de Nerd Font de cada app: lo usan el título de la barra (dwlb) y la bandeja */
#ifndef VANTA_GLYPHS_H
#define VANTA_GLYPHS_H

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* NULL = app desconocida: cada uno pone su glifo genérico */
static inline const char *
vanta_app_glyph(const char *id, const char *icon)
{
	static const struct { const char *key, *glyph; } map[] = {
		{ "firefox", "\U000f0239" }, { "librewolf", "\U000f0239" }, { "zen", "\U000f0239" },
		{ "floorp", "\U000f0239" }, { "waterfox", "\U000f0239" }, { "chrom", "\U000f02af" },
		{ "brave", "\U000f059f" }, { "kitty", "\U000f018d" }, { "foot", "\U000f018d" },
		{ "alacritty", "\U000f018d" }, { "term", "\U000f018d" }, { "code", "\U000f0a1e" },
		{ "discord", "\U000f066f" }, { "vesktop", "\U000f066f" }, { "spotify", "\U000f04c7" },
		{ "steam", "\U000f04d3" }, { "telegram", "\uf2c6" }, { "mpv", "\U000f040a" },
		{ "vlc", "\U000f040a" }, { "thunar", "\U000f024b" }, { "pcmanfm", "\U000f024b" },
		{ "nautilus", "\U000f024b" }, { "dolphin", "\U000f024b" }, { "nemo", "\U000f024b" },
		{ "gimp", "\U000f03d8" }, { "obs", "\U000f0567" }, { "libreoffice", "\U000f0219" },
	};
	char low[300];
	snprintf(low, sizeof low, "%s %s", id, icon ? icon : "");
	for (char *p = low; *p; p++) *p = tolower((unsigned char)*p);
	for (size_t i = 0; i < sizeof map / sizeof *map; i++)
		if (strstr(low, map[i].key)) return map[i].glyph;
	return NULL;
}

#endif
