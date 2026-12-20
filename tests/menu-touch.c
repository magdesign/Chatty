/* -*- mode: c; c-basic-offset: 2; indent-tabs-mode: nil; -*- */
/* menu-touch.c
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#undef NDEBUG
#undef G_DISABLE_ASSERT
#undef G_DISABLE_CHECKS
#undef G_DISABLE_CAST_CHECKS
#undef G_LOG_DOMAIN

#include "chatty-menu-touch.c"

static int activated[3];

static void
action_cb (GSimpleAction *action,
           GVariant      *parameter,
           gpointer       user_data)
{
  activated[GPOINTER_TO_INT (user_data)]++;
}

static void
wait_ms (guint duration)
{
  gint64 end = g_get_monotonic_time () + duration * 1000;

  while (g_get_monotonic_time () < end) {
    while (g_main_context_iteration (NULL, FALSE));
    g_usleep (2000);
  }
}

/* Touch can't be simulated, so this is all but the events */
static void
test_menu (void)
{
  g_autoptr(GSimpleActionGroup) group = g_simple_action_group_new ();
  g_autoptr(GMenu) model = g_menu_new ();
  const char *names[] = { "one", "two", "off" };
  GtkWidget *window, *button, *menu, *item, *last = NULL;
  MenuTouch *touch;
  guint n_items = 0;
  int last_y = 0;

  for (guint i = 0; i < G_N_ELEMENTS (names); i++) {
    g_autoptr(GSimpleAction) action = g_simple_action_new (names[i], NULL);
    g_autofree char *name = g_strconcat ("menu.", names[i], NULL);

    g_signal_connect (action, "activate", G_CALLBACK (action_cb), GINT_TO_POINTER (i));
    g_simple_action_set_enabled (action, i != 2);
    g_action_map_add_action (G_ACTION_MAP (group), G_ACTION (action));
    g_menu_append (model, names[i], name);
  }

  window = gtk_window_new ();
  gtk_window_set_default_size (GTK_WINDOW (window), 360, 400);
  button = gtk_menu_button_new ();
  gtk_widget_set_valign (button, GTK_ALIGN_START);
  gtk_window_set_child (GTK_WINDOW (window), button);
  gtk_widget_insert_action_group (window, "menu", G_ACTION_GROUP (group));
  gtk_menu_button_set_menu_model (GTK_MENU_BUTTON (button), G_MENU_MODEL (model));
  menu = GTK_WIDGET (gtk_menu_button_get_popover (GTK_MENU_BUTTON (button)));
  chatty_menu_touch_attach (GTK_POPOVER (menu));
  touch = g_object_get_data (G_OBJECT (menu), "chatty-menu-touch");
  g_assert_nonnull (touch);

  gtk_window_present (GTK_WINDOW (window));
  wait_ms (200);
  gtk_menu_button_popup (GTK_MENU_BUTTON (button));
  wait_ms (400);
  g_assert_true (gtk_widget_get_mapped (menu));
  g_assert_false (menu_touch_is_scrollable (menu));

  /* A tap is for the item */
  menu_touch_begin (touch, 50, 30);
  g_assert_false (menu_touch_update (touch, 51, 31));
  g_assert_false (menu_touch_end (touch, TRUE));

  /* From the top to the bottom, over each item that can be chosen */
  menu_touch_begin (touch, gtk_widget_get_width (menu) / 2, 0);
  for (int y = 0; y < gtk_widget_get_height (menu); y++) {
    if (!menu_touch_update (touch, gtk_widget_get_width (menu) / 2, y)) {
      g_assert_cmpint (y, <, 20);
      continue;
    }

    item = touch->item;
    if (item && item != last) {
      g_assert_true (gtk_widget_get_state_flags (item) & GTK_STATE_FLAG_SELECTED);
      if (last)
        g_assert_false (gtk_widget_get_state_flags (last) & GTK_STATE_FLAG_SELECTED);
      last = item;
      last_y = y;
      n_items++;
    }
  }
  g_assert_cmpuint (n_items, ==, 2);

  /* Next to the menu or cancelled: nothing is chosen */
  g_assert_true (menu_touch_update (touch, -50, -50));
  g_assert_true (menu_touch_end (touch, TRUE));
  menu_touch_begin (touch, 0, 0);
  g_assert_true (menu_touch_update (touch, gtk_widget_get_width (menu) / 2, last_y));
  g_assert_true (touch->item == last);
  g_assert_true (menu_touch_end (touch, FALSE));
  wait_ms (50);
  g_assert_cmpint (activated[0] + activated[1] + activated[2], ==, 0);
  g_assert_true (gtk_widget_get_mapped (menu));

  /* Chosen: that's a click, the menu closes */
  menu_touch_begin (touch, 0, 0);
  g_assert_true (menu_touch_update (touch, gtk_widget_get_width (menu) / 2, last_y));
  g_assert_true (menu_touch_end (touch, TRUE));
  wait_ms (500);
  g_assert_cmpint (activated[0], ==, 0);
  g_assert_cmpint (activated[1], ==, 1);
  g_assert_false (gtk_widget_get_mapped (menu));

  gtk_window_destroy (GTK_WINDOW (window));
}

int
main (int   argc,
      char *argv[])
{
  /* Warnings are fatal, and there are some if the GPU can't be used */
  g_setenv ("GSK_RENDERER", "cairo", TRUE);
  g_setenv ("GDK_DISABLE", "vulkan,gl", TRUE);

  g_test_init (&argc, &argv, NULL);
  /* GTK 4.24 warns about its own frame timings when a popover is shown */
  g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

  if (!gtk_init_check ())
    return 77;

  g_test_add_func ("/menu-touch/menu", test_menu);

  return g_test_run ();
}
