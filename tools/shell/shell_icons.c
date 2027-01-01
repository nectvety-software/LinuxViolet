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
    { "notifications", 0xE7F4 }, /* notifications */
    { "alarm",     0xE855 },   /* alarm */
    { "call",      0xE61D },   /* phone_in_talk */
    { "terminal",  0xEB8E },   /* terminal */
    { "settings",  0xE8B8 },   /* settings */
    { "clock",     0xE8B5 },   /* schedule */
    { "notes",     0xE06F },   /* note */
    { "maps",      0xE55B },   /* map */
    { "mail",      0xE158 },   /* mail */
    { "calc",      0xEA5F },   /* calculate */
    { "weather",   0xE430 },   /* wb_sunny */
    { "sun",       0xE430 },   /* wb_sunny */
    { "cloudy",    0xE42D },   /* wb_cloudy */
    { "cloud",     0xE2BD },   /* cloud */
    { "volume",    0xE050 },   /* volume_up */
    { "cast",      0xE307 },   /* cast */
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
    { "usb",       0xE1E0 },   /* usb */
    { "sensors",   0xE51E },   /* sensors */
    { "flashlight",0xF00B },   /* flashlight_on */
    { "rotate",    0xE1C1 },   /* screen_rotation */
    { "theme",     0xE40A },   /* palette */
    { "assistant", 0xF06C },   /* smart_toy */
    { "image",     0xE3F4 },   /* image */
    { "code",      0xE86F },   /* code */
    { "calendar",  0xE935 },   /* calendar_today */
    { "contacts",  0xE0BA },   /* contacts */
    { "video",     0xE02C },   /* movie */
    { "game",      0xEA28 },   /* sports_esports */
    { "book",      0xEA19 },   /* menu_book */
    { "download",  0xF090 },   /* download */
    { "security",  0xE32A },   /* security */
    { "face",      0xE87C },   /* face */
    { "fingerprint", 0xE90D }, /* fingerprint */
    { "wallpaper", 0xE1BC },   /* wallpaper */
    { "delete",    0xE872 },   /* delete */
    { "keyboard",  0xE312 },   /* keyboard */
    { "home",      0xE88A },   /* home */
    { "chat",      0xE0B7 },   /* chat */
    { "search",    0xE8B6 },   /* search */
    { "chevron_right", 0xE5CC },
    { "refresh",   0xE5D5 },
    { "backspace", 0xE14A },
    { "shift",     0xE5D8 },   /* arrow_upward */
    { "eye",       0xE8F4 },   /* visibility */
    { "check",     0xE5CA },
    { "back",      0xE5C4 },   /* arrow_back */
    { "vibration", 0xE62D },   /* vibration */
    { "info",      0xE88E },   /* info */
    { "clipboard", 0xE14F },   /* content_paste */
    { "mic",       0xE029 },   /* microphone (keyboard voice input) */
    { "stop",      0xE047 },   /* stop (recording) */
    { "play",      0xE037 },   /* play_arrow */
    { "pause",     0xE034 },   /* pause */
    { "prev",      0xE045 },   /* skip_previous */
    { "next",      0xE044 },   /* skip_next */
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

    /* First match wins, so specific keys come before generic ones.
     * Names follow Material Icons v4 (fonts.google.com/icons). */
    static const struct { const char *key, *icon; } map[] = {
        { "keyboard", "keyboard" }, { "board", "keyboard" },
        { "launcher", "home" }, { "homescreen", "home" }, { "home", "home" },
        { "file", "files" }, { "folder", "files" }, { "manager", "files" },
        { "camera", "camera" },
        { "gallery", "gallery" }, { "photo", "gallery" },
        { "image", "image" }, { "picture", "image" },
        { "video", "video" }, { "movie", "video" }, { "film", "video" },
        { "player", "music" }, { "music", "music" }, { "audio", "music" },
        { "sound", "music" }, { "headphone", "music" }, { "podcast", "music" },
        { "terminal", "terminal" }, { "console", "terminal" },
        { "shell", "terminal" }, { "term", "terminal" },
        { "develop", "code" }, { "editor", "code" }, { "code", "code" },
        { "settings", "settings" }, { "setting", "settings" },
        { "gear", "settings" }, { "preference", "settings" }, { "config", "settings" },
        { "clock", "clock" }, { "alarm", "clock" }, { "time", "clock" }, { "watch", "clock" },
        { "note", "notes" },
        { "map", "maps" }, { "location", "maps" },
        { "mail", "mail" }, { "email", "mail" }, { "gmail", "mail" },
        { "calc", "calc" },
        { "calendar", "calendar" }, { "event", "calendar" }, { "agenda", "calendar" },
        { "weather", "weather" }, { "forecast", "weather" },
        { "store", "store" }, { "shop", "store" },
        { "browser", "browser" }, { "web", "browser" }, { "internet", "browser" },
        { "phone", "phone" }, { "call", "phone" }, { "dialer", "phone" },
        { "message", "messages" }, { "messenger", "messages" },
        { "sms", "messages" }, { "chat", "chat" },
        { "contact", "contacts" }, { "people", "contacts" },
        { "game", "game" }, { "arcade", "game" }, { "emulator", "game" },
        { "retro", "game" },
        { "book", "book" }, { "reader", "book" }, { "library", "book" },
        { "download", "download" }, { "update", "download" },
        { "security", "security" }, { "shield", "security" }, { "vpn", "security" },
        { "wallpaper", "wallpaper" }, { "background", "wallpaper" },
        { "theme", "theme" }, { "night", "theme" }, { "light", "theme" },
        { "assistant", "assistant" }, { "smart", "assistant" }, { "bot", "assistant" },
        { "ai", "assistant" },
        { "chip", "chip" }, { "cpu", "chip" }, { "performance", "chip" },
        { "iot", "sensors" }, { "esp", "chip" }, { "usb", "usb" },
        { "bluetooth", "bluetooth" }, { "bt", "bluetooth" },
        { "battery", "bolt" }, { "charge", "bolt" },
        { "torch", "flashlight" }, { "flashlight", "flashlight" },
        { "rotate", "rotate" }, { "rotation", "rotate" },
        { "cast", "cast" }, { "mirror", "cast" },
        { "lock", "lock" }, { "power", "power" }, { "shutdown", "power" },
        { "reboot", "power" },
        { "wi", "wifi" }, { "network", "wifi" },
        { "recent", "recents" }, { "history", "recents" },
    };
    for(unsigned k = 0; k < sizeof(map) / sizeof(map[0]); k++)
        if(strstr(low, map[k].key)) return shell_icon_cp(map[k].icon);
    return 0xE5C3;   /* apps */
}
