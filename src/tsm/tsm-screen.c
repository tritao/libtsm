/*
 * libtsm - Screen Management
 *
 * Copyright (c) 2011-2013 David Herrmann <dh.herrmann@gmail.com>
 *
 * Permission is hereby granted, free of charge, to any person obtaining
 * a copy of this software and associated documentation files
 * (the "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to
 * the following conditions:
 *
 * The above copyright notice and this permission notice shall be included
 * in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
 * IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
 * CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 * TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
 * SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */

/*
 * Screen Management
 * This provides the abstracted screen management. It does not do any
 * terminal-emulation, instead it provides a resizable table of cells. You can
 * insert, remove and modify the cells freely.
 * A screen has always a fixed, but changeable, width and height. This defines
 * the number of columns and rows. The screen doesn't care for pixels, glyphs or
 * framebuffers. The screen only contains information about each cell.
 *
 * Screens are the logical model behind a real screen of a terminal emulator.
 * Users usually allocate a screen for each terminal-emulator they run. All they
 * have to do is render the screen onto their widget on each change and forward
 * any widget-events to the screen.
 *
 * The screen object already includes scrollback-buffers, selection support and
 * more. This simplifies terminal emulators a lot, but also prevents them from
 * accessing the real screen data. However, terminal emulators should have no
 * reason to access the data directly. The screen API should provide everything
 * they need.
 *
 * AGEING:
 * Each cell, line and screen has an "age" field. This field describes when it
 * was changed the last time. After drawing a screen, the current screen age is
 * returned. This allows users to skip drawing specific cells, if their
 * framebuffer was already drawn with a newer age than a given cell.
 * However, the screen-age might overflow. This is properly detected and causes
 * drawing functions to return "0" as age. Users must reset all their
 * framebuffer ages then. Otherwise, further drawing operations might
 * incorrectly skip cells.
 * Furthermore, if a cell has age "0", it means it _has_ to be drawn. No ageing
 * information is available.
 */

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "libtsm.h"
#include "libtsm-int.h"
#include "shl-llog.h"
#include "shl-macro.h"
#include "shl_dlist.h"

#define LLOG_SUBSYSTEM "tsm-screen"
#define TSM_SCREEN_LINE_CACHE_SIZE 128

static struct cell *get_cursor_cell(struct tsm_screen *con)
{
	unsigned int cur_x, cur_y;

	cur_x = con->cursor_x;
	if (cur_x >= con->size_x)
		cur_x = con->size_x - 1;

	cur_y = con->cursor_y;
	if (cur_y >= con->size_y)
		cur_y = con->size_y - 1;

	return &con->lines[cur_y]->cells[cur_x];
}

static void move_cursor(struct tsm_screen *con, unsigned int x, unsigned int y)
{
	struct cell *c;

	/* if cursor is hidden, just move it */
	if (con->flags & TSM_SCREEN_HIDE_CURSOR) {
		con->cursor_x = x;
		con->cursor_y = y;
		return;
	}

	/* If cursor is visible, we have to mark the current and the new cell
	 * as changed by resetting their age. We skip it if the cursor-position
	 * didn't actually change. */

	if (con->cursor_x == x && con->cursor_y == y)
		return;

	c = get_cursor_cell(con);
	c->age = con->age_cnt;

	con->cursor_x = x;
	con->cursor_y = y;

	c = get_cursor_cell(con);
	c->age = con->age_cnt;
}

static void screen_cell_init_generic(struct tsm_screen *con, struct cell *cell, struct tsm_screen_attr *attr)
{
	cell->ch = 0;
	cell->width = 1;
	cell->age = con->age_cnt;

	memcpy(&cell->attr, attr, sizeof(cell->attr));
}

void screen_cell_init(struct tsm_screen *con, struct cell *cell)
{
	screen_cell_init_generic(con, cell, &con->def_attr);
}

static uint64_t next_line_id(struct tsm_screen *con)
{
	if (con->last_line_id == UINT64_MAX)
		con->last_line_id = 0;
	return ++con->last_line_id;
}

static int line_new(struct tsm_screen *con, struct line **out,
		    unsigned int width)
{
	struct line *line;
	unsigned int i;

	if (!width)
		return -EINVAL;

	line = malloc(sizeof(*line));
	if (!line)
		return -ENOMEM;
	line->list.next = NULL;
	line->list.prev = NULL;
	line->id = next_line_id(con);
	line->soft_wrapped = false;
	line->sb_id = 0;
	line->size = width;
	line->age = con->age_cnt;
	line->packed = NULL;

	line->cells = malloc(sizeof(struct cell) * width);
	if (!line->cells) {
		free(line);
		return -ENOMEM;
	}

	for (i = 0; i < width; ++i)
		screen_cell_init(con, &line->cells[i]);

	*out = line;
	return 0;
}

static void line_free(struct line *line)
{
	free(line->cells);
	free(line->packed);
	free(line);
}

static int line_resize(struct tsm_screen *con, struct line *line,
		       unsigned int width)
{
	struct cell *tmp;

	if (!line || !width)
		return -EINVAL;

	if (line->size < width) {
		tmp = realloc(line->cells, width * sizeof(struct cell));
		if (!tmp)
			return -ENOMEM;

		line->cells = tmp;

		while (line->size < width) {
			screen_cell_init(con, &line->cells[line->size]);
			++line->size;
		}
	}

	return 0;
}

static void clear_selection_on_line(struct tsm_screen *con, struct line *line)
{
	if (!con->sel_active)
		return;
	if (con->sel_anchor_start.line == line || con->sel_anchor_end.line == line) {
		tsm_screen_selection_reset(con);
		return;
	}
	if (con->sel_begin.line == line)
		con->sel_begin.line = NULL;
	if (con->sel_start.line == line)
		con->sel_start.line = NULL;
	if (con->sel_end.line == line)
		con->sel_end.line = NULL;
}

/* A scrollback line keeps only the cells that were written. Its trailing
 * unwritten cells, those that share the attributes of its last cell, are
 * dropped and their attributes kept once as the line's tail: a cell between
 * the stored ones and the line's original width draws as a blank in the tail's
 * attributes, while columns added by a later widening draw in the screen's
 * default attributes, so the line looks and copies the same while its memory
 * is bounded by what was written rather than by the screen width. At least one
 * cell stays.
 *
 * What stays is packed, since a struct cell is 24 bytes while most scrollback
 * cells share their attributes with their neighbours and hold a narrow
 * character. A packed line is a struct line_pack, its attribute runs, then
 * one byte per cell when every cell is a width-1 symbol below 256, or else a
 * 32-bit symbol per cell followed by a width byte per cell. Its cells take
 * the line's age, which is raised to the newest cell's when the line is
 * packed. remove_from_sb() unpacks a line that returns to the screen. */
struct line_pack {
	uint32_t runs;			/* number of attribute runs */
	uint32_t wide;			/* 32-bit symbols and widths */
	uint32_t orig_width;		/* width before trimming trailing blanks */
	struct tsm_screen_attr tail;	/* attributes for [line->size, orig_width) */
};

struct line_pack_run {
	uint32_t start;			/* first cell of the run */
	struct tsm_screen_attr attr;
};

static struct line_pack_run *pack_runs(const struct line_pack *pack)
{
	return (struct line_pack_run *)(pack + 1);
}

static unsigned char *pack_symbols(const struct line_pack *pack)
{
	return (unsigned char *)(pack_runs(pack) + pack->runs);
}

void line_packed_cell(const struct line *line, unsigned int x,
		      struct cell *out)
{
	const struct line_pack *pack = (const struct line_pack *)line->packed;
	const struct line_pack_run *runs = pack_runs(pack);
	const unsigned char *symbols = pack_symbols(pack);
	uint32_t low = 0, high = pack->runs - 1;

	while (low < high) {
		uint32_t middle = low + (high - low + 1) / 2;
		if (runs[middle].start <= x)
			low = middle;
		else
			high = middle - 1;
	}
	memcpy(&out->attr, &runs[low].attr, sizeof(out->attr));
	out->age = line->age;
	if (pack->wide) {
		memcpy(&out->ch, symbols + (size_t)x * sizeof(uint32_t),
		       sizeof(uint32_t));
		out->width = symbols[(size_t)line->size * sizeof(uint32_t) + x];
	} else {
		out->ch = symbols[x];
		out->width = 1;
	}
}

const struct cell *line_draw_cell(struct tsm_screen *con,
				  const struct line *line, unsigned int x,
				  struct cell *scratch)
{
	if (x < line->size)
		return line_cell(line, x, scratch);
	screen_cell_init(con, scratch);
	scratch->age = line->age;
	if (line->packed) {
		const struct line_pack *pack =
			(const struct line_pack *)line->packed;
		if (x < pack->orig_width)
			memcpy(&scratch->attr, &pack->tail,
			       sizeof(scratch->attr));
	}
	return scratch;
}

static bool cell_unwritten(const struct cell *cell)
{
	return cell->ch == 0 && cell->width == 1;
}

static void line_pack(struct tsm_screen *con, struct line *line)
{
	unsigned int orig_width = line->size;
	unsigned int size = orig_width, x, runs = 1;
	bool wide = false;
	struct line_pack *pack;
	struct line_pack_run *run;
	unsigned char *symbols;
	struct tsm_screen_attr tail;
	tsm_age_t age = line->age;

	if (!line->cells || !size)
		return;
	/* A line that ends in written cells keeps the attributes a widening
	 * resize would have given its new cells. */
	memcpy(&tail, &con->def_attr, sizeof(tail));
	/* A soft-wrapped line's blanks run on into the next line: they stay. */
	if (!line->soft_wrapped && cell_unwritten(&line->cells[size - 1])) {
		memcpy(&tail, &line->cells[size - 1].attr, sizeof(tail));
		while (size > 1 && cell_unwritten(&line->cells[size - 1]) &&
		       !memcmp(&line->cells[size - 1].attr, &tail, sizeof(tail))) {
			if (line->cells[size - 1].age > age)
				age = line->cells[size - 1].age;
			--size;
		}
	}
	for (x = 0; x < size; ++x) {
		const struct cell *cell = &line->cells[x];
		if (cell->ch > 255 || cell->width != 1)
			wide = true;
		if (x && memcmp(&cell->attr, &line->cells[x - 1].attr,
				sizeof(cell->attr)))
			++runs;
		if (cell->age > age)
			age = cell->age;
	}
	pack = malloc(sizeof(*pack) + runs * sizeof(*run) +
		      (size_t)size * (wide ? sizeof(uint32_t) + 1 : 1));
	if (!pack)
		return;
	pack->runs = runs;
	pack->wide = wide;
	pack->orig_width = orig_width;
	memcpy(&pack->tail, &tail, sizeof(tail));
	run = pack_runs(pack);
	symbols = pack_symbols(pack);
	for (x = 0; x < size; ++x) {
		const struct cell *cell = &line->cells[x];
		if (!x || memcmp(&cell->attr, &line->cells[x - 1].attr,
				 sizeof(cell->attr))) {
			run->start = x;
			memcpy(&run->attr, &cell->attr, sizeof(run->attr));
			++run;
		}
		if (wide) {
			memcpy(symbols + (size_t)x * sizeof(uint32_t), &cell->ch,
			       sizeof(uint32_t));
			symbols[(size_t)size * sizeof(uint32_t) + x] =
				(unsigned char)cell->width;
		} else {
			symbols[x] = (unsigned char)cell->ch;
		}
	}
	free(line->cells);
	line->cells = NULL;
	line->packed = (unsigned char *)pack;
	line->size = size;
	line->age = age;
}

/* Gives a packed line its cell array back, at least width (and its original
 * packed width) cells wide: the cells between the stored ones and the original
 * width are blanks in the tail's attributes, and any newly widened cells take
 * the screen's default attributes. */
static int line_unpack(struct tsm_screen *con, struct line *line,
		       unsigned int width)
{
	const struct line_pack *pack = (const struct line_pack *)line->packed;
	struct cell *cells;
	unsigned int x;

	if (line->cells)
		return 0;
	if (width < line->size)
		width = line->size;
	if (pack && width < pack->orig_width)
		width = pack->orig_width;
	cells = malloc(width * sizeof(struct cell));
	if (!cells)
		return -ENOMEM;
	for (x = 0; x < width; ++x)
		line_draw_cell(con, line, x, &cells[x]);
	free(line->packed);
	line->packed = NULL;
	line->cells = cells;
	line->size = width;
	return 0;
}

/* This links the given line into the scrollback-buffer */
static void link_to_scrollback(struct tsm_screen *con, struct line *line)
{
	struct line *tmp;

	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	if (con->sb.max == 0) {
		clear_selection_on_line(con, line);
		line_free(line);
		return;
	}

	/* Remove a line from the scrollback buffer if it reaches its maximum.
	 * We must take care to correctly keep the current position as the new
	 * line is linked in after we remove the top-most line here. */
	if (con->sb.count >= con->sb.max) {
		tmp = shl_dlist_first(&con->sb.list, struct line, list);
		shl_dlist_unlink(&tmp->list);
		--con->sb.count;

		/* Only consider sb.max > 1, so there is always another line in sb. */
		if (con->sb.pos == tmp) {
			con->sb.pos = shl_dlist_first(&con->sb.list, struct line, list);
			con->sb.pos_num = 0;
		} else {
			con->sb.pos_num--;
		}
		clear_selection_on_line(con, tmp);
		line_free(tmp);
	}

	line_pack(con, line);
	line->sb_id = ++con->sb.last_id;
	shl_dlist_link_tail(&con->sb.list, &line->list);
	++con->sb.count;
	if (con->sb.pos == NULL)
		con->sb.pos_num = con->sb.count;
}

/* Remove num lines from scroll back to current buffer */
static void remove_from_sb(struct tsm_screen *con, unsigned int num)
{
	struct line *tmp;

	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	if (!con->sb.max || !con->sb.count || shl_dlist_empty(&con->sb.list))
		return;

	if (num > con->sb.count)
		num = con->sb.count;

	while (num--) {
		tmp = shl_dlist_last(&con->sb.list, struct line, list);

		if (line_unpack(con, tmp, con->size_x) < 0)
			goto end_sbpos;
		if (tmp->size < con->size_x)
			if (line_resize(con, tmp, con->size_x) < 0)
				goto end_sbpos;
		shl_dlist_unlink(&tmp->list);
		--con->sb.count;

		if (con->sb.pos == tmp) {
			con->sb.pos_num = con->sb.count;
			con->sb.pos = NULL;
		}
		clear_selection_on_line(con, con->lines[num]);
		line_free(con->lines[num]);
		tmp->sb_id = 0;
		con->lines[num] = tmp;
		con->lines[num]->age = con->age_cnt;
	}
end_sbpos:
	if (!con->sb.pos)
		con->sb.pos_num = con->sb.count;
}

static void screen_scroll_up(struct tsm_screen *con, unsigned int num)
{
	unsigned int i, j, max, pos;
	int ret;

	if (!num)
		return;

	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	max = con->margin_bottom + 1 - con->margin_top;
	if (num > max)
		num = max;

	/* We cache lines in a temporary array to speed up the scrolling. However,
	 * if num is too big we might get overflows here so use recursion if num
	 * exceeds a hard-coded limit.
	 * 128 seems to be a sane limit that should never be reached but should
	 * also be small enough so we do not get stack overflows. */
	if (num > 128) {
		screen_scroll_up(con, 128);
		screen_scroll_up(con, num - 128);
		return;
	}
	struct line *cache[TSM_SCREEN_LINE_CACHE_SIZE];

	for (i = 0; i < num; ++i) {
		pos = con->margin_top + i;
		if (!(con->flags & TSM_SCREEN_ALTERNATE))
			ret = line_new(con, &cache[i], con->size_x);
		else
			ret = -EAGAIN;

		if (!ret) {
			link_to_scrollback(con, con->lines[pos]);
		} else {
			cache[i] = con->lines[pos];
			cache[i]->soft_wrapped = false;
			for (j = 0; j < con->size_x; ++j)
				screen_cell_init(con, &cache[i]->cells[j]);
		}
	}

	if (num < max) {
		memmove(&con->lines[con->margin_top],
			&con->lines[con->margin_top + num],
			(max - num) * sizeof(struct line*));
	}

	memcpy(&con->lines[con->margin_top + (max - num)],
	       cache, num * sizeof(struct line*));
}

static void screen_scroll_down(struct tsm_screen *con, unsigned int num)
{
	unsigned int i, j, max;

	if (!num)
		return;

	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	max = con->margin_bottom + 1 - con->margin_top;
	if (num > max)
		num = max;

	/* see screen_scroll_up() for an explanation */
	if (num > 128) {
		screen_scroll_down(con, 128);
		screen_scroll_down(con, num - 128);
		return;
	}
	struct line *cache[TSM_SCREEN_LINE_CACHE_SIZE];

	for (i = 0; i < num; ++i) {
		cache[i] = con->lines[con->margin_bottom - i];
		cache[i]->soft_wrapped = false;
		for (j = 0; j < con->size_x; ++j)
			screen_cell_init(con, &cache[i]->cells[j]);
	}

	if (num < max) {
		memmove(&con->lines[con->margin_top + num],
			&con->lines[con->margin_top],
			(max - num) * sizeof(struct line*));
	}

	memcpy(&con->lines[con->margin_top],
	       cache, num * sizeof(struct line*));
}

static void screen_write(struct tsm_screen *con, unsigned int x,
			  unsigned int y, tsm_symbol_t ch, unsigned int len,
			  const struct tsm_screen_attr *attr)
{
	struct line *line;
	unsigned int i;

	if (!len)
		return;

	if (x >= con->size_x || y >= con->size_y) {
		llog_warning(con, "writing beyond buffer boundary");
		return;
	}

	line = con->lines[y];

	if ((con->flags & TSM_SCREEN_INSERT_MODE) &&
	    (int)x < ((int)con->size_x - len)) {
		line->age = con->age_cnt;
		memmove(&line->cells[x + len], &line->cells[x],
			sizeof(struct cell) * (con->size_x - len - x));
	}

	line->cells[x].age = con->age_cnt;
	line->cells[x].ch = ch;
	line->cells[x].width = len;
	memcpy(&line->cells[x].attr, attr, sizeof(*attr));

	for (i = 1; i < len && i + x < con->size_x; ++i) {
		line->cells[x + i].age = con->age_cnt;
		line->cells[x + i].width = 0;
		line->cells[x + i].ch = 0;
	}
}

/*
 * Attach a zero-width symbol to the preceding printable cell. Combining
 * marks do not consume a terminal column, but they must remain part of the
 * stored symbol so renderers and selection copy can see the complete text.
 */
static void screen_write_combining(struct tsm_screen *con, tsm_symbol_t ch)
{
	struct line *line;
	struct cell *cell;
	unsigned int x;

	if (con->cursor_y >= con->size_y || !con->cursor_x)
		return;

	line = con->lines[con->cursor_y];
	x = con->cursor_x > con->size_x ? con->size_x : con->cursor_x;
	while (x > 0) {
		cell = &line->cells[--x];
		/* A wide glyph's continuation cells do not own a symbol. */
		if (!cell->width)
			continue;
		/* There is no base character to which this mark can attach. */
		if (!cell->ch)
			return;

		cell->ch = tsm_symbol_append(con->sym_table, cell->ch, ch);
		cell->age = con->age_cnt;
		line->age = con->age_cnt;
		/*
		 * VS16 (U+FE0F) asks for emoji presentation, which takes two
		 * columns: "➡️" is wide though "➡" is not. Windows' ConPTY widens
		 * any narrow character it follows, and programs measure it so, so
		 * the cell grows here too while the cursor still follows it.
		 * Without this every later cursor move on the row lands one column
		 * off and leaves stale characters behind.
		 */
		if (ch == 0xfe0f && cell->width == 1 && x + 1 == con->cursor_x
		    && x + 1 < con->size_x) {
			cell->width = 2;
			line->cells[x + 1].ch = 0;
			line->cells[x + 1].width = 0;
			line->cells[x + 1].age = con->age_cnt;
			memcpy(&line->cells[x + 1].attr, &cell->attr, sizeof(cell->attr));
			move_cursor(con, con->cursor_x + 1, con->cursor_y);
		}
		return;
	}
}

static void screen_erase_region(struct tsm_screen *con,
				 unsigned int x_from,
				 unsigned int y_from,
				 unsigned int x_to,
				 unsigned int y_to,
				 bool protect)
{
	unsigned int to;
	struct line *line;

	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	if (y_to >= con->size_y)
		y_to = con->size_y - 1;
	if (x_to >= con->size_x)
		x_to = con->size_x - 1;

	for ( ; y_from <= y_to; ++y_from) {
		line = con->lines[y_from];
		if (!line) {
			x_from = 0;
			continue;
		}

		if (y_from == y_to)
			to = x_to;
		else
			to = con->size_x - 1;
		if (x_from == 0 && to == con->size_x - 1) line->soft_wrapped = false;
		for ( ; x_from <= to; ++x_from) {
			if (protect && line->cells[x_from].attr.protect)
				continue;

			screen_cell_init(con, &line->cells[x_from]);
		}
		x_from = 0;
	}
}

static inline unsigned int to_abs_x(struct tsm_screen *con, unsigned int x)
{
	return x;
}

static inline unsigned int to_abs_y(struct tsm_screen *con, unsigned int y)
{
	if (!(con->flags & TSM_SCREEN_REL_ORIGIN))
		return y;

	return con->margin_top + y;
}

static void reset_scrollback_position(struct tsm_screen *con)
{
	con->sb.pos = NULL;
	con->sb.pos_num = con->sb.count;
}

SHL_EXPORT
int tsm_screen_new(struct tsm_screen **out, tsm_log_t log, void *log_data)
{
	struct tsm_screen *con;
	int ret;
	unsigned int i;

	if (!out)
		return -EINVAL;

	con = malloc(sizeof(*con));
	if (!con)
		return -ENOMEM;

	memset(con, 0, sizeof(*con));
	con->ref = 1;
	con->llog = log;
	con->llog_data = log_data;
	con->age_cnt = 1;
	con->age = con->age_cnt;
	con->def_attr.fccode = TSM_COLOR_FOREGROUND;
	con->def_attr.bccode = TSM_COLOR_BACKGROUND;
	con->def_attr.fr = 255;
	con->def_attr.fg = 255;
	con->def_attr.fb = 255;
	shl_dlist_init(&con->sb.list);

	ret = tsm_symbol_table_new(&con->sym_table);
	if (ret)
		goto err_free;

	ret = tsm_screen_resize(con, 80, 24);
	if (ret)
		goto err_free;

	llog_debug(con, "new screen");
	*out = con;

	return 0;

err_free:
	for (i = 0; i < con->line_num; ++i) {
		line_free(con->main_lines[i]);
		line_free(con->alt_lines[i]);
	}
	free(con->main_lines);
	free(con->alt_lines);
	free(con->tab_ruler);
	tsm_symbol_table_unref(con->sym_table);
	free(con);
	return ret;
}

SHL_EXPORT
void tsm_screen_ref(struct tsm_screen *con)
{
	if (!con)
		return;

	++con->ref;
}

SHL_EXPORT
void tsm_screen_unref(struct tsm_screen *con)
{
	unsigned int i;

	if (!con || !con->ref || --con->ref)
		return;

	llog_debug(con, "destroying screen");
	tsm_screen_clear_sb(con);

	for (i = 0; i < con->line_num; ++i) {
		line_free(con->main_lines[i]);
		line_free(con->alt_lines[i]);
	}
	free(con->main_lines);
	free(con->alt_lines);
	free(con->tab_ruler);
	tsm_symbol_table_unref(con->sym_table);
	free(con->cells);
	free(con);
}

void tsm_screen_set_opts(struct tsm_screen *scr, unsigned int opts)
{
	if (!scr || !opts)
		return;

	scr->opts |= opts;
}

void tsm_screen_reset_opts(struct tsm_screen *scr, unsigned int opts)
{
	if (!scr || !opts)
		return;

	scr->opts &= ~opts;
}

unsigned int tsm_screen_get_opts(struct tsm_screen *scr)
{
	if (!scr)
		return 0;

	return scr->opts;
}

SHL_EXPORT
unsigned int tsm_screen_get_width(struct tsm_screen *con)
{
	if (!con)
		return 0;

	return con->size_x;
}

SHL_EXPORT
unsigned int tsm_screen_get_height(struct tsm_screen *con)
{
	if (!con)
		return 0;

	return con->size_y;
}

static struct line *get_visible_line(struct tsm_screen *con,
				     unsigned int row)
{
	struct line *scroll_line;
	unsigned int main_row = 0;
	unsigned int index;
	unsigned int limit;

	if (!con)
		return NULL;
	limit = con->size_y + (con->sb.pos ? 1 : 0);
	if (row >= limit)
		return NULL;

	scroll_line = con->sb.pos;
	for (index = 0; index < limit; ++index) {
		struct line *line;

		if (scroll_line) {
			line = scroll_line;
			scroll_line = shl_dlist_next(scroll_line, &con->sb.list,
						     struct line, list);
		} else if (main_row < con->size_y) {
			line = con->lines[main_row++];
		} else {
			return NULL;
		}

		if (index == row)
			return line;
	}

	return NULL;
}

SHL_EXPORT
uint64_t tsm_screen_get_row_id(struct tsm_screen *con, unsigned int row)
{
	struct line *line = get_visible_line(con, row);
	return line == NULL ? 0 : line->id;
}

SHL_EXPORT
int tsm_screen_resize(struct tsm_screen *con, unsigned int x,
		      unsigned int y)
{
	struct line **cache;
	unsigned int i, width, diff;
	int ret;
	bool *tab_ruler;

	if (!con || !x || !y)
		return -EINVAL;

	if (con->size_x == x && con->size_y == y)
		return 0;

	/* First make sure the line buffer is big enough for our new screen.
	 * That is, allocate all new lines and make sure each line has enough
	 * cells to hold the new screen or the current screen. If we fail, we
	 * can safely return -ENOMEM and the buffer is still valid. We must
	 * allocate the new lines to at least the same size as the current
	 * lines. Otherwise, if this function fails in later turns, we will have
	 * invalid lines in the buffer. */
	if (y > con->line_num) {
		/* resize main buffer */
		cache = realloc(con->main_lines, sizeof(struct line*) * y);
		if (!cache)
			return -ENOMEM;

		if (con->lines == con->main_lines)
			con->lines = cache;
		con->main_lines = cache;

		/* resize alt buffer */
		cache = realloc(con->alt_lines, sizeof(struct line*) * y);
		if (!cache)
			return -ENOMEM;

		if (con->lines == con->alt_lines)
			con->lines = cache;
		con->alt_lines = cache;

		/* allocate new lines */
		if (x > con->size_x)
			width = x;
		else
			width = con->size_x;

		while (con->line_num < y) {
			ret = line_new(con, &con->main_lines[con->line_num],
				       width);
			if (ret)
				return ret;

			ret = line_new(con, &con->alt_lines[con->line_num],
				       width);
			if (ret) {
				line_free(con->main_lines[con->line_num]);
				return ret;
			}

			++con->line_num;
		}
	}

	/* Resize all lines in the buffer if we increase screen width. This
	 * will guarantee that all lines are big enough so we can resize the
	 * buffer without reallocating them later. */
	if (x > con->size_x) {
		tab_ruler = realloc(con->tab_ruler, sizeof(bool) * x);
		if (!tab_ruler)
			return -ENOMEM;
		con->tab_ruler = tab_ruler;

		for (i = 0; i < con->line_num; ++i) {
			ret = line_resize(con, con->main_lines[i], x);
			if (ret)
				return ret;
			ret = line_resize(con, con->alt_lines[i], x);
			if (ret)
				return ret;
		}
	}

	screen_inc_age(con);

	/* xterm destroys margins on resize, so do we */
	con->margin_top = 0;
	con->margin_bottom = con->size_y - 1;

	/* reset tabs */
	for (i = 0; i < x; ++i) {
		if (i % 8 == 0)
			con->tab_ruler[i] = true;
		else
			con->tab_ruler[i] = false;
	}

	/* We need to adjust x-size first as screen_scroll_up() and friends may
	 * have to reallocate lines. The y-size is adjusted after them to avoid
	 * missing lines when shrinking y-size.
	 * We need to carefully look for the functions that we call here as they
	 * have stronger invariants as when called normally. */

	con->size_x = x;
	if (con->cursor_x >= con->size_x)
		move_cursor(con, con->size_x - 1, con->cursor_y);

	/* scroll buffer if screen height shrinks */
	if (y < con->size_y) {
		diff = con->size_y - y;
		if (shl_dlist_empty(&con->sb.list) || (con->flags & TSM_SCREEN_ALTERNATE)) {
			/* If there is nothing in the scrollback buffer,
			 * Only scroll up if the cursor would go off-screen */
			if (con->cursor_y >= y) {
				diff = con->cursor_y - y + 1;
				tsm_screen_scroll_up(con, diff);
				move_cursor(con, con->cursor_x, y - 1);
			}
		} else {
			tsm_screen_scroll_up(con, diff);
			if (con->cursor_y > diff)
				move_cursor(con, con->cursor_x, con->cursor_y - diff);
			else
			 	move_cursor(con, con->cursor_x, 0);
		}
	} else if (y > con->size_y) {
		diff = y - con->size_y;
		if (diff > con->sb.count)
			diff = con->sb.count;
		/*
		 * When increasing the terminal number of rows, we can move some
		 * lines from the scrollback buffer to the main buffer.
		 */
		if (diff && !(con->flags & TSM_SCREEN_ALTERNATE)) {
			con->size_y = y;
			con->margin_bottom = con->size_y - 1;
			tsm_screen_scroll_down(con, diff);
			remove_from_sb(con, diff);
			move_cursor(con, con->cursor_x, con->cursor_y + diff);
		}
	}

	con->size_y = y;
	con->margin_bottom = con->size_y - 1;
	if (con->cursor_y >= con->size_y)
		move_cursor(con, con->cursor_x, con->size_y - 1);

	return 0;
}

SHL_EXPORT
int tsm_screen_set_margins(struct tsm_screen *con,
			       unsigned int top, unsigned int bottom)
{
	unsigned int upper, lower;

	if (!con)
		return -EINVAL;

	if (!top)
		top = 1;

	if (bottom <= top) {
		upper = 0;
		lower = con->size_y - 1;
	} else if (bottom > con->size_y) {
		upper = 0;
		lower = con->size_y - 1;
	} else {
		upper = top - 1;
		lower = bottom - 1;
	}

	con->margin_top = upper;
	con->margin_bottom = lower;
	return 0;
}

/* set maximum scrollback buffer size in number of lines*/
SHL_EXPORT
void tsm_screen_set_max_sb(struct tsm_screen *con,
			       unsigned int max)
{
	struct line *line;

	if (!con)
		return;

	// Don't allow only one line in the scrollback buffer, this simplifies
	// the code, and is not a useful usecase.
	if (max == 1)
		max = 2;

	screen_inc_age(con);
	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	while (con->sb.count > max) {
		line = shl_dlist_first(&con->sb.list, struct line, list);
		shl_dlist_unlink(&line->list);
		--con->sb.count;

		/* We treat fixed/unfixed position the same here because we
		 * remove lines from the TOP of the scrollback buffer. */
		if (con->sb.pos == line)
			con->sb.pos = shl_dlist_first(&con->sb.list, struct line, list);

		clear_selection_on_line(con, line);
		line_free(line);
	}
	con->sb.max = max;
}

/* clear scrollback buffer */
SHL_EXPORT
void tsm_screen_clear_sb(struct tsm_screen *con)
{
	struct shl_dlist *iter, *safe;
	struct line *tmp;

	if (!con)
		return;

	screen_inc_age(con);
	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	if (con->sel_active) {
		if (con->sel_begin.line && is_in_scrollback(&con->sel_begin))
			con->sel_begin.line = NULL;
		if (con->sel_start.line && is_in_scrollback(&con->sel_start))
			con->sel_start.line = NULL;
		if (con->sel_end.line && is_in_scrollback(&con->sel_end))
			con->sel_end.line = NULL;
	}
	shl_dlist_for_each_safe(iter, safe, &con->sb.list) {
		tmp = shl_dlist_entry(iter, struct line, list);
		shl_dlist_unlink(&tmp->list);
		line_free(tmp);
	}
	con->sb.count = 0;
	con->sb.pos = NULL;
	con->sb.pos_num = 0;
}

SHL_EXPORT
void tsm_screen_sb_up(struct tsm_screen *con, unsigned int num)
{
	struct line *prev;

	if (!con || !num)
		return;

	screen_inc_age(con);
	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	if (shl_dlist_empty(&con->sb.list))
		return;

	while (num--) {
		if (con->sb.pos) {
			if (con->sb.pos_num == 0)
				return;

			prev = shl_dlist_prev(con->sb.pos, &con->sb.list,
						      struct line, list);
			if (!prev) {
				llog_error(con, "prev is NULL, con->sb.pos_num: %d con->sb.count: %d",
					   con->sb.pos_num, con->sb.count);
				return;
			}
			--con->sb.pos_num;
			con->sb.pos = prev;
		} else {
			con->sb.pos = shl_dlist_last(&con->sb.list, struct line, list);
			con->sb.pos_num = con->sb.count - 1;
		}
	}
}

SHL_EXPORT
void tsm_screen_sb_down(struct tsm_screen *con, unsigned int num)
{
	if (!con || !num)
		return;

	screen_inc_age(con);
	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	while (num-- && con->sb.pos && con->sb.pos_num < con->sb.count) {
			con->sb.pos = shl_dlist_next(con->sb.pos, &con->sb.list,
							     struct line, list);
			++con->sb.pos_num;
	}
	if (con->sb.pos_num == con->sb.count)
		con->sb.pos = NULL;
}

SHL_EXPORT
void tsm_screen_sb_page_up(struct tsm_screen *con, unsigned int num)
{
	if (!con || !num)
		return;

	screen_inc_age(con);
	tsm_screen_sb_up(con, num * con->size_y);
}

SHL_EXPORT
void tsm_screen_sb_page_down(struct tsm_screen *con, unsigned int num)
{
	if (!con || !num)
		return;

	screen_inc_age(con);
	tsm_screen_sb_down(con, num * con->size_y);
}

SHL_EXPORT
void tsm_screen_sb_reset(struct tsm_screen *con)
{
	if (!con || !con->sb.pos)
		return;

	screen_inc_age(con);
	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	con->sb.pos = NULL;
	con->sb.pos_num = con->sb.count;
}

unsigned int tsm_screen_sb_get_line_count(struct tsm_screen *con)
{
	if (!con) {
		return 0;
	}

	return con->sb.count;
}

unsigned int tsm_screen_sb_get_line_pos(struct tsm_screen *con)
{
	if (!con) {
		return 0;
	}

	return con->sb.pos_num;
}

SHL_EXPORT
void tsm_screen_set_def_attr(struct tsm_screen *con,
				 const struct tsm_screen_attr *attr)
{
	if (!con || !attr)
		return;
	memcpy(&con->def_attr, attr, sizeof(*attr));
	if (!(con->flags & TSM_SCREEN_ALTERNATE))
		memcpy(&con->def_attr_main, attr, sizeof(*attr));
}

SHL_EXPORT
void tsm_screen_reset(struct tsm_screen *con)
{
	unsigned int i;

	if (!con)
		return;

	screen_inc_age(con);
	con->age = con->age_cnt;

	con->flags = 0;
	con->margin_top = 0;
	con->margin_bottom = con->size_y - 1;
	con->lines = con->main_lines;

	for (i = 0; i < con->size_x; ++i) {
		if (i % 8 == 0)
			con->tab_ruler[i] = true;
		else
			con->tab_ruler[i] = false;
	}
	tsm_screen_selection_reset(con);
	reset_scrollback_position(con);
}

SHL_EXPORT
void tsm_screen_set_flags(struct tsm_screen *con, unsigned int flags)
{
	unsigned int old;
	struct cell *c;

	if (!con || !flags)
		return;

	screen_inc_age(con);

	old = con->flags;
	con->flags |= flags;

	if (!(old & TSM_SCREEN_ALTERNATE) && (flags & TSM_SCREEN_ALTERNATE)) {
		con->age = con->age_cnt;
		con->lines = con->alt_lines;
		tsm_screen_selection_reset(con);
		reset_scrollback_position(con);

		/* save attributes of main screen when we switch to alt screen */
		memcpy(&con->def_attr_main, &con->def_attr, sizeof(con->def_attr));
	}

	if (!(old & TSM_SCREEN_HIDE_CURSOR) &&
	    (flags & TSM_SCREEN_HIDE_CURSOR)) {
		c = get_cursor_cell(con);
		c->age = con->age_cnt;
	}

	if (!(old & TSM_SCREEN_INVERSE) && (flags & TSM_SCREEN_INVERSE))
		con->age = con->age_cnt;
}

SHL_EXPORT
void tsm_screen_reset_flags(struct tsm_screen *con, unsigned int flags)
{
	unsigned int old;
	struct cell *c;

	if (!con || !flags)
		return;

	screen_inc_age(con);

	old = con->flags;
	con->flags &= ~flags;

	if ((old & TSM_SCREEN_ALTERNATE) && (flags & TSM_SCREEN_ALTERNATE)) {
		con->age = con->age_cnt;
		con->lines = con->main_lines;
		tsm_screen_selection_reset(con);
		reset_scrollback_position(con);
	}

	if ((old & TSM_SCREEN_HIDE_CURSOR) &&
	    (flags & TSM_SCREEN_HIDE_CURSOR)) {
		c = get_cursor_cell(con);
		c->age = con->age_cnt;
	}

	if ((old & TSM_SCREEN_INVERSE) && (flags & TSM_SCREEN_INVERSE))
		con->age = con->age_cnt;
}

SHL_EXPORT
unsigned int tsm_screen_get_flags(struct tsm_screen *con)
{
	if (!con)
		return 0;

	return con->flags;
}

SHL_EXPORT
unsigned int tsm_screen_get_cursor_x(struct tsm_screen *con)
{
	if (!con)
		return 0;

	return con->cursor_x;
}

SHL_EXPORT
unsigned int tsm_screen_get_cursor_y(struct tsm_screen *con)
{
	if (!con)
		return 0;

	return con->cursor_y;
}

SHL_EXPORT
void tsm_screen_set_tabstop(struct tsm_screen *con)
{
	if (!con || con->cursor_x >= con->size_x)
		return;

	con->tab_ruler[con->cursor_x] = true;
}

SHL_EXPORT
void tsm_screen_reset_tabstop(struct tsm_screen *con)
{
	if (!con || con->cursor_x >= con->size_x)
		return;

	con->tab_ruler[con->cursor_x] = false;
}

SHL_EXPORT
void tsm_screen_reset_all_tabstops(struct tsm_screen *con)
{
	unsigned int i;

	if (!con)
		return;

	for (i = 0; i < con->size_x; ++i)
		con->tab_ruler[i] = false;
}

SHL_EXPORT
void tsm_screen_write(struct tsm_screen *con, tsm_symbol_t ch,
			  const struct tsm_screen_attr *attr)
{
	unsigned int last, len;

	if (!con)
		return;

	len = tsm_symbol_get_width(con->sym_table, ch);
	if (!len) {
		screen_inc_age(con);
		screen_write_combining(con, ch);
		return;
	}

	screen_inc_age(con);

	if (con->cursor_y <= con->margin_bottom ||
	    con->cursor_y >= con->size_y)
		last = con->margin_bottom;
	else
		last = con->size_y - 1;

	if (con->cursor_x >= con->size_x) {
		if (con->flags & TSM_SCREEN_AUTO_WRAP) {
			con->lines[con->cursor_y]->soft_wrapped = true;
			move_cursor(con, 0, con->cursor_y + 1);
		}
		else
			move_cursor(con, con->size_x - 1, con->cursor_y);
	}

	if (con->cursor_y > last) {
		move_cursor(con, con->cursor_x, last);
		screen_scroll_up(con, 1);
	}

	screen_write(con, con->cursor_x, con->cursor_y, ch, len, attr);
	move_cursor(con, con->cursor_x + len, con->cursor_y);
}

SHL_EXPORT
void tsm_screen_newline(struct tsm_screen *con)
{
	if (!con)
		return;

	screen_inc_age(con);

	tsm_screen_move_down(con, 1, true);
	tsm_screen_move_line_home(con);
}

SHL_EXPORT
void tsm_screen_scroll_up(struct tsm_screen *con, unsigned int num)
{
	if (!con || !num)
		return;

	screen_inc_age(con);

	screen_scroll_up(con, num);
}

SHL_EXPORT
void tsm_screen_scroll_down(struct tsm_screen *con, unsigned int num)
{
	if (!con || !num)
		return;

	screen_inc_age(con);

	screen_scroll_down(con, num);
}

SHL_EXPORT
void tsm_screen_move_to(struct tsm_screen *con, unsigned int x,
			    unsigned int y)
{
	unsigned int last;

	if (!con)
		return;

	screen_inc_age(con);

	if (con->flags & TSM_SCREEN_REL_ORIGIN)
		last = con->margin_bottom;
	else
		last = con->size_y - 1;

	x = to_abs_x(con, x);
	if (x >= con->size_x)
		x = con->size_x - 1;

	y = to_abs_y(con, y);
	if (y > last)
		y = last;

	move_cursor(con, x, y);
}

SHL_EXPORT
void tsm_screen_move_up(struct tsm_screen *con, unsigned int num,
			    bool scroll)
{
	unsigned int diff, size;

	if (!con || !num)
		return;

	screen_inc_age(con);

	if (con->cursor_y >= con->margin_top)
		size = con->margin_top;
	else
		size = 0;

	diff = con->cursor_y - size;
	if (num > diff) {
		num -= diff;
		if (scroll)
			screen_scroll_down(con, num);
		move_cursor(con, con->cursor_x, size);
	} else {
		move_cursor(con, con->cursor_x, con->cursor_y - num);
	}
}

SHL_EXPORT
void tsm_screen_move_down(struct tsm_screen *con, unsigned int num,
			      bool scroll)
{
	unsigned int diff, size;

	if (!con || !num)
		return;

	/* LF/IND explicitly ends a physical row; automatic wrapping uses move_cursor. */
	if (scroll && con->cursor_y < con->size_y) con->lines[con->cursor_y]->soft_wrapped = false;

	screen_inc_age(con);

	if (con->cursor_y <= con->margin_bottom)
		size = con->margin_bottom + 1;
	else
		size = con->size_y;

	diff = size - con->cursor_y - 1;
	if (num > diff) {
		num -= diff;
		if (scroll)
			screen_scroll_up(con, num);
		move_cursor(con, con->cursor_x, size - 1);
	} else {
		move_cursor(con, con->cursor_x, con->cursor_y + num);
	}
}

SHL_EXPORT
void tsm_screen_move_left(struct tsm_screen *con, unsigned int num)
{
	unsigned int x;

	if (!con || !num)
		return;

	screen_inc_age(con);

	if (num > con->size_x)
		num = con->size_x;

	x = con->cursor_x;
	if (x >= con->size_x)
		x = con->size_x - 1;

	if (num > x)
		move_cursor(con, 0, con->cursor_y);
	else
		move_cursor(con, x - num, con->cursor_y);
}

SHL_EXPORT
void tsm_screen_move_right(struct tsm_screen *con, unsigned int num)
{
	if (!con || !num)
		return;

	screen_inc_age(con);

	if (num > con->size_x)
		num = con->size_x;

	if (num + con->cursor_x >= con->size_x)
		move_cursor(con, con->size_x - 1, con->cursor_y);
	else
		move_cursor(con, con->cursor_x + num, con->cursor_y);
}

SHL_EXPORT
void tsm_screen_move_line_end(struct tsm_screen *con)
{
	if (!con)
		return;

	screen_inc_age(con);

	move_cursor(con, con->size_x - 1, con->cursor_y);
}

SHL_EXPORT
void tsm_screen_move_line_home(struct tsm_screen *con)
{
	if (!con)
		return;

	screen_inc_age(con);

	move_cursor(con, 0, con->cursor_y);
}

SHL_EXPORT
void tsm_screen_tab_right(struct tsm_screen *con, unsigned int num)
{
	unsigned int i, j, x;

	if (!con || !num)
		return;

	screen_inc_age(con);

	x = con->cursor_x;
	for (i = 0; i < num; ++i) {
		for (j = x + 1; j < con->size_x; ++j) {
			if (con->tab_ruler[j])
				break;
		}

		x = j;
		if (x + 1 >= con->size_x)
			break;
	}

	/* tabs never cause pending new-lines */
	if (x >= con->size_x)
		x = con->size_x - 1;

	move_cursor(con, x, con->cursor_y);
}

SHL_EXPORT
void tsm_screen_tab_left(struct tsm_screen *con, unsigned int num)
{
	unsigned int i, x;
	int j;

	if (!con || !num)
		return;

	screen_inc_age(con);

	x = con->cursor_x;

	/* cursor_x may exceed size_x (e.g. CHT then a wide glyph at the last
	 * column); clamp before indexing tab_ruler[0..size_x-1]. */
	if (x > con->size_x)
		x = con->size_x;
	for (i = 0; i < num; ++i) {
		for (j = x - 1; j > 0; --j) {
			if (con->tab_ruler[j])
				break;
		}

		if (j <= 0) {
			x = 0;
			break;
		}
		x = j;
	}

	move_cursor(con, x, con->cursor_y);
}

SHL_EXPORT
void tsm_screen_insert_lines(struct tsm_screen *con, unsigned int num)
{
	unsigned int i, j, max;

	if (!con || !num)
		return;

	if (con->cursor_y < con->margin_top ||
	    con->cursor_y > con->margin_bottom)
		return;

	screen_inc_age(con);
	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	max = con->margin_bottom - con->cursor_y + 1;
	if (num > max)
		num = max;
	if (num > TSM_SCREEN_LINE_CACHE_SIZE) {
		tsm_screen_insert_lines(con, TSM_SCREEN_LINE_CACHE_SIZE);
		tsm_screen_insert_lines(con, num - TSM_SCREEN_LINE_CACHE_SIZE);
		return;
	}

	struct line *cache[TSM_SCREEN_LINE_CACHE_SIZE];

	for (i = 0; i < num; ++i) {
		cache[i] = con->lines[con->margin_bottom - i];
		cache[i]->soft_wrapped = false;
		for (j = 0; j < con->size_x; ++j)
			screen_cell_init(con, &cache[i]->cells[j]);
	}

	if (num < max) {
		memmove(&con->lines[con->cursor_y + num],
			&con->lines[con->cursor_y],
			(max - num) * sizeof(struct line*));

		memcpy(&con->lines[con->cursor_y],
		       cache, num * sizeof(struct line*));
	}
	con->cursor_x = 0;
}

SHL_EXPORT
void tsm_screen_delete_lines(struct tsm_screen *con, unsigned int num)
{
	unsigned int i, j, max;

	if (!con || !num)
		return;

	if (con->cursor_y < con->margin_top ||
	    con->cursor_y > con->margin_bottom)
		return;

	screen_inc_age(con);
	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	max = con->margin_bottom - con->cursor_y + 1;
	if (num > max)
		num = max;
	if (num > TSM_SCREEN_LINE_CACHE_SIZE) {
		tsm_screen_delete_lines(con, TSM_SCREEN_LINE_CACHE_SIZE);
		tsm_screen_delete_lines(con, num - TSM_SCREEN_LINE_CACHE_SIZE);
		return;
	}

	struct line *cache[TSM_SCREEN_LINE_CACHE_SIZE];

	for (i = 0; i < num; ++i) {
		cache[i] = con->lines[con->cursor_y + i];
		cache[i]->soft_wrapped = false;
		for (j = 0; j < con->size_x; ++j)
			screen_cell_init(con, &cache[i]->cells[j]);
	}

	if (num < max) {
		memmove(&con->lines[con->cursor_y],
			&con->lines[con->cursor_y + num],
			(max - num) * sizeof(struct line*));

		memcpy(&con->lines[con->cursor_y + (max - num)],
		       cache, num * sizeof(struct line*));
	}
	con->cursor_x = 0;
}

SHL_EXPORT
void tsm_screen_insert_chars(struct tsm_screen *con, unsigned int num)
{
	struct cell *cells;
	unsigned int max, mv, i;

	if (!con || !num || !con->size_y || !con->size_x)
		return;

	screen_inc_age(con);
	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	if (con->cursor_x >= con->size_x)
		con->cursor_x = con->size_x - 1;
	if (con->cursor_y >= con->size_y)
		con->cursor_y = con->size_y - 1;

	max = con->size_x - con->cursor_x;
	if (num > max)
		num = max;
	mv = max - num;

	cells = con->lines[con->cursor_y]->cells;
	if (mv)
		memmove(&cells[con->cursor_x + num],
			&cells[con->cursor_x],
			mv * sizeof(*cells));

	for (i = 0; i < num; ++i)
		screen_cell_init(con, &cells[con->cursor_x + i]);
}

void tsm_screen_repeat_char(struct tsm_screen *con, unsigned int num)
{
	struct cell *cells;
	unsigned int max, i;

	if (!con || !num || !con->size_y || !con->size_x)
		return;

	screen_inc_age(con);
	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	if (con->cursor_x >= con->size_x)
		con->cursor_x = con->size_x - 1;
	if (con->cursor_y >= con->size_y)
		con->cursor_y = con->size_y - 1;

	if (!con->cursor_x)
		return;

	max = con->size_x - con->cursor_x;
	if (num > max)
		num = max;

	cells = con->lines[con->cursor_y]->cells;
	for (i = 0; i < num; i++)
		cells[con->cursor_x + i] = cells[con->cursor_x - 1];
	con->cursor_x += num;
}

SHL_EXPORT
void tsm_screen_delete_chars(struct tsm_screen *con, unsigned int num)
{
	struct cell *cells;
	unsigned int max, mv, i;

	if (!con || !num || !con->size_y || !con->size_x)
		return;

	screen_inc_age(con);
	/* TODO: more sophisticated ageing */
	con->age = con->age_cnt;

	if (con->cursor_x >= con->size_x)
		con->cursor_x = con->size_x - 1;
	if (con->cursor_y >= con->size_y)
		con->cursor_y = con->size_y - 1;

	max = con->size_x - con->cursor_x;
	if (num > max)
		num = max;
	mv = max - num;

	cells = con->lines[con->cursor_y]->cells;
	if (mv)
		memmove(&cells[con->cursor_x],
			&cells[con->cursor_x + num],
			mv * sizeof(*cells));

	for (i = 0; i < num; ++i)
		screen_cell_init(con, &cells[con->cursor_x + mv + i]);
}

SHL_EXPORT
void tsm_screen_erase_cursor(struct tsm_screen *con)
{
	unsigned int x;

	if (!con)
		return;

	screen_inc_age(con);

	if (con->cursor_x >= con->size_x)
		x = con->size_x - 1;
	else
		x = con->cursor_x;

	screen_erase_region(con, x, con->cursor_y, x, con->cursor_y, false);
}

SHL_EXPORT
void tsm_screen_erase_chars(struct tsm_screen *con, unsigned int num)
{
	unsigned int x;

	if (!con || !num)
		return;

	screen_inc_age(con);

	if (con->cursor_x >= con->size_x)
		x = con->size_x - 1;
	else
		x = con->cursor_x;

	screen_erase_region(con, x, con->cursor_y, x + num - 1, con->cursor_y,
			     false);
}

SHL_EXPORT
void tsm_screen_erase_cursor_to_end(struct tsm_screen *con,
				        bool protect)
{
	unsigned int x;

	if (!con)
		return;

	screen_inc_age(con);

	if (con->cursor_x >= con->size_x)
		x = con->size_x - 1;
	else
		x = con->cursor_x;

	screen_erase_region(con, x, con->cursor_y, con->size_x - 1,
			     con->cursor_y, protect);
}

SHL_EXPORT
void tsm_screen_erase_home_to_cursor(struct tsm_screen *con,
					 bool protect)
{
	if (!con)
		return;

	screen_inc_age(con);

	screen_erase_region(con, 0, con->cursor_y, con->cursor_x,
			     con->cursor_y, protect);
}

SHL_EXPORT
void tsm_screen_erase_current_line(struct tsm_screen *con,
				       bool protect)
{
	if (!con)
		return;

	screen_inc_age(con);

	screen_erase_region(con, 0, con->cursor_y, con->size_x - 1,
			     con->cursor_y, protect);
}

SHL_EXPORT
void tsm_screen_erase_screen_to_cursor(struct tsm_screen *con,
					   bool protect)
{
	if (!con)
		return;

	screen_inc_age(con);

	screen_erase_region(con, 0, 0, con->cursor_x, con->cursor_y, protect);
}

SHL_EXPORT
void tsm_screen_erase_cursor_to_screen(struct tsm_screen *con,
					   bool protect)
{
	unsigned int x;

	if (!con)
		return;

	screen_inc_age(con);

	if (con->cursor_x >= con->size_x)
		x = con->size_x - 1;
	else
		x = con->cursor_x;

	screen_erase_region(con, x, con->cursor_y, con->size_x - 1,
			     con->size_y - 1, protect);
}

SHL_EXPORT
void tsm_screen_erase_screen(struct tsm_screen *con, bool protect)
{
	if (!con)
		return;

	screen_inc_age(con);

	screen_erase_region(con, 0, 0, con->size_x - 1, con->size_y - 1,
			     protect);
}

SHL_EXPORT
enum tsm_screen_cursor_style tsm_screen_get_cursor_style(struct tsm_screen *con)
{
	if (!con)
		return 0;

	return con->cstyle;
}

SHL_EXPORT
void tsm_screen_set_cursor_style(struct tsm_screen *con, enum tsm_screen_cursor_style type)
{
	if (!con)
		return;

	con->cstyle = type;
}
