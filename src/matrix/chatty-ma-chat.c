/* chatty-ma-chat.c
 *
 * Copyright 2020 Purism SPC
 *
 * Author(s):
 *   Mohammed Sadiq <sadiq@sadiqpk.org>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-ma-chat"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <glib/gi18n.h>
#define CMATRIX_USE_EXPERIMENTAL_API
#include "cmatrix.h"

#include "chatty-file.h"
#include "chatty-ma-buddy.h"
#include "chatty-mentions.h"
#include "chatty-ma-chat.h"
#include "chatty-log.h"

/**
 * SECTION: chatty-ma-chat
 * @title: ChattyMaChat
 * @short_description: An abstraction over libcmatrix
 * @include: "chatty-ma-chat.h"
 */

struct _ChattyMaChat
{
  ChattyChat           parent_instance;

  char                *room_name;
  char                *room_id;
  GdkPixbuf           *avatar;
  GCancellable        *avatar_cancellable;
  GListStore          *buddy_list;
  /* Who wrote messages without being a member (yet, or anymore).  They
   * aren't in @buddy_list, which has the members in the order of the room */
  GListStore          *sender_list;
  GListStore          *message_list;
  GtkFilterListModel  *filtered_event_list;

  ChattyAccount    *account;
  CmClient         *cm_client;
  CmRoom           *cm_room;

  ChattyItemState visibility_state;
  time_t          last_message_time;
  guint          history_is_loading : 1;

  guint          buddy_typing : 1;

  /* A room without picture of the user and one other person shows the
   * picture of that person */
  ChattyMaBuddy  *other_buddy;
  guint          avatar_loading : 1;
  guint          no_room_avatar : 1;
  guint          members_requested : 1;
  guint          marking_read : 1;
};

G_DEFINE_TYPE (ChattyMaChat, chatty_ma_chat, CHATTY_TYPE_CHAT)

enum {
  OTHER_BUDDY_CHANGED,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

/* Private */
CmStatus cm_room_get_status (CmRoom *self);

static gboolean
ma_chat_filter_event_list (ChattyMessage *message,
                           ChattyMaChat  *self)
{
  g_assert (CHATTY_IS_MESSAGE (message));
  g_assert (CHATTY_IS_MA_CHAT (self));

  return !!chatty_message_get_cm_event (message);
}

static ChattyMaBuddy *
ma_chat_find_cm_user (ChattyMaChat *self,
                      GListModel   *model,
                      CmUser       *user,
                      guint        *index,
                      gboolean      add_if_missing)
{
  guint n_items;

  g_assert (CHATTY_IS_MA_CHAT (self));
  g_assert (G_IS_LIST_MODEL (model));

  n_items = g_list_model_get_n_items (model);

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyMaBuddy) buddy = NULL;

    buddy = g_list_model_get_item (model, i);
    if (chatty_ma_buddy_matches_cm_user (buddy, user)) {
      if (index)
        *index = i;

      return g_steal_pointer (&buddy);
    }
  }

  if (model != G_LIST_MODEL (self->sender_list))
    {
      ChattyMaBuddy *buddy;

      buddy = ma_chat_find_cm_user (self, G_LIST_MODEL (self->sender_list), user, NULL, FALSE);
      if (buddy)
        return buddy;
    }

  if (add_if_missing)
    {
      ChattyMaBuddy *buddy;

      buddy = chatty_ma_buddy_new_with_user (user);
      g_list_store_append (self->sender_list, buddy);

      return buddy;
    }

  return NULL;
}

static void
ma_chat_get_past_events_cb (GObject      *object,
                            GAsyncResult *result,
                            gpointer      user_data)
{
  g_autoptr(ChattyMaChat) self = user_data;
  g_autoptr(GError) error = NULL;
  CmRoom *room = CM_ROOM (object);

  g_assert (CHATTY_IS_MA_CHAT (self));

  cm_room_load_past_events_finish (room, result, &error);

  self->history_is_loading = FALSE;
  g_object_notify (G_OBJECT (self), "loading-history");

  if (error) {
    g_autoptr(GString) str = NULL;

    str = g_string_new (NULL);
    g_string_append (str, "Error getting past events in room");
    chatty_log_anonymize_value (str, cm_room_get_id (room));
    g_string_append_printf (str, ": %s", error->message);

    g_warning ("%s", str->str);

  }
}

static gboolean
chatty_ma_chat_is_im (ChattyChat *chat)
{
  return TRUE;
}

static ChattyChatState
chatty_ma_chat_get_chat_state (ChattyChat *chat)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;

  g_assert (CHATTY_IS_MA_CHAT (self));

  if (cm_room_get_status (self->cm_room) == CM_STATUS_INVITE)
    return CHATTY_CHAT_INVITED;

  return CHATTY_CHAT_JOINED;
}

static gboolean
chatty_ma_chat_has_file_upload (ChattyChat *chat)
{
  return TRUE;
}

static const char *
chatty_ma_chat_get_chat_name (ChattyChat *chat)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;

  g_assert (CHATTY_IS_MA_CHAT (self));

  return self->room_id;
}

static void
chatty_ma_chat_real_past_messages (ChattyChat *chat,
                                   int         count)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;

  g_assert (CHATTY_IS_MA_CHAT (self));
  g_assert (count > 0);

  CHATTY_TRACE (self->room_id, "Loading %d past messages from", count);

  self->history_is_loading = TRUE;
  g_object_notify (G_OBJECT (self), "loading-history");

  cm_room_load_past_events_async (self->cm_room,
                                  ma_chat_get_past_events_cb,
                                  g_object_ref (self));
}

static gboolean
chatty_ma_chat_is_loading_history (ChattyChat *chat)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;

  g_assert (CHATTY_IS_MA_CHAT (self));

  return self->history_is_loading;
}

static GListModel *
chatty_ma_chat_get_messages (ChattyChat *chat)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;

  g_assert (CHATTY_IS_MA_CHAT (self));

  return G_LIST_MODEL (self->filtered_event_list);
}

static ChattyAccount *
chatty_ma_chat_get_account (ChattyChat *chat)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;

  g_assert (CHATTY_IS_MA_CHAT (self));

  return self->account;
}


static ChattyEncryption
chatty_ma_chat_get_encryption (ChattyChat *chat)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;

  g_assert (CHATTY_IS_MA_CHAT (self));

  if (self->cm_room && cm_room_is_encrypted (self->cm_room))
    return CHATTY_ENCRYPTION_ENABLED;

  return CHATTY_ENCRYPTION_DISABLED;
}

static void
ma_chat_set_encryption_cb (GObject      *object,
                           GAsyncResult *result,
                           gpointer      user_data)
{
  ChattyMaChat *self;
  g_autoptr(GTask) task = user_data;
  GError *error = NULL;
  gboolean ret;

  g_assert (G_IS_TASK (task));

  self = g_task_get_source_object (task);
  g_assert (CHATTY_IS_MA_CHAT (self));

  ret = cm_room_enable_encryption_finish (self->cm_room, result, &error);
  CHATTY_DEBUG (self->room_id, "Setting encryption, success: %d, room:", ret);

  if (error) {
    g_warning ("Failed to set encryption: %s", error->message);
    g_task_return_error (task, error);
  } else {
    g_object_notify (G_OBJECT (self), "encrypt");
    g_task_return_boolean (task, ret);
  }
}

static void
chatty_ma_chat_set_encryption_async (ChattyChat          *chat,
                                     gboolean             enable,
                                     GAsyncReadyCallback  callback,
                                     gpointer             user_data)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;
  g_autoptr(GTask) task = NULL;

  g_assert (CHATTY_IS_MA_CHAT (self));
  g_assert (self->cm_client);

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_ma_chat_set_encryption_async);

  if (!enable) {
    g_task_return_new_error (task,
                             G_IO_ERROR,
                             G_IO_ERROR_NOT_SUPPORTED,
                             "Disabling encryption not allowed");
    return;
  }

  CHATTY_DEBUG (self->room_id, "Setting encryption for room:");
  cm_room_enable_encryption_async (self->cm_room, NULL,
                                   ma_chat_set_encryption_cb,
                                   g_steal_pointer (&task));
}

static gboolean
chatty_ma_chat_set_encryption_finish (ChattyChat   *self,
                                      GAsyncResult *result,
                                      GError       **error)
{
  g_assert (CHATTY_IS_CHAT (self));
  g_assert (G_IS_TASK (result));
  g_assert (g_task_get_source_tag (G_TASK (result)) == chatty_ma_chat_set_encryption_async);

  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
ma_chat_accept_invite_cb (GObject      *object,
                          GAsyncResult *result,
                          gpointer      user_data)
{
  ChattyMaChat *self;
  g_autoptr(GTask) task = user_data;
  GError *error = NULL;
  gboolean success;

  self = g_task_get_source_object (task);
  success = cm_room_accept_invite_finish (self->cm_room, result, &error);

  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, success);
}

static void
chatty_ma_chat_accept_invite_async (ChattyChat          *chat,
                                    GAsyncReadyCallback  callback,
                                    gpointer             user_data)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;
  GTask *task;

  g_assert (CHATTY_IS_MA_CHAT (chat));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_ma_chat_accept_invite_async);

  cm_room_accept_invite_async (self->cm_room, NULL,
                               ma_chat_accept_invite_cb,
                               task);
}

static gboolean
chatty_ma_chat_accept_invite_finish (ChattyChat   *self,
                                     GAsyncResult *result,
                                     GError       **error)
{
  g_assert (CHATTY_IS_CHAT (self));
  g_assert (G_IS_TASK (result));
  g_assert (g_task_get_source_tag (G_TASK (result)) == chatty_ma_chat_accept_invite_async);

  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
ma_chat_reject_invite_cb (GObject      *object,
                          GAsyncResult *result,
                          gpointer      user_data)
{
  ChattyMaChat *self;
  g_autoptr(GTask) task = user_data;
  g_autoptr(GError) error = NULL;
  gboolean success;

  self = g_task_get_source_object (task);
  success = cm_room_reject_invite_finish (self->cm_room, result, &error);

  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, success);
}

static void
chatty_ma_chat_reject_invite_async (ChattyChat          *chat,
                                    GAsyncReadyCallback  callback,
                                    gpointer             user_data)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;
  GTask *task;

  g_assert (CHATTY_IS_MA_CHAT (chat));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_ma_chat_reject_invite_async);

  cm_room_reject_invite_async (self->cm_room, NULL,
                               ma_chat_reject_invite_cb,
                               task);
}

static gboolean
chatty_ma_chat_reject_invite_finish (ChattyChat   *self,
                                     GAsyncResult *result,
                                     GError       **error)
{
  g_assert (CHATTY_IS_CHAT (self));
  g_assert (G_IS_TASK (result));
  g_assert (g_task_get_source_tag (G_TASK (result)) == chatty_ma_chat_reject_invite_async);

  return g_task_propagate_boolean (G_TASK (result), error);
}

static const char *
chatty_ma_chat_get_last_message (ChattyChat *chat)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;
  g_autoptr(ChattyMessage) message = NULL;
  GListModel *model;
  guint n_items;

  g_assert (CHATTY_IS_MA_CHAT (self));

  model = G_LIST_MODEL (self->filtered_event_list);
  n_items = g_list_model_get_n_items (model);

  if (n_items == 0)
    return "";

  message = g_list_model_get_item (model, n_items - 1);

  return chatty_message_get_text (message);
}

static guint
chatty_ma_chat_get_unread_count (ChattyChat *chat)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;

  g_assert (CHATTY_IS_MA_CHAT (self));

  return cm_room_get_unread_notification_counts (self->cm_room);
}

static void
chat_set_read_marker_cb (GObject      *object,
                         GAsyncResult *result,
                         gpointer      user_data)
{
  ChattyMaChat *self = user_data;
  g_autoptr(GError) error = NULL;

  g_assert (CHATTY_IS_MA_CHAT (self));

  self->marking_read = FALSE;

  if (cm_room_set_read_marker_finish (self->cm_room, result, &error)) {
    g_signal_emit_by_name (self, "changed", 0);
  } else if (error && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_warning ("Error updating read marker: %s", error->message);
}

static void
chatty_ma_chat_set_unread_count (ChattyChat *chat,
                                 guint       unread_count)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;

  g_assert (CHATTY_IS_MA_CHAT (self));

  if (unread_count == 0 && !self->marking_read) {
    GListModel *model;

    model = cm_room_get_events_list (self->cm_room);

    for (guint i = g_list_model_get_n_items (model); i > 0; i--) {
      g_autoptr(CmEvent) event = NULL;

      event = g_list_model_get_item (model, i - 1);
      /* Messages being sent have no id yet */
      if (!cm_event_get_id (event))
        continue;

      self->marking_read = TRUE;
      cm_room_set_read_marker_async (self->cm_room,
                                     event, event,
                                     chat_set_read_marker_cb, self);
      break;
    }
  }
}

static void
ma_chat_send_message_cb (GObject      *object,
                         GAsyncResult *result,
                         gpointer      user_data)
{
  ChattyMaChat *self;
  g_autoptr(GTask) task = user_data;
  g_autofree char *event_id = NULL;
  ChattyMessage *message;
  g_autoptr(GError) err = NULL;
  gboolean is_file;

  g_assert (G_IS_TASK (task));

  self = g_task_get_source_object (task);
  message = g_task_get_task_data (task);
  g_assert (CHATTY_IS_MA_CHAT (self));
  g_assert (CHATTY_IS_MESSAGE (message));

  is_file = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (task), "is-file"));

  if (is_file)
    event_id = cm_room_send_file_finish (self->cm_room, result, &err);
  else
    event_id = cm_room_send_text_finish (self->cm_room, result, &err);

  /* We add only failed to send messages.  If sending succeeded,
   * we shall get the same via the /sync responses */
  if (event_id) {
    chatty_message_set_status (message, CHATTY_STATUS_SENT, 0);
  } else {
    g_debug ("Failed to send: %s", err->message);
    chatty_message_set_status (message, CHATTY_STATUS_SENDING_FAILED, 0);
  }

  /* Inovke callback passed to chatty_ma_chat_send_message_async */
  g_task_return_pointer (task, NULL, NULL);
}

static void
chatty_ma_chat_send_message_async (ChattyChat          *chat,
                                   ChattyMessage       *message,
                                   GAsyncReadyCallback  callback,
                                   gpointer             user_data)
{
  ChattyMaChat *self = CHATTY_MA_CHAT (chat);
  g_autoptr (GTask) task = NULL;
  const char *event_id;
  GList *files = NULL;
  GFile *file = NULL;

  g_assert (CHATTY_IS_MA_CHAT (self));
  g_assert (CHATTY_IS_MESSAGE (message));

  chatty_message_set_status (message, CHATTY_STATUS_SENDING, 0);

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_ma_chat_send_message_async);
  g_task_set_task_data (task, g_object_ref (message), g_object_unref);
  g_list_store_append (self->message_list, message);

  files = chatty_message_get_files (message);

  if (files && files->data && chatty_file_get_path (files->data))
    file = g_file_new_for_path (chatty_file_get_path (files->data));

  if (file) {
    g_object_set_data (G_OBJECT (task), "is-file", GINT_TO_POINTER (TRUE));
    if (chatty_file_get_waveform (files->data)) {
      GArray *waveform = chatty_file_get_waveform (files->data);

      event_id = cm_room_send_voice_async (self->cm_room, file,
                                           chatty_file_get_duration (files->data),
                                           (guint16 *)waveform->data, waveform->len,
                                           NULL,
                                           ma_chat_send_message_cb, g_steal_pointer (&task));
    } else {
      event_id = cm_room_send_file_async (self->cm_room, file, NULL,
                                          NULL, NULL, NULL,
                                          ma_chat_send_message_cb, g_steal_pointer (&task));
    }
  } else {
    g_auto(GStrv) user_ids = NULL;
    g_autofree char *html = NULL;

    user_ids = chatty_mentions_parse (G_LIST_MODEL (self->buddy_list),
                                      chatty_message_get_text (message), &html);
    event_id = cm_room_send_mentions_async (self->cm_room,
                                            chatty_message_get_text (message),
                                            html, (const char * const *)user_ids,
                                            NULL,
                                            ma_chat_send_message_cb, g_steal_pointer (&task));
  }
  g_object_set_data_full (G_OBJECT (message), "event-id", g_strdup (event_id), g_free);
}

static gboolean
chatty_ma_chat_send_message_finish (ChattyChat    *self,
                                    GAsyncResult  *result,
                                    GError       **error)
{
  g_assert (CHATTY_IS_CHAT (self));
  g_assert (G_IS_TASK (result));
  g_assert (g_task_get_source_tag (G_TASK (result)) == chatty_ma_chat_send_message_async);

  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
ma_chat_download_cb (GObject      *object,
                     GAsyncResult *result,
                     gpointer      user_data)
{
  ChattyMaChat *self;
  g_autoptr(GTask) task = user_data;
  g_autoptr(GInputStream) istream = NULL;
  GError *error = NULL;

  g_assert (G_IS_TASK (task));

  self = g_task_get_source_object (task);
  g_assert (CHATTY_IS_MA_CHAT (self));

  istream = chatty_file_get_stream_finish (CHATTY_FILE (object), result, &error);
}

static void
ma_chat_delete_message_cb (GObject      *object,
                           GAsyncResult *result,
                           gpointer      user_data)
{
  ChattyMaChat *self;
  g_autoptr(GTask) task = user_data;
  g_autoptr(GError) error = NULL;
  g_autofree char *redaction_id = NULL;

  self = g_task_get_source_object (task);
  redaction_id = cm_room_redact_event_finish (self->cm_room, result, &error);

  if (error)
    g_task_return_error (task, g_steal_pointer (&error));
  else
    g_task_return_boolean (task, TRUE);
}

static void
chatty_ma_chat_delete_message_async (ChattyChat          *chat,
                                     ChattyMessage       *message,
                                     GAsyncReadyCallback  callback,
                                     gpointer             user_data)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;
  g_autoptr(GTask) task = NULL;
  CmEvent *event;

  g_assert (CHATTY_IS_MA_CHAT (self));
  g_assert (CHATTY_IS_MESSAGE (message));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_ma_chat_delete_message_async);

  event = chatty_message_get_cm_event (message);
  if (!event) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                             "Message has no matrix event");
    return;
  }

  cm_room_redact_event_async (self->cm_room, event, NULL, NULL,
                              ma_chat_delete_message_cb,
                              g_steal_pointer (&task));
}

static void
ma_chat_edit_message_cb (GObject      *object,
                         GAsyncResult *result,
                         gpointer      user_data)
{
  g_autoptr(GTask) task = user_data;
  g_autofree char *edit_id = NULL;
  GError *error = NULL;

  edit_id = cm_room_edit_message_finish (CM_ROOM (object), result, &error);

  /* The text changes when the edit arrives via /sync */
  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

static void
chatty_ma_chat_edit_message_async (ChattyChat          *chat,
                                   ChattyMessage       *message,
                                   const char          *text,
                                   GAsyncReadyCallback  callback,
                                   gpointer             user_data)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;
  g_autoptr(GTask) task = NULL;
  g_auto(GStrv) user_ids = NULL;
  g_autofree char *html = NULL;
  CmEvent *event;

  g_assert (CHATTY_IS_MA_CHAT (self));
  g_assert (CHATTY_IS_MESSAGE (message));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_ma_chat_edit_message_async);

  event = chatty_message_get_cm_event (message);
  if (!event || !CM_IS_ROOM_MESSAGE_EVENT (event)) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                             "Message has no matrix event");
    return;
  }

  user_ids = chatty_mentions_parse (G_LIST_MODEL (self->buddy_list), text, &html);
  cm_room_edit_message_async (self->cm_room, event, text,
                              html, (const char * const *)user_ids, NULL,
                              ma_chat_edit_message_cb,
                              g_steal_pointer (&task));
}

static gboolean
chatty_ma_chat_edit_message_finish (ChattyChat    *self,
                                    GAsyncResult  *result,
                                    GError       **error)
{
  g_assert (CHATTY_IS_CHAT (self));
  g_assert (G_IS_TASK (result));
  g_assert (g_task_get_source_tag (G_TASK (result)) == chatty_ma_chat_edit_message_async);

  return g_task_propagate_boolean (G_TASK (result), error);
}

static gboolean
chatty_ma_chat_delete_message_finish (ChattyChat    *self,
                                      GAsyncResult  *result,
                                      GError       **error)
{
  g_assert (CHATTY_IS_CHAT (self));
  g_assert (G_IS_TASK (result));
  g_assert (g_task_get_source_tag (G_TASK (result)) == chatty_ma_chat_delete_message_async);

  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
chatty_ma_chat_get_files_async (ChattyChat          *chat,
                                ChattyMessage       *message,
                                GAsyncReadyCallback  callback,
                                gpointer             user_data)
{
  g_autoptr(GTask) task = NULL;
  ChattyMaChat *self = CHATTY_MA_CHAT (chat);
  GList *files;

  g_assert (CHATTY_IS_MESSAGE (message));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_ma_chat_get_files_async);
  g_object_set_data_full (G_OBJECT (task), "message", g_object_ref (message), g_object_unref);

  files = chatty_message_get_files (message);
  if (!files || !files->data)
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED,
                               "No file found in message");
      return;
    }


  if (chatty_file_get_status (files->data) != CHATTY_FILE_UNKNOWN)
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED,
                               "File URL missing or invalid file state");
      return;
    }

  chatty_file_get_stream_async (files->data, NULL,
                                ma_chat_download_cb,
                                g_steal_pointer (&task));
}

static gboolean
chatty_ma_chat_get_files_finish (ChattyChat    *self,
                                 GAsyncResult  *result,
                                 GError       **error)
{
  g_assert (CHATTY_IS_CHAT (self));
  g_assert (G_IS_TASK (result));
  g_assert (g_task_get_source_tag (G_TASK (result)) == chatty_ma_chat_get_files_async);

  return g_task_propagate_boolean (G_TASK (result), error);
}

static gboolean
chatty_ma_chat_get_buddy_typing (ChattyChat *chat)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;

  g_assert (CHATTY_IS_MA_CHAT (self));

  return self->buddy_typing;
}

static void
chatty_ma_chat_set_typing (ChattyChat *chat,
                           gboolean    is_typing)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;

  g_assert (CHATTY_IS_MA_CHAT (self));

  cm_room_set_typing_notice_async (self->cm_room, is_typing, NULL, NULL, NULL);
}

static const char *
chatty_ma_chat_get_name (ChattyItem *item)
{
  ChattyMaChat *self = (ChattyMaChat *)item;
  const char *name;

  g_assert (CHATTY_IS_MA_CHAT (self));

  name = cm_room_get_name (self->cm_room);

  if (name && cm_room_get_past_name (self->cm_room)) {
    g_free (self->room_name);
    self->room_name = g_strdup_printf ("%s (was %s)", name,
                                       cm_room_get_past_name (self->cm_room));
  }

  if (self->room_name)
    return self->room_name;

  if (name && *name)
    return name;

  if (self->room_id)
    return self->room_id;

  return "";
}

static const char *
chatty_ma_chat_get_username (ChattyItem *item)
{
  ChattyMaChat *self = (ChattyMaChat *)item;

  g_assert (CHATTY_IS_MA_CHAT (self));

  return cm_client_get_user_id (self->cm_client);
}

static ChattyItemState
chatty_ma_chat_get_state (ChattyItem *item)
{
  ChattyMaChat *self = (ChattyMaChat *)item;

  g_assert (CHATTY_IS_MA_CHAT (self));

  return self->visibility_state;
}

static void
chatty_ma_chat_set_state (ChattyItem      *item,
                          ChattyItemState  state)
{
  ChattyMaChat *self = (ChattyMaChat *)item;

  g_assert (CHATTY_IS_MA_CHAT (self));

  self->visibility_state = state;
}

static ChattyProtocol
chatty_ma_chat_get_protocols (ChattyItem *item)
{
  return CHATTY_PROTOCOL_MATRIX;
}

static GListModel *
chatty_ma_chat_get_users (ChattyChat *chat)
{
  ChattyMaChat *self = (ChattyMaChat *)chat;

  g_assert (CHATTY_IS_MA_CHAT (self));

  return G_LIST_MODEL (self->buddy_list);
}

static void
ma_chat_other_avatar_changed_cb (ChattyMaChat *self)
{
  g_assert (CHATTY_IS_MA_CHAT (self));

  if (!self->avatar && self->no_room_avatar)
    g_signal_emit_by_name (self, "avatar-changed", 0);
}

/* Who to take the picture from, if anybody */
static void
ma_chat_update_other_buddy (ChattyMaChat *self)
{
  g_autoptr(ChattyMaBuddy) other = NULL;
  GListModel *buddies;

  g_assert (CHATTY_IS_MA_CHAT (self));

  buddies = G_LIST_MODEL (self->buddy_list);

  /* Only if it's the user and one other person: in a group nobody stands
   * for the room */
  if (self->cm_client && g_list_model_get_n_items (buddies) == 2) {
    const char *own_id = cm_client_get_user_id (self->cm_client);
    guint n_others = 0;

    for (guint i = 0; i < 2; i++) {
      g_autoptr(ChattyMaBuddy) buddy = g_list_model_get_item (buddies, i);

      if (g_strcmp0 (chatty_item_get_username (CHATTY_ITEM (buddy)), own_id) != 0) {
        g_set_object (&other, buddy);
        n_others++;
      }
    }

    if (n_others != 1)
      g_clear_object (&other);
  }

  if (other == self->other_buddy)
    return;

  if (self->other_buddy)
    g_signal_handlers_disconnect_by_func (self->other_buddy,
                                          ma_chat_other_avatar_changed_cb, self);

  g_set_object (&self->other_buddy, other);

  if (self->other_buddy)
    g_signal_connect_object (self->other_buddy, "avatar-changed",
                             G_CALLBACK (ma_chat_other_avatar_changed_cb),
                             self, G_CONNECT_SWAPPED);

  ma_chat_other_avatar_changed_cb (self);
  g_signal_emit (self, signals[OTHER_BUDDY_CHANGED], 0);
}

static void
ma_chat_get_avatar_cb (GObject      *object,
                       GAsyncResult *result,
                       gpointer      user_data)
{
  g_autoptr(ChattyMaChat) self = user_data;
  g_autoptr(GInputStream) stream = NULL;
  g_autoptr(GError) error = NULL;

  self->avatar_loading = FALSE;

  if (self->avatar)
    return;

  stream = cm_room_get_avatar_finish (self->cm_room, result, &error);

  if (error)
    return;

  /* The room has no picture of its own, take the one of the other person
   * if it's a chat of two */
  if (!stream) {
    gboolean changed = !self->no_room_avatar;

    self->no_room_avatar = TRUE;
    chatty_ma_chat_load_members (self);

    if (changed && self->other_buddy)
      g_signal_emit_by_name (self, "avatar-changed", 0);
    return;
  }

  self->avatar = gdk_pixbuf_new_from_stream_at_scale (stream, 192, -1, TRUE, NULL, &error);
  if (self->avatar) {
    self->no_room_avatar = FALSE;
    g_signal_emit_by_name (self, "avatar-changed", 0);
  } else {
    CHATTY_WARNING (chatty_ma_chat_get_chat_name (CHATTY_CHAT (self)),
                    "Could not get avatar '%s' for matrix chat:",
                    error->message);
  }
}

static GdkPixbuf *
chatty_ma_chat_get_avatar (ChattyItem *item)
{
  ChattyMaChat *self = (ChattyMaChat *)item;

  g_assert (CHATTY_IS_MA_CHAT (self));

  if (self->avatar)
    return self->avatar;

  /* Also if the room had no picture the last time: it may have one by
   * now, and nothing tells when the room learns about it */
  if (!self->avatar_loading) {
    self->avatar_loading = TRUE;
    cm_room_get_avatar_async (self->cm_room, NULL,
                              ma_chat_get_avatar_cb,
                              g_object_ref (self));
  }

  if (self->no_room_avatar && self->other_buddy)
    return chatty_item_get_avatar (CHATTY_ITEM (self->other_buddy));

  return NULL;
}

static void
chatty_ma_chat_finalize (GObject *object)
{
  ChattyMaChat *self = (ChattyMaChat *)object;

  g_list_store_remove_all (self->message_list);
  g_list_store_remove_all (self->buddy_list);
  g_list_store_remove_all (self->sender_list);
  g_clear_object (&self->message_list);
  g_clear_object (&self->buddy_list);
  g_clear_object (&self->sender_list);
  g_clear_object (&self->avatar);
  g_clear_object (&self->other_buddy);

  g_free (self->room_name);
  g_free (self->room_id);

  G_OBJECT_CLASS (chatty_ma_chat_parent_class)->finalize (object);
}

static void
chatty_ma_chat_class_init (ChattyMaChatClass *klass)
{
  GObjectClass *object_class  = G_OBJECT_CLASS (klass);
  ChattyItemClass *item_class = CHATTY_ITEM_CLASS (klass);
  ChattyChatClass *chat_class = CHATTY_CHAT_CLASS (klass);

  object_class->finalize = chatty_ma_chat_finalize;

  item_class->get_name = chatty_ma_chat_get_name;
  item_class->get_username = chatty_ma_chat_get_username;
  item_class->get_state = chatty_ma_chat_get_state;
  item_class->set_state = chatty_ma_chat_set_state;
  item_class->get_protocols = chatty_ma_chat_get_protocols;
  item_class->get_avatar = chatty_ma_chat_get_avatar;

  /**
   * ChattyMaChat::other-buddy-changed:
   * @self: A #ChattyMaChat
   *
   * Emitted when chatty_ma_chat_get_other_buddy() changed: the
   * chat became one of the user and one other person, or it's
   * no longer one.
   */
  signals[OTHER_BUDDY_CHANGED] =
    g_signal_new ("other-buddy-changed",
                  G_TYPE_FROM_CLASS (klass),
                  G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL,
                  G_TYPE_NONE, 0);

  chat_class->is_im = chatty_ma_chat_is_im;
  chat_class->get_chat_state = chatty_ma_chat_get_chat_state;
  chat_class->has_file_upload = chatty_ma_chat_has_file_upload;
  chat_class->get_chat_name = chatty_ma_chat_get_chat_name;
  chat_class->load_past_messages = chatty_ma_chat_real_past_messages;
  chat_class->is_loading_history = chatty_ma_chat_is_loading_history;
  chat_class->get_messages = chatty_ma_chat_get_messages;
  chat_class->get_account  = chatty_ma_chat_get_account;
  chat_class->get_users = chatty_ma_chat_get_users;
  chat_class->get_encryption = chatty_ma_chat_get_encryption;
  chat_class->set_encryption_async = chatty_ma_chat_set_encryption_async;
  chat_class->set_encryption_finish = chatty_ma_chat_set_encryption_finish;
  chat_class->accept_invite_async = chatty_ma_chat_accept_invite_async;
  chat_class->accept_invite_finish = chatty_ma_chat_accept_invite_finish;
  chat_class->reject_invite_async = chatty_ma_chat_reject_invite_async;
  chat_class->reject_invite_finish = chatty_ma_chat_reject_invite_finish;
  chat_class->get_last_message = chatty_ma_chat_get_last_message;
  chat_class->get_unread_count = chatty_ma_chat_get_unread_count;
  chat_class->set_unread_count = chatty_ma_chat_set_unread_count;
  chat_class->send_message_async = chatty_ma_chat_send_message_async;
  chat_class->send_message_finish = chatty_ma_chat_send_message_finish;
  chat_class->edit_message_async = chatty_ma_chat_edit_message_async;
  chat_class->edit_message_finish = chatty_ma_chat_edit_message_finish;
  chat_class->delete_message_async = chatty_ma_chat_delete_message_async;
  chat_class->delete_message_finish = chatty_ma_chat_delete_message_finish;
  chat_class->get_files_async = chatty_ma_chat_get_files_async;
  chat_class->get_files_finish = chatty_ma_chat_get_files_finish;
  chat_class->get_buddy_typing = chatty_ma_chat_get_buddy_typing;
  chat_class->set_typing = chatty_ma_chat_set_typing;
}

static void
chatty_ma_chat_init (ChattyMaChat *self)
{
  GtkCustomFilter *filter;

  self->message_list = g_list_store_new (CHATTY_TYPE_MESSAGE);

  filter = gtk_custom_filter_new ((GtkCustomFilterFunc)ma_chat_filter_event_list,
                                  g_object_ref (self),
                                  g_object_unref);
  self->filtered_event_list = gtk_filter_list_model_new (g_object_ref (G_LIST_MODEL (self->message_list)),
                                                         GTK_FILTER (filter));
  self->buddy_list = g_list_store_new (CHATTY_TYPE_MA_BUDDY);
  self->sender_list = g_list_store_new (CHATTY_TYPE_MA_BUDDY);
}

static void
ma_chat_name_changed_cb (ChattyMaChat *self)
{
  g_assert (CHATTY_IS_MA_CHAT (self));

  /* The room may have a picture now, or none anymore: ask again */
  g_clear_object (&self->avatar);
  self->no_room_avatar = FALSE;
  g_object_notify (G_OBJECT (self), "name");
  g_signal_emit_by_name (self, "avatar-changed", 0);
}

static void
ma_chat_encryption_changed_cb (ChattyMaChat *self)
{
  g_assert (CHATTY_IS_MA_CHAT (self));

  g_object_notify (G_OBJECT (self), "encrypt");
}


static void
ma_unread_count_changed_cb (ChattyMaChat *self)
{
  g_assert (CHATTY_IS_MA_CHAT (self));

  g_signal_emit_by_name (self, "changed", 0);
}


static void
joined_members_changed_cb (ChattyMaChat *self,
                           guint         position,
                           guint         removed,
                           guint         added,
                           GListModel   *model)
{
  g_autoptr(GPtrArray) items = NULL;

  g_assert (CHATTY_IS_CHAT (self));
  g_assert (G_IS_LIST_MODEL (model));

  for (guint i = position; i < position + added; i++)
    {
      g_autoptr(CmUser) user = NULL;
      ChattyMaBuddy *buddy;
      guint index = 0;

      if (!items)
        items = g_ptr_array_new_with_free_func (g_object_unref);

      user = g_list_model_get_item (model, i);
      /* The same one as for the messages they wrote before */
      buddy = ma_chat_find_cm_user (self, G_LIST_MODEL (self->sender_list), user, &index, FALSE);
      if (buddy)
        g_list_store_remove (self->sender_list, index);
      else
        buddy = chatty_ma_buddy_new_with_user (user);
      g_ptr_array_add (items, buddy);
    }

  g_list_store_splice (self->buddy_list, position, removed,
                       items ? items->pdata : NULL, added);

  ma_chat_update_other_buddy (self);
}

static void
events_list_changed_cb (ChattyMaChat *self,
                        guint         position,
                        guint         removed,
                        guint         added,
                        GListModel   *model)
{
  g_autoptr(GPtrArray) items = NULL;
  time_t last_message_time;

  g_assert (CHATTY_IS_CHAT (self));
  g_assert (G_IS_LIST_MODEL (model));

  for (guint i = position; i < position + added; i++)
    {
      g_autoptr(CmEvent) event = NULL;
      ChattyMessage *message;

      if (!items)
        items = g_ptr_array_new_with_free_func (g_object_unref);

      event = g_list_model_get_item (model, i);

      if (CM_IS_ROOM_MESSAGE_EVENT (event) &&
          cm_room_message_event_is_edit (CM_ROOM_MESSAGE_EVENT (event))) {
        /* Changes another message, there is nothing to show */
        message = g_object_new (CHATTY_TYPE_MESSAGE, NULL);
      } else if (CM_IS_ROOM_MESSAGE_EVENT (event) ||
                 cm_event_is_encrypted (event)) {
        g_autoptr(ChattyMaBuddy) user = NULL;

        user = ma_chat_find_cm_user (self, G_LIST_MODEL (self->buddy_list),
                                     cm_event_get_sender (event), NULL, TRUE);
        message = chatty_message_new_from_event (CHATTY_ITEM (user), event);
      } else {
        message = g_object_new (CHATTY_TYPE_MESSAGE, NULL);
      }

      g_object_set_data_full (G_OBJECT (message), "cm-event", g_object_ref (event), g_object_unref);
      g_ptr_array_add (items, message);
    }

  g_list_store_splice (self->message_list, position, removed,
                       items ? items->pdata : NULL, added);

  /* todo: Keep track of unread messages instead of
   * blindly notifying about the last message
   */
  if (chatty_chat_get_unread_count (CHATTY_CHAT (self)))
    chatty_chat_show_notification (CHATTY_CHAT (self), NULL);
  g_signal_emit_by_name (self, "changed", 0);

  last_message_time = chatty_chat_get_last_msg_time (CHATTY_CHAT (self));
  if (last_message_time != self->last_message_time) {
    self->last_message_time = last_message_time;
    g_object_notify (G_OBJECT (self), "last-message-time");
  }
}

ChattyMaChat *
chatty_ma_chat_new_with_room (CmRoom *room)
{
  ChattyMaChat *self;
  GListModel *members, *events;

  g_return_val_if_fail (CM_IS_ROOM (room), NULL);

  self = g_object_new (CHATTY_TYPE_MA_CHAT, NULL);
  self->room_id = g_strdup (cm_room_get_id (room));
  self->cm_room = g_object_ref (room);
  g_signal_connect_object (room, "notify::name",
                           G_CALLBACK (ma_chat_name_changed_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (room, "notify::encrypted",
                           G_CALLBACK (ma_chat_encryption_changed_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (room, "notify::unread-count",
                           G_CALLBACK (ma_unread_count_changed_cb),
                           self, G_CONNECT_SWAPPED);

  members = cm_room_get_joined_members (room);
  g_signal_connect_object (members, "items-changed",
                           G_CALLBACK (joined_members_changed_cb),
                           self, G_CONNECT_SWAPPED);
  joined_members_changed_cb (self, 0, 0,
                             g_list_model_get_n_items (members),
                             members);

  events = cm_room_get_events_list (room);
  g_signal_connect_object (events, "items-changed",
                           G_CALLBACK (events_list_changed_cb),
                           self, G_CONNECT_SWAPPED);
  events_list_changed_cb (self, 0, 0,
                          g_list_model_get_n_items (events),
                          events);

  return self;
}

CmRoom *
chatty_ma_chat_get_cm_room (ChattyMaChat *self)
{
  g_return_val_if_fail (CHATTY_IS_MA_CHAT (self), FALSE);

  return self->cm_room;
}

gboolean
chatty_ma_chat_can_set_encryption (ChattyMaChat *self)
{
  g_return_val_if_fail (CHATTY_IS_MA_CHAT (self), FALSE);

  if (!self->cm_room)
    return FALSE;

  return cm_room_self_has_power_for_event (self->cm_room, CM_M_ROOM_ENCRYPTION);
}

/**
 * chatty_ma_chat_set_data:
 * @self: a #ChattyMaChat
 * @account: A #ChattyMaAccount
 * @client: A #CmClient
 *
 * Use this function to set internal data required
 * to connect to a matrix server.
 */
void
chatty_ma_chat_set_data (ChattyMaChat  *self,
                         ChattyAccount *account,
                         gpointer       client)
{
  g_return_if_fail (CHATTY_IS_MA_CHAT (self));
  g_return_if_fail (CM_IS_CLIENT (client));

  g_set_weak_pointer (&self->account, account);
  g_set_object (&self->cm_client, client);

  /* Who the other one in the chat is depends on who we are */
  ma_chat_update_other_buddy (self);

  /* Only the last event is loaded at start.  If that's an edit there is
   * nothing to show in the chat list without the message it's for. */
  if (g_list_model_get_n_items (G_LIST_MODEL (self->message_list)) &&
      !g_list_model_get_n_items (G_LIST_MODEL (self->filtered_event_list)) &&
      cm_room_get_status (self->cm_room) == CM_STATUS_JOIN)
    chatty_chat_load_past_messages (CHATTY_CHAT (self), 20);
}

/**
 * chatty_ma_chat_has_unread_messages:
 * @self: A #ChattyMaChat
 *
 * Whether there are messages the user didn't read, including those the user
 * doesn't want to be notified about.  chatty_chat_get_unread_count() is 0 if
 * there are only such messages.
 *
 * Returns: %TRUE if there are unread messages
 */
gboolean
chatty_ma_chat_has_unread_messages (ChattyMaChat *self)
{
  g_return_val_if_fail (CHATTY_IS_MA_CHAT (self), FALSE);

  return cm_room_has_unread_messages (self->cm_room);
}

/**
 * chatty_ma_chat_get_other_buddy:
 * @self: A #ChattyMaChat
 *
 * Returns: (transfer none) (nullable): The other person if @self is
 * a chat of the user and one other person, as far as the members of
 * the chat are known.  See chatty_ma_chat_load_members().
 */
ChattyItem *
chatty_ma_chat_get_other_buddy (ChattyMaChat *self)
{
  g_return_val_if_fail (CHATTY_IS_MA_CHAT (self), NULL);

  return self->other_buddy ? CHATTY_ITEM (self->other_buddy) : NULL;
}

/**
 * chatty_ma_chat_load_members:
 * @self: A #ChattyMaChat
 *
 * Ask the server who is in the chat, once.  The members
 * aren't known until somebody asks for them.
 */
void
chatty_ma_chat_load_members (ChattyMaChat *self)
{
  g_return_if_fail (CHATTY_IS_MA_CHAT (self));

  if (self->members_requested ||
      cm_room_get_status (self->cm_room) != CM_STATUS_JOIN)
    return;

  self->members_requested = TRUE;
  cm_room_load_joined_members_async (self->cm_room, NULL, NULL, NULL);
}

gboolean
chatty_ma_chat_matches_id (ChattyMaChat *self,
                           const char   *room_id)
{
  g_return_val_if_fail (CHATTY_IS_MA_CHAT (self), FALSE);

  if (!self->room_id)
    return FALSE;

  return g_strcmp0 (self->room_id, room_id) == 0;
}

const char *
chatty_ma_chat_get_topic (ChattyMaChat  *self)
{
  g_return_val_if_fail (CHATTY_IS_MA_CHAT (self), NULL);

  return cm_room_get_topic (self->cm_room);
}

const char *
chatty_ma_chat_get_room_version (ChattyMaChat *self)
{
  g_return_val_if_fail (CHATTY_IS_MA_CHAT (self), NULL);

  return cm_room_get_room_version (self->cm_room);
}
