/* chatty-message-bar.c
 *
 * Copyright 2023 Purism SPC
 *
 * Author(s):
 *   Mohammed Sadiq <sadiq@sadiqpk.org>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The libspelling code was heavily inspired by gtranslator
 * https://gitlab.gnome.org/GNOME/gtranslator/
 */
#define G_LOG_DOMAIN "chatty-message-bar"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <glib/gi18n.h>
#include <gtksourceview/gtksource.h>
#ifdef LIBSPELL_ENABLED
#include <libspelling.h>
#endif

#include "chatty-message-bar.h"

#include "chatty-account.h"
#include "chatty-audio-player.h"
#include "chatty-attachments-bar.h"
#include "chatty-avatar.h"
#include "chatty-mentions.h"
#include "chatty-entry.h"
#include "chatty-history.h"
#include "chatty-log.h"
#include "chatty-ma-chat.h"
#include "chatty-file.h"
#include "chatty-message.h"
#include "chatty-mm-chat.h"
#include "chatty-xmpp-chat.h"
#include "chatty-settings.h"
#include "chatty-voice-recorder.h"

struct _ChattyMessageBar
{
  GtkBox         parent_instance;

  GtkWidget     *attachment_revealer;
  GtkWidget     *attachment_bar;

  GtkWidget     *send_file_button;
  GtkWidget     *scrolled_window;
  GtkWidget     *message_input;
  GtkWidget     *send_message_button;
  GtkWidget     *record_button;
  GtkWidget     *input_box;
  GtkWidget     *mention_list;

  GtkWidget     *voice_box;
  GtkWidget     *voice_icon;
  GtkWidget     *voice_time;
  GtkWidget     *voice_level;
  GtkWidget     *send_voice_button;
  GtkSourceBuffer *message_buffer;

  ChattyHistory *history;
  ChattyChat    *chat;
  ChattyVoiceRecorder *recorder;
  gboolean       send_when_finished;
  guint          save_timeout_id;
  gboolean       draft_is_loading;
  gboolean       is_self_change;
#ifdef LIBSPELL_ENABLED
  SpellingChecker *checker;
#endif
};


/* As many as fit above the keyboard of a phone */
#define MAX_MENTIONS      4
#define SAVE_TIMEOUT      300 /* milliseconds */
/* A double tap on the record button must not send what it recorded */
#define SHORTEST_VOICE    500 /* milliseconds */

typedef struct {
  ChattyMessageBar    *bar;
  ChattyMessage       *message;
  ChattyVoiceRecorder *recorder;
} SendVoiceData;

G_DEFINE_TYPE (ChattyMessageBar, chatty_message_bar, GTK_TYPE_BOX)

static const char *emoticons[][2] = {
  {":)", "🙂"},
  {";)", "😉"},
  {":(", "🙁"},
  {":'(", "😢"},
  {":/", "😕"},
  {":D", "😀"},
  {":'D", "😂"},
  {";P", "😜"},
  {":P", "😛"},
  {";p", "😜"},
  {":p", "😛"},
  {":o", "😮"},
  {"B)", "😎 "},
  {"SANTA", "🎅"},
  {"FROSTY", "⛄"},
};

static void message_bar_send_voice (ChattyMessageBar *self);

static void
send_voice_data_free (SendVoiceData *data)
{
  g_object_unref (data->bar);
  g_object_unref (data->message);
  g_object_unref (data->recorder);
  g_free (data);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (SendVoiceData, send_voice_data_free)

static void
message_bar_show_error (ChattyMessageBar *self,
                        const char       *title,
                        const char       *text)
{
  AdwDialog *dialog;

  dialog = adw_alert_dialog_new (title, text);
  adw_alert_dialog_add_response (ADW_ALERT_DIALOG (dialog), "close", _("Close"));
  adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (dialog), "close");
  adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (dialog), "close");
  adw_dialog_present (dialog, GTK_WIDGET (self));
}

static gboolean
message_bar_is_connected (ChattyMessageBar *self)
{
  ChattyAccount *account;

  account = self->chat ? chatty_chat_get_account (self->chat) : NULL;

  return account && chatty_account_get_status (account) == CHATTY_CONNECTED;
}

/* There is either something to send, or the offer to record something */
static void
message_bar_update_buttons (ChattyMessageBar *self)
{
  gboolean has_files, has_text;

  has_files = gtk_revealer_get_reveal_child (GTK_REVEALER (self->attachment_revealer));
  has_text = gtk_text_buffer_get_char_count (GTK_TEXT_BUFFER (self->message_buffer)) > 0;

  gtk_widget_set_visible (self->send_message_button, has_files || has_text);
  gtk_widget_set_visible (self->record_button, !has_files && !has_text &&
                          (CHATTY_IS_XMPP_CHAT (self->chat) || CHATTY_IS_MA_CHAT (self->chat)));
}

static void
message_bar_update_voice (ChattyMessageBar *self)
{
  g_autofree char *time = NULL;
  gboolean recording;
  guint duration;

  gtk_widget_set_visible (self->input_box, !self->recorder);
  gtk_widget_set_visible (self->voice_box, !!self->recorder);

  if (!self->recorder)
    return;

  recording = chatty_voice_recorder_is_recording (self->recorder);
  duration = chatty_voice_recorder_get_duration (self->recorder);
  time = g_strdup_printf ("%u:%02u", duration / 60000, duration / 1000 % 60);

  gtk_label_set_text (GTK_LABEL (self->voice_time), time);
  gtk_level_bar_set_value (GTK_LEVEL_BAR (self->voice_level),
                           chatty_voice_recorder_get_level (self->recorder));
  if (recording)
    gtk_widget_add_css_class (self->voice_icon, "error");
  else
    gtk_widget_remove_css_class (self->voice_icon, "error");
  gtk_widget_set_sensitive (self->send_voice_button,
                            !self->send_when_finished &&
                            duration >= SHORTEST_VOICE &&
                            message_bar_is_connected (self));
}

static void
message_bar_drop_recorder (ChattyMessageBar *self,
                           gboolean          discard)
{
  g_autoptr(ChattyVoiceRecorder) recorder = g_steal_pointer (&self->recorder);

  self->send_when_finished = FALSE;
  if (!recorder)
    return;

  g_signal_handlers_disconnect_by_data (recorder, self);
  if (discard)
    chatty_voice_recorder_discard (recorder);
}

static void
message_bar_voice_finished_cb (ChattyMessageBar *self)
{
  if (self->send_when_finished)
    message_bar_send_voice (self);
  else
    message_bar_update_voice (self);
}

static void
message_bar_voice_failed_cb (ChattyMessageBar *self,
                             const GError     *error)
{
  message_bar_drop_recorder (self, TRUE);
  message_bar_update_voice (self);
  message_bar_show_error (self, _("Recording Failed"), error->message);
}

static void
message_bar_take_recorder (ChattyMessageBar    *self,
                           ChattyVoiceRecorder *recorder)
{
  g_assert (!self->recorder);

  self->recorder = recorder;
  g_signal_connect_object (recorder, "progress",
                           G_CALLBACK (message_bar_update_voice),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (recorder, "finished",
                           G_CALLBACK (message_bar_voice_finished_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (recorder, "failed",
                           G_CALLBACK (message_bar_voice_failed_cb),
                           self, G_CONNECT_SWAPPED);
}

static void
message_bar_record_button_clicked_cb (ChattyMessageBar *self)
{
  g_autoptr(GError) error = NULL;

  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  if (self->recorder)
    return;

  chatty_audio_player_pause_all ();
  message_bar_take_recorder (self, chatty_voice_recorder_new (NULL));
  if (!chatty_voice_recorder_start (self->recorder, &error))
    message_bar_voice_failed_cb (self, error);
  else
    message_bar_update_voice (self);
}

static void
message_bar_discard_voice_button_clicked_cb (ChattyMessageBar *self)
{
  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  message_bar_drop_recorder (self, TRUE);
  message_bar_update_voice (self);
}

static void
message_bar_send_voice_button_clicked_cb (ChattyMessageBar *self)
{
  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  if (!self->recorder || self->send_when_finished)
    return;

  if (chatty_voice_recorder_is_finished (self->recorder)) {
    message_bar_send_voice (self);
    return;
  }

  self->send_when_finished = TRUE;
  chatty_voice_recorder_stop (self->recorder);
  message_bar_update_voice (self);
}

static void
message_bar_send_voice_cb (GObject      *object,
                           GAsyncResult *result,
                           gpointer      user_data)
{
  g_autoptr(SendVoiceData) data = user_data;
  g_autoptr(GError) error = NULL;
  ChattyMessageBar *self = data->bar;

  /* Matrix chats don't return an error, they mark the message */
  chatty_chat_send_message_finish (CHATTY_CHAT (object), result, &error);

  if (self->chat != CHATTY_CHAT (object))
    return;

  if (!error && chatty_message_get_status (data->message) != CHATTY_STATUS_SENDING_FAILED) {
    chatty_chat_set_unread_count (self->chat, 0);
    chatty_chat_withdraw_notification (self->chat);
    return;
  }

  /* Offer to send it again */
  if (!self->recorder) {
    message_bar_take_recorder (self, g_object_ref (data->recorder));
    message_bar_update_voice (self);
  }

  message_bar_show_error (self, _("Message Not Sent"),
                          error ? error->message : _("The voice message could not be uploaded"));
}

static void
message_bar_send_voice (ChattyMessageBar *self)
{
  g_autoptr(ChattyMessage) message = NULL;
  g_autoptr(GArray) waveform = NULL;
  ChattyFile *file;
  SendVoiceData *data;

  g_assert (CHATTY_IS_MESSAGE_BAR (self));
  g_assert (chatty_voice_recorder_is_finished (self->recorder));

  self->send_when_finished = FALSE;

  if (!message_bar_is_connected (self)) {
    message_bar_update_voice (self);
    return;
  }

  waveform = chatty_voice_recorder_dup_waveform (self->recorder);
  file = chatty_file_new_for_voice (chatty_voice_recorder_get_path (self->recorder),
                                    chatty_voice_recorder_get_duration (self->recorder),
                                    waveform);
  if (!file) {
    message_bar_discard_voice_button_clicked_cb (self);
    return;
  }

  message = chatty_message_new (NULL, "", NULL, time (NULL),
                                CHATTY_MESSAGE_AUDIO,
                                CHATTY_DIRECTION_OUT, 0);
  chatty_message_set_files (message, g_list_append (NULL, file));

  data = g_new0 (SendVoiceData, 1);
  data->bar = g_object_ref (self);
  data->message = g_object_ref (message);
  data->recorder = g_object_ref (self->recorder);

  message_bar_drop_recorder (self, FALSE);
  message_bar_update_voice (self);

  chatty_chat_send_message_async (self->chat, message,
                                  message_bar_send_voice_cb, data);
}

/* Never record what the user isn't aware of: when the chat is left, or
 * another window like that of a call takes over. What was recorded until
 * then can still be sent. */
static void
message_bar_window_active_cb (ChattyMessageBar *self)
{
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));

  if (self->recorder &&
      (!GTK_IS_WINDOW (root) || !gtk_window_is_active (GTK_WINDOW (root)))) {
    chatty_voice_recorder_stop (self->recorder);
    message_bar_update_voice (self);
  }
}

static void
chatty_message_chat_encrypt_changed_cb (ChattyMessageBar *self)
{
  const char *icon_name = "send-symbolic";

  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  if (chatty_chat_get_encryption (self->chat) == CHATTY_ENCRYPTION_ENABLED)
    icon_name = "send-encrypted-symbolic";

  gtk_button_set_icon_name (GTK_BUTTON (self->send_message_button), icon_name);
  gtk_button_set_icon_name (GTK_BUTTON (self->send_voice_button), icon_name);
}

static void
message_bar_file_chooser_response_cb (GObject         *dialog,
                                      GAsyncResult    *response,
                                      gpointer         user_data)

{
  ChattyMessageBar *self = CHATTY_MESSAGE_BAR (user_data);
  g_autoptr(GError) error = NULL;
  g_autoptr(GFile) open_filename = NULL;

  g_assert (CHATTY_IS_MESSAGE_BAR (self));
  open_filename = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (dialog), response, &error);
  g_clear_object (&dialog);

  if (!open_filename) {
    if (!g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
      g_warning ("Error getting file: %s", error->message);
    return;
  }

  chatty_attachments_bar_add_file (CHATTY_ATTACHMENTS_BAR (self->attachment_bar), open_filename);

  /* Currently multiple files are allowed only for MMS chats */
  gtk_widget_set_sensitive (self->send_file_button, CHATTY_IS_MM_CHAT (self->chat));
  /* Files with message content is supported only by MMS chats */
  gtk_widget_set_sensitive (self->message_input, CHATTY_IS_MM_CHAT (self->chat));
}

static void
chat_page_show_file_chooser (ChattyMessageBar *self)
{
  GtkWindow *window;
  GtkFileDialog *dialog;

  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  g_debug ("Show file chooser");

  window = gtk_application_get_active_window (GTK_APPLICATION (g_application_get_default ()));
  dialog = gtk_file_dialog_new ();

  gtk_file_dialog_open (dialog, window, NULL, message_bar_file_chooser_response_cb, self);
}

static void
chatty_message_account_status_changed_cb (ChattyMessageBar *self)
{
  ChattyAccount *account;
  gboolean enabled;

  account = chatty_chat_get_account (self->chat);
  g_return_if_fail (account);

  enabled = chatty_account_get_status (account) == CHATTY_CONNECTED;
  gtk_widget_set_sensitive (self->send_file_button, enabled);
  gtk_widget_set_sensitive (self->send_message_button, enabled);
  gtk_widget_set_sensitive (self->record_button, enabled);
  message_bar_update_voice (self);

  gtk_widget_set_visible (self->send_file_button, chatty_chat_has_file_upload (self->chat));
}

static gboolean
update_emote (gpointer user_data)
{
  ChattyMessageBar *self = user_data;
  GtkTextIter pos, end;
  GtkTextMark *mark;
  int i;

  i = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (self->message_buffer), "emote-index"));
  mark = gtk_text_buffer_get_insert (GTK_TEXT_BUFFER (self->message_buffer));
  gtk_text_buffer_get_iter_at_mark (GTK_TEXT_BUFFER (self->message_buffer), &end, mark);
  pos = end;

  self->is_self_change = TRUE;
  gtk_text_iter_backward_chars (&pos, strlen (emoticons[i][0]));
  gtk_text_buffer_delete (GTK_TEXT_BUFFER (self->message_buffer), &pos, &end);
  gtk_text_buffer_insert (GTK_TEXT_BUFFER (self->message_buffer), &pos, emoticons[i][1], -1);
  self->is_self_change = FALSE;

  return G_SOURCE_REMOVE;
}

static void
chatty_check_for_emoticon (ChattyMessageBar *self)
{
  GtkTextIter start, end;
  GtkTextMark *mark;
  g_autofree char *text = NULL;

  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  mark = gtk_text_buffer_get_insert (GTK_TEXT_BUFFER (self->message_buffer));
  gtk_text_buffer_get_iter_at_mark (GTK_TEXT_BUFFER (self->message_buffer), &end, mark);
  start = end;
  gtk_text_iter_backward_chars (&start, 7);
  text = gtk_text_buffer_get_text (GTK_TEXT_BUFFER (self->message_buffer), &start, &end, FALSE);

  for (guint i = 0; i < G_N_ELEMENTS (emoticons); i++)
    {
      g_autofree char *match = g_strconcat (" ", emoticons[i][0], NULL);

      /* Convert to emoji only if it is set apart from other text */
      if (g_str_equal (text, emoticons[i][0]) ||
          g_str_has_suffix (text, match)) {
        g_object_set_data (G_OBJECT (self->message_buffer), "emote-index", GINT_TO_POINTER (i));
        /* xxx: We can't modify the buffer midst a change, so update it after some timeout  */
        /* fixme: there is likely a better way to handle this */
        g_timeout_add (1, update_emote, self);
        break;
      }
    }
}

static gboolean
chat_page_save_message_to_db (gpointer user_data)
{
  ChattyMessageBar *self = user_data;
  g_autoptr(ChattyMessage) draft = NULL;
  g_autofree char *text = NULL;
  g_autofree char *message_buffer_text = NULL;
  g_autofree char *uid = NULL;
  int cursor_location = 0;

  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  g_clear_handle_id (&self->save_timeout_id, g_source_remove);
  g_return_val_if_fail (self->chat, G_SOURCE_REMOVE);

  CHATTY_TRACE (chatty_chat_get_chat_name (self->chat), "Saving draft to");

  g_object_get (self->message_buffer,
                "text",
                &message_buffer_text,
                "cursor-position",
                &cursor_location,
                NULL);
  text = g_strdup (message_buffer_text);

  uid = g_uuid_string_random ();
  draft = chatty_message_new (NULL, text, uid, time (NULL),
                              CHATTY_MESSAGE_TEXT,
                              CHATTY_DIRECTION_OUT, CHATTY_STATUS_DRAFT);
  chatty_history_add_message (self->history, self->chat, draft);
  gtk_text_buffer_set_modified (GTK_TEXT_BUFFER (self->message_buffer), FALSE);

  return G_SOURCE_REMOVE;
}

static void
chatty_update_typing_status (ChattyMessageBar *self)
{
  gboolean is_typing;

  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  is_typing = gtk_text_buffer_get_char_count (GTK_TEXT_BUFFER (self->message_buffer)) > 0;
  chatty_chat_set_typing (self->chat, is_typing);
}

/* Get the "@" in front of the cursor and what's entered after it. Returns
 * %NULL if the user isn't about to mention somebody. */
static char *
message_bar_get_mention_query (ChattyMessageBar *self,
                               GtkTextIter      *start,
                               GtkTextIter      *end)
{
  GtkTextBuffer *buffer = GTK_TEXT_BUFFER (self->message_buffer);
  GtkTextIter previous;

  gtk_text_buffer_get_iter_at_mark (buffer, end, gtk_text_buffer_get_insert (buffer));
  *start = *end;

  while (!gtk_text_iter_starts_line (start)) {
    gtk_text_iter_backward_char (start);
    if (gtk_text_iter_get_char (start) != '@')
      continue;

    /* Not in mail addresses */
    previous = *start;
    if (gtk_text_iter_backward_char (&previous) &&
        g_unichar_isalnum (gtk_text_iter_get_char (&previous)))
      return NULL;

    previous = *start;
    gtk_text_iter_forward_char (&previous);

    return gtk_text_buffer_get_text (buffer, &previous, end, FALSE);
  }

  return NULL;
}

static GtkWidget *
message_bar_mention_row_new (ChattyItem *user)
{
  GtkWidget *row, *box, *avatar, *label;
  const char *username;

  box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 9);
  gtk_widget_set_margin_start (box, 9);
  gtk_widget_set_margin_end (box, 9);
  gtk_widget_set_margin_top (box, 6);
  gtk_widget_set_margin_bottom (box, 6);

  avatar = g_object_new (CHATTY_TYPE_AVATAR, "size", 28, NULL);
  chatty_avatar_set_item (CHATTY_AVATAR (avatar), user);
  gtk_box_append (GTK_BOX (box), avatar);

  label = gtk_label_new (chatty_item_get_name (user));
  gtk_label_set_single_line_mode (GTK_LABEL (label), TRUE);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (box), label);

  /* Names aren't unique. The username of XMPP members is the room. */
  username = chatty_item_get_username (user);
  if (username && *username == '@') {
    label = gtk_label_new (username);
    gtk_label_set_single_line_mode (GTK_LABEL (label), TRUE);
    gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_xalign (GTK_LABEL (label), 1.0);
    gtk_widget_set_hexpand (label, TRUE);
    gtk_widget_add_css_class (label, "dim-label");
    gtk_widget_add_css_class (label, "caption");
    gtk_box_append (GTK_BOX (box), label);
  }

  row = gtk_list_box_row_new ();
  /* The keyboard has to stay open */
  gtk_widget_set_focusable (row, FALSE);
  gtk_widget_set_focus_on_click (row, FALSE);
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), box);
  g_object_set_data_full (G_OBJECT (row), "user", g_object_ref (user), g_object_unref);

  return row;
}

static void
message_bar_update_mentions (ChattyMessageBar *self)
{
  g_autoptr(GPtrArray) users = NULL;
  g_autofree char *query = NULL;
  GtkTextIter start, end;

  gtk_list_box_remove_all (GTK_LIST_BOX (self->mention_list));

  if (self->chat && !self->draft_is_loading &&
      chatty_item_get_protocols (CHATTY_ITEM (self->chat)) & (CHATTY_PROTOCOL_MATRIX | CHATTY_PROTOCOL_XMPP))
    query = message_bar_get_mention_query (self, &start, &end);

  if (query) {
    ChattyAccount *account = chatty_chat_get_account (self->chat);
    GListModel *members;

    /* Until now it was enough to know those who wrote something */
    if (CHATTY_IS_MA_CHAT (self->chat))
      chatty_ma_chat_load_members (CHATTY_MA_CHAT (self->chat));

    members = chatty_chat_get_users (self->chat);
    if (members)
      users = chatty_mentions_find (members, query,
                                    account ? chatty_item_get_username (CHATTY_ITEM (account)) : NULL,
                                    MAX_MENTIONS);
  }

  for (guint i = 0; users && i < users->len; i++)
    gtk_list_box_append (GTK_LIST_BOX (self->mention_list),
                         message_bar_mention_row_new (users->pdata[i]));

  gtk_widget_set_visible (self->mention_list, users && users->len);
}

/* The members of a chat are loaded when they are needed */
static void
message_bar_members_changed_cb (ChattyMessageBar *self)
{
  message_bar_update_mentions (self);
}

static void
message_bar_mention_activated_cb (ChattyMessageBar *self,
                                  GtkListBoxRow    *row)
{
  GtkTextBuffer *buffer = GTK_TEXT_BUFFER (self->message_buffer);
  g_autoptr(ChattyItem) user = NULL;
  g_autofree char *query = NULL;
  g_autofree char *text = NULL;
  GtkTextIter start, end;

  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  user = g_object_ref (g_object_get_data (G_OBJECT (row), "user"));
  query = message_bar_get_mention_query (self, &start, &end);
  if (!query || !self->chat)
    return;

  text = chatty_mentions_get_text (chatty_chat_get_users (self->chat), user);

  gtk_text_buffer_begin_user_action (buffer);
  gtk_text_buffer_delete (buffer, &start, &end);
  gtk_text_buffer_insert (buffer, &start, text, -1);
  gtk_text_buffer_insert (buffer, &start, " ", -1);
  gtk_text_buffer_end_user_action (buffer);

  gtk_list_box_remove_all (GTK_LIST_BOX (self->mention_list));
  gtk_widget_set_visible (self->mention_list, FALSE);
  gtk_widget_grab_focus (self->message_input);
}

static void
message_bar_attachment_revealer_notify_cb (ChattyMessageBar *self)
{
  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  message_bar_update_buttons (self);

  if (!gtk_revealer_get_reveal_child (GTK_REVEALER (self->attachment_revealer))) {
    gtk_widget_set_sensitive (self->send_file_button, TRUE);
    gtk_widget_set_sensitive (self->message_input, TRUE);
  }
}

static void
message_bar_input_changed_cb (ChattyMessageBar *self)
{
  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  if (self->is_self_change)
    return;

  g_clear_handle_id (&self->save_timeout_id, g_source_remove);
  message_bar_update_buttons (self);
  message_bar_update_mentions (self);

  if (!self->draft_is_loading)
    self->save_timeout_id = g_timeout_add (SAVE_TIMEOUT,
                                           chat_page_save_message_to_db,
                                           self);
  if (self->draft_is_loading)
    return;

  if (chatty_settings_get_send_typing (chatty_settings_get_default ()))
    chatty_update_typing_status (self);

  if (chatty_settings_get_convert_emoticons (chatty_settings_get_default ()) &&
      chatty_item_get_protocols (CHATTY_ITEM (self->chat)) != CHATTY_PROTOCOL_MMS_SMS)
    chatty_check_for_emoticon (self);

  if (gtk_text_buffer_get_line_count (GTK_TEXT_BUFFER (self->message_buffer)) > 3)
    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (self->scrolled_window),
                                    GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  else
    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (self->scrolled_window),
                                    GTK_POLICY_NEVER, GTK_POLICY_NEVER);
}

static void
message_bar_send_file_button_clicked_cb (ChattyMessageBar *self,
                                         GtkButton        *button)
{
  g_assert (CHATTY_IS_MESSAGE_BAR (self));
  g_assert (GTK_IS_BUTTON (button));
  g_return_if_fail (chatty_chat_has_file_upload (self->chat));

  chat_page_show_file_chooser (self);
}

static void
view_send_message_async_cb (GObject      *object,
                            GAsyncResult *result,
                            gpointer      user_data)
{
  g_autoptr(ChattyMessageBar) self = CHATTY_MESSAGE_BAR (user_data);
  g_autoptr(GError) error = NULL;

  /* XMPP chats refuse to send what can't be encrypted.  The others mark
   * the message as failed if something goes wrong. */
  if (!chatty_chat_send_message_finish (CHATTY_CHAT (object), result, &error) &&
      error && CHATTY_IS_XMPP_CHAT (object))
    message_bar_show_error (self, _("Message Not Sent"), error->message);

  if (!self->chat || self->chat != CHATTY_CHAT (object))
    return;

  chatty_chat_set_unread_count (self->chat, 0);
  chatty_chat_withdraw_notification (self->chat);
}

static void
message_bar_send_message_button_clicked_cb (ChattyMessageBar *self)
{
  ChattyAccount *account;
  g_autoptr(ChattyMessage) msg = NULL;
  g_autofree char *message = NULL;
  g_autofree char *message_buffer_text = NULL;
  GtkTextIter    start, end;
  GList *files;

  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  files = chatty_attachments_bar_get_files (CHATTY_ATTACHMENTS_BAR (self->attachment_bar));

  gtk_text_buffer_get_bounds (GTK_TEXT_BUFFER (self->message_buffer), &start, &end);
  message_buffer_text = gtk_text_buffer_get_text (GTK_TEXT_BUFFER (self->message_buffer), &start, &end, FALSE);
  message = g_strdup (message_buffer_text);

  account = chatty_chat_get_account (self->chat);
  if (chatty_account_get_status (account) != CHATTY_CONNECTED)
    goto end;

  gtk_widget_grab_focus (self->message_input);

  if (gtk_text_buffer_get_char_count (GTK_TEXT_BUFFER (self->message_buffer)) || files) {
    msg = chatty_message_new (NULL, message,
                              NULL, time (NULL),
                              CHATTY_MESSAGE_TEXT,
                              CHATTY_DIRECTION_OUT, 0);
    if (files) {
      chatty_message_set_files (msg, files);
    }
    chatty_chat_send_message_async (self->chat, msg,
                                    view_send_message_async_cb,
                                    g_object_ref (self));

    gtk_widget_set_visible (self->send_message_button, FALSE);
  }
  chatty_attachments_bar_reset (CHATTY_ATTACHMENTS_BAR (self->attachment_bar));

  /* We don't send matrix text if there are files.  So instead of
   * deleting the existing text, simply make the entry sensitive again. */
  if (CHATTY_IS_MA_CHAT (self->chat) && files)
    gtk_widget_set_sensitive (self->message_input, TRUE);
  else
    gtk_text_buffer_delete (GTK_TEXT_BUFFER (self->message_buffer), &start, &end);

  {
    g_autoptr(ChattyMessage) draft = NULL;
    g_autofree char *uid = NULL;

    uid = g_uuid_string_random ();
    draft = chatty_message_new (NULL, "", uid, time (NULL),
                                CHATTY_MESSAGE_TEXT,
                                CHATTY_DIRECTION_OUT, CHATTY_STATUS_DRAFT);
    chatty_history_add_message (self->history, self->chat, draft);
  }

 end:
  g_clear_handle_id (&self->save_timeout_id, g_source_remove);
}

static void
message_bar_strip_utm_id_paste_cb (AdwMessageDialog *dialog,
                                   const char       *response,
                                   gpointer          user_data)

{
  if (g_strcmp0 (response, "dont_show") == 0) {
    ChattySettings  *settings;

    settings = chatty_settings_get_default ();
    chatty_settings_set_strip_url_tracking_ids_dialog (settings, TRUE);
  }
}

static void
message_bar_text_buffer_clipboard_paste_done_cb (ChattyMessageBar *self)
{
  ChattySettings  *settings;
  g_autofree char *stripped_message = NULL;
  g_autofree char *message_buffer_text = NULL;
  GtkTextIter      start, end;

  settings = chatty_settings_get_default ();
  if (!chatty_settings_get_strip_url_tracking_ids (settings)) {
    chatty_settings_set_strip_url_tracking_ids_dialog (settings, FALSE);
    return;
  }

  gtk_text_buffer_get_bounds (GTK_TEXT_BUFFER (self->message_buffer), &start, &end);
  message_buffer_text = gtk_text_buffer_get_text (GTK_TEXT_BUFFER (self->message_buffer), &start, &end, FALSE);

  stripped_message = chatty_utils_strip_utm_from_message (message_buffer_text);

  if (g_strcmp0 (stripped_message, message_buffer_text) != 0) {

    if (!chatty_settings_get_strip_url_tracking_ids_dialog (settings)) {
      AdwDialog *dialog;
      GtkWindow *window;

      window = gtk_application_get_active_window (GTK_APPLICATION (g_application_get_default ()));
      dialog = adw_alert_dialog_new (_("Alert"),
                                     _("Found and automatically deleted tracking IDs from the pasted link."));
      adw_alert_dialog_add_response (ADW_ALERT_DIALOG (dialog), "close", _("Close"));
      adw_alert_dialog_add_response (ADW_ALERT_DIALOG (dialog), "dont_show", _("Don't Show Again"));

      adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (dialog), "close");
      adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (dialog), "close");

      adw_dialog_present (dialog, GTK_WIDGET (window));

      g_signal_connect (dialog, "response", G_CALLBACK (message_bar_strip_utm_id_paste_cb), self);
    }
    gtk_text_buffer_begin_user_action (GTK_TEXT_BUFFER (self->message_buffer));
    gtk_text_buffer_delete (GTK_TEXT_BUFFER (self->message_buffer), &start, &end);
    gtk_text_buffer_insert (GTK_TEXT_BUFFER (self->message_buffer), &start, stripped_message, -1);
    gtk_text_buffer_end_user_action (GTK_TEXT_BUFFER (self->message_buffer));
  }
}

static void
message_bar_text_view_preddit_changed_cb (ChattyMessageBar *self,
                                          char             *preedit)
{
  gboolean has_text, has_files;

  has_text = (gtk_text_buffer_get_char_count (GTK_TEXT_BUFFER (self->message_buffer)) > 0) || (preedit && *preedit);
  has_files = gtk_revealer_get_reveal_child (GTK_REVEALER (self->attachment_revealer));
  gtk_widget_set_visible (self->send_message_button, has_text || has_files);

  g_clear_handle_id (&self->save_timeout_id, g_source_remove);
  if (!self->draft_is_loading)
    self->save_timeout_id = g_timeout_add (SAVE_TIMEOUT,
                                           chat_page_save_message_to_db,
                                           self);
}

static void
message_bar_activate (GtkWidget  *widget,
                      const char *action_name,
                      GVariant   *param)
{
  ChattyMessageBar *self = CHATTY_MESSAGE_BAR (widget);

  if (chatty_settings_get_return_sends_message (chatty_settings_get_default ())) {
    if (gtk_text_buffer_get_char_count (GTK_TEXT_BUFFER (self->message_buffer)) > 0)
      message_bar_send_message_button_clicked_cb (self);
    else
      gtk_widget_error_bell (self->message_input);
  } else {
    gtk_text_buffer_insert_at_cursor (GTK_TEXT_BUFFER (self->message_buffer), "\n", strlen ("\n"));
  }
}

static void
chatty_message_bar_map (GtkWidget *widget)
{
  ChattyMessageBar *self = (ChattyMessageBar *)widget;

  GTK_WIDGET_CLASS (chatty_message_bar_parent_class)->map (widget);

  g_signal_connect_object (gtk_widget_get_root (widget), "notify::is-active",
                           G_CALLBACK (message_bar_window_active_cb),
                           self, G_CONNECT_SWAPPED);

  gtk_widget_grab_focus (self->message_input);
}

static void
chatty_message_bar_unmap (GtkWidget *widget)
{
  ChattyMessageBar *self = (ChattyMessageBar *)widget;

  g_signal_handlers_disconnect_by_func (gtk_widget_get_root (widget),
                                        message_bar_window_active_cb, self);
  if (self->recorder)
    chatty_voice_recorder_stop (self->recorder);

  GTK_WIDGET_CLASS (chatty_message_bar_parent_class)->unmap (widget);
}

/**
 * chatty_message_bar_reload_scheme_color:
 * @self: a #ChattyMessageBar
 *
 * Reloads the gtksourceview scheme color. Neccessary when the scheme color
 * changes.
 */
static void
chatty_message_bar_reload_scheme_color (ChattyMessageBar *self)
{
  GtkSourceBuffer *buf;
  GtkSourceStyleScheme *scheme;
  GtkSourceStyleSchemeManager *manager;
  const gchar *scheme_id;
  AdwStyleManager *style_manager;

  style_manager = adw_style_manager_get_default ();
  buf = GTK_SOURCE_BUFFER (gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->message_input)));
  manager = gtk_source_style_scheme_manager_get_default ();

  if (adw_style_manager_get_dark (style_manager))
    scheme_id = "Adwaita-dark";
  else if (adw_style_manager_get_high_contrast (style_manager))
    scheme_id = "Adwaita-high-contrast";
  else
    scheme_id = "Adwaita";

  scheme = gtk_source_style_scheme_manager_get_scheme (manager, scheme_id);

  gtk_source_buffer_set_style_scheme (buf, scheme);
}

static void
notify_color_scheme_changed_cb (ChattyMessageBar *self)
{
  chatty_message_bar_reload_scheme_color (self);
}

static void
chatty_message_bar_finalize (GObject *object)
{
  ChattyMessageBar *self = (ChattyMessageBar *)object;

  message_bar_drop_recorder (self, TRUE);
  g_clear_handle_id (&self->save_timeout_id, g_source_remove);
  g_clear_object (&self->chat);
  g_clear_object (&self->history);
#ifdef LIBSPELL_ENABLED
  g_clear_object (&self->checker);
#endif

  G_OBJECT_CLASS (chatty_message_bar_parent_class)->finalize (object);
}

static void
chatty_message_bar_class_init (ChattyMessageBarClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->finalize = chatty_message_bar_finalize;

  widget_class->map = chatty_message_bar_map;
  widget_class->unmap = chatty_message_bar_unmap;

  gtk_widget_class_set_template_from_resource (widget_class,
                                               "/sm/puri/Chatty/"
                                               "ui/chatty-message-bar.ui");

  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, attachment_revealer);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, attachment_bar);

  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, send_file_button);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, scrolled_window);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, message_input);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, send_message_button);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, message_buffer);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, record_button);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, input_box);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, mention_list);

  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, voice_box);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, voice_icon);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, voice_time);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, voice_level);
  gtk_widget_class_bind_template_child (widget_class, ChattyMessageBar, send_voice_button);

  gtk_widget_class_bind_template_callback (widget_class, message_bar_attachment_revealer_notify_cb);
  gtk_widget_class_bind_template_callback (widget_class, message_bar_mention_activated_cb);
  gtk_widget_class_bind_template_callback (widget_class, message_bar_input_changed_cb);
  gtk_widget_class_bind_template_callback (widget_class, message_bar_send_file_button_clicked_cb);
  gtk_widget_class_bind_template_callback (widget_class, message_bar_send_message_button_clicked_cb);
  gtk_widget_class_bind_template_callback (widget_class, message_bar_record_button_clicked_cb);
  gtk_widget_class_bind_template_callback (widget_class, message_bar_discard_voice_button_clicked_cb);
  gtk_widget_class_bind_template_callback (widget_class, message_bar_send_voice_button_clicked_cb);
  gtk_widget_class_bind_template_callback (widget_class, message_bar_text_view_preddit_changed_cb);
  gtk_widget_class_bind_template_callback (widget_class, message_bar_text_buffer_clipboard_paste_done_cb);

  gtk_widget_class_install_action (widget_class, "message-bar.activate", NULL, message_bar_activate);

  g_type_ensure (CHATTY_TYPE_ENTRY);
}

static void
attachment_files_changed_cb (ChattyMessageBar *self)
{
  GListModel *files = NULL;
  guint n_items;

  g_assert (CHATTY_IS_MESSAGE_BAR (self));

  if (gtk_widget_in_destruction (GTK_WIDGET (self)))
    return;

  files = chatty_attachments_bar_get_files_list (CHATTY_ATTACHMENTS_BAR (self->attachment_bar));
  n_items = g_list_model_get_n_items (files);
  gtk_revealer_set_reveal_child (GTK_REVEALER (self->attachment_revealer), n_items);
}

static void
chatty_message_bar_init (ChattyMessageBar *self)
{
  GListModel *files = NULL;
  AdwStyleManager *manager;
#ifdef LIBSPELL_ENABLED
  GMenuModel *extra_menu = NULL;
  g_autoptr(SpellingTextBufferAdapter) adapter = NULL;
  const char* const *languages = g_get_language_names ();
#endif

  gtk_widget_init_template (GTK_WIDGET (self));

  /* No colours for how loud it is */
  gtk_level_bar_remove_offset_value (GTK_LEVEL_BAR (self->voice_level), NULL);

  files = chatty_attachments_bar_get_files_list (CHATTY_ATTACHMENTS_BAR (self->attachment_bar));
  g_signal_connect_object (files, "items-changed",
                           G_CALLBACK (attachment_files_changed_cb),
                           self, G_CONNECT_SWAPPED);

#ifdef LIBSPELL_ENABLED
  /* g_get_language_names () picks the most preferred language first */
  self->checker = spelling_checker_new (spelling_provider_get_default (), languages [0]);
  adapter = spelling_text_buffer_adapter_new (GTK_SOURCE_BUFFER (self->message_buffer), self->checker);
  extra_menu = spelling_text_buffer_adapter_get_menu_model (adapter);

  gtk_text_view_set_extra_menu (GTK_TEXT_VIEW (self->message_input), extra_menu);
  gtk_widget_insert_action_group (GTK_WIDGET (self->message_input), "spelling", G_ACTION_GROUP (adapter));

  spelling_text_buffer_adapter_set_enabled (adapter, TRUE);
#endif

  chatty_message_bar_reload_scheme_color (self);
  manager = adw_style_manager_get_default ();
  g_signal_connect_swapped (manager, "notify::dark",
                            G_CALLBACK (notify_color_scheme_changed_cb), self);
  g_signal_connect_swapped (manager, "notify::high-contrast",
                            G_CALLBACK (notify_color_scheme_changed_cb), self);
}

static void
chat_get_draft_cb (GObject      *object,
                   GAsyncResult *result,
                   gpointer      user_data)
{
  ChattyMessageBar *self = CHATTY_MESSAGE_BAR (user_data);
  g_autofree char *draft = NULL;

  draft = chatty_history_get_draft_finish (self->history, result, NULL);

  self->draft_is_loading = TRUE;
  g_object_set (GTK_TEXT_BUFFER (self->message_buffer), "text", draft ? draft : "", NULL);
  self->draft_is_loading = FALSE;
}

void
chatty_message_bar_set_chat (ChattyMessageBar *self,
                             ChattyChat       *chat)
{
  ChattyAccount *account;
  ChattyProtocol protocol;

  g_return_if_fail (CHATTY_IS_MESSAGE_BAR (self));
  g_return_if_fail (!chat || CHATTY_IS_CHAT (chat));

  if (self->chat && chat != self->chat) {
    gtk_button_set_icon_name (GTK_BUTTON (self->send_message_button), "send-symbolic");
    g_signal_handlers_disconnect_by_func (chatty_chat_get_account (self->chat),
                                          chatty_message_account_status_changed_cb,
                                          self);
    g_signal_handlers_disconnect_by_func (self->chat,
                                          chatty_message_chat_encrypt_changed_cb,
                                          self);
    if (chatty_chat_get_users (self->chat))
      g_signal_handlers_disconnect_by_func (chatty_chat_get_users (self->chat),
                                            message_bar_members_changed_cb,
                                            self);
  }

  gtk_widget_set_sensitive (self->message_input, !!chat);

  if (gtk_text_buffer_get_line_count (GTK_TEXT_BUFFER (self->message_buffer)) > 3)
    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (self->scrolled_window),
                                    GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  else
    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (self->scrolled_window),
                                    GTK_POLICY_NEVER, GTK_POLICY_NEVER);

  if (chat) {
    gtk_widget_set_valign (self->message_input, GTK_ALIGN_CENTER);
  } else {
    gtk_widget_set_valign (self->message_input, GTK_ALIGN_FILL);
  }

  if (chat != self->chat) {
    message_bar_drop_recorder (self, TRUE);
    message_bar_update_voice (self);
    gtk_widget_set_visible (self->mention_list, FALSE);
  }

  if (!g_set_object (&self->chat, chat) || !chat)
    return;

  message_bar_update_buttons (self);
  if (chatty_chat_get_users (chat))
    g_signal_connect_object (chatty_chat_get_users (chat), "items-changed",
                             G_CALLBACK (message_bar_members_changed_cb),
                             self, G_CONNECT_SWAPPED);

  protocol = chatty_item_get_protocols (CHATTY_ITEM (chat));
  if (protocol == CHATTY_PROTOCOL_MMS_SMS) {
    gtk_widget_remove_css_class (self->send_message_button, "suggested-action");
    gtk_widget_add_css_class (self->send_message_button, "button_send_green");
  } else {
    gtk_widget_remove_css_class (self->send_message_button, "button_send_green");
    gtk_widget_add_css_class (self->send_message_button, "suggested-action");
  }

  chatty_attachments_bar_reset (CHATTY_ATTACHMENTS_BAR (self->attachment_bar));

  chatty_history_get_draft_async (self->history, self->chat,
                                  chat_get_draft_cb,
                                  g_object_ref (self));

  account = chatty_chat_get_account (chat);
  if (account)
    g_signal_connect_object (account, "notify::status",
                             G_CALLBACK (chatty_message_account_status_changed_cb),
                             self,
                             G_CONNECT_SWAPPED);

  g_signal_connect_object (self->chat, "notify::encrypt",
                           G_CALLBACK (chatty_message_chat_encrypt_changed_cb),
                           self, G_CONNECT_SWAPPED);
  chatty_message_account_status_changed_cb (self);
  chatty_message_chat_encrypt_changed_cb (self);

  gtk_widget_grab_focus (self->message_input);
}

void
chatty_message_bar_set_db (ChattyMessageBar *self,
                           ChattyHistory    *history)
{
  g_return_if_fail (CHATTY_IS_MESSAGE_BAR (self));
  g_return_if_fail (CHATTY_IS_HISTORY (history));
  g_return_if_fail (!self->history);

  g_set_object (&self->history, history);
}

/**
 * chatty_message_bar_add_quote:
 * @self: A #ChattyMessageBar
 * @text: The text of the message to quote
 *
 * Put a quote of @text where the cursor is, for the user to write an answer
 * below. A quote is made of lines that start with ">", which works with
 * every protocol. What @text quotes itself is left out.
 */
void
chatty_message_bar_add_quote (ChattyMessageBar *self,
                              const char       *text)
{
  g_autoptr(GString) quote = NULL;
  g_auto(GStrv) lines = NULL;
  g_autofree char *stripped = NULL;
  GtkTextBuffer *buffer;
  GtkTextIter iter;
  gboolean has_own_text = FALSE, skip_empty = TRUE;

  g_return_if_fail (CHATTY_IS_MESSAGE_BAR (self));

  stripped = g_strstrip (g_strdup (text ? text : ""));
  if (!*stripped)
    return;

  lines = g_strsplit (stripped, "\n", -1);
  for (guint i = 0; lines[i]; i++)
    if (*lines[i] != '>' && *g_strchomp (lines[i]))
      has_own_text = TRUE;

  quote = g_string_new (NULL);
  buffer = GTK_TEXT_BUFFER (self->message_buffer);
  gtk_text_buffer_get_iter_at_mark (buffer, &iter, gtk_text_buffer_get_insert (buffer));
  if (!gtk_text_iter_starts_line (&iter))
    g_string_append_c (quote, '\n');

  for (guint i = 0; lines[i]; i++) {
    if (has_own_text && *lines[i] == '>')
      continue;

    /* The empty lines between an old quote and the answer to it */
    if (skip_empty && !*lines[i])
      continue;

    skip_empty = FALSE;
    g_string_append (quote, *lines[i] ? "> " : ">");
    g_string_append (quote, lines[i]);
    g_string_append_c (quote, '\n');
  }

  gtk_text_buffer_begin_user_action (buffer);
  gtk_text_buffer_insert (buffer, &iter, quote->str, -1);
  gtk_text_buffer_place_cursor (buffer, &iter);
  gtk_text_buffer_end_user_action (buffer);

  gtk_text_view_scroll_mark_onscreen (GTK_TEXT_VIEW (self->message_input),
                                      gtk_text_buffer_get_insert (buffer));
  gtk_widget_grab_focus (self->message_input);
}
