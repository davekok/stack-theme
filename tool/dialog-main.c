/* stack-theme-dialog: the theme dialog on its own, for `stack-theme dialog`. */
#include <stack-theme.h>

int main(void)
{
    gtk_init();
    stack_theme_dialog_present(NULL);
    while (g_list_model_get_n_items(gtk_window_get_toplevels()) > 0)
        g_main_context_iteration(NULL, TRUE);
    return 0;
}
