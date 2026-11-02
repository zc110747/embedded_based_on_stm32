/**
 ******************************************************************************
 * @file    app_ui.h
 * @brief   Text-only screen: track name, playback state, key hints.
 *
 *          The panel is driven directly (bsp_lcd.c); there is no GUI library.
 ******************************************************************************
 */
#ifndef APP_UI_H
#define APP_UI_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  Clear the panel and paint the static rows (title, key hints).
 *         Must run after lcd_driver_init().
 */
void app_ui_init(void);

/**
 * @brief  Create the UI task: key scanning + text refresh.
 */
void app_ui_start(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_UI_H */
