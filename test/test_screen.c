/*
 * TSM - Screen Management Tests
 *
 * Copyright (c) 2018 Aetf <aetf@unlimitedcodeworks.xyz>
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

#include "test_common.h"
#include "libtsm.h"
#include "libtsm-int.h"

START_TEST(test_screen_init)
{
    struct tsm_screen *screen;
	int r;

	r = tsm_screen_new(&screen, NULL, NULL);
	ck_assert_int_eq(r, 0);

	tsm_screen_unref(screen);
	screen = NULL;
}
END_TEST

static int collect_first_cell(struct tsm_screen *screen, uint64_t id,
    const uint32_t *chars, size_t length, unsigned int width,
    unsigned int x, unsigned int y, const struct tsm_screen_attr *attr,
    tsm_age_t age, void *data)
{
    (void)screen; (void)id; (void)width; (void)attr; (void)age;
    if (x == 0 && y == 0)
        *(uint32_t *)data = length ? chars[0] : 0;
    return 0;
}

START_TEST(test_screen_draw_scrollback)
{
    struct tsm_screen *screen;
    struct tsm_screen_attr attr = {0};
    uint32_t first = 0;
    unsigned int position;
    int r = tsm_screen_new(&screen, NULL, NULL);
    ck_assert_int_eq(r, 0);
    ck_assert_int_eq(tsm_screen_resize(screen, 3, 2), 0);
    tsm_screen_set_max_sb(screen, 4);
    tsm_screen_write(screen, 'A', &attr);
    tsm_screen_newline(screen);
    tsm_screen_newline(screen);
    ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 1);
    position = tsm_screen_sb_get_line_pos(screen);
    tsm_screen_draw_scrollback(screen, 1, collect_first_cell, &first);
    ck_assert_uint_eq(first, 'A');
    ck_assert_uint_eq(tsm_screen_sb_get_line_pos(screen), position);
    first = 0;
    tsm_screen_draw_scrollback(screen, 0, collect_first_cell, &first);
    ck_assert_uint_ne(first, 'A');
    ck_assert_uint_eq(tsm_screen_sb_get_line_pos(screen), position);
    tsm_screen_unref(screen);
}
END_TEST

START_TEST(test_screen_null)
{
    int r;
    unsigned int n;

    r = tsm_screen_new(NULL, NULL, NULL);
    ck_assert_int_eq(r, -EINVAL);

    tsm_screen_ref(NULL);
    tsm_screen_unref(NULL);

    tsm_screen_set_opts(NULL, 0u);
	tsm_screen_reset_opts(NULL, 0u);

	n = tsm_screen_get_opts(NULL);
	ck_assert_int_eq(n, 0);

	n = tsm_screen_get_width(NULL);
	ck_assert_int_eq(n, 0);

	n = tsm_screen_get_height(NULL);
	ck_assert_int_eq(n, 0);

	r = tsm_screen_resize(NULL, 0, 0);
	ck_assert_int_eq(r, -EINVAL);

	r = tsm_screen_set_margins(NULL, 0u, 0u);
	ck_assert_int_eq(r, -EINVAL);

	tsm_screen_set_max_sb(NULL, 0u);

	tsm_screen_clear_sb(NULL);

	tsm_screen_sb_up(NULL, 0u);
	tsm_screen_sb_down(NULL, 0u);
	tsm_screen_sb_page_up(NULL, 0u);
	tsm_screen_sb_page_down(NULL, 0u);
	tsm_screen_sb_reset(NULL);

	tsm_screen_set_def_attr(NULL, NULL);

	tsm_screen_reset(NULL);

	tsm_screen_set_flags(NULL, 0u);
	tsm_screen_reset_flags(NULL, 0u);

	n = tsm_screen_get_flags(NULL);
	ck_assert_int_eq(n, 0);

	n = tsm_screen_get_cursor_x(NULL);
	ck_assert_int_eq(n, 0);

	n = tsm_screen_get_cursor_y(NULL);
	ck_assert_int_eq(n, 0);

	tsm_screen_set_tabstop(NULL);
	tsm_screen_reset_tabstop(NULL);
	tsm_screen_reset_all_tabstops(NULL);

	tsm_screen_write(NULL, 0u, NULL);

	tsm_screen_newline(NULL);

	tsm_screen_scroll_up(NULL, 0u);
	tsm_screen_scroll_down(NULL, 0u);

	tsm_screen_move_to(NULL, 0u, 0u);
	tsm_screen_move_up(NULL, 0u, false);
	tsm_screen_move_down(NULL, 0u, false);
	tsm_screen_move_right(NULL, 0u);
	tsm_screen_move_left(NULL, 0u);
	tsm_screen_move_line_end(NULL);
	tsm_screen_move_line_home(NULL);

	tsm_screen_tab_right(NULL, 0u);
	tsm_screen_tab_left(NULL, 0u);

	tsm_screen_insert_lines(NULL, 0u);
	tsm_screen_delete_lines(NULL, 0u);
	tsm_screen_insert_chars(NULL, 0u);
	tsm_screen_delete_chars(NULL, 0u);

	tsm_screen_erase_cursor(NULL);
	tsm_screen_erase_chars(NULL, 0u);
	tsm_screen_erase_cursor_to_end(NULL, false);
	tsm_screen_erase_home_to_cursor(NULL, false);
	tsm_screen_erase_current_line(NULL, false);
	tsm_screen_erase_screen_to_cursor(NULL, false);
	tsm_screen_erase_cursor_to_screen(NULL, false);
	tsm_screen_erase_screen(NULL, false);
}
END_TEST

START_TEST(test_screen_resize_alt_colors)
{
	struct tsm_screen *screen;
	struct line *line;
	int r, y, x;
	struct tsm_screen_attr *attr;
	struct tsm_screen_attr new_attr;

	r = tsm_screen_new(&screen, NULL, NULL);
	ck_assert_int_eq(r, 0);

	/* start with an initial 2x2 screen */
	r = tsm_screen_resize(screen, 2, 2);
	ck_assert_int_eq(r, 0);

	/* switch to alternate screen */
	tsm_screen_set_flags(screen, TSM_SCREEN_ALTERNATE);

	/* change background color to red */
	memset(&new_attr, 0, sizeof(new_attr));
	new_attr.br = 255;
	new_attr.bg = 0;
	new_attr.bb = 0;

	tsm_screen_set_def_attr(screen, &new_attr);
	tsm_screen_erase_screen(screen, false);

	/* now all cells should be red */
	for (y = 0; y < screen->size_y; y++) {
		line = screen->lines[y];
		for (x = 0; x < screen->size_x; x++) {
			attr = &line->cells[x].attr;
			ck_assert_int_eq(attr->br, 255);
			ck_assert_int_eq(attr->bg, 0);
			ck_assert_int_eq(attr->bb, 0);
		}
	}

	/* enlarge to 4x4 while on alternate screen */
	r = tsm_screen_resize(screen, 4, 4);
	ck_assert_int_eq(r, 0);

	/* leave alternate screen */
	tsm_screen_reset_flags(screen, TSM_SCREEN_ALTERNATE);

	/* now all cells should be black (including the new ones) */
	for (y = 0; y < screen->size_y; y++) {
		line = screen->lines[y];
		for (x = 0; x < screen->size_x; x++) {
			attr = &line->cells[x].attr;
			ck_assert_int_eq(attr->br, 0);
			ck_assert_int_eq(attr->bg, 0);
			ck_assert_int_eq(attr->bb, 0);
		}
	}

	tsm_screen_unref(screen);
	screen = NULL;
}
END_TEST

START_TEST(test_screen_sb_get_line_pos)
{
	struct tsm_screen *screen;
	int r;

	r = tsm_screen_new(&screen, NULL, NULL);
	ck_assert_int_eq(r, 0);

	r = tsm_screen_resize(screen, 5, 5);
	ck_assert_int_eq(r, 0);

	tsm_screen_set_max_sb(screen, 5);

	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 0);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 0);

	/* fill up screen */
	tsm_screen_newline(screen);
	tsm_screen_newline(screen);
	tsm_screen_newline(screen);
	tsm_screen_newline(screen);

	/* create first entry in scrollback buffer */
	tsm_screen_newline(screen);

	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 1);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 1);

	tsm_screen_newline(screen);

	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 2);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 2);

	tsm_screen_newline(screen);

	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 3);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 3);

	/* scroll up by one (third line of sb) */
	tsm_screen_sb_up(screen, 1);
	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 3);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 2);

	/* scroll up by one (second line of sb) */
	tsm_screen_sb_up(screen, 1);
	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 3);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 1);

	/* scroll up by one (first line of sb) */
	tsm_screen_sb_up(screen, 1);
	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 3);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 0);

	/* scroll up beyond top end of buffer */
	tsm_screen_sb_up(screen, 1);
	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 3);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 0);

	/* scroll out of scrollback buffer */
	tsm_screen_sb_down(screen, 3);
	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 3);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 3);

	tsm_screen_newline(screen);
	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 4);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 4);

	tsm_screen_newline(screen);
	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 5);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 5);

	tsm_screen_sb_up(screen, 2);
	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 5);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 3);

	tsm_screen_newline(screen);
	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 5);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 2);

	r = tsm_screen_resize(screen, 5, 3);
	ck_assert_int_eq(r, 0);

	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 5);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 0);

	r = tsm_screen_resize(screen, 5, 5);
	ck_assert_int_eq(r, 0);

	ck_assert_int_eq(tsm_screen_sb_get_line_count(screen), 3);
	ck_assert_int_eq(tsm_screen_sb_get_line_pos(screen), 0);

	tsm_screen_unref(screen);
	screen = NULL;
}
END_TEST


struct draw_since_ctx {
	unsigned int row0_drawn;
	unsigned int row0_selected;
};

static int collect_row0_since(struct tsm_screen *screen, uint64_t id,
	const uint32_t *chars, size_t length, unsigned int width,
	unsigned int x, unsigned int y, const struct tsm_screen_attr *attr,
	tsm_age_t age, void *data)
{
	struct draw_since_ctx *ctx = data;
	(void)screen; (void)id; (void)chars; (void)length;
	(void)width; (void)x; (void)age;
	if (y == 0) {
		++ctx->row0_drawn;
		if (attr->selected)
			++ctx->row0_selected;
	}
	return 0;
}

START_TEST(test_screen_packed_draw_since)
{
	struct tsm_screen *screen;
	struct tsm_screen_attr attr;
	struct draw_since_ctx ctx;
	const char *word = "hello";
	tsm_age_t age;
	size_t i;

	ck_assert_int_eq(tsm_screen_new(&screen, NULL, NULL), 0);
	ck_assert_int_eq(tsm_screen_resize(screen, 20, 3), 0);
	tsm_screen_set_max_sb(screen, 10);

	attr = screen->def_attr;
	for (i = 0; word[i]; ++i)
		tsm_screen_write(screen, (tsm_symbol_t)word[i], &attr);
	tsm_screen_newline(screen);
	tsm_screen_newline(screen);
	tsm_screen_newline(screen);
	ck_assert_uint_eq(tsm_screen_sb_get_line_count(screen), 1);

	tsm_screen_sb_up(screen, 1);
	ck_assert_ptr_ne(screen->sb.pos, NULL);
	ck_assert_ptr_ne(screen->sb.pos->packed, NULL);
	ck_assert_uint_eq(screen->sb.pos->size, 5);

	memset(&ctx, 0, sizeof(ctx));
	age = tsm_screen_draw_since(screen, 0, collect_row0_since, &ctx);
	ck_assert_uint_eq(ctx.row0_drawn, 20);

	/* Advancing screen age on another row must not mark unchanged packed
	 * trailing blanks dirty. */
	tsm_screen_selection_start(screen, 0, 2);
	memset(&ctx, 0, sizeof(ctx));
	age = tsm_screen_draw_since(screen, age, collect_row0_since, &ctx);
	ck_assert_uint_ne(age, 0);
	ck_assert_uint_eq(ctx.row0_drawn, 0);

	/* Selecting cells strictly in the blank tail (x >= line->size) must
	 * age the packed line so incremental draw repaints the highlight. */
	tsm_screen_selection_start(screen, 10, 0);
	tsm_screen_selection_target(screen, 15, 0);
	memset(&ctx, 0, sizeof(ctx));
	age = tsm_screen_draw_since(screen, age, collect_row0_since, &ctx);
	ck_assert_uint_eq(ctx.row0_drawn, 20);
	ck_assert_uint_eq(ctx.row0_selected, 6);

	/* Clearing the blank-tail selection must also age the packed line. */
	tsm_screen_selection_reset(screen);
	memset(&ctx, 0, sizeof(ctx));
	age = tsm_screen_draw_since(screen, age, collect_row0_since, &ctx);
	ck_assert_uint_eq(ctx.row0_drawn, 20);
	ck_assert_uint_eq(ctx.row0_selected, 0);

	memset(&ctx, 0, sizeof(ctx));
	age = tsm_screen_draw_since(screen, age, collect_row0_since, &ctx);
	ck_assert_uint_ne(age, 0);
	ck_assert_uint_eq(ctx.row0_drawn, 0);

	tsm_screen_unref(screen);
}
END_TEST

struct row0_bg_ctx {
	uint8_t bg[32];
	int8_t bccode[32];
};

static int collect_row0_bg(struct tsm_screen *screen, uint64_t id,
	const uint32_t *chars, size_t length, unsigned int width,
	unsigned int x, unsigned int y, const struct tsm_screen_attr *attr,
	tsm_age_t age, void *data)
{
	struct row0_bg_ctx *ctx = data;
	(void)screen; (void)id; (void)chars; (void)length;
	(void)width; (void)age;
	if (y == 0 && x < 32) {
		ctx->bg[x] = attr->bg;
		ctx->bccode[x] = attr->bccode;
	}
	return 0;
}

START_TEST(test_screen_packed_widen_style)
{
	struct tsm_screen *screen;
	struct tsm_screen_attr def_attr, green_attr;
	struct row0_bg_ctx ctx;
	unsigned int x;

	ck_assert_int_eq(tsm_screen_new(&screen, NULL, NULL), 0);
	ck_assert_int_eq(tsm_screen_resize(screen, 10, 2), 0);
	tsm_screen_set_max_sb(screen, 10);

	def_attr = screen->def_attr;
	green_attr = def_attr;
	green_attr.bccode = TSM_COLOR_GREEN;
	green_attr.bg = 200;

	/* Advance onto a newly allocated 10-column line, write "hi" and
	 * BCE-erase the rest of the 10-column row in green. */
	tsm_screen_newline(screen);
	tsm_screen_newline(screen);
	tsm_screen_set_def_attr(screen, &green_attr);
	tsm_screen_write(screen, 'h', &green_attr);
	tsm_screen_write(screen, 'i', &green_attr);
	tsm_screen_erase_cursor_to_end(screen, false);
	tsm_screen_set_def_attr(screen, &def_attr);

	/* Push the green-tail line into scrollback so it is packed. */
	tsm_screen_newline(screen);
	tsm_screen_newline(screen);
	ck_assert_uint_eq(tsm_screen_sb_get_line_count(screen), 3);

	/* Widening while packed must not bleed the green tail past column 9. */
	ck_assert_int_eq(tsm_screen_resize(screen, 16, 2), 0);
	tsm_screen_sb_up(screen, 1);
	ck_assert_ptr_ne(screen->sb.pos, NULL);
	ck_assert_ptr_ne(screen->sb.pos->packed, NULL);
	ck_assert_uint_eq(screen->sb.pos->size, 2);

	memset(&ctx, 0, sizeof(ctx));
	tsm_screen_draw(screen, collect_row0_bg, &ctx);
	for (x = 0; x < 10; ++x) {
		ck_assert_int_eq(ctx.bccode[x], TSM_COLOR_GREEN);
		ck_assert_uint_eq(ctx.bg[x], 200);
	}
	for (x = 10; x < 16; ++x) {
		ck_assert_int_eq(ctx.bccode[x], TSM_COLOR_BACKGROUND);
		ck_assert_uint_eq(ctx.bg[x], 0);
	}

	/* Unpacking back onto the widened screen keeps the same boundary. */
	tsm_screen_sb_reset(screen);
	ck_assert_int_eq(tsm_screen_resize(screen, 16, 3), 0);
	memset(&ctx, 0, sizeof(ctx));
	tsm_screen_draw(screen, collect_row0_bg, &ctx);
	for (x = 0; x < 10; ++x) {
		ck_assert_int_eq(ctx.bccode[x], TSM_COLOR_GREEN);
		ck_assert_uint_eq(ctx.bg[x], 200);
	}
	for (x = 10; x < 16; ++x) {
		ck_assert_int_eq(ctx.bccode[x], TSM_COLOR_BACKGROUND);
		ck_assert_uint_eq(ctx.bg[x], 0);
	}
	tsm_screen_unref(screen);

	/* Shrink, unpack, and widen back: original green tail [0..9] survives. */
	ck_assert_int_eq(tsm_screen_new(&screen, NULL, NULL), 0);
	ck_assert_int_eq(tsm_screen_resize(screen, 10, 2), 0);
	tsm_screen_set_max_sb(screen, 10);
	tsm_screen_newline(screen);
	tsm_screen_newline(screen);
	tsm_screen_set_def_attr(screen, &green_attr);
	tsm_screen_write(screen, 'h', &green_attr);
	tsm_screen_write(screen, 'i', &green_attr);
	tsm_screen_erase_cursor_to_end(screen, false);
	tsm_screen_set_def_attr(screen, &def_attr);
	tsm_screen_newline(screen);
	tsm_screen_newline(screen);
	ck_assert_int_eq(tsm_screen_resize(screen, 6, 2), 0);
	ck_assert_int_eq(tsm_screen_resize(screen, 6, 3), 0);
	ck_assert_int_eq(tsm_screen_resize(screen, 10, 3), 0);
	memset(&ctx, 0, sizeof(ctx));
	tsm_screen_draw(screen, collect_row0_bg, &ctx);
	for (x = 0; x < 10; ++x) {
		ck_assert_int_eq(ctx.bccode[x], TSM_COLOR_GREEN);
		ck_assert_uint_eq(ctx.bg[x], 200);
	}
	tsm_screen_unref(screen);
}
END_TEST

TEST_DEFINE_CASE(misc)
	TEST(test_screen_init)
	TEST(test_screen_null)
	TEST(test_screen_resize_alt_colors)
	TEST(test_screen_sb_get_line_pos)
	TEST(test_screen_draw_scrollback)
	TEST(test_screen_packed_draw_since)
	TEST(test_screen_packed_widen_style)
TEST_END_CASE

TEST_DEFINE(
	TEST_SUITE(screen,
		TEST_CASE(misc),
		TEST_END
	)
)
