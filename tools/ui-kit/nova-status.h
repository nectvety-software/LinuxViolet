/* Shared OS status bar component (VQE package org.novalinux.statusbar).
 *
 * One implementation for the VQE shell, system apps, Browser, QEAF runtime
 * (and therefore externally installed .qeapp apps) so clock, Wi-Fi, signal,
 * battery percent and the Material Icons battery glyph look identical
 * everywhere. Depends on the UI core (nova-ui.h) for drawing/metrics.
 */
#ifndef NOVA_STATUS_H
#define NOVA_STATUS_H

#include <stdint.h>

#define NOVA_STATUS_COMPONENT_VERSION "0.1.0"

/* ---------- shared system status bar ----------
 * One implementation for system and developer apps, so clock, signal,
 * Wi-Fi and battery look the same everywhere (24 dp tall). */
struct nv_status_info {
	int cap;        /* battery 0..100, -1 unknown */
	int charging;
	int wifi;       /* a wlan0..3 interface is up */
	int wifi_bars;  /* 0..4 from RSSI, -1 = Wi-Fi off */
	int bars;       /* cellular/default-route signal 0..4 */
};

int  nv_status_height(void);
void nv_status_collect(struct nv_status_info *si);
/* Battery percent for display. Corrects fuel-gauge errors (violet QG can
 * keep a stale/low SOC across reboots or while charging) using the
 * IR-compensated OCV. */
int  nv_batt_capacity(void);
/* Shared battery status-bar visuals so the VQE shell and every app use the
 * same Material Icons glyph and semantic colours. */
unsigned nv_batt_glyph_cp(int cap, int charging);
uint32_t nv_batt_color(int cap, int charging, uint32_t normal, int dark);
/* Shared status-bar accent (connected Wi-Fi) matching the shell palette. */
uint32_t nv_sb_accent(int dark);
/* Paints the strip at the top of the logical canvas; caller owns the
 * background it is drawn over. */
void nv_status_bar(const struct nv_status_info *si, uint32_t fg, uint32_t dim);
/* Same strip with explicit UI darkness: dark_ui=1 uses the dark-UI
 * semantic colours (bright charging/accent battery/Wi-Fi) even when the OS
 * theme is light — for always-dark apps such as the Firefox UI. */
void nv_status_bar_ex(const struct nv_status_info *si, uint32_t fg, uint32_t dim,
		      int dark_ui);

#endif /* NOVA_STATUS_H */
