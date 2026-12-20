/* chatty-message-row.c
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

#include "chatty-avatar.h"
#include "chatty-enums.h"
#include "chatty-file.h"
#include "chatty-file-item.h"
#include "chatty-clock.h"
#include "chatty-menu-touch.h"
#include "chatty-message-row.h"
#include "chatty-settings.h"


struct _ChattyMessageRow
{
  GtkListBoxRow  parent_instance;

  GtkWidget  *content_grid;
  GtkWidget  *avatar_image;
  GtkWidget  *author_label;

  GtkWidget  *message_content;
  GtkWidget  *files_box;
  GtkWidget  *content_separator;
  GtkWidget  *message_title;
  GtkWidget  *message_body;

  GtkWidget  *footer_label;
  GtkWidget  *reactions_label;
  GtkWidget  *error_label;

  GtkWidget  *content;

  GtkWidget  *popover;
  GtkWidget  *delete_button;
  GtkWidget  *quote_button;
  GtkWidget  *edit_button;

  GBinding   *name_binding;
  char       *shown_text;

  ChattyMessage *message;
  ChattyProtocol protocol;
  gulong         clock_id;
  gboolean       is_im;
  gboolean       force_hide_footer;
  gboolean       show_avatar;
};

G_DEFINE_TYPE (ChattyMessageRow, chatty_message_row, GTK_TYPE_LIST_BOX_ROW)

enum {
  DELETE_REQUESTED,
  EDIT_REQUESTED,
  QUOTE_REQUESTED,
  USER_ACTIVATED,
  N_SIGNALS
};

static guint signals[N_SIGNALS];


static char *
text_item_linkify (const char *message)
{
  g_autoptr(GString) link_str = NULL;
  GString *str = NULL;
  const char *start, *end, *url;

  if (!message || !*message)
    return NULL;

  str = g_string_sized_new (256);
  link_str = g_string_sized_new (256);
  start = end = (char *)message;

  while ((url = chatty_utils_find_url (start, &end))) {
    ChattySettings *settings;
    g_autofree char *link = NULL;
    g_autofree char *escaped_link = NULL;
    g_autofree char *utm_stripped_link = NULL;
    char *escaped = NULL;

    settings = chatty_settings_get_default ();
    escaped = g_markup_escape_text (start, url - start);
    g_string_append (str, escaped);
    g_free (escaped);

    link = g_strndup (url, end - url);
    if (chatty_settings_get_strip_url_tracking_ids (settings))
      utm_stripped_link = chatty_utils_strip_utm_from_url (link);
    else
      utm_stripped_link = g_strdup (link);

    escaped_link = g_markup_escape_text (utm_stripped_link, -1);
    g_string_set_size (link_str, 0);
    /* Don't escape sub-delims and gen-delims */
    g_string_append_uri_escaped (link_str, utm_stripped_link, ":/?#[]@!$&'()*+,;=", TRUE);
    escaped = g_markup_escape_text (link_str->str, link_str->len);
    g_string_append_printf (str, "<a href=\"%s\">%s</a>", escaped, escaped_link);
    g_free (escaped);

    start = end;
  }

  /* Append rest of the string, only if we there is already content */
  if (str->len && start && *start) {
    g_autofree char *escaped = NULL;

    escaped = g_markup_escape_text (start, -1);
    g_string_append (str, escaped);
  }

  return g_string_free (str, FALSE);
}

static void
text_item_update_quotes (ChattyMessageRow *self)
{
  const char *text, *end;
  const char *quote;

  text = gtk_label_get_text (GTK_LABEL (self->message_body));
  end = text;

  if (!gtk_label_get_attributes (GTK_LABEL (self->message_body))) {
    PangoAttrList *list;

    list = pango_attr_list_new ();
    gtk_label_set_attributes (GTK_LABEL (self->message_body), list);
    pango_attr_list_unref (list);

  }

  if (!text || !*text)
    return;

  do {
    quote = strchr (end, '>');

    if (quote &&
        (quote == text ||
         *(quote - 1) == '\n')) {
      PangoAttrList *list;
      PangoAttribute *attribute;

      list = gtk_label_get_attributes (GTK_LABEL (self->message_body));
      end = strchr (quote, '\n');

      if (!end)
        end = quote + strlen (quote);

      attribute = pango_attr_foreground_new (30000, 30000, 30000);
      attribute->start_index = quote - text;
      attribute->end_index = end - text + 1;
      pango_attr_list_insert (list, attribute);
    } else if (quote && *quote) {
      /* Move forward one character if '>' happend midst a line */
      end = end + 1;
    }
  } while (quote && *quote);
}

static const char *
message_row_get_clock_signal (time_t time_stamp)
{
  double diff;

  diff = difftime (time (NULL), time_stamp);

  if (diff >= - SECONDS_PER_MINUTE &&
      diff <= SECONDS_PER_HOUR)
    return g_intern_static_string ("changed");

  if (diff < 0)
    return NULL;

  if (diff < SECONDS_PER_WEEK)
    return g_intern_static_string ("day-changed");

  return NULL;
}

static gboolean
chatty_message_row_update_footer (ChattyMessageRow *self)
{
  g_autofree char *time_str = NULL;
  g_autofree char *footer = NULL;
  gboolean is_restored;
  CmEvent *event;
  const char *status_str = "", *time_signal, *error_text, *key_owner;
  ChattyMsgStatus status;
  time_t time_stamp;

  g_assert (CHATTY_IS_MESSAGE_ROW (self));
  g_assert (self->message);

  event = chatty_message_get_cm_event (self->message);
  is_restored = event && cm_event_is_key_from_backup (event);
  key_owner = event ? cm_event_get_key_owner (event) : NULL;

  /* Always tell when it's not certain who wrote the message */
  if (self->force_hide_footer && !is_restored) {
    gtk_widget_set_visible (self->footer_label, FALSE);
    g_clear_signal_handler (&self->clock_id, chatty_clock_get_default ());
    g_object_set_data (G_OBJECT (self), "time-signal", NULL);

    return G_SOURCE_REMOVE;
  }

  status = chatty_message_get_status (self->message);

  /* Tell why sending failed, if we know */
  error_text = chatty_message_get_error_text (self->message);
  gtk_widget_set_visible (self->error_label,
                          status == CHATTY_STATUS_SENDING_FAILED && error_text && *error_text);
  gtk_label_set_text (GTK_LABEL (self->error_label), error_text ? error_text : "");

  if (status == CHATTY_STATUS_SENDING_FAILED)
    status_str = "<span color='red'> x</span>";
  else if (status == CHATTY_STATUS_SENT)
    status_str = " ✓";
  else if (status == CHATTY_STATUS_DELIVERED)
    status_str = "<span color='#6cba3d'> ✓</span>";

  time_stamp = chatty_message_get_time (self->message);
  time_str = chatty_clock_get_human_time (chatty_clock_get_default (),
                                          time_stamp, TRUE);

  if (chatty_message_get_edited (self->message))
    /* TRANSLATORS: Shown in front of the time of a message that was changed after sending */
    footer = g_strconcat (_("Edited"), " · ", time_str, status_str, NULL);
  else
    footer = g_strconcat (time_str, status_str, NULL);

  if (is_restored) {
    g_autofree char *old_footer = g_steal_pointer (&footer);

    /* TRANSLATORS: The message was decrypted with a key from the key backup */
    footer = g_strconcat (_("From backup"), " · ", old_footer, NULL);
  }

  /* Encrypted by somebody else than the sender, as bridges do with their bot */
  if (key_owner) {
    g_autofree char *old_footer = g_steal_pointer (&footer);
    g_autofree char *owner = g_markup_escape_text (key_owner, -1);
    g_autofree char *via = NULL;

    /* TRANSLATORS: %s is the ID of the user (mostly the bot of a bridge)
     * who encrypted the message in the name of its sender */
    via = g_strdup_printf (_("Via %s"), owner);
    footer = g_strconcat (via, " · ", old_footer, NULL);
  }

  gtk_label_set_markup (GTK_LABEL (self->footer_label), footer);
  gtk_widget_set_visible (self->footer_label, footer && *footer);

  time_signal = message_row_get_clock_signal (time_stamp);

  if (time_signal != g_object_get_data (G_OBJECT (self), "time-signal")) {
    g_clear_signal_handler (&self->clock_id, chatty_clock_get_default ());
    g_object_set_data (G_OBJECT (self), "time-signal", (gpointer)time_signal);

    if (time_signal)
      self->clock_id = g_signal_connect_object (chatty_clock_get_default (), time_signal,
                                                G_CALLBACK (chatty_message_row_update_footer),
                                                self, G_CONNECT_SWAPPED);
    return G_SOURCE_REMOVE;
  }

  return G_SOURCE_CONTINUE;
}

static void
chatty_message_row_copy_message_text (GtkWidget  *widget,
                                           const char *action_name,
                                           GVariant   *param)
{
  ChattySettings  *settings;
  ChattyMessageRow *self = CHATTY_MESSAGE_ROW (widget);
  GdkClipboard *clipboard;
  const char *text;

  g_assert (CHATTY_IS_MESSAGE_ROW (self));

  text = chatty_message_get_text (self->message);

  if (!text || !*text)
    return;

  clipboard = gdk_display_get_clipboard (gdk_display_get_default ());

  settings = chatty_settings_get_default ();
  if (chatty_settings_get_strip_url_tracking_ids (settings)) {
    g_autofree char *stripped_message = NULL;

    stripped_message = chatty_utils_strip_utm_from_message (text);
    gdk_clipboard_set_text (clipboard, stripped_message);
  } else
    gdk_clipboard_set_text (clipboard, text);
}

static void
chatty_message_row_delete_message (GtkWidget  *widget,
                                   const char *action_name,
                                   GVariant   *param)
{
  ChattyMessageRow *self = CHATTY_MESSAGE_ROW (widget);

  g_assert (CHATTY_IS_MESSAGE_ROW (self));

  g_signal_emit (self, signals[DELETE_REQUESTED], 0, self->message);
}

/* Own, sent, Matrix messages that aren't deleted yet can be deleted,
 * and the messages their chat said so about */
static gboolean
message_row_can_delete (ChattyMessageRow *self)
{
  CmEvent *event;

  g_assert (CHATTY_IS_MESSAGE_ROW (self));

  if (chatty_message_get_can_delete (self->message))
    return !chatty_message_is_redacted (self->message);

  event = chatty_message_get_cm_event (self->message);

  return event &&
    cm_event_get_id (event) &&
    !chatty_message_is_redacted (self->message) &&
    chatty_message_get_msg_direction (self->message) == CHATTY_DIRECTION_OUT;
}

static void
message_row_update_delete (ChattyMessageRow *self)
{
  gboolean can_delete = message_row_can_delete (self);

  gtk_widget_set_visible (self->delete_button, can_delete);
  gtk_widget_action_set_enabled (GTK_WIDGET (self), "win.delete-message", can_delete);
}

static void
chatty_message_row_edit_message (GtkWidget  *widget,
                                 const char *action_name,
                                 GVariant   *param)
{
  ChattyMessageRow *self = CHATTY_MESSAGE_ROW (widget);

  g_assert (CHATTY_IS_MESSAGE_ROW (self));

  g_signal_emit (self, signals[EDIT_REQUESTED], 0, self->message);
}

static void
chatty_message_row_quote_message (GtkWidget  *widget,
                                  const char *action_name,
                                  GVariant   *param)
{
  ChattyMessageRow *self = CHATTY_MESSAGE_ROW (widget);

  g_assert (CHATTY_IS_MESSAGE_ROW (self));

  /* The focus moves to the message bar, so the menu has to be gone before */
  gtk_popover_popdown (GTK_POPOVER (self->popover));
  g_signal_emit (self, signals[QUOTE_REQUESTED], 0, self->message);
}

static void
message_row_update_quote (ChattyMessageRow *self)
{
  const char *text = chatty_message_get_text (self->message);
  gboolean can_quote;

  can_quote = text && *text && !chatty_message_is_redacted (self->message);

  gtk_widget_set_visible (self->quote_button, can_quote);
  gtk_widget_action_set_enabled (GTK_WIDGET (self), "win.quote-message", can_quote);
}

/* The chat tells which of the own messages can be edited */
static void
message_row_update_edit (ChattyMessageRow *self)
{
  gboolean can_edit;

  can_edit = chatty_message_get_can_edit (self->message) &&
    chatty_message_get_msg_direction (self->message) == CHATTY_DIRECTION_OUT &&
    !chatty_message_is_redacted (self->message);

  gtk_widget_set_visible (self->edit_button, can_edit);
  gtk_widget_action_set_enabled (GTK_WIDGET (self), "win.edit-message", can_edit);
}

static void
long_pressed (GtkGestureLongPress *gesture,
              gdouble              x,
              gdouble              y,
              ChattyMessageRow    *self)
{
  if (chatty_message_is_redacted (self->message))
    return;

  if (!gtk_widget_get_parent (self->popover))
    gtk_widget_set_parent (self->popover, self->message_content);

  gtk_popover_popup (GTK_POPOVER (self->popover));
}

static void
row_clicked_cb (GtkGestureLongPress *gesture,
                int                  n_press,
                gdouble              x,
                gdouble              y,
                ChattyMessageRow    *self)
{
  if (n_press != 1 || chatty_message_is_redacted (self->message))
    return;

  if (!gtk_widget_get_parent (self->popover))
    gtk_widget_set_parent (self->popover, self->message_content);

  gtk_popover_popup (GTK_POPOVER (self->popover));
}

/* Replace the content of a deleted message with a placeholder */
static void
message_row_show_redacted (ChattyMessageRow *self)
{
  PangoAttrList *list;

  g_assert (CHATTY_IS_MESSAGE_ROW (self));

  gtk_widget_set_visible (self->files_box, FALSE);
  gtk_widget_set_visible (self->content_separator, FALSE);
  gtk_widget_set_visible (self->message_title, FALSE);

  list = pango_attr_list_new ();
  pango_attr_list_insert (list, pango_attr_style_new (PANGO_STYLE_ITALIC));
  gtk_label_set_attributes (GTK_LABEL (self->message_body), list);
  pango_attr_list_unref (list);

  gtk_label_set_text (GTK_LABEL (self->message_body), _("Message deleted"));
  gtk_widget_set_visible (self->message_body, TRUE);
  gtk_widget_add_css_class (self->message_body, "dim-label");
}

/* The text is set when the row is created, and again if the message was edited */
static void
message_row_update_text (ChattyMessageRow *self)
{
  const char *text;

  g_assert (CHATTY_IS_MESSAGE_ROW (self));

  text = chatty_message_get_text (self->message);

  if (chatty_message_is_redacted (self->message) ||
      g_strcmp0 (text, self->shown_text) == 0)
    return;

  g_free (self->shown_text);
  self->shown_text = g_strdup (text);

  gtk_widget_set_visible (self->message_body, text && *text);
  /* Drop what was set for the quotes of the old text */
  gtk_label_set_attributes (GTK_LABEL (self->message_body), NULL);

  if (text && *text) {
    g_autofree char *content = NULL;

    content = text_item_linkify (text);

    if (content && *content)
      gtk_label_set_markup (GTK_LABEL (self->message_body), content);
    else
      gtk_label_set_text (GTK_LABEL (self->message_body), text);
  } else {
    gtk_label_set_text (GTK_LABEL (self->message_body), "");
  }

  text_item_update_quotes (self);
}

static void
message_row_update_reactions (ChattyMessageRow *self)
{
  g_autofree char *reactions = NULL;

  reactions = chatty_message_get_reactions (self->message);
  gtk_label_set_text (GTK_LABEL (self->reactions_label), reactions ? reactions : "");
  gtk_widget_set_visible (self->reactions_label, reactions && *reactions);
}

static void
message_row_update_message (ChattyMessageRow *self)
{
  g_assert (CHATTY_IS_MESSAGE_ROW (self));
  g_assert (self->message);

  if (chatty_message_is_redacted (self->message))
    message_row_show_redacted (self);
  else
    message_row_update_text (self);

  message_row_update_delete (self);
  message_row_update_edit (self);
  message_row_update_quote (self);
  message_row_update_reactions (self);

  chatty_message_row_update_footer (self);

  /* Don't show author label for outgoing SMS/MMS */
  if (chatty_message_get_msg_direction (self->message) == CHATTY_DIRECTION_OUT &&
      self->protocol & (CHATTY_PROTOCOL_MMS | CHATTY_PROTOCOL_MMS_SMS))
    return;

  if (!self->is_im || self->protocol == CHATTY_PROTOCOL_MATRIX) {
    const char *alias;

    alias = chatty_message_get_user_alias (self->message);

    if (alias)
      gtk_label_set_label (GTK_LABEL (self->author_label), alias);

    g_clear_object (&self->name_binding);

    if (chatty_message_get_user (self->message))
      self->name_binding = g_object_bind_property (chatty_message_get_user (self->message), "name",
                                                   self->author_label, "label",
                                                   G_BINDING_SYNC_CREATE);

    alias = gtk_label_get_label (GTK_LABEL (self->author_label));
    gtk_widget_set_visible (self->author_label, alias && *alias);
  }
}

static void
chatty_message_row_dispose (GObject *object)
{
  ChattyMessageRow *self = (ChattyMessageRow *)object;

  g_clear_object (&self->message);
  g_clear_pointer (&self->shown_text, g_free);

  G_OBJECT_CLASS (chatty_message_row_parent_class)->dispose (object);
}

static void
chatty_message_row_class_init (ChattyMessageRowClass *klass)
{
  GObjectClass   *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = chatty_message_row_dispose;

  /**
   * ChattyMessageRow::delete-requested:
   * @self: A #ChattyMessageRow
   * @message: The #ChattyMessage the user wants to delete
   *
   * Emitted when the user asks to delete the message of the row.
   */
  signals[DELETE_REQUESTED] =
    g_signal_new ("delete-requested",
                  G_TYPE_FROM_CLASS (klass),
                  G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL,
                  G_TYPE_NONE, 1,
                  CHATTY_TYPE_MESSAGE);

  /**
   * ChattyMessageRow::edit-requested:
   * @self: A #ChattyMessageRow
   * @message: The #ChattyMessage the user wants to edit
   *
   * Emitted when the user asks to edit the message of the row.
   */
  signals[EDIT_REQUESTED] =
    g_signal_new ("edit-requested",
                  G_TYPE_FROM_CLASS (klass),
                  G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL,
                  G_TYPE_NONE, 1,
                  CHATTY_TYPE_MESSAGE);

  /**
   * ChattyMessageRow::quote-requested:
   * @self: A #ChattyMessageRow
   * @message: The #ChattyMessage the user wants to quote
   *
   * Emitted when the user asks to quote the message of the row.
   */
  signals[QUOTE_REQUESTED] =
    g_signal_new ("quote-requested",
                  G_TYPE_FROM_CLASS (klass),
                  G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL,
                  G_TYPE_NONE, 1,
                  CHATTY_TYPE_MESSAGE);

  /**
   * ChattyMessageRow::user-activated:
   * @self: A #ChattyMessageRow
   * @message: The #ChattyMessage of the row
   *
   * Emitted when the user clicks the picture of who sent the message.
   */
  signals[USER_ACTIVATED] =
    g_signal_new ("user-activated",
                  G_TYPE_FROM_CLASS (klass),
                  G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL,
                  G_TYPE_NONE, 1,
                  CHATTY_TYPE_MESSAGE);

  gtk_widget_class_set_template_from_resource (widget_class,
                                               "/sm/puri/Chatty/"
                                               "ui/chatty-message-row.ui");
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, content_grid);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, avatar_image);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, author_label);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, popover);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, delete_button);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, quote_button);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, edit_button);

  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, message_content);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, files_box);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, content_separator);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, message_title);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, message_body);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, footer_label);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, reactions_label);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageRow, error_label);

  gtk_widget_class_install_action (widget_class, "win.copy-text", NULL, chatty_message_row_copy_message_text);
  gtk_widget_class_install_action (widget_class, "win.delete-message", NULL, chatty_message_row_delete_message);
  gtk_widget_class_install_action (widget_class, "win.quote-message", NULL, chatty_message_row_quote_message);
  gtk_widget_class_install_action (widget_class, "win.edit-message", NULL, chatty_message_row_edit_message);
}

static void
message_row_avatar_clicked_cb (ChattyMessageRow *self)
{
  g_assert (CHATTY_IS_MESSAGE_ROW (self));

  if (self->message && chatty_message_get_user (self->message))
    g_signal_emit (self, signals[USER_ACTIVATED], 0, self->message);
}

static void
chatty_message_row_init (ChattyMessageRow *self)
{
  GtkGesture *click;

  gtk_widget_init_template (GTK_WIDGET (self));

  chatty_menu_touch_attach (GTK_POPOVER (self->popover));
  self->show_avatar = TRUE;

  click = gtk_gesture_click_new ();
  g_signal_connect_object (click, "released",
                           G_CALLBACK (message_row_avatar_clicked_cb),
                           self, G_CONNECT_SWAPPED);
  gtk_widget_add_controller (self->avatar_image, GTK_EVENT_CONTROLLER (click));
  gtk_widget_set_cursor_from_name (self->avatar_image, "pointer");
}

static void
message_row_add_files (ChattyMessageRow *self)
{
  GList *files;

  g_assert (CHATTY_IS_MESSAGE_ROW (self));

  files = chatty_message_get_files (self->message);
  gtk_widget_set_visible (self->files_box, files && files->data);

  for (GList *file = files; file && file->data; file = file->next) {
    const char *mime_type;
    GtkWidget *child;

    g_assert (CHATTY_IS_FILE (file->data));
    mime_type = chatty_file_get_mime_type (file->data);

    child = chatty_file_item_new (self->message, file->data, mime_type);

    gtk_widget_set_visible (child, TRUE);
    gtk_box_append (GTK_BOX (self->files_box), child);
  }
}

GtkWidget *
chatty_message_row_new (ChattyMessage  *message,
                        ChattyProtocol  protocol,
                        gboolean        is_im)
{
  ChattyMessageRow *self;
  const char *text, *subject;
  ChattyMsgDirection direction;

  g_return_val_if_fail (CHATTY_IS_MESSAGE (message), NULL);

  self = g_object_new (CHATTY_TYPE_MESSAGE_ROW, NULL);
  self->protocol = protocol;

  self->message = g_object_ref (message);
  self->is_im = !!is_im;
  direction = chatty_message_get_msg_direction (message);

  message_row_add_files (self);

  subject = chatty_message_get_subject (message);
  text = chatty_message_get_text (message);

  if (text && *text) {
    GtkGesture *gesture = gtk_gesture_long_press_new ();
    GtkGesture *click_gesture = gtk_gesture_click_new ();
    /*
     * gtk_widget_add_controller () transfers ownership of the gesture to
     * ChattyMessageRow so you will not have to worry about freeing it manually
     */
    gtk_widget_add_controller (GTK_WIDGET (self->message_content), GTK_EVENT_CONTROLLER (gesture));
    g_signal_connect (gesture, "pressed", G_CALLBACK (long_pressed), self);

    gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click_gesture));
    gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (click_gesture), GDK_BUTTON_SECONDARY);
    g_signal_connect (click_gesture, "pressed", G_CALLBACK (row_clicked_cb), self);
  }

  gtk_widget_set_visible (self->message_title, subject && *subject);

  if (subject && *subject) {
    g_autofree char *content = NULL;

    content = text_item_linkify (subject);

    if (content && *content)
      gtk_label_set_markup (GTK_LABEL (self->message_title), content);
    else
      gtk_label_set_text (GTK_LABEL (self->message_title), subject);
  }

  message_row_update_text (self);

  if (((text && *text) || (subject && *subject)) &&
      chatty_message_get_files (message))
    gtk_widget_set_visible (self->content_separator, TRUE);

  if (direction == CHATTY_DIRECTION_IN) {
    gtk_widget_add_css_class (self->message_content, "bubble_white");
    gtk_widget_set_halign (self->files_box, GTK_ALIGN_START);
    gtk_widget_set_halign (self->content_grid, GTK_ALIGN_START);
    gtk_widget_set_halign (self->message_content, GTK_ALIGN_START);
    gtk_widget_set_halign (self->author_label, GTK_ALIGN_START);
  } else if (direction == CHATTY_DIRECTION_OUT && protocol == CHATTY_PROTOCOL_MMS_SMS) {
    gtk_widget_add_css_class (self->message_content, "bubble_green");
  } else if (direction == CHATTY_DIRECTION_OUT) {
    gtk_widget_add_css_class (self->message_content, "bubble_blue");
  } else { /* System message */
    gtk_widget_add_css_class (self->message_content, "bubble_purple");
    gtk_widget_set_hexpand (self->message_content, TRUE);
  }

  if (direction == CHATTY_DIRECTION_OUT) {
    gtk_label_set_xalign (GTK_LABEL (self->footer_label), 1);
    gtk_widget_set_halign (self->files_box, GTK_ALIGN_END);
    gtk_widget_set_halign (self->content_grid, GTK_ALIGN_END);
    gtk_widget_set_halign (self->message_content, GTK_ALIGN_END);
    gtk_widget_set_halign (self->author_label, GTK_ALIGN_END);
  } else {
    gtk_label_set_xalign (GTK_LABEL (self->footer_label), 0);
  }

  if ((is_im && protocol != CHATTY_PROTOCOL_MATRIX) || direction == CHATTY_DIRECTION_SYSTEM ||
      direction == CHATTY_DIRECTION_OUT)
    self->show_avatar = FALSE;
  else
    chatty_avatar_set_item (CHATTY_AVATAR (self->avatar_image),
                            chatty_message_get_user (message));

  g_signal_connect_object (message, "updated",
                           G_CALLBACK (message_row_update_message),
                           self, G_CONNECT_SWAPPED);
  message_row_update_message (self);

  return GTK_WIDGET (self);
}

ChattyMessage *
chatty_message_row_get_item (ChattyMessageRow *self)
{
  g_return_val_if_fail (CHATTY_IS_MESSAGE_ROW (self), NULL);

  return self->message;
}

void
chatty_message_row_hide_footer (ChattyMessageRow *self)
{
  g_return_if_fail (CHATTY_IS_MESSAGE_ROW (self));

  self->force_hide_footer = TRUE;
  chatty_message_row_update_footer (self);
}

void
chatty_message_row_set_alias (ChattyMessageRow *self,
                              const char       *alias)
{
  g_return_if_fail (CHATTY_IS_MESSAGE_ROW (self));

  chatty_avatar_set_title (CHATTY_AVATAR (self->avatar_image), alias);
}

void
chatty_message_row_show_user_detail (ChattyMessageRow *self,
                                     gboolean          show)
{
  g_return_if_fail (CHATTY_IS_MESSAGE_ROW (self));

  gtk_widget_set_visible (self->author_label, show);
  gtk_widget_set_visible (self->avatar_image, show && self->show_avatar);
}
