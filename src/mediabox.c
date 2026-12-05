/*
 * mediabox - goodluckOS (R36S clone, GA36-MB): MP3 player + PDF reader + MP4/MKV/AVI video player.
 * Arayuz dili: Ingilizce (varsayilan) / Rusca, ana menude Y ile degisir.
 * SDL2 + SDL2_ttf (cihazda var), dr_mp3 (MP3 cozucu), MuPDF (PDF cizici, statik).
 * Dosyalar tek tek listelenmez: Muzik / Kitaplar -> klasor klasor gezilir.
 */
#define _GNU_SOURCE
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <mupdf/fitz.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include <pthread.h>
#include <stdatomic.h>
#include <dlfcn.h>
#include <strings.h>

#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define W 640
#define H 480
#define MAXP 1024

/* Ayni dosya goodluckOS'un puppy uygulamasinda kullaniliyor. */
static const char *FONT_MAIN = "/usr/share/fonts/Inter_24pt-Medium.ttf";
static const char *FONT_ALT  = "/home/player/ports/kennel/assets/fonts/Inter-Regular.ttf";
static const char *PROG_DIR  = "/home/player/.config/mediabox";
static const char *PROG_FILE = "/home/player/.config/mediabox/progress.tsv";
static const char *SET_FILE  = "/home/player/.config/mediabox/settings.cfg";

/* /etc/profile.d/sdl_controller.sh icindeki eslemenin aynisi (ortamdan gelmezse diye). */
static const char *PAD_MAP =
    "1900c621474133362d4d422047616d00,GA36-MB Gamepad,dpleft:b15,rightx:a2,dpright:b16,"
    "rightshoulder:b5,dpdown:b14,righty:a3,leftshoulder:b4,y:b3,x:b2,b:b0,a:b1,dpup:b13,"
    "back:b8,leftstick:b11,start:b9,lefty:a1,guide:b8,lefttrigger:b6,righttrigger:b7,"
    "rightstick:b12,leftx:a0,platform:Linux";

/* ---------------------------------------------------------------- tipler */
typedef enum { T_DIR, T_MP3, T_PDF, T_VID, T_CAT_MUSIC, T_CAT_BOOKS, T_CAT_VIDEO, T_CAT_LANG, T_CAT_HELP } EType;
typedef struct { char name[256]; char path[MAXP]; EType type; } Entry;
typedef enum { S_HOME, S_BROWSE, S_PLAYER, S_READER, S_VIDEO, S_HELP } Screen;
typedef enum { K_UP, K_DOWN, K_LEFT, K_RIGHT, K_A, K_B, K_X, K_Y, K_L, K_R, K_L2, K_R2,
               K_START, K_SELECT } Key;

/* ---------------------------------------------------------------- global durum */
static SDL_Window *win;
static SDL_Renderer *R;
static TTF_Font *f_big, *f_mid, *f_small, *f_tiny;
static SDL_GameController *pad;
static int running = 1;
static int dirty = 1;
static Screen scr = S_HOME;

/* iPod (klasik) temasi: beyaz zemin, gumus baslik, mavi secim cubugu */
static const SDL_Color C_BG   = {255, 255, 255, 255};
static const SDL_Color C_TEXT = {0, 0, 0, 255};
static const SDL_Color C_DIM  = {125, 128, 135, 255};
static const SDL_Color C_ACC  = {38, 110, 220, 255};
static const SDL_Color C_RED  = {200, 40, 40, 255};
static const SDL_Color C_AMB  = {130, 136, 148, 255};
static const SDL_Color C_ONSEL  = {255, 255, 255, 255};     /* secili satir / koyu ustu yazi */
static const SDL_Color C_SELDIM = {214, 230, 250, 255};     /* secili satirda soluk yazi */
static const SDL_Color C_SEL_T  = {94, 165, 242, 255};      /* secim gradyani ust */
static const SDL_Color C_SEL_B  = {22, 98, 208, 255};       /* secim gradyani alt */
static const SDL_Color C_HDR_T  = {248, 249, 251, 255};     /* baslik gradyani ust */
static const SDL_Color C_HDR_B  = {192, 198, 208, 255};     /* baslik gradyani alt */
static const SDL_Color C_HDR_LN = {140, 146, 158, 255};     /* baslik alt cizgisi */
static const SDL_Color C_VPILL  = {84, 86, 92, 255};        /* video ustu pill */
static const SDL_Color C_VDIM   = {196, 198, 204, 255};     /* video ustu soluk yazi */

/* gezgin */
static Entry *ents; static int nent, ncap;
static int sel, topi;
static char cwd[MAXP];
static int cat;                 /* 0 muzik, 1 kitaplar, 2 videolar */
static char roots[2][MAXP]; static int nroots;
static char msg[160];

/* ---------------------------------------------------------------- dil (EN / RU) */
typedef enum { L_EN, L_RU } Lang;
static Lang lang = L_EN;            /* varsayilan Ingilizce; secim settings.cfg'de saklanir */
static int home_sel;

enum {
    X_MUSIC, X_BOOKS, X_VIDEOS, X_LANGUAGE, X_HELP,
    X_SUB_MUSIC, X_SUB_BOOKS, X_SUB_VIDEOS, X_SUB_HELP,
    X_INTERNAL, X_EXTERNAL, X_NO_FILES, X_NO_FOLDER, X_ERR_DIR, X_ITEMS,
    X_NOW_PLAYING, X_NOTHING, X_REPEAT, X_SHUFFLE, X_OFF, X_ON, X_LIST, X_ONE,
    X_ERR_MP3, X_ERR_AUDIO, X_LOADING, X_OPENING, X_ERR_PAGE, X_ERR_MUPDF, X_ERR_LOCKED, X_ERR_PDF,
    X_ZOOM_PAGE, X_ZOOM_WIDTH,
    X_ERR_VOPEN, X_ERR_VINFO, X_ERR_NOVID, X_ERR_VCODEC, X_ERR_VSIZE, X_ERR_VTEX, X_ERR_THREAD,
    X_BUFFERING, X_VOL, X_DROPPED, X_FIT, X_FILL, X_RESUMED,
    X_H_OPEN, X_H_BACK, X_H_EXIT, X_H_PAGE, X_H_NOWPLAYING, X_H_SEEK, X_H_TRACK, X_H_PAUSE, X_H_STOP, X_H_LANG,
    X_HELP_MUSIC_T, X_HELP_MUSIC_1, X_HELP_MUSIC_2,
    X_HELP_VIDEO_T, X_HELP_VIDEO_1, X_HELP_VIDEO_2,
    X_HELP_BOOK_T, X_HELP_BOOK_1, X_HELP_BOOK_2,
    X_HELP_DIR_T, X_HELP_DIR_1, X_HELP_DIR_2,
    X_HELP_LANG,
    X_N_OF,
    X_N
};

static const char *const STR[X_N][2] = {
    [X_MUSIC]       = {"Music", "Музыка"},
    [X_BOOKS]       = {"Books (PDF)", "Книги (PDF)"},
    [X_VIDEOS]      = {"Videos", "Видео"},
    [X_LANGUAGE]    = {"Language", "Язык"},
    [X_HELP]        = {"Help", "Справка"},
    [X_SUB_MUSIC]   = {"MP3 player", "MP3-плеер"},
    [X_SUB_BOOKS]   = {"PDF reader", "Чтение PDF"},
    [X_SUB_VIDEOS]  = {"MP4 / MKV / AVI player", "Плеер MP4 / MKV / AVI"},
    [X_SUB_HELP]    = {"Controls and folders", "Управление и папки"},
    [X_INTERNAL]    = {"Internal card", "Встроенная карта"},
    [X_EXTERNAL]    = {"External card", "Внешняя карта"},
    [X_NO_FILES]    = {"No files in this folder", "В этой папке нет файлов"},
    [X_NO_FOLDER]   = {"Folder not found: %s", "Папка не найдена: %s"},
    [X_ERR_DIR]     = {"Could not open folder", "Не удалось открыть папку"},
    [X_ITEMS]       = {"%d items", "Элементов: %d"},
    [X_NOW_PLAYING] = {"Now playing", "Сейчас играет"},
    [X_NOTHING]     = {"Nothing is playing", "Ничего не играет"},
    [X_REPEAT]      = {"Repeat", "Повтор"},
    [X_SHUFFLE]     = {"Shuffle", "Случайно"},
    [X_OFF]         = {"Off", "Выкл"},
    [X_ON]          = {"On", "Вкл"},
    [X_LIST]        = {"List", "Список"},
    [X_ONE]         = {"One", "Один"},
    [X_ERR_MP3]     = {"Could not open MP3", "Не удалось открыть MP3"},
    [X_ERR_AUDIO]   = {"Could not open audio device", "Не удалось открыть аудиоустройство"},
    [X_LOADING]     = {"Loading...", "Загрузка..."},
    [X_OPENING]     = {"Opening...", "Открытие..."},
    [X_ERR_PAGE]    = {"Could not render page", "Не удалось отобразить страницу"},
    [X_ERR_MUPDF]   = {"Could not start MuPDF", "Не удалось запустить MuPDF"},
    [X_ERR_LOCKED]  = {"Password-protected PDFs are not supported", "PDF с паролем не поддерживаются"},
    [X_ERR_PDF]     = {"Could not open PDF", "Не удалось открыть PDF"},
    [X_ZOOM_PAGE]   = {"Fit page", "По странице"},
    [X_ZOOM_WIDTH]  = {"Fit width", "По ширине"},
    [X_ERR_VOPEN]   = {"Could not open video", "Не удалось открыть видео"},
    [X_ERR_VINFO]   = {"Could not read video info", "Не удалось прочитать сведения о видео"},
    [X_ERR_NOVID]   = {"No video stream found", "Видеопоток не найден"},
    [X_ERR_VCODEC]  = {"Unsupported video format (H.264 / MPEG-4 needed)", "Не поддерживается: нужен H.264 / MPEG-4"},
    [X_ERR_VSIZE]   = {"Invalid video size", "Неверный размер видео"},
    [X_ERR_VTEX]    = {"Could not create video texture", "Не удалось создать текстуру видео"},
    [X_ERR_THREAD]  = {"Could not start decoder thread", "Не удалось запустить поток декодера"},
    [X_BUFFERING]   = {"Buffering...", "Буферизация..."},
    [X_VOL]         = {"Vol", "Громк."},
    [X_DROPPED]     = {"Dropped", "Пропущено"},
    [X_FIT]         = {"Fit", "Вписать"},
    [X_FILL]        = {"Fill", "Заполнить"},
    [X_RESUMED]     = {"Continuing from %s   (Y: start over)", "Продолжение с %s   (Y: сначала)"},
    [X_H_OPEN]      = {"Open", "Открыть"},
    [X_H_BACK]      = {"Back", "Назад"},
    [X_H_EXIT]      = {"Exit", "Выход"},
    [X_H_PAGE]      = {"Page", "Стр."},
    [X_H_NOWPLAYING]= {"Now playing", "Плеер"},
    [X_H_SEEK]      = {"Seek", "Перемотка"},
    [X_H_TRACK]     = {"Track", "Трек"},
    [X_H_PAUSE]     = {"Pause", "Пауза"},
    [X_H_STOP]      = {"Stop", "Стоп"},
    [X_H_LANG]      = {"Language", "Язык"},
    [X_HELP_MUSIC_T] = {"Music (MP3)", "Музыка (MP3)"},
    [X_HELP_MUSIC_1] = {"A pause    < > seek 10 s    L/R previous / next",
                        "A пауза    < > перемотка 10 с    L/R пред. / след."},
    [X_HELP_MUSIC_2] = {"X shuffle    Y repeat    Select stop    B back (music keeps playing)",
                        "X случайно    Y повтор    Select стоп    B назад (музыка продолжает играть)"},
    [X_HELP_VIDEO_T] = {"Videos (MP4, MKV, AVI)", "Видео (MP4, MKV, AVI)"},
    [X_HELP_VIDEO_1] = {"A pause    < > seek (hold to speed up)    L/R 1 min steps",
                        "A пауза    < > перемотка (удерживать: быстрее)    L/R шаг 1 мин"},
    [X_HELP_VIDEO_2] = {"^ v volume    X fit / fill    Y start over    B quit (position is saved)",
                        "^ v громкость    X вписать / заполнить    Y сначала    B выход (с сохранением)"},
    [X_HELP_BOOK_T]  = {"Books (PDF)", "Книги (PDF)"},
    [X_HELP_BOOK_1]  = {"L/R page    L2/R2 10 pages    A zoom    X fit page",
                        "L/R страница    L2/R2 10 страниц    A масштаб    X по странице"},
    [X_HELP_BOOK_2]  = {"D-pad scrolls a zoomed page    B back (your page is saved)",
                        "Крестовина двигает увеличенную страницу    B назад (страница сохранится)"},
    [X_HELP_DIR_T]   = {"Folders", "Папки"},
    [X_HELP_DIR_1]   = {"/home/player/music    /home/player/books    /home/player/videos",
                        "/home/player/music    /home/player/books    /home/player/videos"},
    [X_HELP_DIR_2]   = {"Same folder names on the external card: /media/external/...",
                        "Те же папки на внешней карте: /media/external/..."},
    [X_HELP_LANG]    = {"Y on the main menu switches between English and Russian",
                        "Y в главном меню переключает English и Русский"},
    [X_N_OF]         = {"%d of %d", "%d из %d"},
};
#define TX(id) (STR[id][lang])

static char mixer_name[64];          /* settings.cfg: mixer=NAME (bos: otomatik sec) */

static void settings_load(void) {
    FILE *f = fopen(SET_FILE, "r");
    if (!f) return;
    char l[64];
    while (fgets(l, sizeof l, f)) {
        if (strncmp(l, "lang=ru", 7) == 0) lang = L_RU;
        else if (strncmp(l, "lang=en", 7) == 0) lang = L_EN;
        else if (strncmp(l, "mixer=", 6) == 0) {
            snprintf(mixer_name, sizeof mixer_name, "%s", l + 6);
            mixer_name[strcspn(mixer_name, "\r\n")] = 0;
        }
    }
    fclose(f);
}

static void settings_save(void) {
    mkdir(PROG_DIR, 0755);
    FILE *f = fopen(SET_FILE, "w");
    if (!f) return;
    fprintf(f, "lang=%s\n", lang == L_RU ? "ru" : "en");
    if (mixer_name[0]) fprintf(f, "mixer=%s\n", mixer_name);
    fclose(f);
}

static void lang_toggle(void) {
    lang = lang == L_EN ? L_RU : L_EN;
    settings_save();
    dirty = 1;
}

/* ---------------------------------------------------------------- yardimcilar */
static void fill(int x, int y, int w, int h, SDL_Color c, int a) {
    if (w <= 0 || h <= 0) return;
    SDL_SetRenderDrawBlendMode(R, a < 255 ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(R, c.r, c.g, c.b, (Uint8)a);
    SDL_Rect r = {x, y, w, h};
    SDL_RenderFillRect(R, &r);
}

static size_t put_utf8(char *o, size_t cap, size_t pos, unsigned cp) {
    char t[4];
    size_t k;
    if (cp < 0x80) { t[0] = (char)cp; k = 1; }
    else if (cp < 0x800) { t[0] = (char)(0xC0 | (cp >> 6)); t[1] = (char)(0x80 | (cp & 0x3F)); k = 2; }
    else if (cp < 0x10000) {
        t[0] = (char)(0xE0 | (cp >> 12)); t[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); t[2] = (char)(0x80 | (cp & 0x3F)); k = 3;
    } else {
        t[0] = (char)(0xF0 | (cp >> 18)); t[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        t[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); t[3] = (char)(0x80 | (cp & 0x3F)); k = 4;
    }
    if (pos + k + 1 > cap) return pos;
    memcpy(o + pos, t, k);
    return pos + k;
}

/* UTF-8 gecerli mi? */
static int utf8_valid(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p < 0x80) { p++; continue; }
        int n;
        unsigned cp;
        if (*p >= 0xC2 && *p <= 0xDF) { n = 1; cp = *p & 0x1F; }
        else if (*p >= 0xE0 && *p <= 0xEF) { n = 2; cp = *p & 0x0F; }
        else if (*p >= 0xF0 && *p <= 0xF4) { n = 3; cp = *p & 0x07; }
        else return 0;
        for (int i = 1; i <= n; i++) {
            if ((p[i] & 0xC0) != 0x80) return 0;
            cp = (cp << 6) | (p[i] & 0x3F);
        }
        if ((n == 2 && (cp < 0x800 || (cp >= 0xD800 && cp < 0xE000))) || (n == 3 && (cp < 0x10000 || cp > 0x10FFFF))) return 0;
        p += n + 1;
    }
    return 1;
}

/* UTF-8 olmayan (eski) dosya adlarini cevir: cp1251 veya cp866 Kiril; once hangisi oldugu tahmin edilir */
static void legacy_to_utf8(const char *s, char *out, size_t cap) {
    int lo = 0, hi = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p >= 0xC0) hi++;
        else if (*p >= 0x80 && *p <= 0xAF) lo++;
    }
    int dos = lo > 0 && lo * 2 > hi;                        /* cp866: 0x80-0xAF + 0xE0-0xEF */
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned b = *p, cp = '?';
        if (b < 0x80) cp = b;
        else if (dos) {
            if (b <= 0x9F) cp = 0x410 + (b - 0x80);
            else if (b <= 0xAF) cp = 0x430 + (b - 0xA0);
            else if (b >= 0xE0 && b <= 0xEF) cp = 0x440 + (b - 0xE0);
            else if (b == 0xF0) cp = 0x401;
            else if (b == 0xF1) cp = 0x451;
        } else {
            if (b >= 0xC0) cp = 0x410 + (b - 0xC0);
            else switch (b) {
                case 0xA8: cp = 0x401; break;   case 0xB8: cp = 0x451; break;
                case 0xAA: cp = 0x404; break;   case 0xBA: cp = 0x454; break;
                case 0xB2: cp = 0x406; break;   case 0xB3: cp = 0x456; break;
                case 0xAF: cp = 0x407; break;   case 0xBF: cp = 0x457; break;
                case 0xA0: cp = ' ';   break;   case 0xAB: cp = 0xAB;  break;
                case 0xBB: cp = 0xBB;  break;   case 0xB9: cp = 0x2116; break;
                case 0x96: cp = 0x2013; break;  case 0x97: cp = 0x2014; break;
                case 0x85: cp = 0x2026; break;  case 0x91: cp = 0x2018; break;
                case 0x92: cp = 0x2019; break;  case 0x93: cp = 0x201C; break;
                case 0x94: cp = 0x201D; break;  default: break;
            }
        }
        o = put_utf8(out, cap, o, cp);
    }
    out[o] = 0;
}

/* ekranda gosterilecek guvenli UTF-8 kopya (gecersizse eski kodlamadan cevrilir) */
static void u8_copy_fix(char *out, size_t cap, const char *s) {
    if (utf8_valid(s)) {
        size_t n = strlen(s);
        if (n >= cap) {
            n = cap - 1;
            while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
        }
        memcpy(out, s, n);
        out[n] = 0;
    } else {
        legacy_to_utf8(s, out, cap);
    }
}

static int font_h(TTF_Font *f) {
    int w = 0, h = 0;
    if (f) TTF_SizeUTF8(f, "Ay", &w, &h);
    return h;
}

static int text_w(TTF_Font *f, const char *s) {
    int w = 0, h = 0;
    char t[512];
    if (f && s[0]) {
        u8_copy_fix(t, sizeof t, s);
        TTF_SizeUTF8(f, t, &w, &h);
    }
    return w;
}

#define TC_N 128
typedef struct { TTF_Font *f; SDL_Color c; char s[200]; SDL_Texture *t; int w, h; Uint32 used; } TCache;
static TCache tcache[TC_N];
static Uint32 tc_clock;

static void tc_free(void) {
    for (int i = 0; i < TC_N; i++)
        if (tcache[i].t) { SDL_DestroyTexture(tcache[i].t); tcache[i].t = NULL; }
}

static void draw_text(TTF_Font *f, const char *s, int x, int y, SDL_Color c, int maxw) {
    if (!f || !s) return;
    char buf[512];
    u8_copy_fix(buf, sizeof buf, s);
    if (maxw > 0 && text_w(f, buf) > maxw) {
        size_t n = strlen(buf);
        while (n > 0) {
            n--;
            while (n > 0 && (buf[n] & 0xC0) == 0x80) n--;   /* UTF-8 karakter basina git */
            buf[n] = 0;
            char t[520];
            snprintf(t, sizeof t, "%s...", buf);
            if (text_w(f, t) <= maxw) { snprintf(buf, sizeof buf, "%s", t); break; }
        }
    }
    if (!buf[0]) return;
    int cacheable = strlen(buf) < sizeof tcache[0].s;
    if (cacheable) {                                      /* ayni yaziyi her karede yeniden cizme */
        for (int i = 0; i < TC_N; i++) {
            TCache *e = &tcache[i];
            if (e->t && e->f == f && e->c.r == c.r && e->c.g == c.g && e->c.b == c.b && strcmp(e->s, buf) == 0) {
                e->used = ++tc_clock;
                SDL_Rect d = {x, y, e->w, e->h};
                SDL_RenderCopy(R, e->t, NULL, &d);
                return;
            }
        }
    }
    SDL_Surface *sf = TTF_RenderUTF8_Blended(f, buf, c);
    if (!sf) return;
    SDL_Texture *t = SDL_CreateTextureFromSurface(R, sf);
    if (t) {
        SDL_Rect d = {x, y, sf->w, sf->h};
        SDL_RenderCopy(R, t, NULL, &d);
        if (cacheable) {
            TCache *v = &tcache[0];
            for (int i = 0; i < TC_N; i++) {
                if (!tcache[i].t) { v = &tcache[i]; break; }
                if (tcache[i].used < v->used) v = &tcache[i];
            }
            if (v->t) SDL_DestroyTexture(v->t);
            v->f = f; v->c = c;
            snprintf(v->s, sizeof v->s, "%s", buf);
            v->t = t; v->w = sf->w; v->h = sf->h; v->used = ++tc_clock;
        } else SDL_DestroyTexture(t);
    }
    SDL_FreeSurface(sf);
}

static void draw_text_right(TTF_Font *f, const char *s, int xr, int y, SDL_Color c) {
    draw_text(f, s, xr - text_w(f, s), y, c, 0);
}

/* ---------------------------------------------------------------- cizim ilkelleri */
static const SDL_Color CC_MUSIC = {38, 110, 220, 255};
static const SDL_Color CC_BOOKS = {96, 118, 150, 255};
static const SDL_Color CC_VIDEO = {64, 170, 80, 255};
static const SDL_Color CC_LANG  = {130, 136, 148, 255};
static const SDL_Color CC_HELP  = {100, 106, 120, 255};
static const SDL_Color C_DARK   = {22, 23, 26, 255};
static const SDL_Color C_PILL   = {222, 225, 230, 255};
static const SDL_Color C_CARD   = {242, 243, 246, 255};
static const SDL_Color C_ART1   = {196, 202, 213, 255};
static const SDL_Color C_ART2   = {226, 230, 237, 255};
static const SDL_Color C_SEP    = {222, 224, 229, 255};     /* satir ayirici */
static const SDL_Color C_BATT_T = {132, 214, 110, 255};
static const SDL_Color C_BATT_B = {52, 164, 56, 255};

static SDL_Texture *bg_tex;

static void bg_init(void) {
    Uint32 px[H];
    for (int y = 0; y < H; y++) {
        double t = (double)y / (H - 1);
        int r = (int)(255 + (245 - 255) * t), g = (int)(255 + (246 - 255) * t), b = (int)(255 + (249 - 255) * t);
        px[y] = 0xFF000000u | ((Uint32)r << 16) | ((Uint32)g << 8) | (Uint32)b;
    }
    bg_tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 1, H);
    if (bg_tex) SDL_UpdateTexture(bg_tex, NULL, px, 4);
}

static void draw_bg(void) {
    if (bg_tex) SDL_RenderCopy(R, bg_tex, NULL, NULL);
    else fill(0, 0, W, H, C_BG, 255);
}

static void fill_rr(int x, int y, int w, int h, int r, SDL_Color c, int a) {
    if (w <= 0 || h <= 0) return;
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    if (r <= 0) { fill(x, y, w, h, c, a); return; }
    fill(x, y + r, w, h - 2 * r, c, a);
    for (int i = 0; i < r; i++) {
        double dy = (double)(r - i) - 0.5;
        int dx = r - (int)(sqrt((double)r * r - dy * dy) + 0.5);
        fill(x + dx, y + i, w - 2 * dx, 1, c, a);
        fill(x + dx, y + h - 1 - i, w - 2 * dx, 1, c, a);
    }
}

static void fill_circle(int cx, int cy, int r, SDL_Color c, int a) {
    for (int dy = -r; dy <= r; dy++) {
        int dx = (int)(sqrt((double)r * r - (double)dy * dy) + 0.5);
        fill(cx - dx, cy + dy, 2 * dx + 1, 1, c, a);
    }
}

static SDL_Color lerp_col(SDL_Color a, SDL_Color b, double t) {
    SDL_Color c = { (Uint8)(a.r + (b.r - a.r) * t), (Uint8)(a.g + (b.g - a.g) * t),
                    (Uint8)(a.b + (b.b - a.b) * t), 255 };
    return c;
}

/* dikey gradyanli (istege bagli yuvarlak kose) dikdortgen */
static void fill_grad(int x, int y, int w, int h, int r, SDL_Color top, SDL_Color bot) {
    if (w <= 0 || h <= 0) return;
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    for (int i = 0; i < h; i++) {
        int dx = 0;
        if (r > 0 && (i < r || i >= h - r)) {
            int k = i < r ? i : h - 1 - i;
            double dy = (double)(r - k) - 0.5;
            dx = r - (int)(sqrt((double)r * r - dy * dy) + 0.5);
        }
        fill(x + dx, y + i, w - 2 * dx, 1, lerp_col(top, bot, h > 1 ? (double)i / (h - 1) : 0), 255);
    }
}

static void draw_text_center(TTF_Font *f, const char *s, int cx, int y, SDL_Color c, int maxw) {
    int w = text_w(f, s);
    if (maxw > 0 && w > maxw) w = maxw;
    draw_text(f, s, cx - w / 2, y, c, maxw);
}

/* ikonlar: cx,cy merkez, s yaricap/olcek */
static void icon_play(int cx, int cy, int s, SDL_Color c) {
    for (int i = -s; i <= s; i++) {
        int w = (int)((double)s * 1.5 * (1.0 - (double)abs(i) / (double)s)) + 1;
        fill(cx - s / 2, cy + i, w, 1, c, 255);
    }
}
static void icon_pause(int cx, int cy, int s, SDL_Color c) {
    int bw = s * 2 / 3 > 3 ? s * 2 / 3 : 3, gap = s / 2 + 2;
    fill_rr(cx - gap / 2 - bw, cy - s, bw, 2 * s, 2, c, 255);
    fill_rr(cx + gap / 2, cy - s, bw, 2 * s, 2, c, 255);
}
static void icon_note(int cx, int cy, int s, SDL_Color c) {        /* bagli sekizlik nota */
    int r = s * 33 / 100 > 3 ? s * 33 / 100 : 3, sw = s / 7 > 2 ? s / 7 : 2;
    int h1x = cx - s / 2, h1y = cy + s / 2, h2x = cx + s / 2, h2y = cy + s / 4;
    int x1 = h1x + r - sw, x2 = h2x + r - sw, top = cy - s;
    fill_circle(h1x, h1y, r, c, 255);
    fill_circle(h2x, h2y, r, c, 255);
    fill(x1, top, sw, h1y - top, c, 255);
    fill(x2, top, sw, h2y - top, c, 255);
    fill_rr(x1, top, x2 - x1 + sw, s * 3 / 10 > 3 ? s * 3 / 10 : 3, 2, c, 255);
}
/* ">" oku (menu satiri sagi) */
static void icon_chev(int cx, int cy, int s, SDL_Color c) {
    for (int i = 0; i <= s; i++) {
        fill(cx - s / 2 + i, cy - s + i, 3, 2, c, 255);
        fill(cx - s / 2 + i, cy + s - i - 1, 3, 2, c, 255);
    }
}

/* pil yuzdesi (sysfs); okunamazsa -1 */
static int batt_pct(void) {
    static Uint32 last; static int pct = -1, tried;
    Uint32 now = SDL_GetTicks();
    if (tried && now - last < 30000) return pct;
    tried = 1; last = now; pct = -1;
    static const char *const paths[] = {
        "/sys/class/power_supply/battery/capacity", "/sys/class/power_supply/BAT0/capacity",
        "/sys/class/power_supply/BAT1/capacity", "/sys/class/power_supply/axp20x-battery/capacity", NULL };
    for (int i = 0; paths[i] && pct < 0; i++) {
        FILE *f = fopen(paths[i], "r");
        if (!f) continue;
        char b[16];
        if (fgets(b, sizeof b, f) && b[0] >= '0' && b[0] <= '9') {
            int v = 0;
            for (const char *p = b; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0');
            if (v >= 0 && v <= 100) pct = v;
        }
        fclose(f);
    }
    return pct;
}

/* iPod tarzi pil: xr sag kenar, cy dikey orta */
static void icon_battery(int xr, int cy, int pct) {
    int w = 38, x = xr - w - 3;
    SDL_Color edge = {96, 102, 114, 255};
    fill_rr(x, cy - 9, w, 18, 3, edge, 255);
    fill_rr(x + w, cy - 4, 3, 8, 1, edge, 255);
    fill_rr(x + 2, cy - 7, w - 4, 14, 2, (SDL_Color){240, 242, 245, 255}, 255);
    int fw = (w - 4) * pct / 100;
    if (fw > 0) {
        if (pct <= 15) fill_rr(x + 2, cy - 7, fw, 14, 2, C_RED, 255);
        else fill_grad(x + 2, cy - 7, fw, 14, 2, C_BATT_T, C_BATT_B);
    }
}

static int pill_l(int x, int y, const char *s, SDL_Color bg, SDL_Color fg) {
    int w = text_w(f_tiny, s) + 18;
    fill_rr(x, y, w, 22, 11, bg, 255);
    draw_text(f_tiny, s, x + 9, y + 2, fg, 0);
    return x + w + 8;
}
static int pill(int xr, int y, const char *s, SDL_Color bg, SDL_Color fg) {
    int w = text_w(f_tiny, s) + 18;
    pill_l(xr - w, y, s, bg, fg);
    return xr - w - 8;
}

static int has_ext(const char *name, const char *ext) {
    size_t n = strlen(name), e = strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

static int is_video_name(const char *n) {
    return has_ext(n, ".mp4") || has_ext(n, ".m4v") || has_ext(n, ".mov") ||
           has_ext(n, ".mkv") || has_ext(n, ".avi");
}

static int is_dir(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static const char *base_name(const char *p) {
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static void title_from_path(const char *p, char *out, size_t n) {
    snprintf(out, n, "%s", base_name(p));
    char *dot = strrchr(out, '.');
    if (dot && dot != out) *dot = 0;
}

static void fmt_time(char *out, size_t n, double sec) {
    int s = sec < 0 ? 0 : (int)sec;
    if (s >= 3600) snprintf(out, n, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
    else snprintf(out, n, "%d:%02d", s / 60, s % 60);
}

/* ---------------------------------------------------------------- PDF ilerleme kaydi */
typedef struct { char path[MAXP]; int page; } Prog;
static Prog progs[256]; static int nprogs;

static void prog_load(void) {
    FILE *f = fopen(PROG_FILE, "r");
    if (!f) return;
    char line[MAXP + 32];
    while (nprogs < 256 && fgets(line, sizeof line, f)) {
        char *tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = 0;
        char *p = tab + 1;
        size_t l = strlen(p);
        while (l && (p[l - 1] == '\n' || p[l - 1] == '\r')) p[--l] = 0;
        progs[nprogs].page = atoi(line);
        snprintf(progs[nprogs].path, MAXP, "%s", p);
        nprogs++;
    }
    fclose(f);
}

static int prog_get(const char *path) {
    for (int i = 0; i < nprogs; i++) if (strcmp(progs[i].path, path) == 0) return progs[i].page;
    return 0;
}

static void prog_set(const char *path, int page) {
    int idx = -1;
    for (int i = 0; i < nprogs; i++) if (strcmp(progs[i].path, path) == 0) { idx = i; break; }
    if (idx < 0) {
        if (nprogs == 256) { memmove(progs, progs + 1, sizeof(Prog) * 255); nprogs = 255; }
        idx = nprogs++;
        snprintf(progs[idx].path, MAXP, "%s", path);
    }
    progs[idx].page = page;
    mkdir(PROG_DIR, 0755);
    FILE *f = fopen(PROG_FILE, "w");
    if (!f) return;
    for (int i = 0; i < nprogs; i++) fprintf(f, "%d\t%s\n", progs[i].page, progs[i].path);
    fclose(f);
}

/* ---------------------------------------------------------------- gezgin */
static void ents_clear(void) { nent = 0; sel = 0; topi = 0; }

static Entry *ents_add(void) {
    if (nent == ncap) {
        ncap = ncap ? ncap * 2 : 128;
        ents = realloc(ents, sizeof(Entry) * ncap);
        if (!ents) { fprintf(stderr, "bellek yok\n"); exit(1); }
    }
    Entry *e = &ents[nent++];
    memset(e, 0, sizeof *e);
    return e;
}

/* bir sonraki UTF-8 karakteri oku (isaretciyi ilerletir) */
static unsigned u8_next(const char **pp) {
    const unsigned char *p = (const unsigned char *)*pp;
    unsigned cp = *p;
    int n = 0;
    if (cp >= 0xF0) { cp &= 0x07; n = 3; }
    else if (cp >= 0xE0) { cp &= 0x0F; n = 2; }
    else if (cp >= 0xC0) { cp &= 0x1F; n = 1; }
    p++;
    while (n-- > 0 && (*p & 0xC0) == 0x80) { cp = (cp << 6) | (*p & 0x3F); p++; }
    *pp = (const char *)p;
    return cp;
}

/* buyuk/kucuk harf farksiz siralama anahtari (Latin + Kiril; yo, e ile zh arasinda) */
static unsigned sort_key(unsigned c) {
    if (c >= 'A' && c <= 'Z') c += 32;
    else if (c >= 0xC0 && c <= 0xDE && c != 0xD7) c += 32;
    else if (c >= 0x410 && c <= 0x42F) c += 32;
    else if (c >= 0x400 && c <= 0x40F) c += 80;
    if (c == 0x451) return 0x435 * 2 + 1;
    return c * 2;
}

/* dogal siralama: 1, 2, 10 ...; harfler alfabetik */
static int natcmp(const char *a, const char *b) {
    while (*a && *b) {
        if (*a >= '0' && *a <= '9' && *b >= '0' && *b <= '9') {
            while (*a == '0' && a[1] >= '0' && a[1] <= '9') a++;
            while (*b == '0' && b[1] >= '0' && b[1] <= '9') b++;
            size_t la = 0, lb = 0;
            while (a[la] >= '0' && a[la] <= '9') la++;
            while (b[lb] >= '0' && b[lb] <= '9') lb++;
            if (la != lb) return la < lb ? -1 : 1;
            int c = strncmp(a, b, la);
            if (c) return c < 0 ? -1 : 1;
            a += la; b += lb;
            continue;
        }
        unsigned ca = sort_key(u8_next(&a)), cb = sort_key(u8_next(&b));
        if (ca != cb) return ca < cb ? -1 : 1;
    }
    if (*a) return 1;
    if (*b) return -1;
    return 0;
}

static int cmp_ent(const void *a, const void *b) {
    const Entry *x = a, *y = b;
    int dx = x->type == T_DIR, dy = y->type == T_DIR;
    if (dx != dy) return dy - dx;                 /* klasorler once */
    int c = natcmp(x->name, y->name);
    if (c) return c;
    c = strcmp(x->name, y->name);
    return c ? c : strcmp(x->path, y->path);
}

static void show_home(void) {
    static const EType items[] = {T_CAT_MUSIC, T_CAT_BOOKS, T_CAT_VIDEO, T_CAT_LANG, T_CAT_HELP};
    ents_clear();
    for (int i = 0; i < 5; i++) { Entry *e = ents_add(); e->type = items[i]; }
    sel = home_sel < 5 ? home_sel : 0;
    cwd[0] = 0;
    scr = S_HOME;
}

static void enter_dir(const char *path) {
    ents_clear();
    snprintf(cwd, sizeof cwd, "%s", path);
    DIR *d = opendir(path);
    if (!d) { snprintf(msg, sizeof msg, "%s", TX(X_ERR_DIR)); return; }
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        char full[MAXP];
        snprintf(full, sizeof full, "%s/%s", path, de->d_name);
        EType t;
        if (is_dir(full)) t = T_DIR;
        else if (cat == 0 && has_ext(de->d_name, ".mp3")) t = T_MP3;
        else if ((cat == 0 || cat == 2) && is_video_name(de->d_name)) t = T_VID;
        else if (cat == 1 && has_ext(de->d_name, ".pdf")) t = T_PDF;
        else continue;
        Entry *e = ents_add();
        u8_copy_fix(e->name, sizeof e->name, de->d_name);   /* UTF-8 degilse cp1251/cp866 cevir */
        snprintf(e->path, sizeof e->path, "%s", full);
        e->type = t;
        if (t != T_DIR) {                       /* uzantiyi gizle */
            char *dot = strrchr(e->name, '.');
            if (dot) *dot = 0;
        }
    }
    closedir(d);
    qsort(ents, nent, sizeof(Entry), cmp_ent);
}

static void show_roots(void) {
    ents_clear();
    cwd[0] = 0;
    for (int i = 0; i < nroots; i++) {
        Entry *e = ents_add();
        e->name[0] = 0;                            /* etiket cizimde dile gore secilir */
        snprintf(e->path, sizeof e->path, "%s", roots[i]);
        e->type = T_DIR;
    }
}

static void open_category(int c) {
    static const char *rm[2] = {"/home/player/music", "/media/external/music"};
    static const char *rb[2] = {"/home/player/books", "/media/external/books"};
    static const char *rv[2] = {"/home/player/videos", "/media/external/videos"};
    cat = c;
    nroots = 0;
    msg[0] = 0;
    for (int i = 0; i < 2; i++) {
        const char *p = c == 0 ? rm[i] : c == 1 ? rb[i] : rv[i];
        if (is_dir(p)) snprintf(roots[nroots++], MAXP, "%s", p);
    }
    scr = S_BROWSE;
    if (nroots == 0) {
        ents_clear(); cwd[0] = 0;
        snprintf(msg, sizeof msg, TX(X_NO_FOLDER), c == 0 ? rm[0] : c == 1 ? rb[0] : rv[0]);
    } else if (nroots == 1) enter_dir(roots[0]);
    else show_roots();
}

static int is_root(const char *p) {
    for (int i = 0; i < nroots; i++) if (strcmp(roots[i], p) == 0) return 1;
    return 0;
}

static void select_path(const char *path) {
    for (int i = 0; i < nent; i++) if (strcmp(ents[i].path, path) == 0) { sel = i; return; }
}

static void go_up(void) {
    if (!cwd[0]) { show_home(); return; }
    if (is_root(cwd)) {
        if (nroots > 1) { char prev[MAXP]; snprintf(prev, sizeof prev, "%s", cwd); show_roots(); select_path(prev); }
        else show_home();
        return;
    }
    char prev[MAXP], parent[MAXP];
    snprintf(prev, sizeof prev, "%s", cwd);
    snprintf(parent, sizeof parent, "%s", cwd);
    char *s = strrchr(parent, '/');
    if (s && s != parent) *s = 0;
    enter_dir(parent);
    select_path(prev);
}

/* ---------------------------------------------------------------- ses (MP3) */
static SDL_AudioDeviceID adev;
static drmp3 mp3;
static int mp3_open;
static volatile int a_ended;
static int a_paused;
static drmp3_uint64 cur_frames, total_frames;
static Uint32 rate = 44100;

static char **pl; static int pl_n, pl_i;
static int repeat_mode = 1;     /* 0 kapali, 1 liste, 2 tek */
static int shuffle;
static char play_err[160];

static void audio_cb(void *ud, Uint8 *stream, int len) {
    (void)ud;
    int ch = (int)mp3.channels;
    drmp3_uint64 want = (drmp3_uint64)len / (2u * (drmp3_uint64)ch);
    drmp3_uint64 got = drmp3_read_pcm_frames_s16(&mp3, want, (drmp3_int16 *)stream);
    cur_frames += got;
    if (got < want) {
        memset(stream + got * 2u * (drmp3_uint64)ch, 0, (size_t)((want - got) * 2u * (drmp3_uint64)ch));
        a_ended = 1;
    }
}

static void track_close(void) {
    if (adev) { SDL_CloseAudioDevice(adev); adev = 0; }
    if (mp3_open) { drmp3_uninit(&mp3); mp3_open = 0; }
    cur_frames = total_frames = 0;
}

static int track_open(const char *path) {
    track_close();
    a_ended = 0; a_paused = 0; play_err[0] = 0;
    if (!drmp3_init_file(&mp3, path, NULL)) {
        snprintf(play_err, sizeof play_err, "%s", TX(X_ERR_MP3));
        return 0;
    }
    mp3_open = 1;
    total_frames = drmp3_get_pcm_frame_count(&mp3);
    drmp3_seek_to_pcm_frame(&mp3, 0);          /* sayimdan sonra basa don */
    cur_frames = 0;
    rate = mp3.sampleRate ? mp3.sampleRate : 44100;

    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = (int)rate;
    want.format = AUDIO_S16SYS;
    want.channels = (Uint8)(mp3.channels > 2 ? 2 : mp3.channels);
    want.samples = 4096;
    want.callback = audio_cb;
    adev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!adev) {
        snprintf(play_err, sizeof play_err, "%s", TX(X_ERR_AUDIO));
        drmp3_uninit(&mp3); mp3_open = 0;
        return 0;
    }
    SDL_PauseAudioDevice(adev, 0);
    return 1;
}

static void pl_free(void) {
    for (int i = 0; i < pl_n; i++) free(pl[i]);
    free(pl); pl = NULL; pl_n = 0; pl_i = 0;
}

static int playing(void) { return mp3_open && adev; }

static void play_index(int i) {
    pl_i = i;
    track_open(pl[i]);
    dirty = 1;
}

static void playlist_from_browser(int idx) {
    pl_free();
    int start = 0;
    for (int i = 0; i < nent; i++) {
        if (ents[i].type != T_MP3) continue;
        pl = realloc(pl, sizeof(char *) * (pl_n + 1));
        pl[pl_n] = strdup(ents[i].path);
        if (i == idx) start = pl_n;
        pl_n++;
    }
    if (pl_n) play_index(start);
}

static void track_step(int dir, int automatic) {
    if (pl_n == 0) return;
    int idx = pl_i;
    if (automatic && repeat_mode == 2) {
        /* ayni parca */
    } else if (shuffle && pl_n > 1) {
        do idx = rand() % pl_n; while (idx == pl_i);
    } else {
        idx += dir;
        if (idx >= pl_n) {
            if (automatic && repeat_mode == 0) { track_close(); dirty = 1; return; }
            idx = 0;
        }
        if (idx < 0) idx = pl_n - 1;
    }
    play_index(idx);
}

static double elapsed_sec(void) {
    if (!adev) return 0;
    SDL_LockAudioDevice(adev);
    drmp3_uint64 c = cur_frames;
    SDL_UnlockAudioDevice(adev);
    return (double)c / (double)rate;
}

static void seek_rel(double secs) {
    if (!adev) return;
    SDL_LockAudioDevice(adev);
    double cur = (double)cur_frames / (double)rate + secs;
    if (cur < 0) cur = 0;
    drmp3_uint64 t = (drmp3_uint64)(cur * (double)rate);
    if (total_frames && t >= total_frames) t = total_frames - 1;
    if (drmp3_seek_to_pcm_frame(&mp3, t)) cur_frames = t;
    SDL_UnlockAudioDevice(adev);
}

/* ---------------------------------------------------------------- PDF okuyucu */
static fz_context *ctx;
static fz_document *doc;
static int npages, page;
static SDL_Texture *ptex;
static int tw, th, px, py;
static int zoomi;       /* 0 sayfaya sigdir, 1 genislige sigdir, 2.. buyutme */
static const float zmult[] = {0.f, 1.0f, 1.5f, 2.0f, 3.0f};
static const char *zoom_name(int i) {
    static const char *pct[] = {"", "", "150%", "200%", "300%"};
    return i == 0 ? TX(X_ZOOM_PAGE) : i == 1 ? TX(X_ZOOM_WIDTH) : pct[i];
}
static char rd_path[MAXP];
static char rd_err[160];
static int pan_bottom_next;

static void reader_close(void) {
    if (ptex) { SDL_DestroyTexture(ptex); ptex = NULL; }
    if (doc) { fz_drop_document(ctx, doc); doc = NULL; }
    if (ctx) { fz_drop_context(ctx); ctx = NULL; }
    npages = 0;
}

static void draw_center_msg(const char *s) {
    draw_bg();
    int w = text_w(f_mid, s) + 60;
    if (w > W - 40) w = W - 40;
    fill_grad((W - w) / 2, H / 2 - 34, w, 60, 16, C_SEL_T, C_SEL_B);
    draw_text_center(f_mid, s, W / 2, H / 2 - 20, C_ONSEL, W - 100);
    SDL_RenderPresent(R);
}

static void reader_render(void) {
    if (ptex) { SDL_DestroyTexture(ptex); ptex = NULL; }
    rd_err[0] = 0;
    draw_center_msg(TX(X_LOADING));

    SDL_RendererInfo info;
    int maxtex = 2048;
    if (SDL_GetRendererInfo(R, &info) == 0 && info.max_texture_width > 0 && info.max_texture_height > 0)
        maxtex = info.max_texture_width < info.max_texture_height ? info.max_texture_width : info.max_texture_height;

    fz_page *pg = NULL;
    fz_pixmap *pix = NULL;
    SDL_Texture *tex = NULL;
    int w = 0, h = 0;
    fz_var(pg); fz_var(pix); fz_var(tex); fz_var(w); fz_var(h);

    fz_try(ctx) {
        pg = fz_load_page(ctx, doc, page);
        fz_rect b = fz_bound_page(ctx, pg);
        float bw = b.x1 - b.x0, bh = b.y1 - b.y0;
        if (bw < 1 || bh < 1) fz_throw(ctx, FZ_ERROR_GENERIC, "bos sayfa");
        float s = zoomi == 0 ? fminf((float)W / bw, (float)H / bh) : ((float)W / bw) * zmult[zoomi];
        float smax = fminf((float)maxtex / bw, (float)maxtex / bh);
        float smem = sqrtf(8.0e6f / (bw * bh));         /* en fazla ~8 megapiksel */
        if (s > smax) s = smax;
        if (s > smem) s = smem;
        pix = fz_new_pixmap_from_page(ctx, pg, fz_scale(s, s), fz_device_rgb(ctx), 0);
        w = fz_pixmap_width(ctx, pix);
        h = fz_pixmap_height(ctx, pix);
        tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STATIC, w, h);
        if (!tex) fz_throw(ctx, FZ_ERROR_GENERIC, "texture");
        SDL_UpdateTexture(tex, NULL, fz_pixmap_samples(ctx, pix), fz_pixmap_stride(ctx, pix));
    }
    fz_always(ctx) {
        fz_drop_pixmap(ctx, pix);
        fz_drop_page(ctx, pg);
    }
    fz_catch(ctx) {
        if (tex) { SDL_DestroyTexture(tex); tex = NULL; }
        snprintf(rd_err, sizeof rd_err, "%s", TX(X_ERR_PAGE));
    }
    ptex = tex; tw = w; th = h;
    px = tw > W ? (tw - W) / 2 : 0;
    py = 0;
    if (pan_bottom_next) { py = th > H ? th - H : 0; pan_bottom_next = 0; }
    prog_set(rd_path, page);
    dirty = 1;
}

static void reader_open(const char *path) {
    reader_close();
    snprintf(rd_path, sizeof rd_path, "%s", path);
    rd_err[0] = 0;
    scr = S_READER;
    draw_center_msg(TX(X_OPENING));
    ctx = fz_new_context(NULL, NULL, 48 * 1024 * 1024);
    if (!ctx) { snprintf(rd_err, sizeof rd_err, "%s", TX(X_ERR_MUPDF)); return; }
    int ok = 0, locked = 0;
    fz_var(ok); fz_var(locked);
    fz_try(ctx) {
        fz_register_document_handlers(ctx);
        doc = fz_open_document(ctx, path);
        if (fz_needs_password(ctx, doc)) { locked = 1; fz_throw(ctx, FZ_ERROR_GENERIC, "sifre"); }
        npages = fz_count_pages(ctx, doc);
        ok = npages > 0;
    }
    fz_catch(ctx) { ok = 0; }
    if (!ok) {
        snprintf(rd_err, sizeof rd_err, "%s", locked ? TX(X_ERR_LOCKED) : TX(X_ERR_PDF));
        return;
    }
    page = prog_get(path);
    if (page < 0 || page >= npages) page = 0;
    reader_render();
}

static void reader_goto(int p) {
    if (npages <= 0) return;
    if (p < 0) p = 0;
    if (p >= npages) p = npages - 1;
    if (p == page && ptex) return;
    page = p;
    reader_render();
}

static void reader_key(Key k) {
    if (!doc) { if (k == K_B || k == K_A) scr = S_BROWSE; if (k == K_B || k == K_A) reader_close(); return; }
    int step = 64;
    switch (k) {
    case K_B: reader_close(); scr = S_BROWSE; break;
    case K_L: reader_goto(page - 1); break;
    case K_R: reader_goto(page + 1); break;
    case K_L2: reader_goto(page - 10); break;
    case K_R2: reader_goto(page + 10); break;
    case K_A: zoomi = (zoomi + 1) % 5; reader_render(); break;
    case K_X: zoomi = 0; reader_render(); break;
    case K_LEFT:
        if (tw > W) { px -= step; if (px < 0) px = 0; } else reader_goto(page - 1);
        break;
    case K_RIGHT:
        if (tw > W) { px += step; if (px > tw - W) px = tw - W; } else reader_goto(page + 1);
        break;
    case K_UP:
        if (th > H) {
            if (py <= 0) { if (page > 0) { pan_bottom_next = 1; reader_goto(page - 1); } }
            else { py -= step; if (py < 0) py = 0; }
        } else reader_goto(page - 1);
        break;
    case K_DOWN:
        if (th > H) {
            if (py >= th - H) reader_goto(page + 1);
            else { py += step; if (py > th - H) py = th - H; }
        } else reader_goto(page + 1);
        break;
    default: break;
    }
    dirty = 1;
}

static void reader_draw(void) {
    fill(0, 0, W, H, (SDL_Color){0, 0, 0, 255}, 255);
    if (rd_err[0] || !doc) {
        draw_bg();
        const char *m = rd_err[0] ? rd_err : TX(X_ERR_PDF);
        fill_rr(60, 170, W - 120, 110, 16, C_CARD, 255);
        draw_text_center(f_mid, m, W / 2, 200, C_RED, W - 130);
        return;
    }
    if (ptex) {
        SDL_Rect src, dst;
        src.w = tw > W ? W : tw;  src.h = th > H ? H : th;
        src.x = tw > W ? px : 0;  src.y = th > H ? py : 0;
        dst.w = src.w; dst.h = src.h;
        dst.x = (W - dst.w) / 2;  dst.y = (H - dst.h) / 2;
        SDL_RenderCopy(R, ptex, &src, &dst);
    }
    char lab[160];
    snprintf(lab, sizeof lab, "%d / %d   %s", page + 1, npages, zoom_name(zoomi));
    pill(W - 10, H - 34, lab, C_DARK, C_ONSEL);
}

/* ---------------------------------------------------------------- video konum kaydi */
#define VP_N 128
typedef struct { char path[MAXP]; int sec; } VProg;
static VProg vprogs[VP_N];
static int nvprogs;
static const char *VPROG_FILE = "/home/player/.config/mediabox/video_progress.tsv";

static int vprog_find(const char *p) {
    for (int i = 0; i < nvprogs; i++) if (strcmp(vprogs[i].path, p) == 0) return i;
    return -1;
}
static int vprog_get(const char *p) { int i = vprog_find(p); return i >= 0 ? vprogs[i].sec : 0; }
static void vprog_write(void) {
    mkdir(PROG_DIR, 0755);
    FILE *f = fopen(VPROG_FILE, "w");
    if (!f) return;
    for (int i = 0; i < nvprogs; i++) fprintf(f, "%d\t%s\n", vprogs[i].sec, vprogs[i].path);
    fclose(f);
}
static void vprog_load(void) {
    FILE *f = fopen(VPROG_FILE, "r");
    if (!f) return;
    char l[MAXP + 32];
    while (nvprogs < VP_N && fgets(l, sizeof l, f)) {
        l[strcspn(l, "\r\n")] = 0;
        char *tab = strchr(l, '\t');
        if (!tab) continue;
        *tab = 0;
        int sec = atoi(l);
        if (sec <= 0 || !tab[1]) continue;
        snprintf(vprogs[nvprogs].path, sizeof vprogs[0].path, "%s", tab + 1);
        vprogs[nvprogs].sec = sec;
        nvprogs++;
    }
    fclose(f);
}
/* sec <= 0: kaydi sil. Aksi halde guncelle ve en sona (en yeni) tasi. */
static void vprog_set(const char *p, int sec) {
    int i = vprog_find(p);
    if (sec <= 0) {
        if (i < 0) return;
        memmove(&vprogs[i], &vprogs[i + 1], sizeof(VProg) * (size_t)(nvprogs - i - 1));
        nvprogs--;
    } else {
        if (i >= 0) {
            if (vprogs[i].sec == sec) return;
            VProg v = vprogs[i];
            memmove(&vprogs[i], &vprogs[i + 1], sizeof(VProg) * (size_t)(nvprogs - i - 1));
            vprogs[nvprogs - 1] = v;
            vprogs[nvprogs - 1].sec = sec;
        } else {
            if (nvprogs == VP_N) { memmove(&vprogs[0], &vprogs[1], sizeof(VProg) * (VP_N - 1)); nvprogs--; }
            snprintf(vprogs[nvprogs].path, sizeof vprogs[0].path, "%s", p);
            vprogs[nvprogs].sec = sec;
            nvprogs++;
        }
    }
    vprog_write();
}

/* ---------------------------------------------------------------- sistem sesi (ALSA mixer, dlopen) */
/* Yan ses tuslari sistem mixer'ini degistirir. Uygulama ayni mixer'i okur/yazar, boylece iki ses ayni kalir.
 * libasound calisma aninda yuklenir; yoksa video kendi yazilim sesine geri doner. */
typedef struct {
    int tried, ok;
    int (*mopen)(void **, int);
    int (*attach)(void *, const char *);
    int (*reg)(void *, void *, void **);
    int (*load)(void *);
    void *(*first)(void *);
    void *(*next)(void *);
    const char *(*name)(void *);
    int (*active)(void *);
    int (*hasvol)(void *);
    int (*range)(void *, long *, long *);
    int (*getv)(void *, int, long *);
    int (*setall)(void *, long);
    int (*mclose)(void *);
} Alsa;
static Alsa al;

static int alsa_init(void) {
    if (al.tried) return al.ok;
    al.tried = 1;
    void *h = dlopen("libasound.so.2", RTLD_LAZY);
    if (!h) return 0;
    *(void **)&al.mopen  = dlsym(h, "snd_mixer_open");
    *(void **)&al.attach = dlsym(h, "snd_mixer_attach");
    *(void **)&al.reg    = dlsym(h, "snd_mixer_selem_register");
    *(void **)&al.load   = dlsym(h, "snd_mixer_load");
    *(void **)&al.first  = dlsym(h, "snd_mixer_first_elem");
    *(void **)&al.next   = dlsym(h, "snd_mixer_elem_next");
    *(void **)&al.name   = dlsym(h, "snd_mixer_selem_get_name");
    *(void **)&al.active = dlsym(h, "snd_mixer_selem_is_active");
    *(void **)&al.hasvol = dlsym(h, "snd_mixer_selem_has_playback_volume");
    *(void **)&al.range  = dlsym(h, "snd_mixer_selem_get_playback_volume_range");
    *(void **)&al.getv   = dlsym(h, "snd_mixer_selem_get_playback_volume");
    *(void **)&al.setall = dlsym(h, "snd_mixer_selem_set_playback_volume_all");
    *(void **)&al.mclose = dlsym(h, "snd_mixer_close");
    al.ok = al.mopen && al.attach && al.reg && al.load && al.first && al.next && al.name && al.active &&
            al.hasvol && al.range && al.getv && al.setall && al.mclose;
    return al.ok;
}

static void *mix_pick(void *mx) {
    static const char *pref[] = {"Master", "Playback", "PCM", "Headphone", "Line Out", "Speaker", "Digital", NULL};
    void *any = NULL, *best = NULL;
    int bestrank = 99;
    for (void *e = al.first(mx); e; e = al.next(e)) {
        if (!al.active(e) || !al.hasvol(e)) continue;
        const char *n = al.name(e);
        if (mixer_name[0]) { if (strcasecmp(n, mixer_name) == 0) return e; continue; }
        if (!any) any = e;
        for (int i = 0; pref[i]; i++)
            if (strcasecmp(n, pref[i]) == 0 && i < bestrank) { best = e; bestrank = i; }
    }
    if (mixer_name[0]) return NULL;
    return best ? best : any;
}

static void *mix_open(void **elem) {
    if (!alsa_init()) return NULL;
    static const char *devs[] = {"default", "hw:0", NULL};
    for (int i = 0; devs[i]; i++) {
        void *mx = NULL;
        if (al.mopen(&mx, 0) < 0 || !mx) continue;
        if (al.attach(mx, devs[i]) < 0 || al.reg(mx, NULL, NULL) < 0 || al.load(mx) < 0) { al.mclose(mx); continue; }
        *elem = mix_pick(mx);
        if (*elem) return mx;
        al.mclose(mx);
    }
    return NULL;
}

/* 0..100, kullanilamazsa -1 */
static int sysvol_get(void) {
    void *e = NULL, *mx = mix_open(&e);
    if (!mx) return -1;
    long lo = 0, hi = 0, v = 0;
    int r = -1;
    if (al.range(e, &lo, &hi) == 0 && hi > lo && al.getv(e, 0, &v) == 0)
        r = (int)(((v - lo) * 100 + (hi - lo) / 2) / (hi - lo));
    al.mclose(mx);
    return r;
}

/* yeni yuzdeyi (aygitin adimina yuvarlanmis) dondurur, hata -1 */
static int sysvol_set(int pct) {
    void *e = NULL, *mx = mix_open(&e);
    if (!mx) return -1;
    long lo = 0, hi = 0;
    int r = -1;
    if (al.range(e, &lo, &hi) == 0 && hi > lo) {
        long raw = lo + ((long)pct * (hi - lo) + 50) / 100;
        if (al.setall(e, raw) == 0) r = (int)(((raw - lo) * 100 + (hi - lo) / 2) / (hi - lo));
    }
    al.mclose(mx);
    return r;
}

/* ---------------------------------------------------------------- video (MP4) */
/* Mimari: tek bir cozucu is parcacigi (demux + video + ses cozme). Ses, halka tamponla SDL ses
 * aygitina akar; ses saati ana saattir. Video kareleri kucuk bir kuyruga girer, ana dongu saate
 * gore gosterir, gecikmis kareleri atar. */
#define VQ_N 12
typedef struct { AVFrame *f; double pts; } VSlot;

static AVFormatContext *v_fmt;
static AVCodecContext *v_vctx, *v_actx;
static AVStream *v_vst, *v_ast;
static int v_vidx = -1, v_aidx = -1;
static struct SwrContext *v_swr;
static struct SwsContext *v_sws, *v_sws2;
static pthread_t v_th;
static int v_th_on;
static pthread_mutex_t v_mx = PTHREAD_MUTEX_INITIALIZER;
static atomic_int v_abort, v_seek_req, v_eof;
static double v_seek_to;
static unsigned v_seek_gen, v_seek_done;
static double v_discard_until, v_t0, v_last_vpts, v_frame_dur;

static VSlot v_q[VQ_N];
static int v_qr, v_qw, v_qn;

static Uint8 *v_ring;
static int v_ring_sz, v_ring_r, v_ring_w, v_ring_n;
static SDL_AudioDeviceID v_adev;
static int v_arate;
static double v_alat, v_clock_base;
static long long v_consumed;
static int v_vol = 100;
static Uint8 *v_abuf;
static int v_abuf_cap;

static int v_open_ok, v_paused, v_buffering, v_audio_done, v_fit;
static Uint32 v_buf_t0, v_wall_t0, v_osd_until, v_last_seek_tick, v_osd_tick;
static double v_buf_pos, v_wall_base, v_dur;
static int v_dropped, v_have_frame, v_osd_prev;
static char v_title[300];
static char v_err[160];
static char v_path[MAXP];
static int v_use_sysvol, v_sysvol = -1;
static Uint32 v_sysvol_tick, v_save_tick;
static int v_scrub_on, v_scrub_dir, v_scrub_was_paused;
static double v_scrub_base, v_scrub_acc;
static Uint32 v_scrub_t0, v_scrub_commit;
static char v_notice[96];
static Uint32 v_notice_until;

static SDL_Texture *v_tex;
static int v_tex_rgb, v_w, v_h;
static double v_sar = 1.0;
static Uint8 *v_rgb;

static void v_audio_cb(void *ud, Uint8 *stream, int len) {
    (void)ud;
    pthread_mutex_lock(&v_mx);
    int n = len < v_ring_n ? len : v_ring_n;
    if (n > 0) {
        int first = v_ring_sz - v_ring_r;
        if (first > n) first = n;
        memcpy(stream, v_ring + v_ring_r, (size_t)first);
        if (n > first) memcpy(stream + first, v_ring, (size_t)(n - first));
        v_ring_r = (v_ring_r + n) % v_ring_sz;
        v_ring_n -= n;
        v_consumed += n / 4;
    }
    pthread_mutex_unlock(&v_mx);
    if (n < len) memset(stream + n, 0, (size_t)(len - n));
    if (v_vol != 100) {
        Sint16 *p = (Sint16 *)stream;
        for (int i = 0; i < n / 2; i++) {
            int x = (p[i] * v_vol) / 100;
            p[i] = (Sint16)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
        }
    }
}

static int v_ring_put(const Uint8 *d, int len, int block) {
    while (len > 0) {
        pthread_mutex_lock(&v_mx);
        int space = v_ring_sz - v_ring_n;
        int n = len < space ? len : space;
        if (n > 0) {
            int first = v_ring_sz - v_ring_w;
            if (first > n) first = n;
            memcpy(v_ring + v_ring_w, d, (size_t)first);
            if (n > first) memcpy(v_ring, d + first, (size_t)(n - first));
            v_ring_w = (v_ring_w + n) % v_ring_sz;
            v_ring_n += n;
        }
        pthread_mutex_unlock(&v_mx);
        d += n; len -= n;
        if (len > 0) {
            if (!block) return 0;                      /* tampon dolu: artani birak */
            if (atomic_load(&v_abort) || atomic_load(&v_seek_req)) return 0;
            usleep(4000);
        }
    }
    return 1;
}

static void v_handle_audio(AVFrame *fr, int block) {
    if (!v_adev) return;
    double pts = fr->best_effort_timestamp == AV_NOPTS_VALUE ? -1.0
               : (double)fr->best_effort_timestamp * av_q2d(v_ast->time_base) - v_t0;
    if (pts >= 0 && fr->sample_rate > 0 &&
        pts + (double)fr->nb_samples / fr->sample_rate < v_discard_until) return;   /* sarma sonrasi atla */
    if (!v_swr) {
        AVChannelLayout out, in;
        memset(&out, 0, sizeof out); memset(&in, 0, sizeof in);
        av_channel_layout_default(&out, 2);
        if (fr->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
            av_channel_layout_default(&in, fr->ch_layout.nb_channels > 0 ? fr->ch_layout.nb_channels : 2);
        else av_channel_layout_copy(&in, &fr->ch_layout);
        int r = swr_alloc_set_opts2(&v_swr, &out, AV_SAMPLE_FMT_S16, v_arate, &in,
                                    (enum AVSampleFormat)fr->format, fr->sample_rate, 0, NULL);
        av_channel_layout_uninit(&in);
        av_channel_layout_uninit(&out);
        if (r < 0 || swr_init(v_swr) < 0) { swr_free(&v_swr); return; }
    }
    int maxo = swr_get_out_samples(v_swr, fr->nb_samples) + 64;
    if (maxo * 4 > v_abuf_cap) {
        free(v_abuf);
        v_abuf_cap = maxo * 4;
        v_abuf = malloc((size_t)v_abuf_cap);
        if (!v_abuf) { v_abuf_cap = 0; return; }
    }
    uint8_t *outp[1] = { v_abuf };
    int got = swr_convert(v_swr, outp, maxo, (const uint8_t **)fr->extended_data, fr->nb_samples);
    if (got > 0) v_ring_put(v_abuf, got * 4, block);
}

static void v_handle_video(AVFrame *fr, int block) {
    double pts;
    if (fr->best_effort_timestamp != AV_NOPTS_VALUE)
        pts = (double)fr->best_effort_timestamp * av_q2d(v_vst->time_base) - v_t0;
    else pts = v_last_vpts + v_frame_dur;
    v_last_vpts = pts;
    if (pts + 1e-3 < v_discard_until) return;
    for (;;) {
        pthread_mutex_lock(&v_mx);
        int n = v_qn;
        pthread_mutex_unlock(&v_mx);
        if (n < VQ_N) break;
        if (!block) return;                            /* kuyruk dolu: kareyi birak */
        if (atomic_load(&v_abort) || atomic_load(&v_seek_req)) return;
        usleep(3000);
    }
    AVFrame *out = NULL;
    if (fr->format == AV_PIX_FMT_YUV420P || fr->format == AV_PIX_FMT_YUVJ420P) {
        out = av_frame_clone(fr);
    } else {
        out = av_frame_alloc();
        if (!out) return;
        out->format = AV_PIX_FMT_YUV420P; out->width = fr->width; out->height = fr->height;
        if (av_frame_get_buffer(out, 32) < 0) { av_frame_free(&out); return; }
        v_sws = sws_getCachedContext(v_sws, fr->width, fr->height, (enum AVPixelFormat)fr->format,
                                     fr->width, fr->height, AV_PIX_FMT_YUV420P, SWS_FAST_BILINEAR,
                                     NULL, NULL, NULL);
        if (!v_sws) { av_frame_free(&out); return; }
        sws_scale(v_sws, (const uint8_t *const *)fr->data, fr->linesize, 0, fr->height,
                  out->data, out->linesize);
    }
    if (!out) return;
    pthread_mutex_lock(&v_mx);
    v_q[v_qw].f = out; v_q[v_qw].pts = pts;
    v_qw = (v_qw + 1) % VQ_N; v_qn++;
    pthread_mutex_unlock(&v_mx);
}

static void v_queue_clear_locked(void) {
    while (v_qn > 0) {
        av_frame_free(&v_q[v_qr].f);
        v_qr = (v_qr + 1) % VQ_N; v_qn--;
    }
}

/* Paket kuyruklari: demux hicbir zaman cozucuyu beklemez, ses ve goruntu paketleri ayri birikir.
 * (Tek kuyrukta video dolunca okuma duruyor, dosyada arkadaki ses paketlerine siranin gelmesi
 * gecikiyor ve ses tamponu bosaliyordu.) Yalnizca cozucu is parcacigi kullanir. */
#define PQ_N 4096
typedef struct { AVPacket *p[PQ_N]; int r, w, n; size_t bytes; } PQ;
static PQ v_vpq, v_apq;

static int pq_push(PQ *q, AVPacket *pk) {
    if (q->n >= PQ_N) return 0;
    AVPacket *c = av_packet_alloc();
    if (!c) return 0;
    q->bytes += (size_t)(pk->size > 0 ? pk->size : 0);
    av_packet_move_ref(c, pk);
    q->p[q->w] = c; q->w = (q->w + 1) % PQ_N; q->n++;
    return 1;
}
static AVPacket *pq_pop(PQ *q) {
    if (q->n == 0) return NULL;
    AVPacket *c = q->p[q->r];
    q->r = (q->r + 1) % PQ_N; q->n--;
    size_t sz = (size_t)(c->size > 0 ? c->size : 0);
    q->bytes = q->bytes > sz ? q->bytes - sz : 0;
    return c;
}
static void pq_clear(PQ *q) {
    AVPacket *c;
    while ((c = pq_pop(q)) != NULL) av_packet_free(&c);
    q->r = q->w = q->n = 0; q->bytes = 0;
}

static void v_drain(AVCodecContext *c, AVFrame *fr, int is_video) {
    if (!c) return;
    avcodec_send_packet(c, NULL);
    while (!atomic_load(&v_abort) && !atomic_load(&v_seek_req) && avcodec_receive_frame(c, fr) == 0) {
        if (is_video) v_handle_video(fr, 1); else v_handle_audio(fr, 1);
        av_frame_unref(fr);
    }
}

static void *v_thread(void *arg) {
    (void)arg;
    AVPacket *pk = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    int demux_done = 0, drained = 0;
    while (!atomic_load(&v_abort)) {
        if (atomic_load(&v_seek_req)) {
            pthread_mutex_lock(&v_mx);
            double t = v_seek_to; unsigned gen = v_seek_gen;
            atomic_store(&v_seek_req, 0);
            pthread_mutex_unlock(&v_mx);
            if (t < 0) t = 0;
            av_seek_frame(v_fmt, -1, (int64_t)((t + v_t0) * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
            if (v_vctx) avcodec_flush_buffers(v_vctx);
            if (v_actx) avcodec_flush_buffers(v_actx);
            if (v_swr) swr_init(v_swr);
            pq_clear(&v_vpq); pq_clear(&v_apq);
            demux_done = 0; drained = 0;
            v_discard_until = t; v_last_vpts = t;
            atomic_store(&v_eof, 0);
            pthread_mutex_lock(&v_mx);
            v_queue_clear_locked();
            v_ring_r = v_ring_w = v_ring_n = 0;
            v_consumed = 0; v_clock_base = t;
            v_seek_done = gen;
            pthread_mutex_unlock(&v_mx);
            continue;
        }
        int did = 0;
        pthread_mutex_lock(&v_mx);
        int qn = v_qn, rfree = v_ring_sz - v_ring_n;
        pthread_mutex_unlock(&v_mx);

        /* 1) ses: ucuz, her turda birkac paket (sessizlik en kotu takilma) */
        for (int i = 0; i < 4 && v_actx && v_apq.n > 0 && rfree >= 16384 &&
                        !atomic_load(&v_seek_req); i++) {
            AVPacket *p = pq_pop(&v_apq);
            if (avcodec_send_packet(v_actx, p) == 0)
                while (avcodec_receive_frame(v_actx, fr) == 0) {
                    v_handle_audio(fr, 0);
                    av_frame_unref(fr);
                }
            av_packet_free(&p);
            pthread_mutex_lock(&v_mx);
            rfree = v_ring_sz - v_ring_n;
            pthread_mutex_unlock(&v_mx);
            did = 1;
        }
        /* 2) video: kuyrukta yer varsa bir paket coz */
        if (v_vctx && v_vpq.n > 0 && qn < VQ_N - 4 && !atomic_load(&v_seek_req)) {
            AVPacket *p = pq_pop(&v_vpq);
            if (avcodec_send_packet(v_vctx, p) == 0)
                while (avcodec_receive_frame(v_vctx, fr) == 0) {
                    v_handle_video(fr, 0);
                    av_frame_unref(fr);
                }
            av_packet_free(&p);
            did = 1;
        }
        /* 3) demux: kuyruklar sinirin altindaysa birkac paket oku */
        for (int i = 0; i < 4 && !demux_done && v_vpq.n < 3000 && v_vpq.bytes < (16u << 20) &&
                        v_apq.n < 3000 && v_apq.bytes < (4u << 20); i++) {
            int r = av_read_frame(v_fmt, pk);
            if (r < 0) { demux_done = 1; break; }
            if (pk->stream_index == v_vidx && v_vctx) { if (!pq_push(&v_vpq, pk)) av_packet_unref(pk); }
            else if (pk->stream_index == v_aidx && v_actx) { if (!pq_push(&v_apq, pk)) av_packet_unref(pk); }
            else av_packet_unref(pk);
            did = 1;
        }
        /* 4) dosya bitti ve paketler tukendi: cozuculeri bosalt */
        if (demux_done && !drained && v_vpq.n == 0 && v_apq.n == 0) {
            v_drain(v_vctx, fr, 1);
            v_drain(v_actx, fr, 0);
            if (!atomic_load(&v_seek_req) && !atomic_load(&v_abort)) { drained = 1; atomic_store(&v_eof, 1); }
            did = 1;
        }
        if (!did) usleep(2000);
    }
    av_frame_free(&fr);
    av_packet_free(&pk);
    return NULL;
}

static void v_close(void) {
    if (v_th_on) { atomic_store(&v_abort, 1); pthread_join(v_th, NULL); v_th_on = 0; }
    if (v_adev) { SDL_CloseAudioDevice(v_adev); v_adev = 0; }
    pq_clear(&v_vpq); pq_clear(&v_apq);
    pthread_mutex_lock(&v_mx);
    v_queue_clear_locked();
    pthread_mutex_unlock(&v_mx);
    if (v_swr) swr_free(&v_swr);
    if (v_sws) { sws_freeContext(v_sws); v_sws = NULL; }
    if (v_sws2) { sws_freeContext(v_sws2); v_sws2 = NULL; }
    if (v_vctx) avcodec_free_context(&v_vctx);
    if (v_actx) avcodec_free_context(&v_actx);
    if (v_fmt) avformat_close_input(&v_fmt);
    if (v_tex) { SDL_DestroyTexture(v_tex); v_tex = NULL; }
    free(v_ring); v_ring = NULL; v_ring_sz = 0;
    free(v_abuf); v_abuf = NULL; v_abuf_cap = 0;
    free(v_rgb); v_rgb = NULL;
    v_vidx = v_aidx = -1;
    v_open_ok = 0; v_have_frame = 0;
}

static AVCodecContext *v_open_codec(AVStream *st, int video) {
    const AVCodec *dec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!dec) return NULL;
    AVCodecContext *c = avcodec_alloc_context3(dec);
    if (!c) return NULL;
    if (avcodec_parameters_to_context(c, st->codecpar) < 0) { avcodec_free_context(&c); return NULL; }
    if (video) {
        c->thread_count = 2;
        c->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
        c->skip_loop_filter = AVDISCARD_NONREF;        /* zayif CPU icin hiz */
        c->flags2 |= AV_CODEC_FLAG2_FAST;
    }
    if (avcodec_open2(c, dec, NULL) < 0) { avcodec_free_context(&c); return NULL; }
    return c;
}

static void v_start_buffering(double pos) {
    v_buffering = 1;
    v_buf_t0 = SDL_GetTicks();
    v_buf_pos = pos;
    v_wall_base = pos;
    v_audio_done = 0;
    if (v_adev) SDL_PauseAudioDevice(v_adev, 1);
}

static int v_open(const char *path) {
    track_close(); pl_free();                     /* calan muzigi durdur */
    v_close();
    v_err[0] = 0;
    scr = S_VIDEO;
    draw_center_msg(TX(X_OPENING));
    title_from_path(path, v_title, sizeof v_title);
    snprintf(v_path, sizeof v_path, "%s", path);
    atomic_store(&v_abort, 0); atomic_store(&v_seek_req, 0); atomic_store(&v_eof, 0);
    v_seek_gen = v_seek_done = 0; v_discard_until = 0; v_last_vpts = 0;
    v_consumed = 0; v_clock_base = 0; v_dropped = 0; v_paused = 0; v_audio_done = 0;
    v_osd_until = SDL_GetTicks() + 3000; v_last_seek_tick = 0; v_osd_prev = 1;
    v_scrub_on = 0; v_notice[0] = 0; v_save_tick = v_sysvol_tick = SDL_GetTicks();
    v_vol = 100;
    v_sysvol = sysvol_get();                           /* sistem mixer'i varsa tek ses kaynagi o */
    v_use_sysvol = v_sysvol >= 0;
    v_ring_r = v_ring_w = v_ring_n = 0;

    if (avformat_open_input(&v_fmt, path, NULL, NULL) < 0) { snprintf(v_err, sizeof v_err, "%s", TX(X_ERR_VOPEN)); return 0; }
    if (avformat_find_stream_info(v_fmt, NULL) < 0) { snprintf(v_err, sizeof v_err, "%s", TX(X_ERR_VINFO)); goto fail; }
    v_vidx = av_find_best_stream(v_fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (v_vidx < 0) { snprintf(v_err, sizeof v_err, "%s", TX(X_ERR_NOVID)); goto fail; }
    v_vst = v_fmt->streams[v_vidx];
    v_vctx = v_open_codec(v_vst, 1);
    if (!v_vctx) { snprintf(v_err, sizeof v_err, "%s", TX(X_ERR_VCODEC)); goto fail; }
    v_aidx = av_find_best_stream(v_fmt, AVMEDIA_TYPE_AUDIO, -1, v_vidx, NULL, 0);
    if (v_aidx >= 0) {
        v_ast = v_fmt->streams[v_aidx];
        v_actx = v_open_codec(v_ast, 0);
        if (!v_actx) v_aidx = -1;
    }

    v_t0 = v_fmt->start_time != AV_NOPTS_VALUE ? (double)v_fmt->start_time / AV_TIME_BASE : 0.0;
    v_dur = v_fmt->duration != AV_NOPTS_VALUE ? (double)v_fmt->duration / AV_TIME_BASE : 0.0;
    AVRational fr = av_guess_frame_rate(v_fmt, v_vst, NULL);
    v_frame_dur = fr.num > 0 && fr.den > 0 ? (double)fr.den / fr.num : 1.0 / 25.0;
    v_w = v_vctx->width; v_h = v_vctx->height;
    if (v_w <= 0 || v_h <= 0) { snprintf(v_err, sizeof v_err, "%s", TX(X_ERR_VSIZE)); goto fail; }
    AVRational sar = av_guess_sample_aspect_ratio(v_fmt, v_vst, NULL);
    v_sar = sar.num > 0 && sar.den > 0 ? (double)sar.num / sar.den : 1.0;

    if (v_actx) {
        SDL_AudioSpec want, have;
        SDL_zero(want);
        want.freq = v_actx->sample_rate > 0 ? v_actx->sample_rate : 44100;
        want.format = AUDIO_S16SYS;
        want.channels = 2;
        want.samples = 2048;
        want.callback = v_audio_cb;
        v_adev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (v_adev) {
            v_arate = have.freq;
            v_alat = (double)have.samples / (double)have.freq;
            v_ring_sz = (v_arate * 6) & ~3;           /* ~1,5 sn tampon */
            v_ring = malloc((size_t)v_ring_sz);
            if (!v_ring) { SDL_CloseAudioDevice(v_adev); v_adev = 0; }
        }
    }

    if (!v_adev && v_actx) { avcodec_free_context(&v_actx); v_aidx = -1; }

    v_tex_rgb = 0;
    v_tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, v_w, v_h);
    if (!v_tex) {                                      /* YUV dokusu yoksa RGB'ye don */
        v_tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, v_w, v_h);
        v_tex_rgb = 1;
        v_rgb = malloc((size_t)v_w * (size_t)v_h * 3u);
        if (!v_tex || !v_rgb) { snprintf(v_err, sizeof v_err, "%s", TX(X_ERR_VTEX)); goto fail; }
    }

    v_have_frame = 0; v_open_ok = 1;
    v_start_buffering(0.0);
    {   /* kaldigin yerden devam */
        int rs = vprog_get(path);
        if (rs >= 10 && (v_dur <= 0 || rs < v_dur - 30)) {
            pthread_mutex_lock(&v_mx);
            v_seek_to = rs; v_seek_gen++;
            pthread_mutex_unlock(&v_mx);
            atomic_store(&v_seek_req, 1);
            v_start_buffering(rs);
            char tm[32];
            fmt_time(tm, sizeof tm, rs);
            snprintf(v_notice, sizeof v_notice, TX(X_RESUMED), tm);
            v_notice_until = SDL_GetTicks() + 8000;
        }
    }
    if (pthread_create(&v_th, NULL, v_thread, NULL) != 0) { snprintf(v_err, sizeof v_err, "%s", TX(X_ERR_THREAD)); v_open_ok = 0; goto fail; }
    v_th_on = 1;
    return 1;
fail:
    v_close();
    return 0;
}

static double v_audio_clock(void) {
    pthread_mutex_lock(&v_mx);
    double c = v_clock_base + (double)v_consumed / (double)v_arate;
    pthread_mutex_unlock(&v_mx);
    c -= v_alat;
    return c < 0 ? 0 : c;
}

static int v_wall(void) { return !v_adev || v_audio_done; }

static double v_get_clock(void) {
    if (v_buffering) return v_buf_pos;
    if (!v_wall()) return v_audio_clock();
    if (v_paused) return v_wall_base;
    return v_wall_base + (double)(SDL_GetTicks() - v_wall_t0) / 1000.0;
}

static void v_set_paused(int p) {
    if (p == v_paused) return;
    if (v_wall() && !v_buffering) { if (p) v_wall_base = v_get_clock(); else v_wall_t0 = SDL_GetTicks(); }
    v_paused = p;
    if (v_adev) SDL_PauseAudioDevice(v_adev, v_paused || v_buffering);
}

static void v_do_seek(double t) {
    if (t < 0) t = 0;
    if (v_dur > 2 && t > v_dur - 1) t = v_dur - 1;
    pthread_mutex_lock(&v_mx);
    v_seek_to = t; v_seek_gen++;
    pthread_mutex_unlock(&v_mx);
    atomic_store(&v_seek_req, 1);
    v_start_buffering(t);
}

/* Sarma: tus basili tutuldukca adim buyur. Sarilirken goruntu durur, hedef gosterilir;
 * tus birakilinca (450 ms sonra) tek bir gercek sarma yapilir. */
static void v_scrub_commit_do(void) {
    if (!v_scrub_on) return;
    v_scrub_on = 0;
    if (fabs(v_scrub_acc) >= 0.5) v_do_seek(v_scrub_base + v_scrub_acc);
    v_set_paused(v_scrub_was_paused);
}

static void v_scrub(int dir, double step) {
    Uint32 now = SDL_GetTicks();
    if (!v_scrub_on) {
        v_scrub_on = 1;
        v_scrub_base = v_get_clock();
        v_scrub_acc = 0;
        v_scrub_t0 = now;
        v_scrub_dir = dir;
        v_scrub_was_paused = v_paused;
        v_set_paused(1);
    } else if (dir != v_scrub_dir) {
        v_scrub_dir = dir;
        v_scrub_t0 = now;
    }
    Uint32 held = now - v_scrub_t0;
    double mult = held < 600 ? 1 : held < 1600 ? 2 : held < 3200 ? 4 : 9;
    v_scrub_acc += dir * step * mult;
    double hi = v_dur > 2 ? v_dur - 1 : 1e9, t = v_scrub_base + v_scrub_acc;
    if (t < 0) t = 0;
    if (t > hi) t = hi;
    v_scrub_acc = t - v_scrub_base;
    v_scrub_commit = now + 450;
}

static void v_save_pos(void) {
    if (!v_open_ok || !v_path[0]) return;
    double c = v_scrub_on ? v_scrub_base : v_get_clock();
    if (c < 10 || (v_dur > 0 && c >= v_dur - 30)) vprog_set(v_path, 0);    /* basta ya da bitmis */
    else vprog_set(v_path, (int)c);
}

static void v_vol_step(int dir) {
    if (v_use_sysvol) {
        int n = (v_sysvol < 0 ? 50 : v_sysvol) + dir * 5;
        if (n < 0) n = 0;
        if (n > 100) n = 100;
        int r = sysvol_set(n);
        if (r >= 0) v_sysvol = r;
        else { v_use_sysvol = 0; v_vol = 100; }          /* mixer yazilamadi: yazilim sesine don */
    } else {
        v_vol += dir * 10;
        if (v_vol > 200) v_vol = 200;
        if (v_vol < 0) v_vol = 0;
    }
}

static void v_show(AVFrame *f) {
    if (!v_tex_rgb) {
        SDL_UpdateYUVTexture(v_tex, NULL, f->data[0], f->linesize[0], f->data[1], f->linesize[1],
                             f->data[2], f->linesize[2]);
    } else {
        v_sws2 = sws_getCachedContext(v_sws2, v_w, v_h, AV_PIX_FMT_YUV420P, v_w, v_h, AV_PIX_FMT_RGB24,
                                      SWS_FAST_BILINEAR, NULL, NULL, NULL);
        if (!v_sws2) return;
        uint8_t *dst[1] = { v_rgb };
        int dls[1] = { v_w * 3 };
        sws_scale(v_sws2, (const uint8_t *const *)f->data, f->linesize, 0, v_h, dst, dls);
        SDL_UpdateTexture(v_tex, NULL, v_rgb, v_w * 3);
    }
    v_have_frame = 1;
    dirty = 1;
}

static void v_tick(void) {
    if (!v_open_ok) return;
    Uint32 now = SDL_GetTicks();
    if (v_scrub_on && now >= v_scrub_commit) { v_scrub_commit_do(); dirty = 1; }
    if (v_notice[0] && now >= v_notice_until) { v_notice[0] = 0; dirty = 1; }
    if (!v_buffering && !v_paused && now - v_save_tick >= 15000) { v_save_tick = now; v_save_pos(); }
    if (v_use_sysvol && now - v_sysvol_tick >= 800) {      /* yan tuslarla degisen sistem sesini yakala */
        v_sysvol_tick = now;
        int sv = sysvol_get();
        if (sv >= 0 && sv != v_sysvol) { v_sysvol = sv; v_osd_until = now + 2500; dirty = 1; }
    }
    pthread_mutex_lock(&v_mx);
    int qn = v_qn, rn = v_ring_n;
    int synced = v_seek_done == v_seek_gen;
    pthread_mutex_unlock(&v_mx);
    int eof = atomic_load(&v_eof);

    if (v_buffering) {
        int ready = synced && !atomic_load(&v_seek_req) &&
                    (eof || (qn >= 3 && (!v_adev || rn >= v_arate)));
        if (ready || now - v_buf_t0 > 3000) {
            v_buffering = 0;
            if (v_wall()) v_wall_t0 = now;
            if (v_adev) SDL_PauseAudioDevice(v_adev, v_paused);
            dirty = 1;
        }
    } else if (v_adev && !v_audio_done && eof && rn == 0) {
        v_wall_base = v_audio_clock();                 /* ses bitti, saat duvar saatine gecer */
        v_wall_t0 = now;
        v_audio_done = 1;
    }

    if (!v_buffering && !v_paused) {
        double clk = v_get_clock();
        AVFrame *show = NULL;
        for (;;) {
            pthread_mutex_lock(&v_mx);
            if (v_qn == 0 || v_q[v_qr].pts > clk + 0.004) { pthread_mutex_unlock(&v_mx); break; }
            AVFrame *f = v_q[v_qr].f;
            v_qr = (v_qr + 1) % VQ_N; v_qn--;
            pthread_mutex_unlock(&v_mx);
            if (show) { av_frame_free(&show); v_dropped++; }
            show = f;
        }
        if (show) { v_show(show); av_frame_free(&show); }

        pthread_mutex_lock(&v_mx);
        int done = eof && v_qn == 0 && (!v_adev || v_ring_n == 0);
        pthread_mutex_unlock(&v_mx);
        if (done) {
            vprog_set(v_path, 0);                          /* izlendi: konumu sil */
            v_close();
            scr = S_BROWSE;
            dirty = 1;
            return;
        }
    }

    int osd = now < v_osd_until || v_paused || v_buffering;
    if (osd != v_osd_prev) { v_osd_prev = osd; dirty = 1; }
    if (osd && now - v_osd_tick >= 250) { v_osd_tick = now; dirty = 1; }
}

static void v_key(Key k) {
    if (!v_open_ok) { if (k == K_A || k == K_B) { v_close(); scr = S_BROWSE; } return; }
    Uint32 now = SDL_GetTicks();
    v_osd_until = now + 3000;
    switch (k) {
    case K_A: case K_START:
        if (v_scrub_on) v_scrub_commit_do();               /* sarma sirasinda A: hemen git */
        else v_set_paused(!v_paused);
        break;
    case K_LEFT:  v_scrub(-1, 10); break;
    case K_RIGHT: v_scrub(1, 10); break;
    case K_L: v_scrub(-1, 60); break;
    case K_R: v_scrub(1, 60); break;
    case K_UP:   v_vol_step(1); break;
    case K_DOWN: v_vol_step(-1); break;
    case K_X: v_fit = !v_fit; break;
    case K_Y:                                                /* "devam ediliyor" uyarisi varken: bastan basla */
        if (v_notice[0] && now < v_notice_until) {
            v_scrub_on = 0;
            v_do_seek(0);
            v_notice[0] = 0;
        }
        break;
    case K_B: case K_SELECT:
        v_save_pos();
        v_close();
        scr = S_BROWSE;
        break;
    default: break;
    }
}

static void v_draw(void) {
    fill(0, 0, W, H, (SDL_Color){0, 0, 0, 255}, 255);
    if (!v_open_ok) {
        draw_bg();
        const char *m = v_err[0] ? v_err : TX(X_ERR_VOPEN);
        fill_rr(60, 170, W - 120, 110, 16, C_CARD, 255);
        draw_text_center(f_mid, m, W / 2, 200, C_RED, W - 130);
        return;
    }
    if (v_tex && v_have_frame) {
        double dar = (double)v_w * v_sar / (double)v_h;
        if (!v_fit) {                                   /* sigdir (siyah bantlar) */
            int dw = W, dh = (int)(W / dar);
            if (dh > H) { dh = H; dw = (int)(H * dar); }
            SDL_Rect dst = {(W - dw) / 2, (H - dh) / 2, dw, dh};
            SDL_RenderCopy(R, v_tex, NULL, &dst);
        } else {                                        /* doldur (kenarlar kirpilir) */
            double ta = (double)W / H;
            SDL_Rect src;
            int sw = (int)((double)v_h * ta / v_sar);
            if (sw <= v_w) { src.w = sw; src.h = v_h; src.x = (v_w - sw) / 2; src.y = 0; }
            else {
                int sh = (int)((double)v_w * v_sar / ta);
                src.w = v_w; src.h = sh; src.x = 0; src.y = (v_h - sh) / 2;
            }
            SDL_RenderCopy(R, v_tex, &src, NULL);
        }
    }
    Uint32 now = SDL_GetTicks();
    if (v_buffering) {
        const char *m = TX(X_BUFFERING);
        int w = text_w(f_small, m) + 44;
        fill_rr((W - w) / 2, H / 2 - 24, w, 40, 20, C_DARK, 190);
        draw_text_center(f_small, m, W / 2, H / 2 - 15, C_ONSEL, W - 80);
    } else if (v_paused && !v_scrub_on) {
        fill_circle(W / 2, H / 2 - 20, 42, C_DARK, 150);
        icon_pause(W / 2, H / 2 - 20, 16, C_ONSEL);
    }
    if (v_notice[0]) pill_l(14, 14, v_notice, C_DARK, C_ONSEL);
    if (now < v_osd_until || v_paused || v_buffering) {
        fill_rr(14, H - 100, W - 28, 88, 14, C_DARK, 190);
        draw_text(f_small, v_title, 30, H - 94, C_ONSEL, W - 60);
        double cur = v_scrub_on ? v_scrub_base + v_scrub_acc : v_get_clock();
        if (v_dur > 0 && cur > v_dur) cur = v_dur;
        int bx = 30, bw = W - 60, by = H - 62;
        fill_rr(bx, by, bw, 8, 4, C_VPILL, 255);
        if (v_dur > 0) {
            int fw = (int)(bw * (cur / v_dur));
            if (fw > 0) fill_rr(bx, by, fw < 8 ? 8 : fw, 8, 4, CC_VIDEO, 255);
            fill_circle(bx + fw, by + 4, 7, C_ONSEL, 255);
        }
        if (v_paused || v_buffering) icon_play(38, H - 34, 8, CC_VIDEO);
        else icon_pause(38, H - 34, 8, CC_VIDEO);
        char a[32], b[32], tm[80], p[64];
        fmt_time(a, sizeof a, cur);
        fmt_time(b, sizeof b, v_dur);
        snprintf(tm, sizeof tm, v_dur > 0 ? "%s / %s" : "%s", a, b);
        draw_text(f_small, tm, 58, H - 45, C_ONSEL, 220);
        int xr = W - 30;
        snprintf(p, sizeof p, "%s: %d", TX(X_DROPPED), v_dropped);
        if (v_scrub_on) {
            char q[32];
            fmt_time(q, sizeof q, fabs(v_scrub_acc));
            snprintf(p, sizeof p, "%s %c%s", TX(X_H_SEEK), v_scrub_acc < 0 ? '-' : '+', q);
            xr = pill(xr, H - 44, p, CC_VIDEO, C_ONSEL);
        } else {
            xr = pill(xr, H - 44, p, C_VPILL, C_VDIM);
            xr = pill(xr, H - 44, v_fit ? TX(X_FILL) : TX(X_FIT), C_VPILL, C_ONSEL);
            snprintf(p, sizeof p, "%s %d%%", TX(X_VOL), v_use_sysvol ? v_sysvol : v_vol);
            pill(xr, H - 44, p, C_VPILL, C_ONSEL);
        }
    }
}

/* ---------------------------------------------------------------- cizim: ekranlar */
#define ROW_H 52
#define HOME_H 52
#define LIST_Y 56

static int np_visible(void) { return playing() && (scr == S_HOME || scr == S_BROWSE); }

static int rows_visible(void) {
    if (scr == S_HOME) return nent > 0 ? nent : 1;
    int bottom = H;
    return (bottom - LIST_Y) / ROW_H;
}

static void list_clamp(void) {
    int rv = rows_visible();
    if (nent == 0) { sel = topi = 0; return; }
    if (sel < 0) sel = 0;
    if (sel >= nent) sel = nent - 1;
    if (sel < topi) topi = sel;
    if (sel >= topi + rv) topi = sel - rv + 1;
    if (topi < 0) topi = 0;
}

/* saat: "9:30 PM" */
static void clock_str(char *o, size_t n) {
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    int h = tmv.tm_hour % 12;
    if (h == 0) h = 12;
    snprintf(o, n, "%d:%02d %s", h, tmv.tm_min, tmv.tm_hour < 12 ? "AM" : "PM");
}

static void draw_header(const char *title, SDL_Color col) {
    (void)col;
    int ty = (55 - font_h(f_mid)) / 2;
    fill_grad(0, 0, W, 55, 0, C_HDR_T, C_HDR_B);
    fill(0, 55, W, 1, C_HDR_LN, 255);
    char tm[16];
    clock_str(tm, sizeof tm);
    draw_text(f_mid, tm, 16, ty, C_TEXT, 150);                       /* sol: saat */
    if (title && title[0]) draw_text_center(f_mid, title, W / 2, ty, C_TEXT, W - 260);
    int bp = batt_pct();                                             /* sag: pil + calma durumu */
    if (bp >= 0) icon_battery(W - 14, 28, bp);
    if (playing()) {
        if (a_paused) icon_pause(W - 92, 28, 9, C_ACC); else icon_play(W - 94, 28, 9, C_ACC);
    }
}

static void home_info(EType t, const char **title, const char **sub, SDL_Color *col) {
    switch (t) {
    case T_CAT_MUSIC: *title = TX(X_MUSIC);  *sub = TX(X_SUB_MUSIC);  *col = CC_MUSIC; break;
    case T_CAT_BOOKS: *title = TX(X_BOOKS);  *sub = TX(X_SUB_BOOKS);  *col = CC_BOOKS; break;
    case T_CAT_VIDEO: *title = TX(X_VIDEOS); *sub = TX(X_SUB_VIDEOS); *col = CC_VIDEO; break;
    case T_CAT_LANG:  *title = TX(X_LANGUAGE); *sub = lang == L_EN ? "English" : "Русский"; *col = CC_LANG; break;
    default:          *title = TX(X_HELP);   *sub = TX(X_SUB_HELP);   *col = CC_HELP; break;
    }
}

static void draw_home(void) {
    draw_bg();
    draw_header("mediabox", C_ACC);
    for (int i = 0; i < nent; i++) {
        int y = LIST_Y + i * HOME_H, on = i == sel;
        const char *title, *sub;
        SDL_Color col;
        home_info(ents[i].type, &title, &sub, &col);
        if (on) fill_grad(0, y, W, HOME_H, 0, C_SEL_T, C_SEL_B);
        else    fill(0, y + HOME_H - 1, W, 1, C_SEP, 255);
        draw_text(f_mid, title, 20, y + (HOME_H - font_h(f_mid)) / 2, on ? C_ONSEL : C_TEXT, W - 220);
        if (ents[i].type == T_CAT_LANG)
            draw_text_right(f_mid, sub, W - 20, y + (HOME_H - font_h(f_mid)) / 2, on ? C_SELDIM : C_DIM);
        else
            icon_chev(W - 24, y + HOME_H / 2, 7, on ? C_ONSEL : C_DIM);
    }
}

static void draw_browse(void) {
    draw_bg();
    char title[300];
    if (!cwd[0]) snprintf(title, sizeof title, "%s", cat == 0 ? TX(X_MUSIC) : cat == 1 ? TX(X_BOOKS) : TX(X_VIDEOS));
    else snprintf(title, sizeof title, "%s", base_name(cwd));
    draw_header(title, C_ACC);
    list_clamp();
    int rv = rows_visible();
    if (nent == 0) {
        draw_text(f_mid, msg[0] ? msg : TX(X_NO_FILES), 28, LIST_Y + 24, C_DIM, W - 56);
    }
    int rw = nent > rv ? W - 16 : W;                   /* kaydirma cubugu payi */
    for (int i = 0; i < rv && topi + i < nent; i++) {
        int idx = topi + i, on = idx == sel;
        int y = LIST_Y + i * ROW_H;
        if (on) fill_grad(0, y, rw, ROW_H, 0, C_SEL_T, C_SEL_B);
        else    fill(0, y + ROW_H - 1, rw, 1, C_SEP, 255);
        const char *label = ents[idx].name;
        if (!cwd[0] && ents[idx].type == T_DIR && nroots > 1)
            label = strncmp(ents[idx].path, "/media/external", 15) == 0 ? TX(X_EXTERNAL) : TX(X_INTERNAL);
        int lw = rw - 70;
        if (ents[idx].type == T_VID) {
            int sc = vprog_get(ents[idx].path);
            if (sc >= 10) {                                /* kaldigin yer */
                char tm[32];
                fmt_time(tm, sizeof tm, sc);
                draw_text_right(f_tiny, tm, rw - 20, y + (ROW_H - font_h(f_tiny)) / 2,
                                on ? C_SELDIM : CC_VIDEO);
                lw = rw - 150;
            }
        }
        draw_text(f_mid, label, 20, y + (ROW_H - font_h(f_mid)) / 2, on ? C_ONSEL : C_TEXT, lw);
        if (ents[idx].type == T_DIR) icon_chev(rw - 22, y + ROW_H / 2, 6, on ? C_ONSEL : C_DIM);
    }
    if (nent > rv) {                                  /* kaydirma cubugu */
        int th_ = rv * ROW_H, bh = th_ * rv / nent;
        if (bh < 18) bh = 18;
        int by = LIST_Y + (th_ - bh) * topi / (nent - rv);
        fill_rr(W - 11, LIST_Y, 6, th_, 3, C_PILL, 255);
        fill_rr(W - 11, by, 6, bh, 3, C_DIM, 255);
    }
}

static void draw_help(void) {
    draw_bg();
    draw_header(TX(X_HELP), CC_HELP);
    struct { int t, l1, l2; SDL_Color c; } sec[4] = {
        {X_HELP_MUSIC_T, X_HELP_MUSIC_1, X_HELP_MUSIC_2, CC_MUSIC},
        {X_HELP_VIDEO_T, X_HELP_VIDEO_1, X_HELP_VIDEO_2, CC_VIDEO},
        {X_HELP_BOOK_T,  X_HELP_BOOK_1,  X_HELP_BOOK_2,  CC_BOOKS},
        {X_HELP_DIR_T,   X_HELP_DIR_1,   X_HELP_DIR_2,   CC_LANG},
    };
    int y = 66;
    for (int i = 0; i < 4; i++) {
        draw_text(f_small, TX(sec[i].t), 20, y, C_ACC, W - 40);
        draw_text(f_tiny, TX(sec[i].l1), 20, y + 25, C_TEXT, W - 40);
        draw_text(f_tiny, TX(sec[i].l2), 20, y + 44, C_DIM, W - 40);
        fill(0, y + 69, W, 1, C_SEP, 255);
        y += 76;
    }
    draw_text(f_tiny, TX(X_HELP_LANG), 20, y + 2, C_AMB, W - 40);
}

/* ---------------------------------------------------------------- kapak resmi */
/* Once MP3 icindeki ID3v2 etiketi (APIC / PIC), yoksa sarki klasorundeki cover.jpg / folder.jpg.
 * JPEG/PNG cozumu MuPDF ile yapilir (zaten bagli), resim en fazla COVER_MAX px'e kucultulur. */
#define COVER_MAX 320
#define MD_N 256
static char md_title[MD_N], md_artist[MD_N], md_album[MD_N];   /* ID3: baslik / sanatci / album */
static SDL_Texture *cv_tex;
static int cv_w, cv_h;
static char cv_for[MAXP];

static void cover_free(void) {
    if (cv_tex) { SDL_DestroyTexture(cv_tex); cv_tex = NULL; }
    cv_w = cv_h = 0;
}

static unsigned id3_syncsafe(const unsigned char *p) {
    return ((unsigned)(p[0] & 0x7f) << 21) | ((unsigned)(p[1] & 0x7f) << 14) |
           ((unsigned)(p[2] & 0x7f) << 7) | (unsigned)(p[3] & 0x7f);
}

/* "unsynchronisation": FF 00 -> FF (yerinde); yeni uzunlugu dondurur */
static size_t id3_unsync(unsigned char *b, size_t n) {
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        b[j++] = b[i];
        if (b[i] == 0xFF && i + 1 < n && b[i + 1] == 0x00) i++;
    }
    return j;
}

/* APIC (v2.3/2.4) veya PIC (v2.2) govdesinden resim baytlarini ayir */
static int id3_pic_payload(const unsigned char *p, size_t len, int v2,
                           const unsigned char **img, size_t *imglen, int *ptype) {
    if (len < 6) return 0;
    int enc = p[0];
    size_t i = 1;
    if (v2) i = 4;                                          /* 3 baytlik resim bicimi */
    else { while (i < len && p[i]) i++; i++; }              /* MIME turu */
    if (i >= len) return 0;
    *ptype = p[i++];
    if (enc == 1 || enc == 2) {                             /* UTF-16 aciklama */
        while (i + 1 < len && !(p[i] == 0 && p[i + 1] == 0)) i += 2;
        i += 2;
    } else {
        while (i < len && p[i]) i++;
        i++;
    }
    if (i >= len) return 0;
    *img = p + i;
    *imglen = len - i;
    return 1;
}

/* ID3v2 etiketini okur; kapak bulunursa tamponu dondurur (free() edilmeli); resim bilgisi img ve imglen icine yazilir */
/* ID3 metin kadrini (ilk bayt = kodlama) UTF-8'e cevir; birden cok deger varsa ilki */
static void id3_text(const unsigned char *p, size_t len, char *out, size_t cap) {
    out[0] = 0;
    if (len < 2 || cap < 8) return;
    int enc = p[0];
    p++; len--;
    size_t o = 0;
    if (enc == 0 || enc == 3) {                             /* ISO-8859-1 / UTF-8 */
        for (size_t i = 0; i < len && p[i]; i++) {
            if (enc == 0) o = put_utf8(out, cap, o, p[i]);
            else if (o + 1 < cap) out[o++] = (char)p[i];
        }
    } else {                                                /* UTF-16 (BOM'lu) / UTF-16BE */
        int be = enc == 2;
        size_t i = 0;
        if (enc == 1 && len >= 2) {
            if (p[0] == 0xFF && p[1] == 0xFE) { be = 0; i = 2; }
            else if (p[0] == 0xFE && p[1] == 0xFF) { be = 1; i = 2; }
        }
        for (; i + 1 < len; i += 2) {
            unsigned u = be ? (((unsigned)p[i] << 8) | p[i + 1]) : (((unsigned)p[i + 1] << 8) | p[i]);
            if (u == 0) break;
            if (u >= 0xD800 && u < 0xDC00 && i + 3 < len) {
                unsigned u2 = be ? (((unsigned)p[i + 2] << 8) | p[i + 3]) : (((unsigned)p[i + 3] << 8) | p[i + 2]);
                if (u2 >= 0xDC00 && u2 < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (u2 - 0xDC00); i += 2; }
            }
            o = put_utf8(out, cap, o, u);
        }
    }
    out[o] = 0;
    while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '\r' || out[o - 1] == '\n')) out[--o] = 0;
}

/* ID3v1 (dosya sonundaki 128 bayt): baslik / sanatci / album */
static void id3v1_field(const unsigned char *p, char *out, size_t cap) {
    size_t n = 30;
    while (n > 0 && (p[n - 1] == 0 || p[n - 1] == ' ')) n--;
    size_t o = 0;
    for (size_t i = 0; i < n && p[i]; i++) o = put_utf8(out, cap, o, p[i]);
    out[o] = 0;
}

static void id3v1_read(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return;
    unsigned char t[128];
    if (fseek(f, -128, SEEK_END) == 0 && fread(t, 1, 128, f) == 128 && memcmp(t, "TAG", 3) == 0) {
        id3v1_field(t + 3, md_title, MD_N);
        id3v1_field(t + 33, md_artist, MD_N);
        id3v1_field(t + 63, md_album, MD_N);
    }
    fclose(f);
}

static unsigned char *id3_cover(const char *path, const unsigned char **img, size_t *imglen) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    unsigned char h[10];
    if (fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3) != 0 || h[3] < 2 || h[3] > 4) { fclose(f); return NULL; }
    int ver = h[3];
    size_t tsz = id3_syncsafe(h + 6);
    if (tsz < 10 || tsz > 16u * 1024 * 1024) { fclose(f); return NULL; }
    unsigned char *b = (unsigned char *)malloc(tsz);
    if (!b) { fclose(f); return NULL; }
    size_t got = fread(b, 1, tsz, f);
    fclose(f);
    tsz = got;
    if ((h[5] & 0x80) && ver < 4) tsz = id3_unsync(b, tsz);

    size_t pos = 0;
    if ((h[5] & 0x40) && ver >= 3) {                        /* genisletilmis baslik */
        if (tsz < 4) { free(b); return NULL; }
        pos = ver == 4 ? id3_syncsafe(b)
                       : ((((size_t)b[0] << 24) | ((size_t)b[1] << 16) | ((size_t)b[2] << 8) | b[3]) + 4);
    }
    int v2 = ver == 2;
    size_t hdr = v2 ? 6 : 10;
    const unsigned char *best = NULL;
    size_t bestlen = 0;
    int bestt = -1;
    while (pos + hdr <= tsz && b[pos]) {
        size_t sz;
        if (v2) sz = ((size_t)b[pos + 3] << 16) | ((size_t)b[pos + 4] << 8) | b[pos + 5];
        else if (ver == 4) sz = id3_syncsafe(b + pos + 4);
        else sz = ((size_t)b[pos + 4] << 24) | ((size_t)b[pos + 5] << 16) | ((size_t)b[pos + 6] << 8) | b[pos + 7];
        if (sz > tsz - pos - hdr) break;
        unsigned char *pd = b + pos + hdr;
        size_t plen = sz;
        const unsigned char *id = b + pos;
        int is_pic = v2 ? memcmp(id, "PIC", 3) == 0 : memcmp(id, "APIC", 4) == 0;
        int kind = 0;                                       /* 1 baslik, 2 sanatci, 3 album */
        if (v2) kind = !memcmp(id, "TT2", 3) ? 1 : !memcmp(id, "TP1", 3) ? 2 : !memcmp(id, "TAL", 3) ? 3 : 0;
        else    kind = !memcmp(id, "TIT2", 4) ? 1 : !memcmp(id, "TPE1", 4) ? 2 : !memcmp(id, "TALB", 4) ? 3 : 0;
        int skip = 0;
        if ((is_pic || kind) && !v2) {
            unsigned char fl = b[pos + 9];
            if (ver == 3) {
                if (fl & 0xC0) skip = 1;                    /* sikistirilmis / sifreli */
                else if ((fl & 0x20) && plen > 1) { pd++; plen--; }
            } else {
                if (fl & 0x0C) skip = 1;
                else {
                    if ((fl & 0x40) && plen > 1) { pd++; plen--; }
                    if ((fl & 0x01) && plen > 4) { pd += 4; plen -= 4; }
                    if (fl & 0x02) plen = id3_unsync(pd, plen);
                }
            }
        }
        if (kind && !skip) {
            char *dst = kind == 1 ? md_title : kind == 2 ? md_artist : md_album;
            if (!dst[0]) id3_text(pd, plen, dst, MD_N);
        }
        if (is_pic && !skip) {
            const unsigned char *im;
            size_t il;
            int t;
            if (id3_pic_payload(pd, plen, v2, &im, &il, &t) && il > 16 && (!best || (t == 3 && bestt != 3))) {
                best = im; bestlen = il; bestt = t;
            }
        }
        pos += hdr + sz;
    }
    if (!best) { free(b); return NULL; }
    *img = best;
    *imglen = bestlen;
    return b;
}

static unsigned char *read_whole(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 16 || sz > 16L * 1024 * 1024) { fclose(f); return NULL; }
    unsigned char *b = (unsigned char *)malloc((size_t)sz);
    if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); b = NULL; }
    fclose(f);
    if (b) *n = (size_t)sz;
    return b;
}

/* sarkinin klasorunde cover.jpg / folder.jpg vb. */
static unsigned char *folder_cover(const char *track, size_t *n) {
    static const char *const names[] = {
        "cover.jpg", "folder.jpg", "front.jpg", "album.jpg", "cover.jpeg", "cover.png", "folder.png",
        "front.png", "Cover.jpg", "Folder.jpg", "Front.jpg", "Cover.png", "Folder.png", NULL };
    char dir[MAXP], p[MAXP + 32];
    snprintf(dir, sizeof dir, "%s", track);
    char *sl = strrchr(dir, '/');
    if (!sl) return NULL;
    *sl = 0;
    for (int i = 0; names[i]; i++) {
        snprintf(p, sizeof p, "%s/%s", dir, names[i]);
        unsigned char *b = read_whole(p, n);
        if (b) return b;
    }
    return NULL;
}

/* JPEG/PNG baytlarindan (en fazla COVER_MAX px) SDL dokusu uret */
static SDL_Texture *cover_texture(const unsigned char *data, size_t n, int *ow, int *oh) {
    fz_context *cx = fz_new_context(NULL, NULL, 8 * 1024 * 1024);
    if (!cx) return NULL;
    fz_buffer *buf = NULL;
    fz_image *img = NULL;
    fz_pixmap *pix = NULL, *rgb = NULL;
    SDL_Texture *tex = NULL;
    int w = 0, h = 0;
    fz_var(buf); fz_var(img); fz_var(pix); fz_var(rgb); fz_var(tex); fz_var(w); fz_var(h);

    fz_try(cx) {
        buf = fz_new_buffer_from_copied_data(cx, data, n);
        img = fz_new_image_from_buffer(cx, buf);
        fz_matrix m = fz_scale(COVER_MAX, COVER_MAX);       /* buyuk JPEG'leri daha kucuk cozmek icin ipucu */
        int iw = 0, ih = 0;
        pix = fz_get_pixmap_from_image(cx, img, NULL, &m, &iw, &ih);
        rgb = fz_convert_pixmap(cx, pix, fz_device_rgb(cx), NULL, NULL, fz_default_color_params, 0);

        int sw = fz_pixmap_width(cx, rgb), sh = fz_pixmap_height(cx, rgb);
        int st = fz_pixmap_stride(cx, rgb), nc = fz_pixmap_components(cx, rgb);
        const unsigned char *sm = fz_pixmap_samples(cx, rgb);
        if (sw < 1 || sh < 1 || nc < 3 || !sm) fz_throw(cx, FZ_ERROR_GENERIC, "kapak");

        int dw = sw, dh = sh;
        if (sw > COVER_MAX || sh > COVER_MAX) {
            if (sw >= sh) { dw = COVER_MAX; dh = (int)((long)sh * COVER_MAX / sw); }
            else          { dh = COVER_MAX; dw = (int)((long)sw * COVER_MAX / sh); }
            if (dw < 1) dw = 1;
            if (dh < 1) dh = 1;
        }
        Uint32 *out = (Uint32 *)malloc((size_t)dw * (size_t)dh * 4);
        if (!out) fz_throw(cx, FZ_ERROR_GENERIC, "bellek");
        for (int dy = 0; dy < dh; dy++) {                   /* alan ortalamasi ile kucultme */
            int y0 = (int)((long)dy * sh / dh), y1 = (int)((long)(dy + 1) * sh / dh);
            if (y1 <= y0) y1 = y0 + 1;
            for (int dx = 0; dx < dw; dx++) {
                int x0 = (int)((long)dx * sw / dw), x1 = (int)((long)(dx + 1) * sw / dw);
                if (x1 <= x0) x1 = x0 + 1;
                unsigned long r = 0, g = 0, b = 0, cnt = 0;
                for (int y = y0; y < y1; y++) {
                    const unsigned char *row = sm + (size_t)y * (size_t)st;
                    for (int x = x0; x < x1; x++) {
                        const unsigned char *px_ = row + (size_t)x * (size_t)nc;
                        r += px_[0]; g += px_[1]; b += px_[2]; cnt++;
                    }
                }
                out[(size_t)dy * (size_t)dw + (size_t)dx] =
                    0xFF000000u | ((Uint32)(r / cnt) << 16) | ((Uint32)(g / cnt) << 8) | (Uint32)(b / cnt);
            }
        }
        tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, dw, dh);
        if (tex) SDL_UpdateTexture(tex, NULL, out, dw * 4);
        free(out);
        w = dw; h = dh;
    }
    fz_always(cx) {
        fz_drop_pixmap(cx, rgb);
        fz_drop_pixmap(cx, pix);
        fz_drop_image(cx, img);
        fz_drop_buffer(cx, buf);
    }
    fz_catch(cx) {
        if (tex) { SDL_DestroyTexture(tex); tex = NULL; }
    }
    fz_drop_context(cx);
    if (tex) { *ow = w; *oh = h; }
    return tex;
}

/* calan sarki degistiyse kapagi yeniden yukle */
static void cover_update(const char *path) {
    if (strcmp(cv_for, path) == 0) return;
    snprintf(cv_for, sizeof cv_for, "%s", path);
    cover_free();
    md_title[0] = md_artist[0] = md_album[0] = 0;
    const unsigned char *img = NULL;
    size_t n = 0;
    unsigned char *base = id3_cover(path, &img, &n);
    if (base) { cv_tex = cover_texture(img, n, &cv_w, &cv_h); free(base); }
    if (!md_title[0] && !md_artist[0] && !md_album[0]) id3v1_read(path);
    if (!cv_tex) {
        base = folder_cover(path, &n);
        if (base) { cv_tex = cover_texture(base, n, &cv_w, &cv_h); free(base); }
    }
}

static void draw_player(void) {
    draw_bg();
    draw_header("", CC_MUSIC);
    if (!pl_n || !playing()) {
        draw_text_center(f_mid, play_err[0] ? play_err : TX(X_NOTHING), W / 2, 200, C_DIM, W - 60);
        return;
    }
    cover_update(pl[pl_i]);

    /* solda buyuk kare kapak */
    const int ax = 26, ay = 94, as = 288;
    if (cv_tex) {
        float sc = fminf((float)as / (float)cv_w, (float)as / (float)cv_h);
        int rw = (int)((float)cv_w * sc), rh = (int)((float)cv_h * sc);
        fill(ax, ay, as, as, C_ART2, 255);
        SDL_Rect dst = { ax + (as - rw) / 2, ay + (as - rh) / 2, rw, rh };
        SDL_RenderCopy(R, cv_tex, NULL, &dst);
    } else {
        fill_grad(ax, ay, as, as, 0, (SDL_Color){146, 150, 150, 255}, (SDL_Color){162, 166, 166, 255});
        icon_note(ax + as / 2 + 5, ay + as / 2 + 6, 90, (SDL_Color){110, 114, 114, 255});   /* golge */
        icon_note(ax + as / 2, ay + as / 2, 90, C_ONSEL);
    }
    fill(ax - 1, ay - 1, as + 2, 1, C_ART1, 255);                  /* ince cerceve */
    fill(ax - 1, ay + as, as + 2, 1, C_ART1, 255);
    fill(ax - 1, ay, 1, as, C_ART1, 255);
    fill(ax + as, ay, 1, as, C_ART1, 255);

    /* sagda: baslik / sanatci / album / "N of M" */
    int tx = ax + as + 22, tw = W - tx - 12;
    char t[300];
    if (md_title[0]) snprintf(t, sizeof t, "%s", md_title);
    else title_from_path(pl[pl_i], t, sizeof t);
    TTF_Font *tfont = text_w(f_big, t) > tw ? f_mid : f_big;   /* sigmazsa kucuk punto */
    draw_text(tfont, t, tx, ay + (tfont == f_big ? 9 : 14), C_TEXT, tw);
    char dir[MAXP];
    snprintf(dir, sizeof dir, "%s", pl[pl_i]);
    char *sl = strrchr(dir, '/'); if (sl) *sl = 0;
    if (md_artist[0]) draw_text(f_mid, md_artist, tx, ay + 55, C_DIM, tw);
    draw_text(f_mid, md_album[0] ? md_album : base_name(dir), tx, ay + 89, C_DIM, tw);
    char info[64];
    snprintf(info, sizeof info, TX(X_N_OF), pl_i + 1, pl_n);
    draw_text(f_small, info, tx, ay + 162, C_DIM, 0);

    char st[96];                                        /* shuffle / repeat: yalnizca acikken */
    int sy = ay + 214;
    if (shuffle) {
        snprintf(st, sizeof st, "%s: %s", TX(X_SHUFFLE), TX(X_ON));
        draw_text(f_small, st, tx, sy, C_ACC, tw);
        sy += 28;
    }
    if (repeat_mode) {
        snprintf(st, sizeof st, "%s: %s", TX(X_REPEAT), repeat_mode == 1 ? TX(X_LIST) : TX(X_ONE));
        draw_text(f_small, st, tx, sy, C_ACC, tw);
    }

    /* altta: gecen sure | ilerleme cubugu | kalan sure */
    double el = elapsed_sec();
    double tot = total_frames ? (double)total_frames / (double)rate : 0;
    int by = ay + as + 20, bh = 26;
    int bx = 110, bw = W - 220;
    char a[32], b[32];
    fmt_time(a, sizeof a, el);
    draw_text(f_mid, a, ax, by + (bh - font_h(f_mid)) / 2, C_TEXT, 0);
    fill(bx - 1, by - 1, bw + 2, bh + 2, C_HDR_LN, 255);
    fill_grad(bx, by, bw, bh, 0, C_ART1, C_CARD);
    if (tot > 0) {
        double fr = el / tot; if (fr > 1) fr = 1;
        int fw = (int)(bw * fr);
        if (fw > 0) {
            fill_grad(bx, by, fw, bh, 0, C_SEL_T, C_SEL_B);
            fill(bx, by + 1, fw, 1, C_ONSEL, 90);       /* parlak ust cizgi */
        }
        fmt_time(b, sizeof b, tot > el ? tot - el : 0);
        char r[40];
        snprintf(r, sizeof r, "-%s", b);
        draw_text_right(f_mid, r, W - 24, by + (bh - font_h(f_mid)) / 2, C_TEXT);
    }
}

static void draw_screen(void) {
    switch (scr) {
    case S_HOME:   draw_home(); break;
    case S_BROWSE: draw_browse(); break;
    case S_HELP:   draw_help(); break;
    case S_PLAYER: draw_player(); break;
    case S_READER: reader_draw(); break;
    case S_VIDEO:  v_draw(); break;
    }
}

/* ---------------------------------------------------------------- girdi */
static Screen player_from = S_BROWSE;      /* oynaticiya hangi ekrandan girildi (B/Select oraya doner) */

static void list_move(int d) {
    if (nent == 0) return;
    sel += d;
    if (sel < 0) sel = nent - 1;
    if (sel >= nent) sel = 0;
}

static void list_activate(void) {
    if (nent == 0) return;
    Entry *e = &ents[sel];
    if (scr == S_HOME) home_sel = sel;
    switch (e->type) {
    case T_CAT_MUSIC: open_category(0); break;
    case T_CAT_BOOKS: open_category(1); break;
    case T_CAT_VIDEO: open_category(2); break;
    case T_CAT_LANG: lang_toggle(); break;
    case T_CAT_HELP: scr = S_HELP; break;
    case T_VID: v_open(e->path); break;
    case T_DIR: { char p[MAXP]; snprintf(p, sizeof p, "%s", e->path); enter_dir(p); break; }
    case T_MP3: playlist_from_browser(sel); if (playing() || play_err[0]) { player_from = S_BROWSE; scr = S_PLAYER; } break;
    case T_PDF: { char p[MAXP]; snprintf(p, sizeof p, "%s", e->path); reader_open(p); break; }
    }
}

static void handle_key(Key k) {
    dirty = 1;
    if (scr == S_HELP) { if (k == K_B || k == K_A || k == K_START) scr = S_HOME; return; }
    if (scr == S_READER) { reader_key(k); return; }
    if (scr == S_VIDEO) { v_key(k); return; }
    if (scr == S_PLAYER) {
        switch (k) {
        case K_A: case K_START:
            if (adev) { a_paused = !a_paused; SDL_PauseAudioDevice(adev, a_paused); }
            break;
        case K_LEFT:  seek_rel(-10); break;
        case K_RIGHT: seek_rel(10); break;
        case K_L:
            if (elapsed_sec() > 3) seek_rel(-1e9); else track_step(-1, 0);
            break;
        case K_R: track_step(1, 0); break;
        case K_X: shuffle = !shuffle; break;
        case K_Y: repeat_mode = (repeat_mode + 1) % 3; break;
        case K_SELECT: track_close(); pl_free(); scr = player_from; break;
        case K_B: scr = player_from; break;
        default: break;
        }
        return;
    }
    /* S_HOME / S_BROWSE */
    switch (k) {
    case K_UP: list_move(-1); break;
    case K_DOWN: list_move(1); break;
    case K_L: case K_LEFT:  if (k == K_L) { sel -= rows_visible(); if (sel < 0) sel = 0; } break;
    case K_R: case K_RIGHT: if (k == K_R) { sel += rows_visible(); if (sel >= nent) sel = nent - 1; if (sel < 0) sel = 0; } break;
    case K_A: list_activate(); break;
    case K_B: if (scr == S_HOME) running = 0; else go_up(); break;
    case K_START: if (playing() || pl_n) { player_from = scr; scr = S_PLAYER; } break;
    case K_Y: if (scr == S_HOME) lang_toggle(); break;
    default: break;
    }
}

static int read_dirs(void) {
    if (!pad) return 0;
    int m = 0;
    int ax = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
    int ay = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP))    m |= 1;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN))  m |= 2;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT))  m |= 4;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) m |= 8;
    if (abs(ax) > 16000 || abs(ay) > 16000) {
        if (abs(ax) >= abs(ay)) m |= ax < 0 ? 4 : 8;
        else m |= ay < 0 ? 1 : 2;
    }
    return m;
}

static void fire_dirs(int m) {
    if (m & 1) handle_key(K_UP);
    if (m & 2) handle_key(K_DOWN);
    if (m & 4) handle_key(K_LEFT);
    if (m & 8) handle_key(K_RIGHT);
}

static void open_pad(void) {
    if (pad) return;
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i)) { pad = SDL_GameControllerOpen(i); if (pad) break; }
}

static void handle_event(const SDL_Event *ev) {
    switch (ev->type) {
    case SDL_QUIT: running = 0; break;
    case SDL_CONTROLLERDEVICEADDED: open_pad(); break;
    case SDL_CONTROLLERDEVICEREMOVED:
        if (pad && !SDL_GameControllerGetAttached(pad)) { SDL_GameControllerClose(pad); pad = NULL; }
        break;
    case SDL_CONTROLLERBUTTONDOWN:
        switch (ev->cbutton.button) {
        case SDL_CONTROLLER_BUTTON_A: handle_key(K_A); break;
        case SDL_CONTROLLER_BUTTON_B: handle_key(K_B); break;
        case SDL_CONTROLLER_BUTTON_X: handle_key(K_X); break;
        case SDL_CONTROLLER_BUTTON_Y: handle_key(K_Y); break;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: handle_key(K_L); break;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: handle_key(K_R); break;
        case SDL_CONTROLLER_BUTTON_START: handle_key(K_START); break;
        case SDL_CONTROLLER_BUTTON_BACK: handle_key(K_SELECT); break;
        default: break;
        }
        break;
    case SDL_CONTROLLERAXISMOTION:
        if (ev->caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT && ev->caxis.value > 16000) handle_key(K_L2);
        if (ev->caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT && ev->caxis.value > 16000) handle_key(K_R2);
        break;
    case SDL_KEYDOWN:               /* klavye (test icin) */
        switch (ev->key.keysym.sym) {
        case SDLK_UP: handle_key(K_UP); break;
        case SDLK_DOWN: handle_key(K_DOWN); break;
        case SDLK_LEFT: handle_key(K_LEFT); break;
        case SDLK_RIGHT: handle_key(K_RIGHT); break;
        case SDLK_RETURN: handle_key(K_A); break;
        case SDLK_ESCAPE: handle_key(K_B); break;
        default: break;
        }
        break;
    default: break;
    }
}

/* ---------------------------------------------------------------- main */
int main(void) {
    srand((unsigned)time(NULL));
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_AUDIO) != 0) {
        /* ses olmadan da acilabilsin */
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
            fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
            return 1;
        }
    }
    TTF_Init();
    win = SDL_CreateWindow("mediabox", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, W, H, 0);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
    R = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!R) R = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!R) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); return 1; }
    SDL_RenderSetLogicalSize(R, W, H);
    bg_init();
    SDL_ShowCursor(SDL_DISABLE);

    SDL_GameControllerAddMapping(PAD_MAP);
    open_pad();

    const char *ff = access(FONT_MAIN, R_OK) == 0 ? FONT_MAIN : FONT_ALT;
    f_big   = TTF_OpenFont(ff, 30);
    f_mid   = TTF_OpenFont(ff, 22);
    f_small = TTF_OpenFont(ff, 18);
    f_tiny  = TTF_OpenFont(ff, 14);
    if (!f_big || !f_mid || !f_small || !f_tiny) { fprintf(stderr, "font yuklenemedi: %s\n", ff); return 1; }

    prog_load();
    settings_load();
    vprog_load();
    show_home();

    int held = 0;
    Uint32 next_rep = 0, last_tick = 0;
    while (running) {
        SDL_Event ev;
        int timeout = scr == S_VIDEO ? 5 : (held ? 20 : 250);
        if (SDL_WaitEventTimeout(&ev, timeout)) {
            do handle_event(&ev); while (SDL_PollEvent(&ev));
        }
        Uint32 now = SDL_GetTicks();
        int m = read_dirs();
        int fresh = m & ~held;
        if (fresh) { fire_dirs(fresh); next_rep = now + 350; }
        else if (m && now >= next_rep) { fire_dirs(m); next_rep = now + 85; }
        held = m;

        if (scr == S_VIDEO) v_tick();
        if (a_ended) {
            a_ended = 0;
            track_step(1, 1);
            dirty = 1;
        }
        if (playing() && (scr == S_PLAYER || np_visible()) && now - last_tick >= 500) {
            last_tick = now;
            dirty = 1;
        }
        {
            static long last_min = -1;
            long mnow = (long)(time(NULL) / 60);
            if (mnow != last_min) {
                last_min = mnow;
                if (scr != S_VIDEO && scr != S_READER) dirty = 1;
            }
        }
        if (dirty) {
            dirty = 0;
            draw_screen();
            SDL_RenderPresent(R);
        }
    }

    if (scr == S_VIDEO && v_open_ok) v_save_pos();
    v_close();
    track_close();
    pl_free();
    reader_close();
    free(ents);
    if (pad) SDL_GameControllerClose(pad);
    tc_free();
    if (bg_tex) SDL_DestroyTexture(bg_tex);
    TTF_CloseFont(f_big); TTF_CloseFont(f_mid); TTF_CloseFont(f_small); TTF_CloseFont(f_tiny);
    TTF_Quit();
    SDL_DestroyRenderer(R);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
