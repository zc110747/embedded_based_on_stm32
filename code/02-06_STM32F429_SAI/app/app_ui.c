/**
 ******************************************************************************
 * @file    app_ui.c
 * @brief   Text-only screen: track name, playback state, key hints.
 *
 *  800x480 panel, ASCII bitmap fonts straight from bsp/lcd_ascii_font.c:
 *
 *      +---------------------------------------------------+
 *      |  MUSIC PLAYER                                     |
 *      |  -------------------------------------------------|
 *      |  FILE: 01-song.mp3                                |
 *      |  STATE: PLAYING    00:12 / 03:45                  |
 *      |  TRACK: 1/12    FILES: 15    MP3 44100 Hz 16 bit  |
 *      |  -------------------------------------------------|
 *      |                                                   |
 *      |  KEY0: NEXT        KEY2: PREV                     |
 *      |  KEY_UP: PLAY / PAUSE                             |
 *      |  SD: 0:/MUSIC     .wav / .mp3                     |
 *      +---------------------------------------------------+
 *
 *  No widget library and no frame buffer: every line is erased with
 *  lcd_fill_rect() and redrawn with lcd_text_draw(), and only lines whose text
 *  actually changed are touched, so the polled FMC panel is written a few
 *  times per track change instead of once per frame.
 *
 *  The track name is compared as a string, not as a playlist index: the first
 *  track is index 0, which is exactly what a zero-initialised cache holds, so
 *  an index-only comparison would skip the very first redraw and the player
 *  would boot showing an empty name line.
 ******************************************************************************
 */
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "app_ui.h"
#include "audio_player.h"
#include "bsp_key.h"
#include "bsp_lcd.h"
#include "lcd_fonts.h"
#include "log.h"

#define UI_TASK_STACK 512U
#define UI_TASK_PRIO (tskIDLE_PRIORITY + 2)
#define UI_PERIOD_MS 20U

/* Minimal dark palette: black background, light grey text, one dim tone. */
#define UI_BG LCD_BLACK
#define UI_FG 0xE71CU  /* light grey  */
#define UI_DIM 0x8C71U /* medium grey */
#define UI_RULE 0x2A2DU

/* Left margin and the width used when erasing a line. */
#define UI_X 40
#define UI_LINE_W (LCD_WIDTH - (2 * UI_X))

/* Baselines of the fixed rows. */
#define UI_Y_TITLE 40
#define UI_Y_RULE1 100
#define UI_Y_NAME 130
#define UI_Y_STATE 180
#define UI_Y_TRACK 230
#define UI_Y_RULE2 290
#define UI_Y_KEY1 340
#define UI_Y_KEY2 390
#define UI_Y_FOOT 430

/* Longest string a dynamic line can hold (fits 60 cells of the 12 px font). */
#define UI_LINE_MAX 64U
/* Characters of the track name that still fit next to the "FILE: " prefix. */
#define UI_NAME_MAX 54

static char s_shown_name[UI_LINE_MAX];
static char s_shown_state[UI_LINE_MAX];
static char s_shown_track[UI_LINE_MAX];

/* -------------------------------------------------------------------------- */
/* Helpers                                                                    */
/* -------------------------------------------------------------------------- */
static void ui_draw_line(uint16_t y, const FONT_T *font, uint16_t color, const char *text)
{
    lcd_fill_rect(UI_X, y, UI_LINE_W, font->height, UI_BG);
    lcd_text_draw(UI_X, y, text, font, color, UI_BG);
}

/**
 * @brief  Redraw one dynamic line, but only when its text actually changed.
 *         @p cache holds the text currently on the panel.
 */
static void ui_update_line(uint16_t y, const FONT_T *font, uint16_t color,
                           const char *text, char *cache)
{
    if (strcmp(text, cache) == 0)
    {
        return;
    }
    ui_draw_line(y, font, color, text);
    (void)snprintf(cache, UI_LINE_MAX, "%s", text);
}

static const char *state_text(AUDIO_STATE_T state)
{
    switch (state)
    {
    case AUDIO_STATE_PLAYING:
        return "PLAYING";
    case AUDIO_STATE_PAUSED:
        return "PAUSED";
    case AUDIO_STATE_ERROR:
        return "NO CARD / NO MUSIC";
    default:
        return "IDLE";
    }
}

static void ui_format_mmss(char *out, uint32_t out_size, uint32_t seconds)
{
    (void)snprintf(out, out_size, "%02lu:%02lu",
                   (unsigned long)(seconds / 60U), (unsigned long)(seconds % 60U));
}

/* -------------------------------------------------------------------------- */
/* Refresh                                                                    */
/* -------------------------------------------------------------------------- */
static void ui_refresh(void)
{
    const AUDIO_STATUS_T *status = audio_player_status();
    char                  line[UI_LINE_MAX];
    char                  elapsed[12];
    char                  total[12];

    /* FILE: the name is clipped to what fits in one line (the panel is
     * 800 px wide, the 12 px font leaves 60 cells) instead of being wrapped. */
    (void)snprintf(line, sizeof(line), "FILE: %.*s", UI_NAME_MAX,
                   (status->name[0] != '\0') ? status->name : "--");
    ui_update_line(UI_Y_NAME, &ascii_font24, UI_FG, line, s_shown_name);

    /* STATE + position */
    ui_format_mmss(elapsed, sizeof(elapsed), status->current_seconds);
    ui_format_mmss(total, sizeof(total), status->total_seconds);
    (void)snprintf(line, sizeof(line), "STATE: %s    %s / %s",
                   state_text(status->state), elapsed, total);
    ui_update_line(UI_Y_STATE, &ascii_font24, UI_FG, line, s_shown_state);

    /* TRACK + folder inventory + stream format */
    if (status->track >= 0)
    {
        (void)snprintf(line, sizeof(line), "TRACK: %d/%u    FILES: %u    %s %u Hz %u bit",
                       (int)status->track + 1,
                       (unsigned)status->track_count,
                       (unsigned)status->dir_files,
                       (status->is_mp3 != 0U) ? "MP3" : "WAV",
                       (unsigned)status->sample_rate,
                       (unsigned)status->bits_per_sample);
    }
    else
    {
        (void)snprintf(line, sizeof(line), "TRACK: -/%u    FILES: %u",
                       (unsigned)status->track_count,
                       (unsigned)status->dir_files);
    }
    ui_update_line(UI_Y_TRACK, &ascii_font24, UI_DIM, line, s_shown_track);
}

/* -------------------------------------------------------------------------- */
/* Task                                                                       */
/* -------------------------------------------------------------------------- */
static void ui_task(void *arg)
{
    (void)arg;

    for (;;)
    {
        switch (bsp_key_scan())
        {
        case BSP_KEY_EVENT_PLAY_PAUSE:
            audio_player_toggle_pause();
            break;
        case BSP_KEY_EVENT_NEXT:
            audio_player_next();
            break;
        case BSP_KEY_EVENT_PREV:
            audio_player_prev();
            break;
        default:
            break;
        }

        ui_refresh();
        vTaskDelay(pdMS_TO_TICKS(UI_PERIOD_MS));
    }
}

/* -------------------------------------------------------------------------- */
/* Public API                                                                 */
/* -------------------------------------------------------------------------- */
void app_ui_init(void)
{
    /* Everything that never changes is painted once here. */
    lcd_driver_clear(UI_BG);

    lcd_text_draw(UI_X, UI_Y_TITLE, "MUSIC PLAYER", &ascii_font32, UI_FG, UI_BG);

    lcd_fill_rect(UI_X, UI_Y_RULE1, UI_LINE_W, 2U, UI_RULE);
    lcd_fill_rect(UI_X, UI_Y_RULE2, UI_LINE_W, 2U, UI_RULE);

    lcd_text_draw(UI_X, UI_Y_KEY1, "KEY0: NEXT        KEY2: PREV", &ascii_font24, UI_FG, UI_BG);
    lcd_text_draw(UI_X, UI_Y_KEY2, "KEY_UP: PLAY / PAUSE", &ascii_font24, UI_FG, UI_BG);
    lcd_text_draw(UI_X, UI_Y_FOOT, "SD: 0:/MUSIC     .wav / .mp3", &ascii_font16, UI_DIM, UI_BG);

    /* Force the first ui_refresh() to paint every dynamic line. */
    s_shown_name[0]  = '\0';
    s_shown_state[0] = '\0';
    s_shown_track[0] = '\0';

    PRINT_LOG("[UI  ] text screen up (%ux%u)\r\n",
              (unsigned)LCD_WIDTH, (unsigned)LCD_HEIGHT);
}

void app_ui_start(void)
{
    (void)xTaskCreate(ui_task, "ui", UI_TASK_STACK, NULL, UI_TASK_PRIO, NULL);
}
