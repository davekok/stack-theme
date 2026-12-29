/* The client shim, built without linking libstacktheme. Run with
 * LD_LIBRARY_PATH pointing at the library (expect "library") and without
 * (expect "built-in"); both must give Stack Dark's colours. */
#include "../client/stack-theme-client.h"

#include <stdio.h>
#include <string.h>

static void changed(void *user) { (void)user; }

int main(int argc, char **argv)
{
    const char *want = argc > 1 ? argv[1] : "";
    int display = gtk_init_check();
    gboolean lib = stack_theme_client_init(changed, NULL);
    int bad = 0;
    if (strcmp(want, lib ? "library" : "built-in") != 0) {
        fprintf(stderr, "FAIL: using the %s, expected the %s\n", lib ? "library" : "built-in colours", want);
        bad = 1;
    }
    StackThemeClientColor c = stack_theme_client_color(STACK_THEME_FRAME);
    if ((int)(c.r * 255 + 0.5f) != 0x35) {
        fprintf(stderr, "FAIL: frame\n");
        bad = 1;
    }
    if (strcmp(stack_theme_client_font_family(STACK_THEME_FONT_UI), "Sans") != 0 ||
        stack_theme_client_font_size(STACK_THEME_SIZE_LABEL) != 9 ||
        !stack_theme_client_prefer_dark() || stack_theme_client_has_dialog() != lib) {
        fprintf(stderr, "FAIL: fonts, prefer-dark or dialog\n");
        bad = 1;
    }
    if (display) {
        /* the CSS variables reach a widget */
        GtkCssProvider *p = gtk_css_provider_new();
        gtk_css_provider_load_from_string(p, "label { color: var(--st-accent); }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(p),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        GtkWidget *w = gtk_window_new(), *l = gtk_label_new("x");
        gtk_window_set_child(GTK_WINDOW(w), l);
        gtk_widget_realize(w);
        GdkRGBA rgba;
        gtk_widget_get_color(l, &rgba);
        if ((int)(rgba.blue * 255 + 0.5) != 0xb0) {
            fprintf(stderr, "FAIL: var(--st-accent) didn't reach the label\n");
            bad = 1;
        }
    }
    printf("test-client (%s%s): %s\n", lib ? "library" : "built-in", display ? "" : ", no display",
           bad ? "FAILED" : "ok");
    return bad;
}
