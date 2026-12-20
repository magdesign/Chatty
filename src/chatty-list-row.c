/* chatty-list-row.c
 *
 * Copyright 2020 Purism SPC
 *
 * Author(s):
 *   Mohammed Sadiq <sadiq@sadiqpk.org>
 *   Andrea Schäfer <mosibasu@me.com>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <glib/gi18n.h>

#include "chatty-contact.h"
#include "chatty-contact-list.h"
#include "chatty-chat.h"
#include "chatty-enums.h"
#include "chatty-ma-key-chat.h"
#include "chatty-message.h"
#include "chatty-avatar.h"
#include "chatty-clock.h"
#include "chatty-list-row.h"
#include "chatty-contact-provider.h"
#include "chatty-settings.h"
#include "chatty-ma-chat.h"
#include "chatty-xmpp-buddy.h"

struct _ChattyListRow
{
  GtkListBoxRow  parent_instance;

  GtkWidget     *content_grid;
  GtkWidget     *avatar;
  GtkWidget     *title;
  GtkWidget     *subtitle;
  GtkWidget     *last_modified;
  GtkWidget     *unread_message_count;
  GtkWidget     *checkbox;
  GtkWidget     *close_button;
  GtkWidget     *add_contact_button;
  GtkWidget     *call_button;

  GtkPopover    *popover;
  ChattyItem    *item;
  gboolean       hide_chat_details;
  gulong         clock_id;
};

G_DEFINE_TYPE (ChattyListRow, chatty_list_row, GTK_TYPE_LIST_BOX_ROW)

static gboolean
chatty_list_row_item_is_valid (ChattyItem *item)
{
  return CHATTY_IS_CONTACT (item) ||
    CHATTY_IS_XMPP_BUDDY (item) ||
    CHATTY_IS_CHAT (item);
}

static const char *
list_row_get_clock_signal (time_t time_stamp)
{
  double diff;

  diff = difftime (time (NULL), time_stamp);

  if (diff >= - SECONDS_PER_MINUTE &&
      diff < SECONDS_PER_WEEK)
    return g_intern_static_string ("day-changed");

  return NULL;
}

static gboolean
chatty_list_row_update_last_modified (ChattyListRow *self)
{
  ChattyChat *item;
  g_autofree char *str = NULL;
  const char *time_signal;
  time_t last_message_time;

  item = CHATTY_CHAT (self->item);
  last_message_time = chatty_chat_get_last_msg_time (item);
  if (!last_message_time) {
    g_clear_signal_handler (&self->clock_id, chatty_clock_get_default ());

    return G_SOURCE_REMOVE;
  }

  str = chatty_clock_get_human_time (chatty_clock_get_default (),
                                     last_message_time, FALSE);
  if (str)
    gtk_label_set_label (GTK_LABEL (self->last_modified), str);

  time_signal = list_row_get_clock_signal (last_message_time);

  if (time_signal != g_object_get_data (G_OBJECT (self), "time-signal")) {
    g_clear_signal_handler (&self->clock_id, chatty_clock_get_default ());
    g_object_set_data (G_OBJECT (self), "time-signal", (gpointer)time_signal);

    if (time_signal)
      self->clock_id = g_signal_connect_object (chatty_clock_get_default (), time_signal,
                                                G_CALLBACK (chatty_list_row_update_last_modified),
                                                self, G_CONNECT_SWAPPED);
    return G_SOURCE_REMOVE;
  }

  return G_SOURCE_CONTINUE;
}

static void
chatty_list_row_call_copy_number (GtkWidget  *widget,
                                  const char *action_name,
                                  GVariant   *param)
{
  ChattyListRow *self = CHATTY_LIST_ROW (widget);
  GdkClipboard *clipboard;

  g_assert (CHATTY_IS_LIST_ROW (self));

  clipboard = gdk_display_get_clipboard (gdk_display_get_default ());
  gdk_clipboard_set_text (clipboard, gtk_label_get_label (GTK_LABEL (self->subtitle)));
}

static void
long_pressed (GtkGestureLongPress *gesture,
              gdouble              x,
              gdouble              y,
              ChattyListRow        *self)
{
  gtk_popover_popup (GTK_POPOVER (self->popover));
}

static void
chatty_list_row_update (ChattyListRow *self)
{
  const char *subtitle = NULL;

  g_assert (CHATTY_IS_LIST_ROW (self));
  g_assert (CHATTY_IS_ITEM (self->item));

  if (CHATTY_IS_CONTACT (self->item)) {
    g_autofree gchar *type = NULL;
    const gchar *number;

    number = chatty_item_get_username (self->item);

    if (chatty_contact_is_dummy (CHATTY_CONTACT (self->item)))
      type = g_strdup (number);
    else
      type = g_strconcat (chatty_contact_get_value_type (CHATTY_CONTACT (self->item)), number, NULL);
    gtk_label_set_label (GTK_LABEL (self->subtitle), type);
    chatty_item_get_avatar (self->item);

   if (*number) {
     GtkGesture *gesture;
     gesture = gtk_gesture_long_press_new ();
     /*
      * gtk_widget_add_controller () transfers ownership of the gesture to
      * ChattyListRow so you will not have to worry about freeing it manually
      */
     gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (gesture));
     g_signal_connect (gesture, "pressed", G_CALLBACK (long_pressed), self);
   }

  } else if (CHATTY_IS_XMPP_BUDDY (self->item)) {
    subtitle = chatty_item_get_username (self->item);
  } else if (CHATTY_IS_MA_CHAT (self->item) && self->hide_chat_details) {
    ChattyItem *other;

    /* A Matrix chat with one other person, listed as contact */
    other = chatty_ma_chat_get_other_buddy (CHATTY_MA_CHAT (self->item));
    if (other)
      subtitle = chatty_item_get_username (other);
  } else if (CHATTY_IS_CHAT (self->item) && !self->hide_chat_details) {
    g_autofree char *unread = NULL;
    const char *last_message;
    ChattyChat *item;
    guint unread_count;
    time_t last_message_time;

    item = CHATTY_CHAT (self->item);
    last_message = chatty_chat_get_last_message (item);

    gtk_widget_set_visible (self->subtitle, last_message && *last_message);
    if (last_message && *last_message) {
      ChattySettings *settings;
      g_autofree char *message_stripped = NULL;

      message_stripped = g_strdup (last_message);
      g_strstrip (message_stripped);

      /* Most chat programs replace newline with a space for the preview */
      g_strdelimit (message_stripped, "\n", ' ');

      settings = chatty_settings_get_default ();

      if (chatty_settings_get_strip_url_tracking_ids (settings)) {
        g_autofree char *utm_stripped_message = NULL;

        utm_stripped_message = chatty_utils_strip_utm_from_message (message_stripped);
        gtk_label_set_label (GTK_LABEL (self->subtitle), utm_stripped_message);
      } else
        gtk_label_set_label (GTK_LABEL (self->subtitle), message_stripped);

    } else {
      GListModel *model;
      guint n_items;

      model = chatty_chat_get_messages (item);
      n_items = g_list_model_get_n_items (model);
      if (n_items > 0) {
        g_autoptr(ChattyMessage) message = NULL;
        ChattyMsgType message_type = CHATTY_MESSAGE_UNKNOWN;
        const char *message_text = "";

        message = g_list_model_get_item (model, n_items - 1);
        message_type = chatty_message_get_msg_type (message);
        switch (message_type) {
          case CHATTY_MESSAGE_IMAGE:
            message_text = _("Picture");
          break;
          case CHATTY_MESSAGE_VIDEO:
            message_text = _("Video");
          break;
          case CHATTY_MESSAGE_AUDIO:
            message_text = _("Audio");
          break;
          case CHATTY_MESSAGE_LOCATION:
            message_text = _("Location");
          break;
          case CHATTY_MESSAGE_FILE:
            message_text = _("File");
          break;
          case CHATTY_MESSAGE_MMS:
            message_text = _("MMS Message");
          break;
          case CHATTY_MESSAGE_UNKNOWN:
          case CHATTY_MESSAGE_TEXT:
          case CHATTY_MESSAGE_HTML:
          case CHATTY_MESSAGE_HTML_ESCAPED:
          case CHATTY_MESSAGE_MATRIX_HTML:
          default:
          break;
        }
        if (!*message_text) {
          GList *files = NULL;
          files = chatty_message_get_files (message);
          if (files && g_list_length (files) == 1)
            message_text = _("File");
          else if (files)
            message_text = _("Multiple Files");
        }
        if (*message_text) {
          g_autofree char *markup = NULL;

          markup = g_strdup_printf ("<span style=\"italic\">\%s</span>", message_text);
          gtk_widget_set_visible (self->subtitle, TRUE);
          gtk_label_set_markup (GTK_LABEL (self->subtitle), markup);
        }
      }
    }

    unread_count = chatty_chat_get_unread_count (item);
    gtk_widget_set_visible (self->unread_message_count, unread_count > 0);

    if (unread_count) {
      unread = g_strdup_printf ("%d", unread_count);
      gtk_label_set_text (GTK_LABEL (self->unread_message_count), unread);
    } else if (CHATTY_IS_MA_CHAT (item) &&
               chatty_ma_chat_has_unread_messages (CHATTY_MA_CHAT (item))) {
      /* Messages the user doesn't get notified about, e.g. in group chats
       * with notifications for mentions only */
      gtk_label_set_text (GTK_LABEL (self->unread_message_count), "⚫︎");
      gtk_widget_set_visible (self->unread_message_count, TRUE);
    }

    last_message_time = chatty_chat_get_last_msg_time (item);
    gtk_widget_set_visible (self->last_modified, last_message_time > 0);

    if (chatty_chat_get_chat_state (CHATTY_CHAT (self->item)) == CHATTY_CHAT_INVITED ||
        CHATTY_IS_MA_KEY_CHAT (self->item)) {
      gtk_label_set_text (GTK_LABEL (self->unread_message_count), "⚫︎");
      gtk_widget_set_visible (self->unread_message_count, TRUE);
      g_object_ref (self->unread_message_count);
      gtk_grid_remove (GTK_GRID (self->content_grid), self->unread_message_count);
      gtk_grid_attach (GTK_GRID (self->content_grid), self->unread_message_count, 2, 0, 1, 1);
      g_object_unref (self->unread_message_count);
    } else {
      g_object_ref (self->unread_message_count);
      gtk_grid_remove (GTK_GRID (self->content_grid), self->unread_message_count);
      gtk_grid_attach (GTK_GRID (self->content_grid), self->unread_message_count, 2, 1, 1, 1);
      g_object_unref (self->unread_message_count);
    }

    chatty_list_row_update_last_modified (self);
  }

  if (subtitle)
    gtk_label_set_label (GTK_LABEL (self->subtitle), subtitle);
}

static void
write_eds_contact_cb (GObject      *object,
                      GAsyncResult *result,
                      gpointer      user_data)
{
  ChattyListRow *self = user_data;
  g_autoptr(GError) error = NULL;

  if (chatty_eds_write_contact_finish (result, &error)) {
    gtk_widget_set_visible (self->add_contact_button, FALSE);
    return;
  }
}

static void
chatty_list_row_delete_clicked_cb (ChattyListRow *self)
{
  GtkWidget *scrolled, *list;

  g_assert (CHATTY_IS_LIST_ROW (self));

  /* We can't directly use CHATTY_TYPE_CONTACT_LIST as it's not linked with the shared library */
  scrolled = gtk_widget_get_ancestor (GTK_WIDGET (self), GTK_TYPE_SCROLLED_WINDOW);

  if (!scrolled)
    return;

  list = gtk_widget_get_parent (scrolled);
  if (list)
    g_signal_emit_by_name (list, "delete-row", self);
}

static void
chatty_list_row_add_contact_clicked_cb (ChattyListRow *self)
{
  const char *phone;

  g_return_if_fail (CHATTY_IS_CONTACT (self->item));

  phone = gtk_label_get_text (GTK_LABEL (self->subtitle));
  chatty_eds_write_contact_async ("", phone,
                                  write_eds_contact_cb,
                                  g_object_ref (self));
}

static void
chatty_list_row_call_button_clicked_cb (ChattyListRow *self)
{
  g_autofree char *uri = NULL;
  g_autoptr(GtkUriLauncher) uri_launcher = NULL;
  GtkWindow *window;

  g_return_if_fail (CHATTY_IS_CONTACT (self->item));

  uri = g_strconcat ("tel://", chatty_item_get_username (self->item), NULL);

  g_debug ("Calling uri: %s", uri);
  window = gtk_application_get_active_window (GTK_APPLICATION (g_application_get_default ()));
  uri_launcher = gtk_uri_launcher_new (uri);
  gtk_uri_launcher_launch (uri_launcher, window, NULL, NULL, NULL);
}

static void
chatty_list_row_finalize (GObject *object)
{
  ChattyListRow *self = (ChattyListRow *)object;

  g_clear_object (&self->item);

  G_OBJECT_CLASS (chatty_list_row_parent_class)->finalize (object);
}

static void
chatty_list_row_class_init (ChattyListRowClass *klass)
{
  GObjectClass   *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->finalize = chatty_list_row_finalize;

  gtk_widget_class_set_template_from_resource (widget_class,
                                               "/sm/puri/Chatty/"
                                               "ui/chatty-list-row.ui");

  gtk_widget_class_bind_template_child (widget_class, ChattyListRow, content_grid);
  gtk_widget_class_bind_template_child (widget_class, ChattyListRow, avatar);
  gtk_widget_class_bind_template_child (widget_class, ChattyListRow, checkbox);
  gtk_widget_class_bind_template_child (widget_class, ChattyListRow, close_button);
  gtk_widget_class_bind_template_child (widget_class, ChattyListRow, title);
  gtk_widget_class_bind_template_child (widget_class, ChattyListRow, subtitle);
  gtk_widget_class_bind_template_child (widget_class, ChattyListRow, last_modified);
  gtk_widget_class_bind_template_child (widget_class, ChattyListRow, unread_message_count);
  gtk_widget_class_bind_template_child (widget_class, ChattyListRow, add_contact_button);
  gtk_widget_class_bind_template_child (widget_class, ChattyListRow, call_button);
  gtk_widget_class_bind_template_child (widget_class, ChattyListRow, popover);

  gtk_widget_class_bind_template_callback (widget_class, chatty_list_row_delete_clicked_cb);
  gtk_widget_class_bind_template_callback (widget_class, chatty_list_row_add_contact_clicked_cb);
  gtk_widget_class_bind_template_callback (widget_class, chatty_list_row_call_button_clicked_cb);

  gtk_widget_class_install_action (widget_class, "win.copy-number", NULL, chatty_list_row_call_copy_number);
}

static void
chatty_list_row_init (ChattyListRow *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
}

GtkWidget *
chatty_list_row_new (ChattyItem *item)
{
  ChattyListRow *self;

  g_return_val_if_fail (chatty_list_row_item_is_valid (item), NULL);

  self = g_object_new (CHATTY_TYPE_LIST_ROW, NULL);
  chatty_list_row_set_item (self, item);

  return GTK_WIDGET (self);
}

/**
 * chatty_list_contact_row_new:
 * @item: A #ChattyItem
 *
 * Create and return a new list row to be used in contact
 * list.  If the @item is a #ChattyChat no chat details
 * will be shown (like unread count, time, etc.)
 *
 * Returns: (transfer full): A #ChattyListRow
 */
GtkWidget *
chatty_list_contact_row_new (ChattyItem *item)
{
  ChattyListRow *self;

  g_return_val_if_fail (chatty_list_row_item_is_valid (item), NULL);

  self = g_object_new (CHATTY_TYPE_LIST_ROW, NULL);
  self->hide_chat_details = TRUE;
  chatty_list_row_set_item (self, item);

  return GTK_WIDGET (self);
}

ChattyItem *
chatty_list_row_get_item (ChattyListRow *self)
{
  g_return_val_if_fail (CHATTY_IS_LIST_ROW (self), NULL);

  return self->item;
}

void
chatty_list_row_set_item (ChattyListRow *self,
                          ChattyItem    *item)
{
  g_return_if_fail (CHATTY_IS_LIST_ROW (self));
  g_return_if_fail (chatty_list_row_item_is_valid (item));

  g_set_object (&self->item, item);
  chatty_avatar_set_item (CHATTY_AVATAR (self->avatar), item);
  g_object_bind_property (item, "name",
                          self->title, "label",
                          G_BINDING_SYNC_CREATE);

  if (CHATTY_IS_CHAT (item))
    g_signal_connect_object (item, "changed",
                             G_CALLBACK (chatty_list_row_update),
                             self, G_CONNECT_SWAPPED);
  chatty_list_row_update (self);
}

void
chatty_list_row_set_selectable (ChattyListRow *self, gboolean enable)
{
  g_return_if_fail (CHATTY_IS_LIST_ROW (self));

  gtk_widget_set_visible (self->checkbox, enable);
}

void
chatty_list_row_select (ChattyListRow *self, gboolean enable)
{
  g_return_if_fail (CHATTY_IS_LIST_ROW (self));

  gtk_check_button_set_active (GTK_CHECK_BUTTON (self->checkbox), enable);
}

void
chatty_list_row_set_contact (ChattyListRow *self, gboolean enable)
{
  g_return_if_fail (CHATTY_IS_LIST_ROW (self));

  gtk_widget_set_visible (self->add_contact_button, enable);
}

void
chatty_list_row_set_call (ChattyListRow *self, gboolean enable)
{
  g_autoptr(GAppInfo) app_info = NULL;

  g_return_if_fail (CHATTY_IS_LIST_ROW (self));

  app_info = g_app_info_get_default_for_uri_scheme ("tel");

  if (app_info) {
    gboolean user_valid;
    user_valid = CHATTY_IS_CONTACT (self->item) &&
                 chatty_utils_username_is_valid (chatty_item_get_username (self->item),
                                                 CHATTY_PROTOCOL_MMS_SMS);

    gtk_widget_set_visible (self->call_button, enable && user_valid);
  } else
    gtk_widget_set_visible (self->call_button, FALSE);
}

void
chatty_list_row_show_delete_button (ChattyListRow *self)
{
  g_return_if_fail (CHATTY_IS_LIST_ROW (self));

  gtk_widget_set_visible (self->close_button, TRUE);
  gtk_widget_set_visible (self->checkbox, FALSE);
}
