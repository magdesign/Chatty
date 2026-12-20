/* -*- mode: c; c-basic-offset: 2; indent-tabs-mode: nil; -*- */
/* chatty-menu-touch.c
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-menu-touch"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include "chatty-menu-touch.h"

/*
 * With a mouse the item under the pointer is highlighted. GTK doesn't do that
 * for touch: an item has to be hit with the first touch, and sliding the
 * finger does nothing. Here the highlight follows the finger, and the item
 * where it's lifted is activated.
 */

static void
menu_touch_set_item (GtkGesture *gesture,
                     GtkWidget  *item)
{
  GtkWidget *old = g_object_get_data (G_OBJECT (gesture), "item");

  if (old == item)
    return;

  if (old)
    gtk_widget_unset_state_flags (old, GTK_STATE_FLAG_SELECTED);
  if (item)
    gtk_widget_set_state_flags (item, GTK_STATE_FLAG_SELECTED, FALSE);

  g_object_set_data_full (G_OBJECT (gesture), "item",
                          item ? g_object_ref (item) : NULL, g_object_unref);
}

static GtkWidget *
menu_touch_find_item (GtkWidget *menu,
                      double     x,
                      double     y)
{
  GtkWidget *widget = gtk_widget_pick (menu, x, y, GTK_PICK_DEFAULT);

  /* GtkModelButton can be used in UI files only, there is no header for it */
  while (widget && widget != menu) {
    if (g_strcmp0 (G_OBJECT_TYPE_NAME (widget), "GtkModelButton") == 0)
      return gtk_widget_is_sensitive (widget) ? widget : NULL;

    widget = gtk_widget_get_parent (widget);
  }

  return NULL;
}

/* A menu that doesn't fit on the screen has to scroll instead */
static gboolean
menu_touch_is_scrollable (GtkWidget *widget)
{
  if (GTK_IS_SCROLLED_WINDOW (widget)) {
    GtkAdjustment *adjustment;

    adjustment = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (widget));
    if (gtk_adjustment_get_upper (adjustment) > gtk_adjustment_get_page_size (adjustment))
      return TRUE;
  }

  for (GtkWidget *child = gtk_widget_get_first_child (widget); child;
       child = gtk_widget_get_next_sibling (child))
    if (menu_touch_is_scrollable (child))
      return TRUE;

  return FALSE;
}

static void
menu_touch_update_cb (GtkGestureDrag *drag,
                      double          offset_x,
                      double          offset_y)
{
  GtkGesture *gesture = GTK_GESTURE (drag);
  GtkWidget *menu = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (drag));
  double x, y;

  if (!g_object_get_data (G_OBJECT (gesture), "sliding")) {
    /* A finger is never still, that's a tap as long as it stays near */
    if (!gtk_drag_check_threshold (menu, 0, 0, offset_x, offset_y))
      return;

    if (menu_touch_is_scrollable (menu)) {
      gtk_gesture_set_state (gesture, GTK_EVENT_SEQUENCE_DENIED);
      return;
    }

    /* The item that was touched first must not get it as a click */
    gtk_gesture_set_state (gesture, GTK_EVENT_SEQUENCE_CLAIMED);
    g_object_set_data (G_OBJECT (gesture), "sliding", GINT_TO_POINTER (TRUE));
  }

  if (gtk_gesture_drag_get_start_point (drag, &x, &y))
    menu_touch_set_item (gesture, menu_touch_find_item (menu, x + offset_x, y + offset_y));
}

static void
menu_touch_end_cb (GtkGestureDrag *drag)
{
  g_autoptr(GtkWidget) item = NULL;

  item = g_object_get_data (G_OBJECT (drag), "item");
  if (item)
    g_object_ref (item);

  menu_touch_set_item (GTK_GESTURE (drag), NULL);
  g_object_set_data (G_OBJECT (drag), "sliding", NULL);

  if (item)
    gtk_widget_activate (item);
}

/* E.g. the menu got closed, so nothing was chosen */
static void
menu_touch_cancel_cb (GtkGesture *gesture)
{
  menu_touch_set_item (gesture, NULL);
  g_object_set_data (G_OBJECT (gesture), "sliding", NULL);
}

/**
 * chatty_menu_touch_attach:
 * @menu: A popover with #GtkModelButton items, like #GtkPopoverMenu
 *
 * Let the user choose an item by sliding a finger over @menu.
 */
void
chatty_menu_touch_attach (GtkPopover *menu)
{
  GtkGesture *drag;

  g_return_if_fail (GTK_IS_POPOVER (menu));

  drag = gtk_gesture_drag_new ();
  gtk_gesture_single_set_touch_only (GTK_GESTURE_SINGLE (drag), TRUE);
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (drag), GTK_PHASE_CAPTURE);
  g_signal_connect (drag, "drag-update", G_CALLBACK (menu_touch_update_cb), NULL);
  g_signal_connect (drag, "drag-end", G_CALLBACK (menu_touch_end_cb), NULL);
  g_signal_connect (drag, "cancel", G_CALLBACK (menu_touch_cancel_cb), NULL);
  gtk_widget_add_controller (GTK_WIDGET (menu), GTK_EVENT_CONTROLLER (drag));
}
