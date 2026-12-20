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
 *
 * This can't be done with a gesture, as GtkModelButton claims each touch at
 * once, which cancels all gestures of its parents.
 */

typedef struct {
  GtkWidget        *menu;       /* unowned, it owns the controller */
  GtkWidget        *item;       /* the highlighted one */
  GdkEventSequence *sequence;   /* the finger, only compared */
  double            start_x;
  double            start_y;
  gboolean          sliding;
} MenuTouch;

static void
menu_touch_set_item (MenuTouch *self,
                     GtkWidget *item)
{
  if (self->item == item)
    return;

  if (self->item)
    gtk_widget_unset_state_flags (self->item, GTK_STATE_FLAG_SELECTED);
  if (item)
    gtk_widget_set_state_flags (item, GTK_STATE_FLAG_SELECTED, FALSE);

  g_set_object (&self->item, item);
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

/* Make the widgets forget the touch, so that the item that was touched first
 * doesn't take it as a click */
static void
menu_touch_cancel_gestures (MenuTouch *self)
{
  GtkWidget *widget;

  widget = gtk_widget_pick (self->menu, self->start_x, self->start_y, GTK_PICK_DEFAULT);

  for (; widget && widget != self->menu; widget = gtk_widget_get_parent (widget)) {
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers (widget);

    for (guint i = 0; i < g_list_model_get_n_items (controllers); i++) {
      g_autoptr(GtkEventController) controller = g_list_model_get_item (controllers, i);

      if (GTK_IS_GESTURE (controller))
        gtk_event_controller_reset (controller);
    }
  }
}

static void
menu_touch_begin (MenuTouch *self,
                  double     x,
                  double     y)
{
  self->start_x = x;
  self->start_y = y;
  self->sliding = FALSE;
}

/* Return %TRUE if the touch is for us, and not for the items */
static gboolean
menu_touch_update (MenuTouch *self,
                   double     x,
                   double     y)
{
  if (!self->sliding) {
    /* A finger is never still, that's a tap as long as it stays near */
    if (!gtk_drag_check_threshold (self->menu, self->start_x, self->start_y, x, y) ||
        menu_touch_is_scrollable (self->menu))
      return FALSE;

    menu_touch_cancel_gestures (self);
    self->sliding = TRUE;
  }

  menu_touch_set_item (self, menu_touch_find_item (self->menu, x, y));

  return TRUE;
}

static gboolean
menu_touch_end (MenuTouch *self,
                gboolean   activate)
{
  g_autoptr(GtkWidget) item = NULL;
  gboolean was_sliding = self->sliding;

  if (self->item)
    item = g_object_ref (self->item);

  menu_touch_set_item (self, NULL);
  self->sequence = NULL;
  self->sliding = FALSE;

  if (item && activate)
    gtk_widget_activate (item);

  return was_sliding;
}

static gboolean
menu_touch_event_cb (GtkEventController *controller,
                     GdkEvent           *event,
                     MenuTouch          *self)
{
  GdkEventSequence *sequence = gdk_event_get_event_sequence (event);
  GdkEventType type = gdk_event_get_event_type (event);
  double x, y, offset_x, offset_y;

  if (type != GDK_TOUCH_BEGIN && type != GDK_TOUCH_UPDATE &&
      type != GDK_TOUCH_END && type != GDK_TOUCH_CANCEL)
    return GDK_EVENT_PROPAGATE;

  /* One finger is enough */
  if (type == GDK_TOUCH_BEGIN ? !!self->sequence : sequence != self->sequence)
    return GDK_EVENT_PROPAGATE;

  if (type == GDK_TOUCH_CANCEL)
    return menu_touch_end (self, FALSE);
  if (type == GDK_TOUCH_END)
    return menu_touch_end (self, TRUE);

  if (!gdk_event_get_position (event, &x, &y))
    return GDK_EVENT_PROPAGATE;

  gtk_native_get_surface_transform (GTK_NATIVE (self->menu), &offset_x, &offset_y);
  x -= offset_x;
  y -= offset_y;

  if (type == GDK_TOUCH_UPDATE)
    return menu_touch_update (self, x, y);

  self->sequence = sequence;
  menu_touch_begin (self, x, y);

  return GDK_EVENT_PROPAGATE;
}

static void
menu_touch_closed_cb (MenuTouch *self)
{
  menu_touch_end (self, FALSE);
}

static void
menu_touch_free (MenuTouch *self)
{
  g_clear_object (&self->item);
  g_free (self);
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
  GtkEventController *controller;
  MenuTouch *self;

  g_return_if_fail (GTK_IS_POPOVER (menu));

  self = g_new0 (MenuTouch, 1);
  self->menu = GTK_WIDGET (menu);
  g_object_set_data_full (G_OBJECT (menu), "chatty-menu-touch", self,
                          (GDestroyNotify)menu_touch_free);

  controller = gtk_event_controller_legacy_new ();
  gtk_event_controller_set_propagation_phase (controller, GTK_PHASE_CAPTURE);
  g_signal_connect (controller, "event", G_CALLBACK (menu_touch_event_cb), self);
  gtk_widget_add_controller (GTK_WIDGET (menu), controller);
  g_signal_connect_swapped (menu, "unmap", G_CALLBACK (menu_touch_closed_cb), self);
}
