#include "shell_internal.h"
#include <string.h>
#include <ctype.h>

/* Material Icons codepoints: https://fonts.google.com/icons
 * The glyphs come from MaterialIcons-Regular.ttf (PUA codepoints). */
static const struct {
    const char *name;
    uint32_t cp;
} ICONS[] = {
    { "files",     0xE2C7 },   /* folder */
    { "camera",    0xE412 },   /* photo_camera */
    { "gallery",   0xE413 },   /* photo_library */
    { "music",     0xE405 },   /* music_note */
    { "terminal",  0xEB8E },   /* terminal */
    { "settings",  0xE8B8 },   /* settings */
    { "clock",     0xE8B5 },   /* schedule */
    { "notes",     0xE06F },   /* note */
    { "maps",      0xE55B },   /* map */
    { "mail",      0xE158 },   /* mail */
    { "calc",      0xEA5F },   /* calculate */
    { "weather",   0xE430 },   /* wb_sunny */
    { "apps",      0xE5C3 },   /* apps */
    { "phone",     0xE0CD },   /* phone */
    { "messages",  0xE0C9 },   /* message */
    { "browser",   0xE80B },   /* public */
    { "store",     0xEA12 },   /* storefront */
    { "lock",      0xE897 },   /* lock */
    { "power",     0xE8AC },   /* power_settings_new */
    { "recents",   0xE889 },   /* history */
    { "chip",      0xE322 },   /* memory */
    { "wifi",      0xE63E },   /* wifi */
    { "bolt",      0xEA0B },   /* bolt */
    { "bluetooth", 0xE1A7 },   /* bluetooth */
    { "flashlight",0xF00B },   /* flashlight_on */
    { "rotate",    0xE1C1 },   /* screen_rotation */
    { "theme",     0xE40A },   /* palette */
    { "assistant", 0xF06C },   /* smart_toy */
    { "image",     0xE3F4 },   /* image */
    { "code",      0xE86F },   /* code */
    { "calendar",  0xE935 },   /* calendar_today */
    { "contacts",  0xE0BA },   /* contacts */
    { "video",     0xE02C },   /* movie */
    { "game",      0xE021 },   /* games */
    { "book",      0xEA19 },   /* menu_book */
    { "download",  0xF090 },   /* download */
    { "security",  0xE32A },   /* security */
    { "wallpaper", 0xE1BC },   /* wallpaper */
};

uint32_t shell_icon_cp(const char *name)
{
    if(name)
        for(unsigned k = 0; k < sizeof(ICONS) / sizeof(ICONS[0]); k++)
            if(!strcmp(ICONS[k].name, name)) return ICONS[k].cp;
    return 0xE5C3;   /* apps */
}

uint32_t shell_icon_cp_for_app(const char *name)
{
    char low[64];
    int i = 0;
    if(!name) return 0xE5C3;
    for(; name[i] && i < 63; i++) low[i] = (char)tolower((unsigned char)name[i]);
    low[i] = 0;

    /* First match wins, so specific keys come before generic ones. */
    static const struct { const char *key, *icon; } map[] = {
        { "file", "files" }, { "camera", "camera" }, { "gallery", "gallery" },
        { "photo", "gallery" }, { "image", "image" }, { "music", "music" },
        { "player", "music" }, { "headphone", "music" },
        { "terminal", "terminal" }, { "shell", "terminal" },
        { "code", "code" }, { "editor", "code" },
        { "setting", "settings" }, { "clock", "clock" }, { "note", "notes" },
        { "map", "maps" }, { "mail", "mail" }, { "email", "mail" },
        { "calc", "calc" }, { "calendar", "calendar" }, { "event", "calendar" },
        { "weather", "weather" }, { "store", "store" }, { "browser", "browser" },
        { "web", "browser" }, { "phone", "phone" }, { "call", "phone" },
        { "message", "messages" }, { "chat", "messages" }, { "sms", "messages" },
        { "contact", "contacts" }, { "video", "video" }, { "movie", "video" },
        { "game", "game" }, { "book", "book" }, { "download", "download" },
        { "security", "security" }, { "wallpaper", "wallpaper" },
        { "assistant", "assistant" }, { "chip", "chip" }, { "wi", "wifi" },
        { "recent", "recents" },
    };
    for(unsigned k = 0; k < sizeof(map) / sizeof(map[0]); k++)
        if(strstr(low, map[k].key)) return shell_icon_cp(map[k].icon);
    return 0xE5C3;   /* apps */
}
