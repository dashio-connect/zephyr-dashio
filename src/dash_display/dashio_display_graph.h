/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A graph's frame, shared by the Chart and the Time Graph, as KBGraphs' GraphFrame draws it: a
 * grid in the control colour, faded, over the lines; each axis's numbers and title, shown only
 * when it has a title; the y titles turned to read upwards; and a key of the lines' names in their
 * colours, in a box at the top right (or left).
 */

#ifndef DASHIO_DISPLAY_GRAPH_H
#define DASHIO_DISPLAY_GRAPH_H

#include <stdbool.h>

#include <lvgl.h>

#include "dashio_display_widget.h"

/* What a graph's frame shows: GraphFrame's GraphSetup */
struct dashio_graph_setup {
	const char *x_title;
	const char *y_title;    // "" for no numbers or title on the left
	const char *y_title_rt; // ...on the right
	const char *x_start;    // A Time Graph scrolled back: the time it starts at, else NULL
	float x_min, x_max;
	float y_min, y_max;
	float y_min_rt, y_max_rt;
	int x_bars, y_bars; // Grid lines, 2 or more
	bool x_between;     // The x numbers between the grid lines, one fewer
};

/* Where GraphFrame puts things, in pixels from the area's top left */
struct dashio_graph_geom {
	float grid_x1, grid_y1, grid_w, grid_h; // The grid
	float plot_x1, plot_y1, plot_w, plot_h; // Inside it: the lines'
	float tick_l, tick_r;                   // Ticks left and right of the grid
	float y_space;                          // The y numbers' and title's column
	float y_space_r;
	float x_space; // The x numbers' and title's rows
	float height;  // The frame's
};

/* The numbers' and titles' font: the app's small font */
const lv_font_t *dashio_graph_font(const struct dashio_display_widget_ctx *ctx);

/* The frame's layout, the frame height pixels high from the top of the control's area */
struct dashio_graph_geom dashio_graph_geom(const struct dashio_display_widget_ctx *ctx,
					   const struct dashio_graph_setup *s, float height);

/* Where the lines go, on the screen, for the control's area at a */
lv_area_t dashio_graph_plot(const lv_area_t *a, const struct dashio_graph_geom *g);

/* The grid, then the numbers and the x title */
void dashio_graph_frame_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
			     const lv_area_t *a, const struct dashio_graph_setup *s,
			     const struct dashio_graph_geom *g);

/* The y titles, as label objects: LVGL 9.5 (NCS's) draws text only upright */
void dashio_graph_titles_create(const struct dashio_display_widget_ctx *ctx,
				const struct dashio_graph_setup *s,
				const struct dashio_graph_geom *g);

/* A key's line: its name and colour */
struct dashio_graph_key {
	const char *name;
	lv_color_t color;
};

/* The key of n lines, size pixels high text, in its box against plot's top right (or left) */
void dashio_graph_key_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
			   const lv_area_t *plot, const struct dashio_graph_key *keys, int n,
			   int32_t size, bool left);

/* Run draw with the layer clipped to area, if any of it is left */
void dashio_graph_clipped(lv_layer_t *layer, const lv_area_t *area,
			  void (*draw)(lv_layer_t *layer, const void *arg), const void *arg);

#endif /* DASHIO_DISPLAY_GRAPH_H */
