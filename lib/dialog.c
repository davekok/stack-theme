/* The theme dialog (PLAN.md §8), laid out like StackFolder: a frame with its
 * own title bar, the themes in a black inset on the left, ending in a + that
 * makes a new one, and the selected theme's details on the right: colours,
 * and the details of the selected theme on the right as in StackFolder: the
 * title with a pen, the facts (colours), and below a bar with Use, a
 * Background | Code switcher and Delete. Background shows the path and a
 * preview that takes dropped images; Code is the theme file itself.
 *
 * Your own themes save as you change them; if the theme is in use, the whole
 * desktop follows. Predefined themes are read-only: copy one to change it.
 * The dialog styles itself with the theme's colours, so it follows too. */
#include "stack-theme.h"
#include "core/core.h"

#include <gtksourceview/gtksource.h>

#include <errno.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define N_SWATCH 5
static const int swatch_keys[N_SWATCH] = { ST_KEY_FRAME, ST_KEY_BASE, ST_KEY_TEXT, ST_KEY_ACCENT,
                                           ST_KEY_DANGER };
static const char *mode_names[] = { "fill", "fit", "center", "tile", "stretch", "solid" };
#define PANE_W 380
#define PICK_NONE (-1)
#define PICK_BG   (-2)
#define PREVIEW_W (PANE_W - 32)

typedef struct {
    char *id;                   /* file name without .stack-theme */
    char *path;                 /* NULL: the built-in Stack Dark */
    char *name;
    gboolean user;              /* in ~/.stack/themes */
    StVal sw[N_SWATCH];
    GtkWidget *row, *check, *label, *swatch[N_SWATCH];
} Entry;

typedef struct {
    char *name;
    int key;                    /* -1: a helper of the theme's own file */
    gboolean primary;           /* a colour button, else a formula field */
    char *own;                  /* what this theme sets, or NULL */
    int line;                   /* where it is in the generated text */
    GtkWidget *button, *entry, *swatch, *reset, *msg;
} KeyRow;

typedef struct Dlg Dlg;

/* A value shown as a quiet label; the pen beside it makes it editable. */
typedef struct {
    Dlg *d;
    GtkWidget *box;             /* the field, then its buttons after it */
    GtkWidget *field, *stack, *label, *text, *pen, *check, *cross;
    char *value;
    char *placeholder;
    char *current;              /* what editing starts from when value is unset */
    gboolean centred;           /* centred while shown, full width while editing */
    void (*commit)(Dlg *d, const char *text);
    gboolean editing;
} PenField;

struct Dlg {
    GtkWindow *win;
    StackTheme *theme;          /* the user's theme, followed live */
    char *home;
    GtkLabel *hint;
    GtkLabel *wtitle;           /* the selected theme, in the title bar */

    /* the inset */
    GtkListBox *list;
    GPtrArray *entries;
    GtkSwitch *greeter;
    GtkLabel *greeter_note;
    gboolean greeter_busy;

    /* the details of the selected theme */
    GtkWidget *details;         /* the scrolled window's child, rebuilt per theme */
    GtkScrolledWindow *details_scroll;
    char *sel_id, *sel_path;
    gboolean sel_user;
    PenField *name_field, *path_field;
    GtkDropDown *extends;
    GPtrArray *ext_ids;
    KeyRow *rows;
    int nrows;
    char *image;                /* own background settings: NULL / -1 inherit */
    int mode;
    char *bgcolor;
    GtkWidget *preview, *mode_dd, *bg_button, *bg_reset, *use_btn;
    GtkWidget *bg_row;          /* Mode and Colour, as wide as the drawn preview */
    int bg_inset;
    guint bg_inset_id;
    GtkLabel *status;
    GtkScrolledWindow *facts_scroll;
    GtkWidget *bar_stack;       /* the buttons, or the delete question */
    GtkSourceBuffer *code;
    GtkWidget *code_view;
    GtkLabel *code_status;
    guint code_id;

    /* the colour bars, and the picker that takes the preview's place */
    GtkWidget *views;           /* Background, Derived, Code, and the picker */
    GtkWidget *derived_scroll;
    GtkWidget *bar_hint, *term_hint;
    GtkWidget *bg_cell;
    GPtrArray *cells;           /* every swatch cell, to redraw the selected one */
    int pick;                   /* row index, PICK_BG, or PICK_NONE */
    double h, s, v;             /* the picker's colour */
    GtkWidget *pick_name, *pick_hex, *pick_reset, *pick_stack, *pick_body;
    GtkWidget *sv, *hue, *hex_entry, *custom_box;
    GtkWidget *pick_head;       /* takes the view bar's place while picking */
    const char *prev_view;      /* where Close goes back to */
    GPtrArray *custom;          /* "#rrggbb", from ~/.stack/colors */
    int custom_sel;             /* the slot the editor changes, or -1 */
    GtkWidget *custom_add;
    guint custom_save_id;
    guint eval_id;
    char *preview_text;         /* what the preview file holds, once written */
    gboolean filling;           /* setting widgets: ignore their signals */
    gboolean dirty;             /* changed since the last save */

    /* what the preview draws */
    GdkPixbuf *pv_pix;
    char *pv_path;
    int pv_w, pv_h;             /* the image's own size */
    int pv_mode;
    StVal pv_bg;
};

static Dlg *the;

/* ------------------------------------------------------------ helpers */

static GtkWidget *symbolic_image(const char *icon)
{
    static GtkIconTheme *adwaita;
    if (!adwaita)
        adwaita = g_object_new(GTK_TYPE_ICON_THEME, "display", gdk_display_get_default(),
                               "theme-name", "Adwaita", NULL);
    if (!gtk_icon_theme_has_icon(adwaita, icon))
        return gtk_image_new_from_icon_name(icon);
    GtkIconPaintable *p = gtk_icon_theme_lookup_icon(adwaita, icon, NULL, 16, 2, GTK_TEXT_DIR_NONE,
                                                     GTK_ICON_LOOKUP_FORCE_SYMBOLIC);
    GtkWidget *image = gtk_image_new_from_paintable(GDK_PAINTABLE(p));
    gtk_image_set_pixel_size(GTK_IMAGE(image), 16);
    g_object_unref(p);
    return image;
}

/* StackFolder's glyphs: drawn in the widget's colour, 9 px in a 12 px box */
typedef enum { GLYPH_MINIMIZE, GLYPH_MAXIMIZE, GLYPH_CLOSE, GLYPH_PLUS, GLYPH_PEN, GLYPH_CHECK, GLYPH_UNDO } Glyph;

static void glyph_draw(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
    Glyph glyph = GPOINTER_TO_INT(data);
    GdkRGBA color;
    gtk_widget_get_color(GTK_WIDGET(area), &color);
    gdk_cairo_set_source_rgba(cr, &color);
    cairo_set_line_width(cr, 1.5);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    const double s = 9, x = (w - s) / 2.0, y = (h - s) / 2.0;
    switch (glyph) {
    case GLYPH_MINIMIZE:
        cairo_move_to(cr, x + 0.75, y + s - 0.75);
        cairo_line_to(cr, x + s - 0.75, y + s - 0.75);
        break;
    case GLYPH_MAXIMIZE: {
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(area));
        if (GTK_IS_WINDOW(root) && gtk_window_is_maximized(GTK_WINDOW(root))) {
            cairo_rectangle(cr, x + 0.75, y + 2.75, s - 3.5, s - 3.5);     /* restore */
            cairo_move_to(cr, x + 2.75, y + 2.75);
            cairo_line_to(cr, x + 2.75, y + 0.75);
            cairo_line_to(cr, x + s - 0.75, y + 0.75);
            cairo_line_to(cr, x + s - 0.75, y + s - 2.75);
            cairo_line_to(cr, x + s - 2.75, y + s - 2.75);
        } else {
            cairo_rectangle(cr, x + 0.75, y + 0.75, s - 1.5, s - 1.5);
        }
        break;
    }
    case GLYPH_CLOSE:
        cairo_move_to(cr, x + 0.75, y + 0.75);
        cairo_line_to(cr, x + s - 0.75, y + s - 0.75);
        cairo_move_to(cr, x + s - 0.75, y + 0.75);
        cairo_line_to(cr, x + 0.75, y + s - 0.75);
        break;
    case GLYPH_PLUS:
        cairo_move_to(cr, x + 0.75, y + s / 2);
        cairo_line_to(cr, x + s - 0.75, y + s / 2);
        cairo_move_to(cr, x + s / 2, y + 0.75);
        cairo_line_to(cr, x + s / 2, y + s - 0.75);
        break;
    case GLYPH_PEN:     /* a pencil leaning right: its body, then the tip */
        cairo_move_to(cr, x + s - 2.5, y + 0.75);
        cairo_line_to(cr, x + s - 0.75, y + 2.5);
        cairo_line_to(cr, x + 2.5, y + s - 0.75);
        cairo_line_to(cr, x + 0.75, y + s - 0.75);
        cairo_line_to(cr, x + 0.75, y + s - 2.5);
        cairo_close_path(cr);
        cairo_move_to(cr, x + s - 4, y + 2.25);
        cairo_line_to(cr, x + s - 2.25, y + 4);
        break;
    case GLYPH_UNDO:    /* an arrow pointing left that turns back on itself */
        cairo_move_to(cr, x + 3, y + 0.75);
        cairo_line_to(cr, x + 0.75, y + 3);
        cairo_line_to(cr, x + 3, y + 5.25);
        cairo_move_to(cr, x + 0.75, y + 3);
        cairo_line_to(cr, x + 5.5, y + 3);
        cairo_arc(cr, x + 5.5, y + 5.875, 2.875, -G_PI / 2, G_PI / 2);
        cairo_line_to(cr, x + 2.5, y + s - 0.25);
        break;
    case GLYPH_CHECK:
        cairo_move_to(cr, x + 0.75, y + s * 0.55);
        cairo_line_to(cr, x + s * 0.38, y + s - 1.25);
        cairo_line_to(cr, x + s - 0.75, y + 1.25);
        break;
    }
    cairo_stroke(cr);
}

static GtkWidget *glyph_new(Glyph glyph)
{
    GtkWidget *area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), 12);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), 12);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), glyph_draw, GINT_TO_POINTER(glyph), NULL);
    gtk_widget_set_halign(area, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(area, GTK_ALIGN_CENTER);
    gtk_widget_set_can_target(area, FALSE);
    return area;
}

/* No tooltips: hovering shows the hint in the title bar. */
static void on_hint_enter(GtkEventControllerMotion *c, double x, double y, gpointer data)
{
    (void)x; (void)y; (void)data;
    GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(c));
    if (the) {
        gtk_label_set_text(the->hint, g_object_get_data(G_OBJECT(w), "st-hint"));
        gtk_widget_set_visible(GTK_WIDGET(the->hint), TRUE);
    }
}

static void on_hint_leave(GtkEventControllerMotion *c, gpointer data)
{
    (void)c; (void)data;
    if (the) {
        gtk_label_set_text(the->hint, "");
        gtk_widget_set_visible(GTK_WIDGET(the->hint), FALSE);
    }
}

/* a message in the hint's place; "" hides it */
static void say(Dlg *d, const char *text)
{
    gtk_label_set_text(d->hint, text);
    gtk_widget_set_visible(GTK_WIDGET(d->hint), text && *text);
}

static void add_hint(GtkWidget *w, const char *text)
{
    g_object_set_data_full(G_OBJECT(w), "st-hint", g_strdup(text), g_free);
    GtkEventController *m = gtk_event_controller_motion_new();
    g_signal_connect(m, "enter", G_CALLBACK(on_hint_enter), NULL);
    g_signal_connect(m, "leave", G_CALLBACK(on_hint_leave), NULL);
    gtk_widget_add_controller(w, m);
}

static GtkWidget *glyph_button(Glyph glyph, const char *hint, const char *klass)
{
    GtkWidget *b = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(b), glyph_new(glyph));
    gtk_widget_add_css_class(b, klass);
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    if (hint)
        add_hint(b, hint);
    return b;
}

static GtkWidget *pill(const char *text, const char *klass)
{
    GtkWidget *b = gtk_button_new_with_label(text);
    gtk_widget_add_css_class(b, "st-pill");
    if (klass)
        gtk_widget_add_css_class(b, klass);
    gtk_widget_set_focusable(b, FALSE);
    return b;
}

static GtkWidget *heading(const char *text)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_widget_add_css_class(l, "st-heading");
    return l;
}

static GtkWidget *key_label(const char *text)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 1);      /* right-aligned, against its value */
    gtk_widget_add_css_class(l, "st-key");
    return l;
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

static void draw_swatch(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer data)
{
    (void)data;
    StVal *v = g_object_get_data(G_OBJECT(a), "st-color");
    if (!v || v->type != ST_V_COLOR)
        return;
    rounded(cr, .5, .5, w - 1, h - 1, 3);
    cairo_set_source_rgba(cr, v->r, v->g, v->b, v->a);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, .5, .5, .5, .45);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

static GtkWidget *swatch_new(int w, int h)
{
    GtkWidget *a = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(a), w);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(a), h);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(a), draw_swatch, NULL, NULL);
    gtk_widget_set_valign(a, GTK_ALIGN_CENTER);
    return a;
}

static void swatch_set(GtkWidget *a, const StVal *v)
{
    g_object_set_data_full(G_OBJECT(a), "st-color", g_memdup2(v, sizeof *v), g_free);
    gtk_widget_queue_draw(a);
}

static StOptions options(Dlg *d, int want_info)
{
    StOptions o = { .home = d->home, .datadir = stack_theme_data_dir(), .want_info = want_info };
    return o;
}

static char *user_dir(Dlg *d)
{
    return g_build_filename(d->home, ".stack", "themes", NULL);
}

static char *default_link(Dlg *d)
{
    return g_build_filename(d->home, ".stack", "themes", "default.stack-theme", NULL);
}

static char *current_path(Dlg *d)
{
    char *link = default_link(d);
    char *p = realpath(link, NULL);
    g_free(link);
    return p;
}

static gboolean same_file(const char *a, const char *b)
{
    if (!a || !b)
        return FALSE;
    char *x = realpath(a, NULL), *y = realpath(b, NULL);
    gboolean same = x && y && strcmp(x, y) == 0;
    free(x);
    free(y);
    return same;
}

/* ------------------------------------------------------------ pen fields */

static void pen_show(PenField *f)
{
    const char *shown = f->value && *f->value ? f->value : f->placeholder ? f->placeholder : "";
    gtk_label_set_text(GTK_LABEL(f->label), shown);
    if (f->value && *f->value)
        gtk_widget_remove_css_class(f->label, "st-placeholder");
    else
        gtk_widget_add_css_class(f->label, "st-placeholder");
}

static void pen_set(PenField *f, const char *value, const char *placeholder)
{
    if (value != f->value) {
        char *v = g_strdup(value);
        g_free(f->value);
        f->value = v;
    }
    if (placeholder != f->placeholder) {
        char *p = g_strdup(placeholder);
        g_free(f->placeholder);
        f->placeholder = p;
    }
    if (!f->editing)
        pen_show(f);
}

static void pen_stop(PenField *f, gboolean commit)
{
    if (!f->editing)
        return;
    f->editing = FALSE;
    gtk_widget_remove_css_class(f->field, "st-editing");
    if (f->centred) {
        gtk_widget_set_halign(f->box, GTK_ALIGN_CENTER);
        gtk_widget_set_hexpand(f->field, FALSE);
        gtk_widget_set_hexpand(f->stack, FALSE);
    }
    gtk_stack_set_visible_child_name(GTK_STACK(f->stack), "show");
    gtk_widget_set_visible(f->pen, TRUE);
    gtk_widget_set_visible(f->check, FALSE);
    gtk_widget_set_visible(f->cross, FALSE);
    if (commit) {
        char *t = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(f->text))));
        f->commit(f->d, t);
        g_free(t);
    }
    pen_show(f);
}

static void pen_centre(PenField *f)
{
    f->centred = TRUE;
    gtk_widget_set_halign(f->box, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(f->field, FALSE);
    gtk_widget_set_hexpand(f->stack, FALSE);
}

static void on_pen(GtkButton *b, gpointer data)
{
    (void)b;
    PenField *f = data;
    f->editing = TRUE;
    gtk_widget_add_css_class(f->field, "st-editing");
    if (f->centred) {
        gtk_widget_set_halign(f->box, GTK_ALIGN_FILL);    /* room to type */
        gtk_widget_set_hexpand(f->field, TRUE);
        gtk_widget_set_hexpand(f->stack, TRUE);
    }
    gtk_editable_set_text(GTK_EDITABLE(f->text), f->value ? f->value : f->current ? f->current : "");
    gtk_stack_set_visible_child_name(GTK_STACK(f->stack), "edit");
    gtk_widget_set_visible(f->pen, FALSE);
    gtk_widget_set_visible(f->check, TRUE);
    gtk_widget_set_visible(f->cross, TRUE);
    gtk_widget_grab_focus(f->text);
    gtk_editable_select_region(GTK_EDITABLE(f->text), 0, -1);    /* typing replaces it */
}

static void on_pen_check(GtkButton *b, gpointer data)
{
    (void)b;
    pen_stop(data, TRUE);
}

static void on_pen_cross(GtkButton *b, gpointer data)
{
    (void)b;
    pen_stop(data, FALSE);
}

static void on_pen_activate(GtkEntry *t, gpointer data)
{
    (void)t;
    pen_stop(data, TRUE);
}

static gboolean on_pen_key(GtkEventControllerKey *k, guint key, guint code, GdkModifierType m, gpointer data)
{
    (void)k; (void)code; (void)m;
    if (key != GDK_KEY_Escape)
        return FALSE;
    pen_stop(data, FALSE);
    return TRUE;
}

static void on_pen_leave(GtkEventControllerFocus *c, gpointer data)
{
    (void)c;
    pen_stop(data, TRUE);
}

static void pen_free(gpointer p)
{
    PenField *f = p;
    g_free(f->value);
    g_free(f->placeholder);
    g_free(f->current);
    g_free(f);
}

static PenField *pen_field(Dlg *d, const char *klass, const char *hint,
                           void (*commit)(Dlg *, const char *), gboolean editable)
{
    PenField *f = g_new0(PenField, 1);
    f->d = d;
    f->commit = commit;
    f->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    g_object_set_data_full(G_OBJECT(f->box), "st-pen", f, pen_free);
    f->field = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(f->field, "st-pen-field");
    gtk_widget_add_css_class(f->field, klass);
    gtk_widget_set_hexpand(f->field, TRUE);
    gtk_box_append(GTK_BOX(f->box), f->field);

    f->label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(f->label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(f->label), PANGO_ELLIPSIZE_START);
    gtk_label_set_single_line_mode(GTK_LABEL(f->label), TRUE);
    f->text = gtk_entry_new();     /* an entry, as StackFolder's: the theme draws its focus */
    gtk_widget_add_css_class(f->text, "st-pen-edit");
    gtk_widget_set_hexpand(f->text, TRUE);
    g_signal_connect(f->text, "activate", G_CALLBACK(on_pen_activate), f);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_pen_key), f);
    gtk_widget_add_controller(f->text, keys);
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_signal_connect(focus, "leave", G_CALLBACK(on_pen_leave), f);
    gtk_widget_add_controller(f->text, focus);

    f->stack = gtk_stack_new();
    gtk_stack_set_hhomogeneous(GTK_STACK(f->stack), FALSE);
    gtk_stack_add_named(GTK_STACK(f->stack), f->label, "show");
    gtk_stack_add_named(GTK_STACK(f->stack), f->text, "edit");
    gtk_widget_set_hexpand(f->stack, TRUE);
    gtk_widget_set_valign(f->stack, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(f->field), f->stack);

    f->pen = glyph_button(GLYPH_PEN, hint, "st-pen");
    g_signal_connect(f->pen, "clicked", G_CALLBACK(on_pen), f);
    gtk_widget_set_visible(f->pen, editable);
    gtk_box_append(GTK_BOX(f->box), f->pen);
    /* while editing: ✓ and ✗ in the pen's place; buttons that don't take
     * focus, so clicking them doesn't end the edit first */
    f->check = glyph_button(GLYPH_CHECK, "Save (Enter)", "st-pen");
    g_signal_connect(f->check, "clicked", G_CALLBACK(on_pen_check), f);
    gtk_widget_set_visible(f->check, FALSE);
    gtk_box_append(GTK_BOX(f->box), f->check);
    f->cross = glyph_button(GLYPH_CLOSE, "Cancel (Escape)", "st-pen");
    g_signal_connect(f->cross, "clicked", G_CALLBACK(on_pen_cross), f);
    gtk_widget_set_visible(f->cross, FALSE);
    gtk_box_append(GTK_BOX(f->box), f->cross);
    return f;
}

/* ------------------------------------------------------------ the list */

static void select_theme(Dlg *d, Entry *e);
static void build_list(Dlg *d, const char *select_path);

static void entry_free(gpointer p)
{
    Entry *e = p;
    g_free(e->id);
    g_free(e->path);
    g_free(e->name);
    g_free(e);
}

static Entry *entry_from(Dlg *d, const char *path, const char *id, gboolean user)
{
    StOptions o = options(d, 0);
    StResult *r = path ? st_load_file(path, &o) : st_load_builtin(&o);
    Entry *e = NULL;
    if (!r->error) {
        e = g_new0(Entry, 1);
        e->id = g_strdup(id);
        e->path = g_strdup(path);
        e->name = g_strdup(r->name);
        e->user = user;
        for (int i = 0; i < N_SWATCH; i++)
            e->sw[i] = r->colors[swatch_keys[i]];
    }
    st_result_free(r);
    return e;
}

static int by_name(gconstpointer a, gconstpointer b)
{
    const Entry *x = *(Entry *const *)a, *y = *(Entry *const *)b;
    if (x->user != y->user)
        return x->user - y->user;
    return g_utf8_collate(x->name, y->name);
}

static void scan(Dlg *d, const char *dir, gboolean user)
{
    GDir *g = g_dir_open(dir, 0, NULL);
    const char *f;
    while (g && (f = g_dir_read_name(g))) {
        if (!g_str_has_suffix(f, ".stack-theme") || strcmp(f, "default.stack-theme") == 0)
            continue;
        char *path = g_build_filename(dir, f, NULL);
        char *id = g_strndup(f, strlen(f) - strlen(".stack-theme"));
        Entry *e = entry_from(d, path, id, user);
        if (e)
            g_ptr_array_add(d->entries, e);
        g_free(path);
        g_free(id);
    }
    if (g)
        g_dir_close(g);
}

static Entry *current_entry(Dlg *d)
{
    char *cur = current_path(d);
    Entry *hit = NULL;
    for (guint i = 0; i < d->entries->len && !hit; i++) {
        Entry *e = d->entries->pdata[i];
        if (cur ? same_file(e->path, cur) : strcmp(e->id, "stack-dark") == 0 && !e->user)
            hit = e;
    }
    free(cur);
    return hit;
}

static void refresh_marks(Dlg *d)
{
    Entry *cur = current_entry(d);
    for (guint i = 0; i < d->entries->len; i++) {
        Entry *e = d->entries->pdata[i];
        gtk_widget_set_opacity(e->check, e == cur ? 1 : 0);
    }
    if (d->use_btn) {
        gboolean in_use = FALSE;
        for (guint i = 0; i < d->entries->len; i++) {
            Entry *e = d->entries->pdata[i];
            if (e == cur && g_strcmp0(e->path, d->sel_path) == 0 && g_strcmp0(e->id, d->sel_id) == 0)
                in_use = TRUE;
        }
        gtk_button_set_label(GTK_BUTTON(d->use_btn), in_use ? "In use" : "Use");
        gtk_widget_set_sensitive(d->use_btn, !in_use);
    }
}

static void use_theme(Dlg *d, const char *path)
{
    char *error = NULL;
    if (path) {
        if (st_set_default(d->home, stack_theme_data_dir(), path, &error) < 0) {
            say(d, error);
            free(error);
            return;
        }
    } else {
        char *link = default_link(d);       /* the built-in theme: no link */
        unlink(link);
        g_free(link);
    }
    refresh_marks(d);
}

static void on_row_selected(GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
    (void)box;
    if (row)
        select_theme(data, g_object_get_data(G_OBJECT(row), "st-entry"));
}

static void on_row_activated(GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
    (void)box;
    Entry *e = g_object_get_data(G_OBJECT(row), "st-entry");
    use_theme(data, e->path);       /* double-click, or Enter */
}

static char *unique_path(Dlg *d, const char *name)
{
    GString *s = g_string_new("");
    char *lower = g_utf8_strdown(name, -1);
    char *ascii = g_str_to_ascii(lower, NULL);
    gboolean dash = FALSE;
    for (const char *p = ascii; *p; p++) {
        if (g_ascii_isalnum(*p)) {
            if (dash && s->len)
                g_string_append_c(s, '-');
            g_string_append_c(s, *p);
            dash = FALSE;
        } else {
            dash = TRUE;
        }
    }
    g_free(ascii);
    g_free(lower);
    if (!s->len || strcmp(s->str, "default") == 0)
        g_string_append(s, "theme");
    char *dir = user_dir(d);
    char *path = NULL;
    for (int n = 1; !path || g_file_test(path, G_FILE_TEST_EXISTS); n++) {
        g_free(path);
        char *file = n == 1 ? g_strdup_printf("%s.stack-theme", s->str)
                            : g_strdup_printf("%s-%d.stack-theme", s->str, n);
        path = g_build_filename(dir, file, NULL);
        g_free(file);
    }
    g_free(dir);
    g_string_free(s, TRUE);
    return path;
}

/* A new theme of your own based on base (an id), saved at once. */
static void new_theme(Dlg *d, const char *base, const char *name)
{
    char *dir = user_dir(d);
    char *stack = g_build_filename(d->home, ".stack", NULL);
    st_mkdir_p(stack, 0700);
    st_mkdir_p(dir, 0700);
    g_free(stack);
    g_free(dir);
    char *path = unique_path(d, name);
    GString *s = g_string_new("// written by the Stack theme dialog\nname ");
    g_string_append_c(s, '"');
    for (const char *p = name; *p; p++) {
        if (*p == '"' || *p == '\\')
            g_string_append_c(s, '\\');
        g_string_append_c(s, *p);
    }
    g_string_append_printf(s, "\";\nextends \"%s\";\n", base);
    GError *err = NULL;
    if (!g_file_set_contents(path, s->str, -1, &err)) {
        say(d, err->message);
        g_error_free(err);
    } else {
        build_list(d, path);
        if (d->name_field)
            on_pen(NULL, d->name_field);        /* straight to naming it */
    }
    g_string_free(s, TRUE);
    g_free(path);
}

static void on_new(GtkButton *b, gpointer data)
{
    (void)b;
    Dlg *d = data;
    new_theme(d, d->sel_id ? d->sel_id : "stack-dark", "New theme");
}

static void build_list(Dlg *d, const char *select_path)
{
    g_ptr_array_set_size(d->entries, 0);
    scan(d, stack_theme_data_dir(), FALSE);
    gboolean have_dark = FALSE;
    for (guint i = 0; i < d->entries->len; i++)
        have_dark |= strcmp(((Entry *)d->entries->pdata[i])->id, "stack-dark") == 0;
    if (!have_dark) {
        Entry *e = entry_from(d, NULL, "stack-dark", FALSE);
        if (e)
            g_ptr_array_add(d->entries, e);
    }
    char *dir = user_dir(d);
    scan(d, dir, TRUE);
    g_free(dir);
    g_ptr_array_sort(d->entries, by_name);

    GtkWidget *child;
    g_signal_handlers_block_by_func(d->list, on_row_selected, d);
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(d->list))))
        gtk_list_box_remove(d->list, child);
    g_signal_handlers_unblock_by_func(d->list, on_row_selected, d);

    Entry *want = NULL;
    for (guint i = 0; i < d->entries->len; i++) {
        Entry *e = d->entries->pdata[i];
        e->row = gtk_list_box_row_new();
        g_object_set_data(G_OBJECT(e->row), "st-entry", e);
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        e->check = symbolic_image("object-select-symbolic");
        gtk_widget_add_css_class(e->check, "st-check");
        gtk_box_append(GTK_BOX(box), e->check);
        e->label = gtk_label_new(e->name);
        gtk_label_set_xalign(GTK_LABEL(e->label), 0);
        gtk_label_set_ellipsize(GTK_LABEL(e->label), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(e->label, TRUE);
        gtk_box_append(GTK_BOX(box), e->label);
        GtkWidget *strip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
        for (int k = 0; k < N_SWATCH; k++) {
            e->swatch[k] = swatch_new(12, 12);
            swatch_set(e->swatch[k], &e->sw[k]);
            gtk_box_append(GTK_BOX(strip), e->swatch[k]);
        }
        gtk_box_append(GTK_BOX(box), strip);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(e->row), box);
        gtk_list_box_append(d->list, e->row);
        if (select_path ? same_file(e->path, select_path) : FALSE)
            want = e;
    }
    if (!want)
        for (guint i = 0; i < d->entries->len && !want; i++) {     /* the one selected before */
            Entry *e = d->entries->pdata[i];
            if (d->sel_id && strcmp(e->id, d->sel_id) == 0 && g_strcmp0(e->path, d->sel_path) == 0)
                want = e;
        }
    if (!want)
        want = current_entry(d);
    if (!want && d->entries->len)
        want = d->entries->pdata[0];
    g_free(d->sel_id);          /* force a rebuild of the details */
    d->sel_id = NULL;
    refresh_marks(d);
    if (want)
        gtk_list_box_select_row(d->list, GTK_LIST_BOX_ROW(want->row));
}

/* ------------------------------------------------------------ login screen */

static void refresh_greeter(Dlg *d)
{
    StackThemeAccess a = stack_theme_greeter_access();
    const char *note = "";
    switch (a) {
    case STACK_THEME_ACCESS_ON:
        break;
    case STACK_THEME_ACCESS_OFF:
        note = "It shows Stack Dark.";
        break;
    case STACK_THEME_ACCESS_PARTIAL:
        note = "Partly set up: switch on to repair.";
        break;
    case STACK_THEME_ACCESS_UNSUPPORTED:
        note = "Your home folder doesn't allow this.";
        break;
    case STACK_THEME_ACCESS_NO_GREETER:
        note = "This computer has no login screen to show it.";
        break;
    }
    d->greeter_busy = TRUE;
    gtk_switch_set_active(d->greeter, a == STACK_THEME_ACCESS_ON);
    gtk_switch_set_state(d->greeter, a == STACK_THEME_ACCESS_ON);
    gtk_widget_set_sensitive(GTK_WIDGET(d->greeter),
                             a != STACK_THEME_ACCESS_UNSUPPORTED && a != STACK_THEME_ACCESS_NO_GREETER);
    d->greeter_busy = FALSE;
    gtk_label_set_text(d->greeter_note, note);
    gtk_widget_set_visible(GTK_WIDGET(d->greeter_note), *note != '\0');
}

static gboolean on_greeter_set(GtkSwitch *s, gboolean on, gpointer data)
{
    (void)s;
    Dlg *d = data;
    if (d->greeter_busy)
        return FALSE;
    GError *err = NULL;
    gboolean ok = stack_theme_set_greeter_access(on, &err);
    refresh_greeter(d);
    if (!ok) {
        gtk_label_set_text(d->greeter_note, err->message);
        gtk_widget_set_visible(GTK_WIDGET(d->greeter_note), TRUE);
        g_error_free(err);
    }
    return TRUE;
}

/* ------------------------------------------------------------ text and saving */

static void row_free(KeyRow *r)
{
    g_free(r->name);
    g_free(r->own);
}

static void clear_rows(Dlg *d)
{
    for (int i = 0; i < d->nrows; i++)
        row_free(&d->rows[i]);
    g_free(d->rows);
    d->rows = NULL;
    d->nrows = 0;
}

static void put_string(GString *s, const char *text)
{
    g_string_append_c(s, '"');
    for (const char *p = text; *p; p++) {
        if (*p == '"' || *p == '\\')
            g_string_append_c(s, '\\');
        if (*p == '\n')
            g_string_append(s, "\\n");
        else
            g_string_append_c(s, *p);
    }
    g_string_append_c(s, '"');
}

static int lines_in(GString *s)
{
    int n = 1;
    for (gsize i = 0; i < s->len; i++)
        n += s->str[i] == '\n';
    return n;
}

static const char *extends_id(Dlg *d)
{
    guint i = d->extends ? gtk_drop_down_get_selected(d->extends) : 0;
    return d->ext_ids && i < d->ext_ids->len ? d->ext_ids->pdata[i] : "stack-dark";
}

/* The theme as text: only what differs from what it extends. */
static char *generate(Dlg *d)
{
    GString *s = g_string_new("// written by the Stack theme dialog\n");
    g_string_append(s, "name ");
    put_string(s, d->name_field->value ? d->name_field->value : "");
    g_string_append(s, ";\nextends ");
    put_string(s, extends_id(d));
    g_string_append(s, ";\n");

    for (int pass = 0; pass < 2; pass++) {
        gboolean any = FALSE;
        for (int i = 0; i < d->nrows; i++)
            any |= d->rows[i].own && d->rows[i].primary == !pass;
        if (!any)
            continue;
        g_string_append(s, pass ? "\nderived {\n" : "\nprimary {\n");
        for (int i = 0; i < d->nrows; i++) {
            KeyRow *r = &d->rows[i];
            if (!r->own || r->primary != !pass)
                continue;
            r->line = lines_in(s);
            g_string_append_printf(s, "    %s = %s;\n", r->name, r->own);
        }
        g_string_append(s, "}\n");
    }
    if (d->image || d->mode >= 0 || d->bgcolor) {
        g_string_append(s, "\nbackground {\n");
        if (d->image) {
            g_string_append(s, "    image ");
            put_string(s, d->image);
            g_string_append(s, ";\n");
        }
        if (d->mode >= 0)
            g_string_append_printf(s, "    mode %s;\n", mode_names[d->mode]);
        if (d->bgcolor)
            g_string_append_printf(s, "    color %s;\n", d->bgcolor);
        g_string_append(s, "}\n");
    }
    return g_string_free(s, FALSE);
}

static void set_title(Dlg *d, const char *name);

static void save(Dlg *d, const char *text, StResult *r)
{
    GError *err = NULL;
    if (!g_file_set_contents(d->sel_path, text, -1, &err)) {   /* atomic: temp file, rename */
        say(d, err->message);
        g_error_free(err);
        return;
    }
    d->dirty = FALSE;
    for (guint i = 0; i < d->entries->len; i++) {     /* the row follows */
        Entry *e = d->entries->pdata[i];
        if (g_strcmp0(e->path, d->sel_path) != 0)
            continue;
        g_free(e->name);
        e->name = g_strdup(r->name);
        set_title(d, e->name);
        gtk_label_set_text(GTK_LABEL(e->label), e->name);
        for (int k = 0; k < N_SWATCH; k++) {
            e->sw[k] = r->colors[swatch_keys[k]];
            swatch_set(e->swatch[k], &e->sw[k]);
        }
    }
}

/* ------------------------------------------------------------ the preview */

static void preview_load(Dlg *d, const char *path)
{
    if (g_strcmp0(path, d->pv_path) == 0)
        return;
    g_free(d->pv_path);
    d->pv_path = g_strdup(path);
    g_clear_object(&d->pv_pix);
    if (path && gdk_pixbuf_get_file_info(path, &d->pv_w, &d->pv_h))
        d->pv_pix = gdk_pixbuf_new_from_file_at_scale(path, 1600, 1600, TRUE, NULL);
}

static double screen_aspect(int *width_px)
{
    GListModel *mons = gdk_display_get_monitors(gdk_display_get_default());
    GdkMonitor *m = g_list_model_get_n_items(mons) ? g_list_model_get_item(mons, 0) : NULL;
    double ratio = 16.0 / 9.0;
    *width_px = 1920;
    if (m) {
        GdkRectangle g;
        gdk_monitor_get_geometry(m, &g);
        if (g.width > 0 && g.height > 0) {
            ratio = (double)g.width / g.height;
            *width_px = g.width * gdk_monitor_get_scale_factor(m);
        }
        g_object_unref(m);
    }
    return ratio;
}

/* the pixbuf as a cairo surface: premultiplied, native-endian ARGB */
static cairo_surface_t *surface_from(GdkPixbuf *p)
{
    int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p);
    int n = gdk_pixbuf_get_n_channels(p), rs = gdk_pixbuf_get_rowstride(p);
    const guchar *src = gdk_pixbuf_read_pixels(p);
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    guchar *dst = cairo_image_surface_get_data(s);
    int ds = cairo_image_surface_get_stride(s);
    for (int y = 0; y < h; y++) {
        const guchar *a = src + y * rs;
        guint32 *b = (guint32 *)(dst + y * ds);
        for (int x = 0; x < w; x++, a += n) {
            guint al = n == 4 ? a[3] : 255;
            b[x] = al << 24 | (a[0] * al / 255) << 16 | (a[1] * al / 255) << 8 | (a[2] * al / 255);
        }
    }
    cairo_surface_mark_dirty(s);
    return s;
}

static void draw_preview(GtkDrawingArea *a, cairo_t *cr, int AW, int AH, gpointer data)
{
    (void)a;
    Dlg *d = data;
    int screen_px;
    double ratio = screen_aspect(&screen_px);
    int W = AW, H = (int)lround(AW / ratio);       /* the screen's shape, as large as fits */
    if (H > AH) {
        H = AH;
        W = (int)lround(AH * ratio);
    }
    cairo_translate(cr, (AW - W) / 2, (AH - H) / 2);
    rounded(cr, 0, 0, W, H, 10);
    cairo_clip(cr);
    cairo_set_source_rgb(cr, d->pv_bg.r, d->pv_bg.g, d->pv_bg.b);
    cairo_paint(cr);
    if (!d->pv_pix || d->pv_mode == ST_BG_SOLID)
        return;
    int screen_w;
    screen_aspect(&screen_w);
    double iw = d->pv_w, ih = d->pv_h, sx, sy;
    switch (d->pv_mode) {
    case ST_BG_FIT:
        sx = sy = MIN(W / iw, H / ih);
        break;
    case ST_BG_STRETCH:
        sx = W / iw;
        sy = H / ih;
        break;
    case ST_BG_CENTER:
    case ST_BG_TILE:
        sx = sy = (double)W / screen_w;     /* the image at its own size on the screen */
        break;
    default:
        sx = sy = MAX(W / iw, H / ih);
        break;
    }
    cairo_surface_t *s = surface_from(d->pv_pix);
    double k = gdk_pixbuf_get_width(d->pv_pix) / iw;       /* the loaded copy is smaller */
    double x = d->pv_mode == ST_BG_TILE ? 0 : (W - iw * sx) / 2;
    double y = d->pv_mode == ST_BG_TILE ? 0 : (H - ih * sy) / 2;
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, sx / k, sy / k);
    cairo_set_source_surface(cr, s, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    if (d->pv_mode == ST_BG_TILE) {
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_REPEAT);
        cairo_rectangle(cr, 0, 0, W * k / sx, H * k / sy);
        cairo_fill(cr);
    } else {
        cairo_paint(cr);
    }
    cairo_restore(cr);
    cairo_surface_destroy(s);
}

/* ------------------------------------------------------------ preview */

char *stack_theme_preview_dir_(void);       /* lib/stack-theme.c */
char *stack_theme_preview_path_(void);
char *stack_theme_preview_header_(void);

/* Every Stack program shows the theme selected here, as it is now, until
 * the dialog closes: the library reads it from the preview file. */
static void preview_write(Dlg *d, const char *generated)
{
    char *own = NULL;
    const char *body = generated;
    if (!d->sel_user) {
        if (d->sel_path)
            g_file_get_contents(d->sel_path, &own, NULL, NULL);
        body = own ? own : "";     /* none: the built-in theme */
    }
    char *head = stack_theme_preview_header_();
    char *text = g_strconcat(head, body, NULL);
    g_free(head);
    g_free(own);
    if (g_strcmp0(text, d->preview_text) == 0) {
        g_free(text);
        return;
    }
    char *dir = stack_theme_preview_dir_(), *path = stack_theme_preview_path_();
    g_mkdir_with_parents(dir, 0700);
    if (g_file_set_contents_full(path, text, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL)) {
        g_free(d->preview_text);
        d->preview_text = text;
    } else {
        g_free(text);
    }
    g_free(dir);
    g_free(path);
}

static void preview_remove(Dlg *d)
{
    if (!d->preview_text)
        return;
    char *path = stack_theme_preview_path_();
    unlink(path);
    g_free(path);
    g_clear_pointer(&d->preview_text, g_free);
}

/* ------------------------------------------------------------ evaluating */

static void set_code(Dlg *d, const char *text);
static void pick_show(Dlg *d, const StVal *v);
static const StVal *cell_color(GtkWidget *a);
static void redraw_cells(Dlg *d);

static gboolean evaluate(gpointer data)
{
    Dlg *d = data;
    d->eval_id = 0;
    if (!d->name_field)
        return G_SOURCE_REMOVE;
    char *text = generate(d);
    StOptions o = options(d, 1);
    char *label = d->sel_path ? g_path_get_basename(d->sel_path) : g_strdup("<input>");
    StResult *r;
    if (d->sel_user)
        r = st_load_text(text, strlen(text), d->sel_path, &o);
    else if (d->sel_path)
        r = st_load_file(d->sel_path, &o);
    else
        r = st_load_builtin(&o);

    d->filling = TRUE;
    for (int i = 0; i < d->nrows; i++) {
        KeyRow *k = &d->rows[i];
        if (k->key >= 0) {
            if (k->swatch)
                swatch_set(k->swatch, &r->colors[k->key]);
        }
        if (k->reset)
            gtk_widget_set_opacity(k->reset, k->own && d->sel_user ? 1 : 0);
        if (k->entry && r->info)
            for (int j = 0; j < r->info->ndefs; j++)
                if (strcmp(r->info->defs[j].name, k->name) == 0) {
                    const char *inh = r->info->defs[j].inherited;
                    gtk_entry_set_placeholder_text(GTK_ENTRY(k->entry), inh ? inh : "");
                }
        gtk_label_set_text(GTK_LABEL(k->msg), "");
        gtk_widget_set_visible(k->msg, FALSE);
    }
    /* each warning under its row, the rest below everything */
    GString *rest = g_string_new(r->error ? r->error : "");
    size_t ll = strlen(label);
    for (int w = 0; w < r->warnings.n; w++) {
        const char *msg = r->warnings.items[w];
        int line = 0, col = 0, used = 0;
        KeyRow *hit = NULL;
        if (d->sel_user && strncmp(msg, label, ll) == 0 && msg[ll] == ':' &&
            sscanf(msg + ll, ":%d:%d: %n", &line, &col, &used) == 2 && used)
            for (int i = 0; i < d->nrows; i++)
                if (d->rows[i].own && d->rows[i].line == line)
                    hit = &d->rows[i];
        if (hit) {
            gtk_label_set_text(GTK_LABEL(hit->msg), msg + ll + used);
            gtk_widget_set_visible(hit->msg, TRUE);
        } else {
            if (rest->len)
                g_string_append_c(rest, '\n');
            g_string_append(rest, msg);
        }
    }
    gtk_label_set_text(d->status, rest->str);
    gtk_widget_set_visible(GTK_WIDGET(d->status), rest->len > 0);
    if (r->error)
        gtk_widget_add_css_class(GTK_WIDGET(d->status), "st-error");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(d->status), "st-error");
    g_string_free(rest, TRUE);

    /* background */
    char *inh = r->image ? g_strdup_printf("%s", r->image) : NULL;
    if (inh && g_str_has_prefix(inh, d->home)) {
        char *t = g_strdup_printf("~%s", inh + strlen(d->home));
        g_free(inh);
        inh = t;
    }
    pen_set(d->path_field, d->image, inh ? inh : d->sel_user ? "No image: drop one below" : "No image");
    g_free(d->path_field->current);
    d->path_field->current = g_strdup(inh);
    g_free(inh);
    preview_load(d, r->image);
    d->pv_mode = r->mode;
    d->pv_bg = r->bg;
    gtk_widget_queue_draw(d->preview);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->mode_dd), d->mode < 0 ? 0 : (guint)d->mode + 1);
    swatch_set(d->bg_cell, &r->bg);
    if (d->pick != PICK_NONE &&
        g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(d->views)), "picker") == 0) {
        GtkWidget *pc = d->pick == PICK_BG ? d->bg_cell : d->rows[d->pick].swatch;
        pick_show(d, cell_color(pc));
    }
    redraw_cells(d);
    gtk_widget_set_opacity(d->bg_reset, d->bgcolor && d->sel_user ? 1 : 0);
    d->filling = FALSE;

    if (d->sel_user && d->dirty && !r->error) {
        save(d, text, r);
        set_code(d, text);      /* the code view shows what was written */
    }
    if (!r->error)              /* with an error the programs keep the last good one */
        preview_write(d, text);
    st_result_free(r);
    g_free(label);
    g_free(text);
    return G_SOURCE_REMOVE;
}

static void changed(Dlg *d)
{
    d->dirty = TRUE;
    if (d->eval_id)
        g_source_remove(d->eval_id);
    d->eval_id = g_timeout_add(250, evaluate, d);
}

static void on_formula(GtkEditable *e, gpointer data)
{
    KeyRow *k = data;
    if (the->filling)
        return;
    char *t = g_strstrip(g_strdup(gtk_editable_get_text(e)));
    size_t n = strlen(t);
    if (n && t[n - 1] == ';')       /* "x;" would end the statement early */
        t[n - 1] = '\0';
    g_free(k->own);
    k->own = *t ? t : NULL;
    if (!k->own)
        g_free(t);
    changed(the);
}

static void on_mode(GObject *dd, GParamSpec *ps, gpointer data)
{
    (void)ps; (void)data;
    if (the->filling)
        return;
    guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(dd));
    the->mode = i == 0 ? -1 : (int)i - 1;
    changed(the);
}

static void on_bg_reset(GtkButton *b, gpointer data)
{
    (void)b; (void)data;
    g_free(the->bgcolor);
    the->bgcolor = NULL;
    changed(the);
}

static void commit_name(Dlg *d, const char *text)
{
    if (!*text)
        return;             /* a theme keeps a name */
    pen_set(d->name_field, text, NULL);
    changed(d);
}

static void commit_path(Dlg *d, const char *text)
{
    if (!d->image && g_strcmp0(text, d->path_field->current) == 0)
        return;             /* the inherited path, unchanged: keep inheriting */
    g_free(d->image);
    d->image = *text ? g_strdup(text) : NULL;
    changed(d);
}

static void on_extends_changed(GObject *o, GParamSpec *ps, gpointer data)
{
    (void)o; (void)ps;
    if (!the->filling)
        changed(data);
}

/* Copy an image to ~/.stack/backgrounds, backed up there and readable by the
 * login screen, and use the copy. */
static void take_image(Dlg *d, GFile *f)
{
    if (!d->sel_user) {
        say(d, "Predefined themes don't change: make a copy first.");
        return;
    }
    char *src = g_file_get_path(f);
    int w, h;
    struct stat st;
    if (!src || !gdk_pixbuf_get_file_info(src, &w, &h)) {
        say(d, "That isn't an image.");
        g_free(src);
        return;
    }
    if (stat(src, &st) == 0 && st.st_size > ST_MAX_IMAGE) {
        say(d, "That image is larger than 32 MiB.");
        g_free(src);
        return;
    }
    char *base = g_file_get_basename(f);
    char *dir = g_build_filename(d->home, ".stack", "backgrounds", NULL);
    char *dest = g_build_filename(dir, base, NULL);
    GError *err = NULL;
    if (st_mkdir_p(dir, 0700) < 0) {
        say(d, g_strerror(errno));
    } else {
        GFile *df = g_file_new_for_path(dest);
        if (same_file(src, dest) || g_file_copy(f, df, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, &err)) {
            g_free(d->image);
            d->image = g_strdup_printf("~/.stack/backgrounds/%s", base);
            changed(d);
        } else {
            say(d, err->message);
            g_error_free(err);
        }
        g_object_unref(df);
    }
    g_free(dest);
    g_free(dir);
    g_free(base);
    g_free(src);
}

static gboolean on_drop(GtkDropTarget *t, const GValue *v, double x, double y, gpointer data)
{
    (void)t; (void)x; (void)y;
    GFile *f = NULL;
    if (G_VALUE_HOLDS(v, GDK_TYPE_FILE_LIST)) {
        GSList *l = gdk_file_list_get_files(g_value_get_boxed(v));
        f = l ? l->data : NULL;
        g_slist_free(l);
    } else if (G_VALUE_HOLDS(v, G_TYPE_FILE)) {
        f = g_value_get_object(v);
    }
    if (!f)
        return FALSE;
    take_image(data, f);
    return TRUE;
}

static GdkDragAction on_drop_enter(GtkDropTarget *t, double x, double y, gpointer data)
{
    (void)t; (void)x; (void)y;
    Dlg *d = data;
    say(d, d->sel_user ? "Drop to use this image" : "Make a copy to change this theme");
    return d->sel_user ? GDK_ACTION_COPY : 0;
}

static void on_drop_leave(GtkDropTarget *t, gpointer data)
{
    (void)t;
    say((Dlg *)data, "");
}

/* ------------------------------------------------------------ the details */

static void on_use(GtkButton *b, gpointer data)
{
    (void)b;
    Dlg *d = data;
    use_theme(d, d->sel_path);
}

static void on_delete(GtkButton *b, gpointer data)
{
    (void)b;
    Dlg *d = data;
    gtk_stack_set_visible_child_name(GTK_STACK(d->bar_stack), "confirm");
}

static void on_delete_no(GtkButton *b, gpointer data)
{
    (void)b;
    Dlg *d = data;
    gtk_stack_set_visible_child_name(GTK_STACK(d->bar_stack), "buttons");
}

static void on_delete_yes(GtkButton *b, gpointer data)
{
    (void)b;
    Dlg *d = data;
    char *path = g_strdup(d->sel_path);
    char *cur = current_path(d);
    if (same_file(cur, path)) {
        char *link = default_link(d);       /* back to Stack Dark */
        unlink(link);
        g_free(link);
    }
    free(cur);
    if (unlink(path) < 0)
        say(d, g_strerror(errno));
    if (d->eval_id) {
        g_source_remove(d->eval_id);
        d->eval_id = 0;
    }
    if (d->code_id) {
        g_source_remove(d->code_id);
        d->code_id = 0;
    }
    d->dirty = FALSE;
    g_free(d->sel_path);
    d->sel_path = NULL;
    g_free(d->sel_id);
    d->sel_id = NULL;
    build_list(d, NULL);
    g_free(path);
}

static GtkWidget *warning_label(void)
{
    GtkWidget *l = gtk_label_new("");
    gtk_widget_add_css_class(l, "st-warning");
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_widget_set_visible(l, FALSE);
    return l;
}

static char *tilde(Dlg *d, const char *path)
{
    if (path && g_str_has_prefix(path, d->home) && path[strlen(d->home)] == '/')
        return g_strdup_printf("~%s", path + strlen(d->home));
    return g_strdup(path);
}

/* ------------------------------------------------------------ clamp */

/* Gives its child the width up to CLAMP_W and centres it past that: the
 * colour bars stretch with the pane only so far. */
#define CLAMP_W 440

static void clamp_measure(GtkWidget *w, GtkOrientation o, int for_size, int *min, int *nat,
                          int *min_base, int *nat_base)
{
    GtkWidget *c = gtk_widget_get_first_child(w);
    *min = *nat = 0;
    *min_base = *nat_base = -1;
    if (!c)
        return;
    if (o == GTK_ORIENTATION_VERTICAL && for_size > CLAMP_W)
        for_size = CLAMP_W;
    gtk_widget_measure(c, o, for_size, min, nat, NULL, NULL);
    if (o == GTK_ORIENTATION_HORIZONTAL)
        *nat = MAX(*min, MIN(*nat, CLAMP_W));
}

static void clamp_allocate(GtkWidget *w, int width, int height, int baseline)
{
    (void)baseline;
    GtkWidget *c = gtk_widget_get_first_child(w);
    if (!c)
        return;
    int cw = MIN(width, CLAMP_W), cmin;
    gtk_widget_measure(c, GTK_ORIENTATION_HORIZONTAL, -1, &cmin, NULL, NULL, NULL);
    cw = MAX(cw, cmin);
    gtk_widget_size_allocate(c, &(GtkAllocation){ (width - cw) / 2, 0, cw, height }, -1);
}

static GtkWidget *clamp_new(GtkWidget *child)
{
    GtkWidget *w = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);   /* a box that lays out as a clamp */
    gtk_widget_set_layout_manager(w, gtk_custom_layout_new(NULL, clamp_measure, clamp_allocate));
    gtk_box_append(GTK_BOX(w), child);
    gtk_widget_set_hexpand(w, TRUE);
    return w;
}

/* ------------------------------------------------------------ colour cells */

static void pick_open(Dlg *d, int idx);
static void pick_close(Dlg *d);

static const StVal *cell_color(GtkWidget *a)
{
    return g_object_get_data(G_OBJECT(a), "st-color");
}

static int cell_index(GtkWidget *a)
{
    return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(a), "st-index"));
}

static gboolean cell_own(Dlg *d, int idx)
{
    if (idx == PICK_BG)
        return d->bgcolor != NULL;
    return idx >= 0 && idx < d->nrows && d->rows[idx].own;
}

/* A swatch in a bar: a dot when this theme sets it, a ring when picked. */
static void draw_cell(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer data)
{
    Dlg *d = data;
    const StVal *v = cell_color(GTK_WIDGET(a));
    int idx = cell_index(GTK_WIDGET(a));
    rounded(cr, .5, .5, w - 1, h - 1, 4);
    if (v && v->type == ST_V_COLOR)
        cairo_set_source_rgb(cr, v->r, v->g, v->b);
    else
        cairo_set_source_rgb(cr, .5, .5, .5);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, .5, .5, .5, .45);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    double lab[3] = { 0.5, 0, 0 };
    if (v && v->type == ST_V_COLOR)
        st_color_to_oklab(v, lab);
    double ink = lab[0] > 0.6 ? 0 : 1;      /* marks readable on the swatch */
    if (cell_own(d, idx) && d->sel_user) {
        cairo_arc(cr, w - 6, 6, 2, 0, 2 * G_PI);
        cairo_set_source_rgba(cr, ink, ink, ink, .8);
        cairo_fill(cr);
    }
    if (d->pick == idx && gtk_widget_get_visible(d->views) &&
        g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(d->views)), "picker") == 0) {
        rounded(cr, 2.5, 2.5, w - 5, h - 5, 3);
        cairo_set_source_rgba(cr, ink, ink, ink, .9);
        cairo_set_line_width(cr, 2);
        cairo_stroke(cr);
    }
}

static char *cell_text(Dlg *d, int idx)
{
    const char *name = idx == PICK_BG ? "background colour" : d->rows[idx].name;
    GtkWidget *a = idx == PICK_BG ? d->bg_cell : d->rows[idx].swatch;
    const StVal *v = a ? cell_color(a) : NULL;
    char hex[64] = "";
    if (v && v->type == ST_V_COLOR)
        st_color_format(v, hex, sizeof hex);
    const char *how = cell_own(d, idx) ? "set here" : "inherited";
    if (idx >= 0 && g_str_has_prefix(name, "term-")) {
        static const char *tn[16] = {
            "black", "red", "green", "yellow", "blue", "magenta", "cyan", "white",
            "bright black", "bright red", "bright green", "bright yellow", "bright blue",
            "bright magenta", "bright cyan", "bright white",
        };
        return g_strdup_printf("%s (%s)   %s   %s", name, tn[atoi(name + 5) & 15], hex, how);
    }
    return g_strdup_printf("%s   %s   %s", name, hex, how);
}

static void on_cell_enter(GtkEventControllerMotion *c, double x, double y, gpointer data)
{
    (void)x; (void)y;
    Dlg *d = data;
    GtkWidget *a = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(c));
    GtkWidget *label = g_object_get_data(G_OBJECT(a), "st-hint-label");
    char *t = cell_text(d, cell_index(a));
    if (label)
        gtk_label_set_text(GTK_LABEL(label), t);
    else
        say(d, t);
    g_free(t);
}

static void on_cell_leave(GtkEventControllerMotion *c, gpointer data)
{
    Dlg *d = data;
    GtkWidget *a = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(c));
    GtkWidget *label = g_object_get_data(G_OBJECT(a), "st-hint-label");
    if (label)
        gtk_label_set_text(GTK_LABEL(label), "");
    else
        say(d, "");
}

static void on_cell_click(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
    (void)n; (void)x; (void)y;
    GtkWidget *a = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    pick_open(data, cell_index(a));
}

static GtkWidget *cell_new(Dlg *d, int idx, GtkWidget *hint_label, int w, int h)
{
    GtkWidget *a = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(a), w);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(a), h);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(a), draw_cell, d, NULL);
    gtk_widget_set_hexpand(a, w <= 0);
    gtk_widget_set_cursor_from_name(a, "pointer");
    g_object_set_data(G_OBJECT(a), "st-index", GINT_TO_POINTER(idx));
    g_object_set_data(G_OBJECT(a), "st-hint-label", hint_label);
    GtkEventController *m = gtk_event_controller_motion_new();
    g_signal_connect(m, "enter", G_CALLBACK(on_cell_enter), d);
    g_signal_connect(m, "leave", G_CALLBACK(on_cell_leave), d);
    gtk_widget_add_controller(a, m);
    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "released", G_CALLBACK(on_cell_click), d);
    gtk_widget_add_controller(a, GTK_EVENT_CONTROLLER(click));
    g_ptr_array_add(d->cells, a);
    return a;
}

static void redraw_cells(Dlg *d)
{
    for (guint i = 0; i < d->cells->len; i++)
        gtk_widget_queue_draw(d->cells->pdata[i]);
}

/* ------------------------------------------------------------ the picker */

static void rgb_to_hsv(double r, double g, double b, double *h, double *s, double *v)
{
    double mx = MAX(r, MAX(g, b)), mn = MIN(r, MIN(g, b)), c = mx - mn;
    *v = mx;
    *s = mx > 0 ? c / mx : 0;
    if (c <= 0)
        return;             /* grey: keep the hue it had */
    double hh = mx == r ? fmod((g - b) / c, 6) : mx == g ? (b - r) / c + 2 : (r - g) / c + 4;
    *h = hh < 0 ? hh / 6 + 1 : hh / 6;
}

static void hsv_to_rgb(double h, double s, double v, double *r, double *g, double *b)
{
    double hh = fmod(h, 1) * 6, c = v * s, x = c * (1 - fabs(fmod(hh, 2) - 1)), m = v - c;
    double rr = 0, gg = 0, bb = 0;
    switch ((int)hh) {
    case 0: rr = c; gg = x; break;
    case 1: rr = x; gg = c; break;
    case 2: gg = c; bb = x; break;
    case 3: gg = x; bb = c; break;
    case 4: rr = x; bb = c; break;
    default: rr = c; bb = x; break;
    }
    *r = rr + m;
    *g = gg + m;
    *b = bb + m;
}

static StVal hsv_val(Dlg *d)
{
    StVal v = { .type = ST_V_COLOR, .a = 1 };
    hsv_to_rgb(d->h, d->s, d->v, &v.r, &v.g, &v.b);
    return v;
}

static void custom_save(Dlg *d)
{
    GString *s = g_string_new("");
    for (guint i = 0; i < d->custom->len; i++)
        g_string_append_printf(s, "%s\n", (char *)d->custom->pdata[i]);
    char *path = g_build_filename(d->home, ".stack", "colors", NULL);
    char *dir = g_path_get_dirname(path);
    st_mkdir_p(dir, 0700);
    g_file_set_contents(path, s->str, -1, NULL);
    g_free(dir);
    g_free(path);
    g_string_free(s, TRUE);
}

static void custom_load(Dlg *d)
{
    char *path = g_build_filename(d->home, ".stack", "colors", NULL);
    char *text = NULL;
    g_ptr_array_set_size(d->custom, 0);
    if (g_file_get_contents(path, &text, NULL, NULL)) {
        char **lines = g_strsplit(text, "\n", -1);
        for (int i = 0; lines[i]; i++) {
            StVal v;
            char *l = g_strstrip(lines[i]);
            if (l[0] == '#' && st_color_parse_hash(l + 1, &v) == 0)
                g_ptr_array_add(d->custom, g_strdup(l));
        }
        g_strfreev(lines);
        g_free(text);
    }
    g_free(path);
}

static void pick_apply(Dlg *d, const StVal *v, gboolean from_hsv);
static void custom_build(Dlg *d);

static gboolean custom_save_now(gpointer data)
{
    Dlg *d = data;
    d->custom_save_id = 0;
    custom_save(d);
    return G_SOURCE_REMOVE;
}

/* Saved a moment after the last change: dragging in the square changes a
 * slot many times a second. */
static void custom_save_later(Dlg *d)
{
    if (d->custom_save_id)
        g_source_remove(d->custom_save_id);
    d->custom_save_id = g_timeout_add(300, custom_save_now, d);
}

static void custom_redraw(Dlg *d)
{
    for (GtkWidget *c = gtk_widget_get_first_child(d->custom_box); c; c = gtk_widget_get_next_sibling(c))
        gtk_widget_queue_draw(c);
}

/* The editor changed the colour: the selected slot follows it. */
static void custom_follow(Dlg *d, const StVal *v)
{
    if (d->custom_sel < 0 || d->custom_sel >= (int)d->custom->len)
        return;
    char hex[64];
    st_color_format(v, hex, sizeof hex);
    g_free(d->custom->pdata[d->custom_sel]);
    d->custom->pdata[d->custom_sel] = g_strdup(hex);
    for (GtkWidget *c = gtk_widget_get_first_child(d->custom_box); c; c = gtk_widget_get_next_sibling(c))
        if (g_object_get_data(G_OBJECT(c), "st-slot") &&
            GPOINTER_TO_INT(g_object_get_data(G_OBJECT(c), "st-slot")) - 1 == d->custom_sel) {
            g_object_set_data_full(G_OBJECT(c), "st-color", g_memdup2(v, sizeof *v), g_free);
            gtk_widget_queue_draw(c);
        }
    custom_save_later(d);
}

/* The slot holding this colour, if one does. */
static void custom_select_matching(Dlg *d, const StVal *v)
{
    char hex[64];
    st_color_format(v, hex, sizeof hex);
    d->custom_sel = -1;
    for (guint i = 0; i < d->custom->len; i++)
        if (g_ascii_strcasecmp(d->custom->pdata[i], hex) == 0) {
            d->custom_sel = (int)i;
            break;
        }
    custom_redraw(d);
}

static void on_custom_click(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
    (void)n; (void)x; (void)y;
    Dlg *d = data;
    GtkWidget *a = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(g));
    int i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(a), "st-slot")) - 1;
    if (i < 0 || i >= (int)d->custom->len)
        return;
    if (button == GDK_BUTTON_MIDDLE) {      /* middle-click: away with it, but one stays */
        if (d->custom->len <= 1) {
            say(d, "The last custom colour stays: change it instead");
            return;
        }
        g_ptr_array_remove_index(d->custom, i);
        if (d->custom_sel == i)
            d->custom_sel = -1;
        else if (d->custom_sel > i)
            d->custom_sel--;
        custom_save_later(d);
        custom_build(d);
        return;
    }
    if (button != GDK_BUTTON_PRIMARY)
        return;
    StVal v;
    if (st_color_parse_hash((char *)d->custom->pdata[i] + 1, &v) != 0)
        return;
    d->custom_sel = i;
    custom_redraw(d);
    pick_apply(d, &v, FALSE);
}

static void draw_round(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer data)
{
    Dlg *d = data;
    const StVal *v = g_object_get_data(G_OBJECT(a), "st-color");
    if (!v)
        return;
    int slot = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(a), "st-slot")) - 1;
    gboolean sel = d && slot >= 0 && slot == d->custom_sel;
    double r = MIN(w, h) / 2.0 - 1;
    cairo_arc(cr, w / 2.0, h / 2.0, sel ? r - 3 : r, 0, 2 * G_PI);
    cairo_set_source_rgb(cr, v->r, v->g, v->b);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, .5, .5, .5, .5);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    if (sel) {          /* the selected slot: a ring around it */
        GdkRGBA ink;
        gtk_widget_get_color(GTK_WIDGET(a), &ink);
        cairo_arc(cr, w / 2.0, h / 2.0, r - 0.5, 0, 2 * G_PI);
        cairo_set_source_rgba(cr, ink.red, ink.green, ink.blue, .9);
        cairo_set_line_width(cr, 1.5);
        cairo_stroke(cr);
    }
}

static GtkWidget *round_swatch(const char *hex, int size, GCallback cb, Dlg *d, int slot)
{
    StVal v;
    if (st_color_parse_hash(hex + 1, &v) != 0)
        return NULL;
    GtkWidget *a = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(a), size);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(a), size);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(a), draw_round, slot >= 0 ? d : NULL, NULL);
    gtk_widget_set_cursor_from_name(a, "pointer");
    gtk_widget_set_halign(a, GTK_ALIGN_CENTER);
    g_object_set_data_full(G_OBJECT(a), "st-color", g_memdup2(&v, sizeof v), g_free);
    if (slot >= 0)
        g_object_set_data(G_OBJECT(a), "st-slot", GINT_TO_POINTER(slot + 1));
    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), slot >= 0 ? 0 : GDK_BUTTON_PRIMARY);
    g_signal_connect(click, "released", cb, d);
    gtk_widget_add_controller(a, GTK_EVENT_CONTROLLER(click));
    if (slot >= 0)
        add_hint(a, "Click to use, middle-click to remove");
    else
        add_hint(a, hex);
    return a;
}

/* The slots, then the + right beneath the last one. */
static void custom_build(Dlg *d)
{
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(d->custom_box)))
        gtk_box_remove(GTK_BOX(d->custom_box), c);
    for (guint i = 0; i < d->custom->len; i++) {
        GtkWidget *a = round_swatch(d->custom->pdata[i], 22, G_CALLBACK(on_custom_click), d, (int)i);
        if (a)
            gtk_box_append(GTK_BOX(d->custom_box), a);
    }
    gtk_box_append(GTK_BOX(d->custom_box), d->custom_add);
}

/* + adds a black slot, selects it, and the colour starts over from black. */
static void on_custom_add(GtkButton *b, gpointer data)
{
    (void)b;
    Dlg *d = data;
    g_ptr_array_add(d->custom, g_strdup("#000000"));
    d->custom_sel = (int)d->custom->len - 1;
    custom_save_later(d);
    custom_build(d);
    StVal black = { .type = ST_V_COLOR, .a = 1 };
    pick_apply(d, &black, FALSE);
}

static void on_standard_click(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
    (void)n; (void)x; (void)y;
    GtkWidget *a = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    const StVal *v = g_object_get_data(G_OBJECT(a), "st-color");
    custom_select_matching(data, v);
    pick_apply(data, v, FALSE);
}

static void draw_sv(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer data)
{
    (void)a;
    Dlg *d = data;
    double r, g, b;
    hsv_to_rgb(d->h, 1, 1, &r, &g, &b);
    rounded(cr, 0, 0, w, h, 6);
    cairo_clip(cr);
    cairo_pattern_t *across = cairo_pattern_create_linear(0, 0, w, 0);
    cairo_pattern_add_color_stop_rgb(across, 0, 1, 1, 1);
    cairo_pattern_add_color_stop_rgb(across, 1, r, g, b);
    cairo_set_source(cr, across);
    cairo_paint(cr);
    cairo_pattern_destroy(across);
    cairo_pattern_t *down = cairo_pattern_create_linear(0, 0, 0, h);
    cairo_pattern_add_color_stop_rgba(down, 0, 0, 0, 0, 0);
    cairo_pattern_add_color_stop_rgba(down, 1, 0, 0, 0, 1);
    cairo_set_source(cr, down);
    cairo_paint(cr);
    cairo_pattern_destroy(down);
    double x = d->s * w, y = (1 - d->v) * h;
    cairo_arc(cr, x, y, 5, 0, 2 * G_PI);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_set_line_width(cr, 2);
    cairo_stroke_preserve(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, .5);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

static void draw_hue(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer data)
{
    (void)a;
    Dlg *d = data;
    rounded(cr, 0, 0, w, h, h / 2.0);
    cairo_clip(cr);
    cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, w, 0);
    for (int i = 0; i <= 6; i++) {
        double r, g, b;
        hsv_to_rgb(i / 6.0, 1, 1, &r, &g, &b);
        cairo_pattern_add_color_stop_rgb(p, i / 6.0, r, g, b);
    }
    cairo_set_source(cr, p);
    cairo_paint(cr);
    cairo_pattern_destroy(p);
    cairo_reset_clip(cr);
    double x = d->h * w;
    cairo_rectangle(cr, CLAMP(x - 2, 0, w - 4), 0.5, 4, h - 1);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, .5);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

static void sv_at(Dlg *d, double x, double y)
{
    int w = gtk_widget_get_width(d->sv), h = gtk_widget_get_height(d->sv);
    d->s = CLAMP(x / MAX(w, 1), 0, 1);
    d->v = 1 - CLAMP(y / MAX(h, 1), 0, 1);
    StVal v = hsv_val(d);
    if (d->sel_user)
        custom_follow(d, &v);
    pick_apply(d, &v, TRUE);
}

static void hue_at(Dlg *d, double x)
{
    d->h = CLAMP(x / MAX(gtk_widget_get_width(d->hue), 1), 0, 0.9999);
    StVal v = hsv_val(d);
    if (d->sel_user)
        custom_follow(d, &v);
    pick_apply(d, &v, TRUE);
}

static void on_sv_begin(GtkGestureDrag *g, double x, double y, gpointer data)
{
    (void)g;
    sv_at(data, x, y);
}

static void on_sv_update(GtkGestureDrag *g, double dx, double dy, gpointer data)
{
    double x, y;
    gtk_gesture_drag_get_start_point(g, &x, &y);
    sv_at(data, x + dx, y + dy);
}

static void on_hue_begin(GtkGestureDrag *g, double x, double y, gpointer data)
{
    (void)g; (void)y;
    hue_at(data, x);
}

static void on_hue_update(GtkGestureDrag *g, double dx, double dy, gpointer data)
{
    (void)dy;
    double x, y;
    gtk_gesture_drag_get_start_point(g, &x, &y);
    hue_at(data, x + dx);
}

static void on_hex_activate(GtkEntry *e, gpointer data)
{
    Dlg *d = data;
    const char *t = gtk_editable_get_text(GTK_EDITABLE(e));
    StVal v;
    if (*t == '#')
        t++;
    if (st_color_parse_hash(t, &v) == 0) {
        if (d->sel_user)
            custom_follow(d, &v);
        pick_apply(d, &v, FALSE);
    } else
        say(d, "Type a colour as #rrggbb");
}

/* The picker's header and fields follow the colour being picked. */
static void pick_show(Dlg *d, const StVal *v)
{
    char hex[64] = "";
    if (v && v->type == ST_V_COLOR)
        st_color_format(v, hex, sizeof hex);
    const char *name = d->pick == PICK_BG ? "background colour"
                     : d->pick >= 0 ? d->rows[d->pick].name : "";
    gtk_label_set_text(GTK_LABEL(d->pick_name), name);
    gtk_label_set_text(GTK_LABEL(d->pick_hex), hex);
    gtk_widget_set_opacity(d->pick_reset, cell_own(d, d->pick) && d->sel_user ? 1 : 0);
    gtk_widget_set_sensitive(d->pick_reset, cell_own(d, d->pick) && d->sel_user);
    if (!gtk_widget_has_focus(d->hex_entry))
        gtk_editable_set_text(GTK_EDITABLE(d->hex_entry), hex);
    gtk_widget_queue_draw(d->sv);
    gtk_widget_queue_draw(d->hue);
}

static void pick_apply(Dlg *d, const StVal *v, gboolean from_hsv)
{
    if (!d->sel_user || d->pick == PICK_NONE)
        return;
    char hex[64];
    st_color_format(v, hex, sizeof hex);
    if (!from_hsv)
        rgb_to_hsv(v->r, v->g, v->b, &d->h, &d->s, &d->v);
    if (d->pick == PICK_BG) {
        g_free(d->bgcolor);
        d->bgcolor = g_strdup(hex);
        swatch_set(d->bg_cell, v);
    } else {
        KeyRow *k = &d->rows[d->pick];
        g_free(k->own);
        k->own = g_strdup(hex);
        swatch_set(k->swatch, v);
    }
    pick_show(d, v);
    redraw_cells(d);
    changed(d);
}

static void on_pick_reset(GtkButton *b, gpointer data)
{
    (void)b;
    Dlg *d = data;
    if (d->pick == PICK_BG) {
        g_free(d->bgcolor);
        d->bgcolor = NULL;
    } else if (d->pick >= 0) {
        g_free(d->rows[d->pick].own);
        d->rows[d->pick].own = NULL;
    }
    changed(d);
    /* the inherited colour arrives with the evaluation */
}

static void pick_close(Dlg *d)
{
    if (d->pick == PICK_NONE)
        return;
    d->pick = PICK_NONE;
    gtk_stack_set_visible_child_name(GTK_STACK(d->views), d->prev_view ? d->prev_view : "background");
    gtk_stack_set_visible_child_name(GTK_STACK(d->bar_stack), "buttons");
    redraw_cells(d);
}

static void pick_open(Dlg *d, int idx)
{
    if (d->pick == PICK_NONE) {     /* remember the view to go back to */
        const char *cur = gtk_stack_get_visible_child_name(GTK_STACK(d->views));
        d->prev_view = !g_strcmp0(cur, "derived") ? "derived" : !g_strcmp0(cur, "code") ? "code"
                                                                                       : "background";
    }
    d->pick = idx;
    GtkWidget *a = idx == PICK_BG ? d->bg_cell : d->rows[idx].swatch;
    const StVal *v = a ? cell_color(a) : NULL;
    if (v && v->type == ST_V_COLOR)
        rgb_to_hsv(v->r, v->g, v->b, &d->h, &d->s, &d->v);
    gtk_widget_set_sensitive(d->pick_body, d->sel_user);
    if (v && v->type == ST_V_COLOR) {
        if (d->custom->len == 0 && d->sel_user) {   /* start with one: this colour */
            char hex[64];
            st_color_format(v, hex, sizeof hex);
            g_ptr_array_add(d->custom, g_strdup(hex));
            custom_save_later(d);
            custom_build(d);
        }
        custom_select_matching(d, v);
    }
    pick_show(d, v);
    gtk_stack_set_visible_child_name(GTK_STACK(d->views), "picker");
    gtk_stack_set_visible_child_name(GTK_STACK(d->bar_stack), "picker");
    redraw_cells(d);
    if (!d->sel_user)
        say(d, "Predefined themes don't change: make one of your own with +");
}

static const char *standard_colors[] = {     /* GNOME's palette, as GTK's chooser */
    "#99c1f1", "#8ff0a4", "#f9f06b", "#ffbe6f", "#f66151", "#dc8add", "#cdab8f", "#ffffff", "#77767b",
    "#62a0ea", "#57e389", "#f8e45c", "#ffa348", "#ed333b", "#c061cb", "#b5835a", "#f6f5f4", "#5e5c64",
    "#3584e4", "#33d17a", "#f6d32d", "#ff7800", "#e01b24", "#9141ac", "#986a44", "#deddda", "#3d3846",
    "#1c71d8", "#2ec27e", "#f5c211", "#e66100", "#c01c28", "#813d9c", "#865e3c", "#c0bfbc", "#241f31",
    "#1a5fb4", "#26a269", "#e5a50a", "#c64600", "#a51d2d", "#613583", "#63452c", "#9a9996", "#000000",
};

static GtkWidget *picker_page(Dlg *d)
{
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(page, "st-picker");

    /* in the view bar's place: Standard | Custom and Close */
    GtkWidget *head = d->pick_head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(head, GTK_ALIGN_CENTER);
    /* beneath it, at the top of the picker: the name, the value, undo */
    GtkWidget *info = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(info, GTK_ALIGN_CENTER);
    d->pick_name = gtk_label_new("");
    gtk_widget_add_css_class(d->pick_name, "st-pick-name");
    gtk_box_append(GTK_BOX(info), d->pick_name);
    d->pick_hex = gtk_label_new("");
    gtk_widget_add_css_class(d->pick_hex, "st-key");
    gtk_label_set_selectable(GTK_LABEL(d->pick_hex), TRUE);
    gtk_widget_set_focusable(d->pick_hex, FALSE);
    gtk_box_append(GTK_BOX(info), d->pick_hex);
    d->pick_reset = glyph_button(GLYPH_UNDO, "Back to the inherited colour", "st-pen");
    g_signal_connect(d->pick_reset, "clicked", G_CALLBACK(on_pick_reset), d);
    gtk_box_append(GTK_BOX(info), d->pick_reset);
    gtk_box_append(GTK_BOX(page), info);

    d->pick_stack = gtk_stack_new();
    GtkWidget *switcher = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(switcher), GTK_STACK(d->pick_stack));
    gtk_widget_add_css_class(switcher, "st-views");
    gtk_box_append(GTK_BOX(head), switcher);
    GtkWidget *close = pill("Close", NULL);
    add_hint(close, "Back to the view you came from (or the mouse's back button)");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(pick_close), d);
    gtk_box_append(GTK_BOX(head), close);

    /* standard: the palette */
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    gtk_widget_set_halign(grid, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(grid, GTK_ALIGN_CENTER);
    for (guint i = 0; i < G_N_ELEMENTS(standard_colors); i++) {
        GtkWidget *a = round_swatch(standard_colors[i], 26, G_CALLBACK(on_standard_click), d, -1);
        gtk_grid_attach(GTK_GRID(grid), a, i % 9, i / 9, 1, 1);
    }
    gtk_stack_add_titled(GTK_STACK(d->pick_stack), grid, "standard", "Standard");

    /* custom: your colours in a bar, + beneath; the editor beside it */
    GtkWidget *custom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(bar, "st-custom-bar");
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    d->custom_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), d->custom_box);
    gtk_box_append(GTK_BOX(bar), scroll);
    if (d->custom_save_id) {        /* the picker is rebuilt for each theme */
        g_source_remove(d->custom_save_id);
        custom_save(d);
    }
    g_clear_object(&d->custom_add);
    d->custom_add = glyph_button(GLYPH_PLUS, "A new custom colour, starting from black", "st-add");
    gtk_widget_set_halign(d->custom_add, GTK_ALIGN_CENTER);
    g_signal_connect(d->custom_add, "clicked", G_CALLBACK(on_custom_add), d);
    g_object_ref(d->custom_add);        /* kept across rebuilds of the list */
    gtk_box_append(GTK_BOX(custom), bar);
    custom_load(d);
    d->custom_sel = -1;
    custom_build(d);

    GtkWidget *ed = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_hexpand(ed, TRUE);
    d->sv = gtk_drawing_area_new();
    gtk_widget_set_vexpand(d->sv, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(d->sv), draw_sv, d, NULL);
    gtk_widget_set_cursor_from_name(d->sv, "crosshair");
    GtkGesture *drag = gtk_gesture_drag_new();
    g_signal_connect(drag, "drag-begin", G_CALLBACK(on_sv_begin), d);
    g_signal_connect(drag, "drag-update", G_CALLBACK(on_sv_update), d);
    gtk_widget_add_controller(d->sv, GTK_EVENT_CONTROLLER(drag));
    gtk_box_append(GTK_BOX(ed), d->sv);
    d->hue = gtk_drawing_area_new();
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(d->hue), 14);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(d->hue), draw_hue, d, NULL);
    GtkGesture *hdrag = gtk_gesture_drag_new();
    g_signal_connect(hdrag, "drag-begin", G_CALLBACK(on_hue_begin), d);
    g_signal_connect(hdrag, "drag-update", G_CALLBACK(on_hue_update), d);
    gtk_widget_add_controller(d->hue, GTK_EVENT_CONTROLLER(hdrag));
    gtk_box_append(GTK_BOX(ed), d->hue);
    d->hex_entry = gtk_entry_new();
    gtk_widget_add_css_class(d->hex_entry, "st-pen-edit");
    gtk_entry_set_max_length(GTK_ENTRY(d->hex_entry), 9);
    gtk_editable_set_width_chars(GTK_EDITABLE(d->hex_entry), 9);
    gtk_widget_set_halign(d->hex_entry, GTK_ALIGN_START);
    g_signal_connect(d->hex_entry, "activate", G_CALLBACK(on_hex_activate), d);
    gtk_box_append(GTK_BOX(ed), d->hex_entry);
    gtk_box_append(GTK_BOX(custom), ed);
    gtk_stack_add_titled(GTK_STACK(d->pick_stack), custom, "custom", "Custom");

    d->pick_body = d->pick_stack;
    gtk_widget_set_vexpand(d->pick_stack, TRUE);
    gtk_box_append(GTK_BOX(page), d->pick_stack);
    return page;
}

/* Read the selected theme into the model and build the facts from it. */
static gboolean load_model(Dlg *d)
{
    StOptions o = options(d, 1);
    StResult *r = d->sel_path ? st_load_file(d->sel_path, &o) : st_load_builtin(&o);
    if (r->error || !r->info) {
        say(d, r->error ? r->error : "can't read the theme");
        st_result_free(r);
        return FALSE;
    }
    StInfo *in = r->info;
    gboolean ed = d->sel_user;
    clear_rows(d);
    g_ptr_array_set_size(d->cells, 0);
    if (d->bg_cell)
        g_ptr_array_add(d->cells, d->bg_cell);
    g_free(d->image);
    d->image = g_strdup(in->image);
    d->mode = in->mode;
    g_free(d->bgcolor);
    d->bgcolor = g_strdup(in->bgcolor);
    d->rows = g_new0(KeyRow, in->ndefs);
    d->nrows = in->ndefs;
    for (int i = 0; i < in->ndefs; i++) {
        KeyRow *k = &d->rows[i];
        k->name = g_strdup(in->defs[i].name);
        k->key = in->defs[i].key;
        k->own = g_strdup(in->defs[i].own);
        k->primary = k->key >= 0 && st_key_primary[k->key];
    }

    gboolean was = d->filling;
    d->filling = TRUE;
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(box, "st-details-box");

    /* the title, centred, with its pen */
    d->name_field = pen_field(d, "st-title", "Rename", commit_name, ed);
    pen_centre(d->name_field);
    gtk_label_set_ellipsize(GTK_LABEL(d->name_field->label), PANGO_ELLIPSIZE_END);
    pen_set(d->name_field, r->name, NULL);
    gtk_box_append(GTK_BOX(box), d->name_field->box);
    set_title(d, r->name);

    /* facts */
    GtkWidget *g = gtk_grid_new();
    gtk_widget_add_css_class(g, "st-facts");
    gtk_grid_set_column_spacing(GTK_GRID(g), 10);
    gtk_grid_set_row_spacing(GTK_GRID(g), 4);
    gtk_grid_attach(GTK_GRID(g), key_label("Based on"), 0, 0, 1, 1);
    if (d->ext_ids)
        g_ptr_array_free(d->ext_ids, TRUE);
    d->ext_ids = g_ptr_array_new_with_free_func(g_free);
    d->extends = NULL;
    if (ed) {
        GtkStringList *names = gtk_string_list_new(NULL);
        const char *want = in->extends ? in->extends : "stack-dark";
        guint sel = G_MAXUINT;
        for (guint i = 0; i < d->entries->len; i++) {
            Entry *x = d->entries->pdata[i];
            if (x->user && g_strcmp0(x->path, d->sel_path) == 0)
                continue;
            if (sel == G_MAXUINT && strcmp(x->id, want) == 0)
                sel = d->ext_ids->len;
            g_ptr_array_add(d->ext_ids, g_strdup(x->id));
            gtk_string_list_append(names, x->name);
        }
        if (sel == G_MAXUINT) {     /* keep what the file says, even if it isn't found */
            sel = d->ext_ids->len;
            g_ptr_array_add(d->ext_ids, g_strdup(want));
            gtk_string_list_append(names, want);
        }
        d->extends = GTK_DROP_DOWN(gtk_drop_down_new(G_LIST_MODEL(names), NULL));
        gtk_widget_add_css_class(GTK_WIDGET(d->extends), "st-dropdown");
        gtk_drop_down_set_selected(d->extends, sel);
        gtk_widget_set_halign(GTK_WIDGET(d->extends), GTK_ALIGN_START);
        g_signal_connect(d->extends, "notify::selected", G_CALLBACK(on_extends_changed), d);
        gtk_grid_attach(GTK_GRID(g), GTK_WIDGET(d->extends), 1, 0, 1, 1);
    } else {
        const char *base = in->extends ? in->extends : d->sel_path ? "Stack Dark" : "nothing, built in";
        for (guint i = 0; i < d->entries->len && in->extends; i++)
            if (strcmp(((Entry *)d->entries->pdata[i])->id, in->extends) == 0)
                base = ((Entry *)d->entries->pdata[i])->name;
        GtkWidget *v = gtk_label_new(base);
        gtk_label_set_xalign(GTK_LABEL(v), 0);
        gtk_widget_add_css_class(v, "st-val");
        gtk_grid_attach(GTK_GRID(g), v, 1, 0, 1, 1);
    }
    gtk_grid_attach(GTK_GRID(g), key_label("File"), 0, 1, 1, 1);
    char *file = d->sel_path ? tilde(d, d->sel_path) : g_strdup("built in");
    GtkWidget *fv = gtk_label_new(file);
    g_free(file);
    gtk_label_set_xalign(GTK_LABEL(fv), 0);
    gtk_label_set_ellipsize(GTK_LABEL(fv), PANGO_ELLIPSIZE_START);
    gtk_label_set_selectable(GTK_LABEL(fv), TRUE);
    gtk_widget_set_focusable(fv, FALSE);
    gtk_widget_set_hexpand(fv, TRUE);
    gtk_widget_add_css_class(fv, "st-val");
    gtk_grid_attach(GTK_GRID(g), fv, 1, 1, 1, 1);
    if (!ed) {
        gtk_grid_attach(GTK_GRID(g), key_label("Predefined"), 0, 2, 1, 1);
        GtkWidget *v = gtk_label_new("make one of your own with + to change it");
        gtk_label_set_xalign(GTK_LABEL(v), 0);
        gtk_label_set_wrap(GTK_LABEL(v), TRUE);
        gtk_widget_add_css_class(v, "st-val");
        gtk_grid_attach(GTK_GRID(g), v, 1, 2, 1, 1);
    }
    /* the facts, the colour bars and their messages share one clamped column */
    GtkWidget *colbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(box), clamp_new(colbox));
    gtk_box_append(GTK_BOX(colbox), g);

    /* colours: bars of swatches; hovering names one beneath, clicking picks */
    gtk_box_append(GTK_BOX(colbox), heading("Colours"));
    GtkWidget *main_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    gtk_widget_add_css_class(main_bar, "st-swatch-bar");
    GtkWidget *term1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    GtkWidget *term2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    gtk_widget_add_css_class(term1, "st-swatch-bar");
    gtk_widget_add_css_class(term2, "st-swatch-bar");
    gtk_box_set_homogeneous(GTK_BOX(main_bar), TRUE);
    gtk_box_set_homogeneous(GTK_BOX(term1), TRUE);
    gtk_box_set_homogeneous(GTK_BOX(term2), TRUE);
    d->bar_hint = gtk_label_new("");
    d->term_hint = gtk_label_new("");
    GtkWidget *msgs = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    for (int i = 0; i < d->nrows; i++) {
        KeyRow *k = &d->rows[i];
        if (!k->primary)
            continue;
        k->msg = warning_label();
        gtk_box_append(GTK_BOX(msgs), k->msg);
        if (g_str_has_prefix(k->name, "term-")) {
            int n = atoi(k->name + 5) & 15;
            k->swatch = cell_new(d, i, d->term_hint, 0, 22);
            gtk_box_append(GTK_BOX(n < 8 ? term1 : term2), k->swatch);
        } else {
            k->swatch = cell_new(d, i, d->bar_hint, 0, 30);
            gtk_box_append(GTK_BOX(main_bar), k->swatch);
        }
    }
    gtk_box_append(GTK_BOX(colbox), main_bar);
    gtk_label_set_xalign(GTK_LABEL(d->bar_hint), 0);
    gtk_widget_add_css_class(d->bar_hint, "st-bar-hint");
    gtk_box_append(GTK_BOX(colbox), d->bar_hint);
    gtk_box_append(GTK_BOX(colbox), heading("Terminal"));
    gtk_box_append(GTK_BOX(colbox), term1);
    gtk_box_append(GTK_BOX(colbox), term2);
    gtk_label_set_xalign(GTK_LABEL(d->term_hint), 0);
    gtk_widget_add_css_class(d->term_hint, "st-bar-hint");
    gtk_box_append(GTK_BOX(colbox), d->term_hint);
    gtk_box_append(GTK_BOX(colbox), msgs);

    /* derived: in its own view, a formula each; empty keeps the inherited one */
    GtkWidget *dg = gtk_grid_new();
    gtk_widget_add_css_class(dg, "st-derived");
    gtk_grid_set_column_spacing(GTK_GRID(dg), 6);
    gtk_grid_set_row_spacing(GTK_GRID(dg), 2);
    int drow = 0;
    for (int pass = 0; pass < 2; pass++)        /* helpers first, as in the file */
        for (int i = 0; i < d->nrows; i++) {
            KeyRow *k = &d->rows[i];
            if (k->primary || (k->key < 0) != !pass)
                continue;
            GtkWidget *l = gtk_label_new(k->name);
            gtk_label_set_xalign(GTK_LABEL(l), 0);
            gtk_label_set_width_chars(GTK_LABEL(l), 12);
            gtk_widget_add_css_class(l, "st-val");
            gtk_grid_attach(GTK_GRID(dg), l, 0, drow, 1, 1);
            if (k->key >= 0) {
                k->swatch = swatch_new(14, 14);
                gtk_grid_attach(GTK_GRID(dg), k->swatch, 1, drow, 1, 1);
            }
            k->entry = gtk_entry_new();
            gtk_widget_add_css_class(k->entry, "st-formula");
            gtk_widget_set_hexpand(k->entry, TRUE);
            gtk_editable_set_editable(GTK_EDITABLE(k->entry), ed);
            if (k->own)
                gtk_editable_set_text(GTK_EDITABLE(k->entry), k->own);
            g_signal_connect(k->entry, "changed", G_CALLBACK(on_formula), k);
            gtk_grid_attach(GTK_GRID(dg), k->entry, 2, drow, 1, 1);
            k->msg = warning_label();
            gtk_grid_attach(GTK_GRID(dg), k->msg, 0, drow + 1, 3, 1);
            drow += 2;
        }
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(d->derived_scroll), dg);

    d->status = GTK_LABEL(warning_label());
    gtk_widget_add_css_class(GTK_WIDGET(d->status), "st-status");
    gtk_box_append(GTK_BOX(colbox), GTK_WIDGET(d->status));

    gtk_scrolled_window_set_child(d->facts_scroll, box);
    d->details = box;
    d->filling = was;
    st_result_free(r);
    return TRUE;
}

/* ------------------------------------------------------------ the code view */

static void set_code(Dlg *d, const char *text)
{
    gboolean was = d->filling;
    d->filling = TRUE;
    gtk_text_buffer_begin_irreversible_action(GTK_TEXT_BUFFER(d->code));
    gtk_text_buffer_set_text(GTK_TEXT_BUFFER(d->code), text, -1);
    gtk_text_buffer_end_irreversible_action(GTK_TEXT_BUFFER(d->code));
    GtkTextIter start;
    gtk_text_buffer_get_start_iter(GTK_TEXT_BUFFER(d->code), &start);
    gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(d->code), &start);
    d->filling = was;
    gtk_label_set_text(d->code_status, "");
    gtk_widget_set_visible(GTK_WIDGET(d->code_status), FALSE);
}

static void load_code(Dlg *d)
{
    char *text = NULL;
    if (!d->sel_path)
        text = g_strdup(st_builtin_text);
    else if (!g_file_get_contents(d->sel_path, &text, NULL, NULL))
        text = g_strdup("");
    set_code(d, text);
    g_free(text);
}

/* Typed in the code view: saved when it parses, and the facts follow. */
static gboolean code_check(gpointer data)
{
    Dlg *d = data;
    d->code_id = 0;
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(d->code), &a, &b);
    char *text = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(d->code), &a, &b, FALSE);
    StOptions o = options(d, 0);
    StResult *r = st_load_text(text, strlen(text), d->sel_path, &o);
    if (r->error) {
        gtk_label_set_text(d->code_status, r->error);
        gtk_widget_set_visible(GTK_WIDGET(d->code_status), TRUE);
    } else {
        gtk_label_set_text(d->code_status, "");
        gtk_widget_set_visible(GTK_WIDGET(d->code_status), FALSE);
        GError *err = NULL;
        if (!g_file_set_contents(d->sel_path, text, -1, &err)) {
            say(d, err->message);
            g_error_free(err);
        } else if (load_model(d)) {
            d->dirty = FALSE;
            d->filling = TRUE;
            evaluate(d);            /* not dirty: updates the widgets only */
            d->filling = FALSE;
            save(d, text, r);       /* the list row follows */
        }
    }
    st_result_free(r);
    g_free(text);
    return G_SOURCE_REMOVE;
}

static void on_code_changed(GtkTextBuffer *b, gpointer data)
{
    (void)b;
    Dlg *d = data;
    if (d->filling || !d->sel_user)
        return;
    if (d->code_id)
        g_source_remove(d->code_id);
    d->code_id = g_timeout_add(400, code_check, d);
}

static GtkWidget *code_page(Dlg *d)
{
    GtkSourceLanguageManager *lm = gtk_source_language_manager_get_default();
    static gboolean added;
    if (!added) {       /* stack-theme.lang lives with the predefined themes */
        const char *const *old = gtk_source_language_manager_get_search_path(lm);
        GPtrArray *dirs = g_ptr_array_new();
        g_ptr_array_add(dirs, (gpointer)stack_theme_data_dir());
        for (int i = 0; old && old[i]; i++)
            g_ptr_array_add(dirs, (gpointer)old[i]);
        g_ptr_array_add(dirs, NULL);
        char **copy = g_strdupv((char **)dirs->pdata);
        gtk_source_language_manager_set_search_path(lm, (const char *const *)copy);
        g_strfreev(copy);
        g_ptr_array_free(dirs, TRUE);
        added = TRUE;
    }
    d->code = gtk_source_buffer_new(NULL);
    GtkSourceLanguage *lang = gtk_source_language_manager_get_language(lm, "stack-theme");
    if (lang)
        gtk_source_buffer_set_language(d->code, lang);
    GtkSourceStyleSchemeManager *sm = gtk_source_style_scheme_manager_get_default();
    GtkSourceStyleScheme *scheme = gtk_source_style_scheme_manager_get_scheme(
        sm, stack_theme_prefer_dark(d->theme) ? "Adwaita-dark" : "Adwaita");
    if (scheme)
        gtk_source_buffer_set_style_scheme(d->code, scheme);
    g_signal_connect(d->code, "changed", G_CALLBACK(on_code_changed), d);

    d->code_view = gtk_source_view_new_with_buffer(d->code);
    g_object_unref(d->code);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(d->code_view), TRUE);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(d->code_view), d->sel_user);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(d->code_view), 10);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(d->code_view), 8);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(d->code_view), 8);
    gtk_source_view_set_tab_width(GTK_SOURCE_VIEW(d->code_view), 4);
    gtk_source_view_set_insert_spaces_instead_of_tabs(GTK_SOURCE_VIEW(d->code_view), TRUE);
    gtk_source_view_set_auto_indent(GTK_SOURCE_VIEW(d->code_view), TRUE);
    gtk_widget_add_css_class(d->code_view, "st-code");

    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), d->code_view);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_widget_add_css_class(scroll, "st-code-frame");
    gtk_widget_set_overflow(scroll, GTK_OVERFLOW_HIDDEN);

    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append(GTK_BOX(page), scroll);
    d->code_status = GTK_LABEL(warning_label());
    gtk_widget_add_css_class(GTK_WIDGET(d->code_status), "st-error");
    gtk_box_append(GTK_BOX(page), GTK_WIDGET(d->code_status));
    return page;
}

/* ------------------------------------------------------------ selecting */

static gboolean bg_inset_apply(gpointer data)
{
    Dlg *d = data;
    d->bg_inset_id = 0;
    if (d->bg_row) {
        gtk_widget_set_margin_start(d->bg_row, d->bg_inset);
        gtk_widget_set_margin_end(d->bg_row, d->bg_inset);
    }
    return G_SOURCE_REMOVE;
}

/* The image is drawn centred in the screen's shape: the row beneath starts
 * and ends where the image does. Applied after the allocation, not in it. */
static void on_preview_resize(GtkDrawingArea *a, int w, int h, gpointer data)
{
    (void)a;
    Dlg *d = data;
    int px;
    double ratio = screen_aspect(&px);
    int dw = (int)lround(w / ratio) > h ? (int)lround(h * ratio) : w;
    int inset = MAX(0, (w - dw) / 2);
    if (inset == d->bg_inset)
        return;
    d->bg_inset = inset;
    if (!d->bg_inset_id)
        d->bg_inset_id = g_idle_add(bg_inset_apply, d);
}

static GtkWidget *background_page(Dlg *d)
{
    gboolean ed = d->sel_user;
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    d->path_field = pen_field(d, "st-path", "Type a path; empty inherits", commit_path, ed);
    pen_centre(d->path_field);
    gtk_box_append(GTK_BOX(page), d->path_field->box);
    int screen_w;
    double ratio = screen_aspect(&screen_w);
    d->preview = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(d->preview), PREVIEW_W / 2);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(d->preview), (int)lround(PREVIEW_W / ratio));
    gtk_widget_set_vexpand(d->preview, TRUE);   /* grows; drawn in the screen's shape */
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(d->preview), draw_preview, d, NULL);
    gtk_widget_add_css_class(d->preview, "st-preview");
    GtkDropTarget *drop = gtk_drop_target_new(G_TYPE_INVALID, GDK_ACTION_COPY);
    GType types[] = { GDK_TYPE_FILE_LIST, G_TYPE_FILE };
    gtk_drop_target_set_gtypes(drop, types, G_N_ELEMENTS(types));
    g_signal_connect(drop, "drop", G_CALLBACK(on_drop), d);
    g_signal_connect(drop, "enter", G_CALLBACK(on_drop_enter), d);
    g_signal_connect(drop, "leave", G_CALLBACK(on_drop_leave), d);
    gtk_widget_add_controller(d->preview, GTK_EVENT_CONTROLLER(drop));
    if (ed)
        add_hint(d->preview, "Drop an image here, from StackFolder for instance");
    gtk_box_append(GTK_BOX(page), d->preview);

    GtkWidget *bg = d->bg_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    d->bg_inset = -1;
    g_signal_connect(d->preview, "resize", G_CALLBACK(on_preview_resize), d);
    const char *modes[] = { "Inherited", "Fill", "Fit", "Center", "Tile", "Stretch", "Solid", NULL };
    d->mode_dd = gtk_drop_down_new_from_strings(modes);
    gtk_widget_add_css_class(d->mode_dd, "st-dropdown");
    gtk_widget_set_sensitive(d->mode_dd, ed);
    g_signal_connect(d->mode_dd, "notify::selected", G_CALLBACK(on_mode), d);
    gtk_box_append(GTK_BOX(bg), key_label("Mode"));
    gtk_box_append(GTK_BOX(bg), d->mode_dd);
    GtkWidget *sp = gtk_label_new("");
    gtk_widget_set_hexpand(sp, TRUE);
    gtk_box_append(GTK_BOX(bg), sp);
    gtk_box_append(GTK_BOX(bg), key_label("Colour"));
    d->bg_reset = glyph_button(GLYPH_UNDO, "Back to the inherited colour", "st-pen");
    g_signal_connect(d->bg_reset, "clicked", G_CALLBACK(on_bg_reset), d);
    d->bg_cell = cell_new(d, PICK_BG, NULL, 44, 22);
    gtk_widget_set_valign(d->bg_cell, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(bg), d->bg_cell);
    gtk_box_append(GTK_BOX(bg), d->bg_reset);      /* after the colour, as in the picker */
    gtk_box_append(GTK_BOX(page), bg);
    return page;
}

static GtkWidget *small_glyph(Glyph glyph, const char *hint, GCallback cb, Dlg *d)
{
    GtkWidget *b = glyph_button(glyph, hint, "st-pen");
    g_signal_connect(b, "clicked", cb, d);
    return b;
}

static void select_theme(Dlg *d, Entry *e)
{
    if (d->sel_id && strcmp(d->sel_id, e->id) == 0 && g_strcmp0(d->sel_path, e->path) == 0)
        return;
    if (d->eval_id) {           /* finish the last theme's pending change */
        g_source_remove(d->eval_id);
        evaluate(d);
    }
    if (d->code_id) {
        g_source_remove(d->code_id);
        code_check(d);
    }
    g_free(d->sel_id);
    g_free(d->sel_path);
    d->sel_id = g_strdup(e->id);
    d->sel_path = g_strdup(e->path);
    d->sel_user = e->user;
    d->dirty = FALSE;
    d->filling = TRUE;

    GtkWidget *pane = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    d->facts_scroll = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new());
    gtk_scrolled_window_set_policy(d->facts_scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(d->facts_scroll, TRUE);
    gtk_widget_set_vexpand(GTK_WIDGET(d->facts_scroll), FALSE);
    gtk_box_append(GTK_BOX(pane), GTK_WIDGET(d->facts_scroll));

    /* above the preview: Use, Background | Code, Delete */
    GtkWidget *views = d->views = gtk_stack_new();
    d->pick = PICK_NONE;
    gtk_stack_add_titled(GTK_STACK(views), background_page(d), "background", "Background");
    d->derived_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(d->derived_scroll), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_stack_add_titled(GTK_STACK(views), d->derived_scroll, "derived", "Derived");
    gtk_stack_add_titled(GTK_STACK(views), code_page(d), "code", "Code");
    gtk_stack_add_named(GTK_STACK(views), picker_page(d), "picker");   /* no tab: opened by a swatch */
    g_signal_connect_swapped(views, "notify::visible-child", G_CALLBACK(redraw_cells), d);
    gtk_stack_set_vhomogeneous(GTK_STACK(views), TRUE);
    gtk_widget_set_vexpand(views, TRUE);        /* the views take the spare height */
    GtkWidget *switcher = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(switcher), GTK_STACK(views));
    gtk_widget_add_css_class(switcher, "st-views");

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_CENTER);
    d->use_btn = pill("Use", "st-use");
    g_signal_connect(d->use_btn, "clicked", G_CALLBACK(on_use), d);
    gtk_box_append(GTK_BOX(buttons), d->use_btn);
    gtk_box_append(GTK_BOX(buttons), switcher);
    GtkWidget *del = pill("Delete", "st-delete");
    gtk_widget_set_sensitive(del, e->user);
    if (!e->user)
        add_hint(del, "Predefined themes can't be deleted");
    g_signal_connect(del, "clicked", G_CALLBACK(on_delete), d);
    gtk_box_append(GTK_BOX(buttons), del);

    GtkWidget *confirm = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_halign(confirm, GTK_ALIGN_CENTER);
    GtkWidget *q = gtk_label_new("Confirm delete, can't be undone.");
    gtk_widget_add_css_class(q, "st-confirm");
    gtk_box_append(GTK_BOX(confirm), q);
    gtk_box_append(GTK_BOX(confirm), small_glyph(GLYPH_CHECK, "Delete", G_CALLBACK(on_delete_yes), d));
    gtk_box_append(GTK_BOX(confirm), small_glyph(GLYPH_CLOSE, "Cancel", G_CALLBACK(on_delete_no), d));

    d->bar_stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(d->bar_stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(d->bar_stack), 120);
    gtk_stack_add_named(GTK_STACK(d->bar_stack), buttons, "buttons");
    gtk_stack_add_named(GTK_STACK(d->bar_stack), confirm, "confirm");
    gtk_stack_add_named(GTK_STACK(d->bar_stack), d->pick_head, "picker");
    gtk_widget_add_css_class(d->bar_stack, "st-views-bar");

    GtkWidget *preview = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(preview, "st-preview-area");
    gtk_box_append(GTK_BOX(preview), d->bar_stack);
    gtk_box_append(GTK_BOX(preview), views);
    gtk_box_append(GTK_BOX(pane), preview);
    gtk_scrolled_window_set_child(d->details_scroll, pane);

    if (!load_model(d)) {
        d->filling = FALSE;
        return;
    }
    load_code(d);
    d->filling = FALSE;
    refresh_marks(d);
    evaluate(d);
}

/* ------------------------------------------------------------ the window */

static const char css[] =
    "window.st-theme-dialog, .st-theme-dialog .st-frame { border-radius: 8px; }"
    "window.st-theme-dialog.maximized, window.st-theme-dialog.tiled,"
    "window.st-theme-dialog.maximized .st-frame, window.st-theme-dialog.tiled .st-frame"
    "  { border-radius: 0; }"
    ".st-theme-dialog .st-frame, .st-theme-dialog .st-body, .st-theme-dialog .st-details"
    "  { background: var(--st-frame); color: var(--st-text-body); }"
    ".st-theme-dialog .st-body { padding: 0 0 6px 6px; }"
    /* title bar */
    ".st-theme-dialog .st-titlebar { min-height: 29px; }"
    ".st-theme-dialog .st-appname, .st-theme-dialog .st-hint"
    "  { font-family: Sans; font-size: 9pt; color: var(--st-text-dim); }"
    ".st-theme-dialog .st-wtitle { font-family: Sans; font-size: 9pt; font-weight: bold;"
    "  color: var(--st-text-strong); }"
    ".st-theme-dialog .st-wtitle:backdrop { color: var(--st-text-backdrop); }"
    ".st-theme-dialog .st-wbutton:backdrop { color: var(--st-text-backdrop); }"
    ".st-theme-dialog .st-appname:backdrop { color: var(--st-text-backdrop); }"
    ".st-theme-dialog .st-wbutton { min-width: 30px; min-height: 29px; padding: 0; margin: 0;"
    "  border-radius: 0; color: var(--st-text-strong); background: none; box-shadow: none; border: none; }"
    ".st-theme-dialog .st-wbutton:hover { background: var(--st-frame-hover); }"
    ".st-theme-dialog .st-wclose:hover { background: var(--st-danger); color: var(--st-danger-text); }"
    /* the inset: black, like StackFolder's list and the terminal */
    ".st-theme-dialog .st-inset { background: var(--st-base); border-radius: 8px; }"
    ".st-theme-dialog .st-inset scrolledwindow, .st-theme-dialog .st-inset viewport,"
    ".st-theme-dialog .st-inset list { background: transparent; }"
    ".st-theme-dialog .st-inset list { padding: 8px 0 0 0; }"
    ".st-theme-dialog .st-inset row { padding: 10px 14px; margin: 0 6px; border-radius: 8px;"
    "  color: var(--st-text-body); font-size: 9.5pt; }"
    ".st-theme-dialog .st-inset row:hover { background: var(--st-list-hover); }"
    ".st-theme-dialog .st-inset row:focus, .st-theme-dialog .st-inset row:focus-visible { outline: none; }"
    ".st-theme-dialog .st-inset row:selected, .st-theme-dialog .st-inset row:selected:hover"
    "  { background: var(--st-selection); color: var(--st-accent-text); }"
    ".st-theme-dialog .st-check { color: var(--st-accent); }"
    ".st-theme-dialog .st-inset row:selected .st-check { color: var(--st-accent-text); }"
    /* the + after the last theme: duller than the rows */
    ".st-theme-dialog .st-new-row { padding: 10px 14px; margin: 0 6px 8px 6px; border-radius: 8px;"
    "  background: none; box-shadow: none; border: none; color: var(--st-text-faint); min-height: 0; }"
    ".st-theme-dialog .st-new-row:hover { background: var(--st-list-hover); color: var(--st-text-dim); }"
    ".st-theme-dialog .st-greeter { padding: 10px 14px 12px 14px; box-shadow: inset 0 1px var(--st-side-1); }"
    ".st-theme-dialog .st-greeter label { font-size: 9pt; color: var(--st-text-dim); }"
    ".st-theme-dialog .st-greeter .st-note { font-size: 8.5pt; color: var(--st-text-faint); }"
    /* details */
    ".st-theme-dialog .st-details-box { padding: 24px 16px 12px 16px; }"
    ".st-theme-dialog .st-facts { margin-top: 10px; margin-bottom: 10px; }"
    ".st-theme-dialog .st-swatch-bar { margin-top: 2px; }"
    ".st-theme-dialog .st-bar-hint { font-size: 8.5pt; color: var(--st-text-muted); min-height: 16px; }"
    ".st-theme-dialog .st-derived { margin: 2px 0; }"
    ".st-theme-dialog .st-pick-name { font-weight: bold; font-size: 9.5pt; color: var(--st-text-strong); }"
    ".st-theme-dialog .st-custom-bar { background: var(--st-base); border-radius: 8px; padding: 6px 4px; }"
    ".st-theme-dialog .st-add { min-width: 22px; min-height: 22px; padding: 0; border: none; box-shadow: none;"
    "  background: none; border-radius: 6px; color: var(--st-text-dim); }"
    ".st-theme-dialog .st-add:hover { color: var(--st-text-strong); background: var(--st-list-hover); }"
    ".st-theme-dialog .st-preview-area { padding: 6px 16px 10px 16px; }"
    ".st-theme-dialog .st-views-bar { margin-bottom: 10px; }"
    ".st-theme-dialog .st-views button { min-height: 0; min-width: 0; padding: 3px 12px; font-size: 8.5pt;"
    "  border: none; box-shadow: none; background: var(--st-button); color: var(--st-text-dim); }"
    ".st-theme-dialog .st-views button:hover { background: var(--st-button-hover); color: var(--st-text-strong); }"
    ".st-theme-dialog .st-views button:checked { background: var(--st-button-checked); color: var(--st-text-strong); }"
    ".st-theme-dialog .st-views button:first-child { border-radius: 8px 0 0 8px; }"
    ".st-theme-dialog .st-views button:last-child { border-radius: 0 8px 8px 0; }"
    ".st-theme-dialog .st-confirm { color: var(--st-text-body); font-size: 9pt; margin-right: 4px; }"
    ".st-theme-dialog .st-code-frame { border-radius: 10px; background: var(--st-base); }"
    ".st-theme-dialog .st-code, .st-theme-dialog .st-code text { font-family: monospace; font-size: 8.5pt;"
    "  background: var(--st-base); }"
    ".st-theme-dialog .st-pen-field.st-title { box-shadow: none; padding: 0; background: none; }"
    ".st-theme-dialog .st-pen-field.st-title.st-editing { padding: 0; background: none; }"
    ".st-theme-dialog .st-title .st-pen-edit { font-weight: bold; font-size: 10.5pt; }"
    ".st-theme-dialog .st-title label, .st-theme-dialog .st-title text"
    "  { font-weight: bold; font-size: 10.5pt; color: var(--st-text-strong); }"
    ".st-theme-dialog .st-heading { color: var(--st-text-dim); font-size: 9pt; font-weight: bold;"
    "  margin-top: 10px; margin-bottom: 4px; }"
    ".st-theme-dialog .st-key { color: var(--st-text-muted); font-size: 9pt; }"
    ".st-theme-dialog .st-val { color: var(--st-text-body); font-size: 9pt; }"
    ".st-theme-dialog .st-warning { font-size: 8.5pt; color: var(--st-warning); }"
    ".st-theme-dialog .st-error { color: var(--st-error-text); }"
    ".st-theme-dialog .st-status { margin-top: 6px; }"
    /* a field in the frame's colour until its pen is clicked */
    ".st-theme-dialog .st-pen-field { background: none; border-radius: 5px; padding: 0;"
    "  min-height: 26px; }"
    ".st-theme-dialog .st-pen-field.st-editing { background: none; box-shadow: none; padding: 0; }"
    /* StackFolder's .sf-name-edit */
    ".st-theme-dialog .st-pen-edit { font-family: Sans; font-size: 9pt; color: var(--st-text-strong);"
    "  background: var(--st-field); padding: 2px 8px; border-radius: 5px; min-height: 0;"
    "  caret-color: var(--st-text-strong); }"
    ".st-theme-dialog .st-pen-edit selection { background: var(--st-selection); color: var(--st-accent-text); }"
    ".st-theme-dialog .st-pen-field label, .st-theme-dialog .st-pen-field text"
    "  { font-size: 9pt; color: var(--st-text-body); caret-color: var(--st-text-strong); }"
    ".st-theme-dialog .st-pen-field .st-placeholder { color: var(--st-text-faint); font-style: italic; }"
    ".st-theme-dialog .st-pen { min-width: 22px; min-height: 22px; padding: 0; margin: 2px;"
    "  border: none; box-shadow: none; background: none; border-radius: 5px; color: var(--st-text-muted); }"
    ".st-theme-dialog .st-pen:hover { background: var(--st-button-hover); color: var(--st-text-strong); }"
    ".st-theme-dialog .st-preview { margin-top: 4px; }"
    ".st-theme-dialog .st-preview:drop(active) { box-shadow: 0 0 0 2px var(--st-drop); }"
    ".st-theme-dialog .st-actions { margin: 2px 0 8px 0; }"
    ".st-theme-dialog .st-pill { min-height: 0; min-width: 0; padding: 3px 12px; font-size: 8.5pt;"
    "  border: none; box-shadow: none; border-radius: 8px; background: var(--st-button);"
    "  color: var(--st-text-dim); }"
    ".st-theme-dialog .st-pill:hover { background: var(--st-button-hover); color: var(--st-text-strong); }"
    ".st-theme-dialog .st-pill.st-use { background: var(--st-accent); color: var(--st-accent-text); }"
    ".st-theme-dialog .st-pill.st-use:hover { background: var(--st-accent-hover); }"
    ".st-theme-dialog .st-pill.st-use:disabled { background: var(--st-button); color: var(--st-text-muted); }"
    ".st-theme-dialog .st-pill.st-delete:hover { background: var(--st-danger); color: var(--st-danger-fill-text); }"
    ".st-theme-dialog .st-icon-btn { padding: 2px; min-height: 0; min-width: 0; background: none;"
    "  border: none; box-shadow: none; color: var(--st-text-muted); }"
    ".st-theme-dialog .st-icon-btn:hover { color: var(--st-text-strong); }"
    ".st-theme-dialog .st-color > button { padding: 2px; min-height: 0; min-width: 0; }"
    /* drop-downs in the theme's colours, as the pills; their lists too */
    ".st-theme-dialog .st-dropdown > button { min-height: 0; padding: 1px 6px; font-size: 9pt;"
    "  border: none; box-shadow: none; border-radius: 6px; background: var(--st-frame-hover);"
    "  color: var(--st-text-body); }"
    ".st-theme-dialog .st-dropdown > button:hover, .st-theme-dialog .st-dropdown > button:checked"
    "  { background: color-mix(in srgb, var(--st-frame-hover) 85%, var(--st-text) 15%);"
    "  color: var(--st-text-strong); }"
    ".st-theme-dialog .st-dropdown > button:disabled { background: none; color: var(--st-text-body); }"
    ".st-theme-dialog .st-dropdown popover > contents { background: var(--st-frame);"
    "  color: var(--st-text-body); border-radius: 8px; padding: 4px;"
    "  box-shadow: 0 0 0 1px var(--st-menu-border), 0 2px 8px var(--st-shadow); }"
    ".st-theme-dialog .st-dropdown popover listview { background: transparent; }"
    ".st-theme-dialog .st-dropdown popover row { border-radius: 5px; padding: 3px 8px; font-size: 9pt; }"
    ".st-theme-dialog .st-dropdown popover row:hover { background: var(--st-frame-hover); }"
    ".st-theme-dialog .st-dropdown popover row:selected { background: var(--st-selection);"
    "  color: var(--st-accent-text); }"
    ".st-theme-dialog .st-expander { margin-top: 10px; }"
    ".st-theme-dialog .st-expander title label { color: var(--st-text-dim); font-size: 9pt; font-weight: bold; }"
    ".st-theme-dialog .st-expander title expander { color: var(--st-text-dim); min-width: 12px; min-height: 12px; }"
    ".st-theme-dialog entry.st-formula { background: var(--st-field); color: var(--st-text-body);"
    "  min-height: 22px; border-radius: 5px; font-family: monospace; font-size: 8.5pt; }";

static void on_theme_changed(StackTheme *t, void *data)
{
    Dlg *d = data;
    refresh_marks(d);
    if (d->code) {      /* the code view's colours follow light or dark */
        GtkSourceStyleScheme *scheme = gtk_source_style_scheme_manager_get_scheme(
            gtk_source_style_scheme_manager_get_default(),
            stack_theme_prefer_dark(t) ? "Adwaita-dark" : "Adwaita");
        if (scheme)
            gtk_source_buffer_set_style_scheme(d->code, scheme);
    }
}

static void on_destroy(GtkWidget *w, gpointer data)
{
    (void)w;
    Dlg *d = data;
    if (d->bg_inset_id)
        g_source_remove(d->bg_inset_id);
    if (d->eval_id) {           /* keep the last change */
        g_source_remove(d->eval_id);
        evaluate(d);
    }
    preview_remove(d);          /* back to the theme in use */
    GdkDisplay *disp = gdk_display_get_default();
    gtk_style_context_remove_provider_for_display(disp, stack_theme_css_provider(d->theme));
    stack_theme_close(d->theme);
    clear_rows(d);
    g_ptr_array_free(d->entries, TRUE);
    g_ptr_array_free(d->cells, TRUE);
    if (d->custom_save_id) {
        g_source_remove(d->custom_save_id);
        custom_save(d);
    }
    g_clear_object(&d->custom_add);
    g_ptr_array_free(d->custom, TRUE);
    if (d->ext_ids)
        g_ptr_array_free(d->ext_ids, TRUE);
    g_clear_object(&d->pv_pix);
    g_free(d->pv_path);
    g_free(d->sel_id);
    g_free(d->sel_path);
    g_free(d->image);
    g_free(d->bgcolor);
    g_free(d->home);
    g_free(d);
    the = NULL;
}

static void on_back_button(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
    (void)n; (void)x; (void)y;
    Dlg *d = data;
    if (d->pick != PICK_NONE && d->views) {
        pick_close(d);
        gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
    }
}

static void on_minimize(GtkButton *b, gpointer data)
{
    (void)b;
    gtk_window_minimize(((Dlg *)data)->win);
}

static void on_maximize(GtkButton *b, gpointer data)
{
    (void)b;
    GtkWindow *w = ((Dlg *)data)->win;
    if (gtk_window_is_maximized(w))
        gtk_window_unmaximize(w);
    else
        gtk_window_maximize(w);
}

static void on_close(GtkButton *b, gpointer data)
{
    (void)b;
    gtk_window_close(((Dlg *)data)->win);
}

static void set_title(Dlg *d, const char *name)
{
    gtk_label_set_text(d->wtitle, name ? name : "");
    gtk_window_set_title(d->win, name && *name ? name : "StackTheme");
}

static GtkWidget *titlebar(Dlg *d)
{
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    /* the selected theme on the left, as StackTerm shows its title */
    d->wtitle = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(d->wtitle, 0);
    gtk_label_set_ellipsize(d->wtitle, PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(GTK_WIDGET(d->wtitle), TRUE);
    gtk_widget_set_margin_start(GTK_WIDGET(d->wtitle), 14);
    gtk_widget_set_margin_end(GTK_WIDGET(d->wtitle), 12);
    gtk_widget_add_css_class(GTK_WIDGET(d->wtitle), "st-wtitle");
    gtk_box_append(GTK_BOX(bar), GTK_WIDGET(d->wtitle));
    /* hints on the right, against the name, shown while hovering */
    d->hint = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(d->hint, 1);
    gtk_label_set_ellipsize(d->hint, PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(d->hint, 60);
    gtk_widget_set_margin_end(GTK_WIDGET(d->hint), 12);
    gtk_widget_add_css_class(GTK_WIDGET(d->hint), "st-hint");
    gtk_widget_set_visible(GTK_WIDGET(d->hint), FALSE);
    gtk_box_append(GTK_BOX(bar), GTK_WIDGET(d->hint));
    GtkWidget *name = gtk_label_new("StackTheme");
    gtk_widget_set_margin_end(name, 8);
    gtk_widget_add_css_class(name, "st-appname");
    char *info = g_strdup_printf("StackTheme %s · GTK %u.%u.%u", VERSION, gtk_get_major_version(),
                                 gtk_get_minor_version(), gtk_get_micro_version());
    add_hint(name, info);
    g_free(info);
    gtk_box_append(GTK_BOX(bar), name);
    struct { Glyph glyph; const char *hint; GCallback cb; } wb[] = {
        { GLYPH_MINIMIZE, "Minimize", G_CALLBACK(on_minimize) },
        { GLYPH_MAXIMIZE, "Maximize", G_CALLBACK(on_maximize) },
        { GLYPH_CLOSE, "Close", G_CALLBACK(on_close) },
    };
    for (int i = 0; i < 3; i++) {
        GtkWidget *b = glyph_button(wb[i].glyph, wb[i].hint, "st-wbutton");
        gtk_widget_add_css_class(b, "flat");        /* as in StackTerm and StackFolder */
        gtk_widget_set_valign(b, GTK_ALIGN_FILL);
        if (i == 2)
            gtk_widget_add_css_class(b, "st-wclose");
        g_signal_connect(b, "clicked", wb[i].cb, d);
        gtk_box_append(GTK_BOX(bar), b);
    }
    /* drag to move, double-click to maximize */
    GtkWidget *handle = gtk_window_handle_new();
    gtk_window_handle_set_child(GTK_WINDOW_HANDLE(handle), bar);
    gtk_widget_add_css_class(handle, "st-titlebar");
    return handle;
}

void stack_theme_dialog_present(GtkWindow *parent)
{
    if (the) {
        gtk_window_present(the->win);
        return;
    }
    Dlg *d = g_new0(Dlg, 1);
    the = d;
    d->home = g_strdup(g_get_home_dir());
    d->entries = g_ptr_array_new_with_free_func(entry_free);
    d->cells = g_ptr_array_new();
    d->custom = g_ptr_array_new_with_free_func(g_free);
    d->pick = PICK_NONE;
    d->mode = -1;

    GdkDisplay *disp = gdk_display_get_default();
    static GtkCssProvider *own;
    if (!own) {
        own = gtk_css_provider_new();
        gtk_css_provider_load_from_string(own, css);
        gtk_style_context_add_provider_for_display(disp, GTK_STYLE_PROVIDER(own),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    /* the --st-* values, in case the program hasn't added them */
    d->theme = stack_theme_open(on_theme_changed, d);
    gtk_style_context_add_provider_for_display(disp, stack_theme_css_provider(d->theme),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION - 1);

    d->win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(d->win, "StackTheme");
    gtk_window_set_default_size(d->win, 720, 740);
    gtk_widget_add_css_class(GTK_WIDGET(d->win), "st-theme-dialog");
    if (parent)
        gtk_window_set_transient_for(d->win, parent);
    g_signal_connect(d->win, "destroy", G_CALLBACK(on_destroy), d);
    GtkGesture *back = gtk_gesture_click_new();     /* the mouse's back button */
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(back), 8);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(back), GTK_PHASE_CAPTURE);
    g_signal_connect(back, "pressed", G_CALLBACK(on_back_button), d);
    gtk_widget_add_controller(GTK_WIDGET(d->win), GTK_EVENT_CONTROLLER(back));
    /* our own title bar in the frame; an empty hidden one keeps the window
     * client-side decorated */
    GtkWidget *none = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_visible(none, FALSE);
    gtk_window_set_titlebar(d->win, none);

    /* the inset: themes, the +, and the login screen switch */
    GtkWidget *inset = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(inset, "st-inset");
    gtk_widget_set_overflow(inset, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_hexpand(inset, FALSE);      /* as wide as the names need */
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_widget_set_vexpand(scroll, TRUE);
    GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    d->list = GTK_LIST_BOX(gtk_list_box_new());
    gtk_list_box_set_selection_mode(d->list, GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(d->list, FALSE);
    g_signal_connect(d->list, "row-selected", G_CALLBACK(on_row_selected), d);
    g_signal_connect(d->list, "row-activated", G_CALLBACK(on_row_activated), d);
    gtk_box_append(GTK_BOX(col), GTK_WIDGET(d->list));
    GtkWidget *plus = gtk_button_new();
    GtkWidget *pbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append(GTK_BOX(pbox), glyph_new(GLYPH_PLUS));
    gtk_button_set_child(GTK_BUTTON(plus), pbox);
    gtk_widget_add_css_class(plus, "st-new-row");
    gtk_widget_set_focusable(plus, FALSE);
    add_hint(plus, "New theme, based on the selected one");
    g_signal_connect(plus, "clicked", G_CALLBACK(on_new), d);
    gtk_box_append(GTK_BOX(col), plus);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), col);
    gtk_box_append(GTK_BOX(inset), scroll);

    GtkWidget *gr = gtk_grid_new();
    gtk_widget_add_css_class(gr, "st-greeter");
    gtk_grid_set_column_spacing(GTK_GRID(gr), 8);
    GtkWidget *gl = gtk_label_new("Show my theme on the login screen");
    gtk_label_set_xalign(GTK_LABEL(gl), 0);
    gtk_label_set_wrap(GTK_LABEL(gl), TRUE);       /* the names set the width, not this */
    gtk_label_set_max_width_chars(GTK_LABEL(gl), 18);
    gtk_widget_set_hexpand(gl, TRUE);
    gtk_grid_attach(GTK_GRID(gr), gl, 0, 0, 1, 1);
    d->greeter = GTK_SWITCH(gtk_switch_new());
    gtk_widget_set_valign(GTK_WIDGET(d->greeter), GTK_ALIGN_CENTER);
    g_signal_connect(d->greeter, "state-set", G_CALLBACK(on_greeter_set), d);
    gtk_grid_attach(GTK_GRID(gr), GTK_WIDGET(d->greeter), 1, 0, 1, 2);
    d->greeter_note = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(d->greeter_note, 0);
    gtk_label_set_wrap(d->greeter_note, TRUE);
    gtk_label_set_max_width_chars(d->greeter_note, 18);
    gtk_widget_add_css_class(GTK_WIDGET(d->greeter_note), "st-note");
    gtk_grid_attach(GTK_GRID(gr), GTK_WIDGET(d->greeter_note), 0, 1, 1, 1);
    gtk_box_append(GTK_BOX(inset), gr);

    /* the details pane */
    d->details_scroll = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new());
    gtk_scrolled_window_set_policy(d->details_scroll, GTK_POLICY_NEVER, GTK_POLICY_NEVER);
    gtk_widget_set_size_request(GTK_WIDGET(d->details_scroll), PANE_W, -1);
    gtk_widget_set_hexpand(GTK_WIDGET(d->details_scroll), TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(d->details_scroll), "st-details");

    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(body, "st-body");
    gtk_widget_set_vexpand(body, TRUE);
    gtk_box_append(GTK_BOX(body), inset);
    gtk_box_append(GTK_BOX(body), GTK_WIDGET(d->details_scroll));

    GtkWidget *frame = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(frame, "st-frame");
    gtk_box_append(GTK_BOX(frame), titlebar(d));
    gtk_box_append(GTK_BOX(frame), body);
    gtk_window_set_child(d->win, frame);

    build_list(d, NULL);
    refresh_greeter(d);
    gtk_window_present(d->win);
}
