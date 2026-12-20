/* chatty-xmpp-chat.c
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-xmpp-chat"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <glib/gi18n.h>
#include <gtk/gtk.h>

#include "chatty-application.h"
#include "chatty-file.h"
#include "chatty-xmpp-account.h"
#include "chatty-xmpp-buddy.h"
#include "chatty-xmpp-chat.h"
#include "chatty-log.h"

/**
 * SECTION: chatty-xmpp-chat
 * @title: ChattyXmppChat
 * @short_description: An XMPP chat with a contact or a group chat
 *
 * Wraps a #ChattyDinoConversation of the glue code to libdino
 * which keeps the history and does the sending and receiving.
 */

struct _ChattyXmppChat
{
  ChattyChat              parent_instance;

  ChattyDinoConversation *conversation;
  /* Not owned, the account owns the chat */
  ChattyAccount          *account;

  /* The address of the contact or the group chat */
  char                   *chat_id;
  char                   *name;
  char                   *topic;

  GListStore             *message_list;
  GListStore             *buddy_list;
  /* The senders of the messages by address */
  GHashTable             *buddies;
  /* Has the picture of the contact or the group chat */
  ChattyXmppBuddy        *avatar_buddy;

  ChattyItemState         visibility_state;
  time_t                  last_message_time;
};

G_DEFINE_TYPE (ChattyXmppChat, chatty_xmpp_chat, CHATTY_TYPE_CHAT)

static ChattyMsgStatus
xmpp_chat_get_message_status (ChattyDinoMessage *dino_message)
{
  switch (chatty_dino_message_get_state (dino_message)) {
  case CHATTY_DINO_MESSAGE_STATE_RECEIVED:
    return CHATTY_STATUS_RECEIVED;

  case CHATTY_DINO_MESSAGE_STATE_SENDING:
    return CHATTY_STATUS_SENDING;

  case CHATTY_DINO_MESSAGE_STATE_SENT:
    return CHATTY_STATUS_SENT;

  case CHATTY_DINO_MESSAGE_STATE_DELIVERED:
    return CHATTY_STATUS_DELIVERED;

  case CHATTY_DINO_MESSAGE_STATE_READ:
    return CHATTY_STATUS_READ;

  case CHATTY_DINO_MESSAGE_STATE_FAILED:
    return CHATTY_STATUS_SENDING_FAILED;

  default:
    g_return_val_if_reached (CHATTY_STATUS_UNKNOWN);
  }
}

static void
xmpp_chat_message_state_changed_cb (ChattyMessage     *message,
                                    GParamSpec        *pspec,
                                    ChattyDinoMessage *dino_message)
{
  g_assert (CHATTY_IS_MESSAGE (message));
  g_assert (CHATTY_DINO_IS_MESSAGE (dino_message));

  chatty_message_set_error_text (message, chatty_dino_message_get_error_text (dino_message));
  chatty_message_set_status (message, xmpp_chat_get_message_status (dino_message), 0);
}

/* The sender corrected the message, or it's the one the user can correct now */
static void
xmpp_chat_message_edit_changed_cb (ChattyMessage     *message,
                                   GParamSpec        *pspec,
                                   ChattyDinoMessage *dino_message)
{
  g_assert (CHATTY_IS_MESSAGE (message));
  g_assert (CHATTY_DINO_IS_MESSAGE (dino_message));

  chatty_message_set_can_delete (message, chatty_dino_message_get_can_delete (dino_message));

  if (chatty_dino_message_get_deleted (dino_message)) {
    chatty_message_set_can_edit (message, FALSE);
    chatty_message_set_redacted (message);
    return;
  }

  if (!chatty_dino_message_get_is_file (dino_message))
    chatty_message_set_text (message, chatty_dino_message_get_body (dino_message));
  chatty_message_set_edited (message, chatty_dino_message_get_edited (dino_message));
  chatty_message_set_can_edit (message, chatty_dino_message_get_can_edit (dino_message));
}

static ChattyItem *
xmpp_chat_get_sender (ChattyXmppChat    *self,
                      ChattyDinoMessage *dino_message)
{
  g_autofree char *address = NULL;
  ChattyXmppBuddy *buddy;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  address = chatty_dino_message_get_sender (dino_message);
  buddy = g_hash_table_lookup (self->buddies, address);

  if (!buddy) {
    buddy = chatty_xmpp_buddy_new (address, chatty_dino_message_get_sender_name (dino_message));
    if (self->account)
      chatty_xmpp_buddy_set_dino_account (buddy,
                                          chatty_xmpp_account_get_dino_account (CHATTY_XMPP_ACCOUNT (self->account)));
    g_hash_table_insert (self->buddies, g_steal_pointer (&address), buddy);
  }

  return CHATTY_ITEM (buddy);
}

static ChattyFileStatus
xmpp_chat_get_file_status (ChattyDinoMessage *dino_message)
{
  switch (chatty_dino_message_get_file_state (dino_message)) {
  case CHATTY_DINO_FILE_STATE_COMPLETE:
    return CHATTY_FILE_DOWNLOADED;

  case CHATTY_DINO_FILE_STATE_TRANSFERRING:
    return CHATTY_FILE_DOWNLOADING;

  case CHATTY_DINO_FILE_STATE_FAILED:
    return CHATTY_FILE_ERROR;

  case CHATTY_DINO_FILE_STATE_PENDING:
  case CHATTY_DINO_FILE_STATE_NONE:
  default:
    return CHATTY_FILE_UNKNOWN;
  }
}

/*
 * The file views look files up relative to Chatty's data directory,
 * where libdino stores the files of XMPP chats as well.
 */
static char *
xmpp_chat_get_file_path (ChattyDinoMessage *dino_message)
{
  g_autofree char *path = NULL;
  g_autofree char *data_dir = NULL;

  path = chatty_dino_message_get_file_path (dino_message);

  if (!path)
    return NULL;

  data_dir = g_build_filename (g_get_user_data_dir (), "chatty", G_DIR_SEPARATOR_S, NULL);

  if (g_str_has_prefix (path, data_dir))
    return g_strdup (path + strlen (data_dir));

  g_warning ("File of XMPP chat is outside of the data directory");

  return NULL;
}

static ChattyMsgType
xmpp_chat_get_file_type (const char *mime_type)
{
  if (mime_type && g_str_has_prefix (mime_type, "image/"))
    return CHATTY_MESSAGE_IMAGE;

  if (mime_type && g_str_has_prefix (mime_type, "video/"))
    return CHATTY_MESSAGE_VIDEO;

  if (mime_type && g_str_has_prefix (mime_type, "audio/"))
    return CHATTY_MESSAGE_AUDIO;

  return CHATTY_MESSAGE_FILE;
}

static ChattyMessage *
xmpp_chat_message_new (ChattyXmppChat    *self,
                       ChattyDinoMessage *dino_message)
{
  ChattyMessage *message;
  ChattyItem *sender = NULL;
  g_autofree char *uid = NULL;
  g_autofree char *mime_type = NULL;
  ChattyMsgType type = CHATTY_MESSAGE_TEXT;
  gboolean outgoing, is_file;

  g_assert (CHATTY_IS_XMPP_CHAT (self));
  g_assert (CHATTY_DINO_IS_MESSAGE (dino_message));

  outgoing = chatty_dino_message_get_outgoing (dino_message);
  is_file = chatty_dino_message_get_is_file (dino_message);
  uid = chatty_dino_message_get_uid (dino_message);

  if (!outgoing)
    sender = xmpp_chat_get_sender (self, dino_message);

  if (is_file) {
    mime_type = chatty_dino_message_get_file_mime_type (dino_message);
    type = xmpp_chat_get_file_type (mime_type);
  }

  message = chatty_message_new (sender,
                                chatty_dino_message_get_body (dino_message),
                                uid,
                                chatty_dino_message_get_time (dino_message),
                                type,
                                outgoing ? CHATTY_DIRECTION_OUT : CHATTY_DIRECTION_IN,
                                xmpp_chat_get_message_status (dino_message));
  g_object_set_data_full (G_OBJECT (message), "dino-message",
                          g_object_ref (dino_message), g_object_unref);

  if (is_file) {
    g_autofree char *path = NULL;
    ChattyFile *file;

    path = xmpp_chat_get_file_path (dino_message);
    file = chatty_file_new_full (chatty_dino_message_get_file_name (dino_message),
                                 NULL, path,
                                 mime_type ? mime_type : "application/octet-stream",
                                 MAX (chatty_dino_message_get_file_size (dino_message), 0),
                                 MAX (chatty_dino_message_get_file_width (dino_message), 0),
                                 MAX (chatty_dino_message_get_file_height (dino_message), 0),
                                 0);
    chatty_file_set_status (file, xmpp_chat_get_file_status (dino_message));
    chatty_message_set_files (message, g_list_append (NULL, file));
  }

  chatty_message_set_error_text (message, chatty_dino_message_get_error_text (dino_message));
  chatty_message_set_edited (message, chatty_dino_message_get_edited (dino_message));
  chatty_message_set_can_edit (message, chatty_dino_message_get_can_edit (dino_message));
  chatty_message_set_can_delete (message, chatty_dino_message_get_can_delete (dino_message));
  if (chatty_dino_message_get_deleted (dino_message))
    chatty_message_set_redacted (message);

  /* Text messages can be corrected and deleted */
  if (!is_file) {
    g_signal_connect_object (dino_message, "notify::deleted",
                             G_CALLBACK (xmpp_chat_message_edit_changed_cb),
                             message, G_CONNECT_SWAPPED);
    g_signal_connect_object (dino_message, "notify::can-delete",
                             G_CALLBACK (xmpp_chat_message_edit_changed_cb),
                             message, G_CONNECT_SWAPPED);
    g_signal_connect_object (dino_message, "notify::body",
                             G_CALLBACK (xmpp_chat_message_edit_changed_cb),
                             message, G_CONNECT_SWAPPED);
    g_signal_connect_object (dino_message, "notify::edited",
                             G_CALLBACK (xmpp_chat_message_edit_changed_cb),
                             message, G_CONNECT_SWAPPED);
    g_signal_connect_object (dino_message, "notify::can-edit",
                             G_CALLBACK (xmpp_chat_message_edit_changed_cb),
                             message, G_CONNECT_SWAPPED);
  }

  /* Sent messages change their state as they are delivered and read.
   * Why a message failed may get known after it was marked as failed. */
  if (outgoing) {
    g_signal_connect_object (dino_message, "notify::state",
                             G_CALLBACK (xmpp_chat_message_state_changed_cb),
                             message, G_CONNECT_SWAPPED);
    g_signal_connect_object (dino_message, "notify::error-text",
                             G_CALLBACK (xmpp_chat_message_state_changed_cb),
                             message, G_CONNECT_SWAPPED);
  }

  return message;
}

/* The transfer of a file made progress or the place it's stored at got known */
static void
xmpp_chat_file_changed_cb (ChattyXmppChat    *self,
                           GParamSpec        *pspec,
                           ChattyDinoMessage *dino_message)
{
  GListModel *dino_messages;
  guint position;

  g_assert (CHATTY_IS_XMPP_CHAT (self));
  g_assert (CHATTY_DINO_IS_MESSAGE (dino_message));

  dino_messages = G_LIST_MODEL (chatty_dino_conversation_get_messages (self->conversation));

  /* Both lists have the messages at the same positions */
  if (g_list_store_find (G_LIST_STORE (dino_messages), dino_message, &position) &&
      position < g_list_model_get_n_items (G_LIST_MODEL (self->message_list))) {
    g_autoptr(ChattyMessage) message = NULL;
    g_autofree char *path = NULL;
    GList *files;

    message = g_list_model_get_item (G_LIST_MODEL (self->message_list), position);
    files = chatty_message_get_files (message);
    path = xmpp_chat_get_file_path (dino_message);

    if (files && files->data &&
        g_strcmp0 (chatty_file_get_path (files->data), path) == 0) {
      chatty_file_set_status (files->data, xmpp_chat_get_file_status (dino_message));
    } else {
      /* The path of a file can't be changed, so replace the message */
      g_autoptr(ChattyMessage) new_message = NULL;

      new_message = xmpp_chat_message_new (self, dino_message);
      g_list_store_splice (self->message_list, position, 1, (gpointer *)&new_message, 1);
    }

    g_signal_emit_by_name (self, "changed", 0);
  }
}

static void
xmpp_chat_messages_changed_cb (ChattyXmppChat *self,
                               guint           position,
                               guint           removed,
                               guint           added,
                               GListModel     *model)
{
  g_autoptr(GPtrArray) items = NULL;
  time_t last_message_time;

  g_assert (CHATTY_IS_XMPP_CHAT (self));
  g_assert (G_IS_LIST_MODEL (model));

  for (guint i = position; i < position + added; i++) {
    g_autoptr(ChattyDinoMessage) dino_message = NULL;

    if (!items)
      items = g_ptr_array_new_with_free_func (g_object_unref);

    dino_message = g_list_model_get_item (model, i);
    g_ptr_array_add (items, xmpp_chat_message_new (self, dino_message));

    if (chatty_dino_message_get_is_file (dino_message)) {
      g_signal_connect_object (dino_message, "notify::file-state",
                               G_CALLBACK (xmpp_chat_file_changed_cb),
                               self, G_CONNECT_SWAPPED);
      g_signal_connect_object (dino_message, "notify::file-path",
                               G_CALLBACK (xmpp_chat_file_changed_cb),
                               self, G_CONNECT_SWAPPED);
    }
  }

  g_list_store_splice (self->message_list, position, removed,
                       items ? items->pdata : NULL, added);

  g_signal_emit_by_name (self, "changed", 0);

  /* Loading older messages doesn't change where the chat is sorted */
  last_message_time = chatty_chat_get_last_msg_time (CHATTY_CHAT (self));
  if (last_message_time != self->last_message_time) {
    self->last_message_time = last_message_time;
    g_object_notify (G_OBJECT (self), "last-message-time");
  }
}

static void
xmpp_chat_unread_changed_cb (ChattyXmppChat *self)
{
  g_assert (CHATTY_IS_XMPP_CHAT (self));

  g_signal_emit_by_name (self, "changed", 0);
}

static void
xmpp_chat_typing_changed_cb (ChattyXmppChat *self)
{
  g_assert (CHATTY_IS_XMPP_CHAT (self));

  g_object_notify (G_OBJECT (self), "buddy-typing");
}

static void
xmpp_chat_encrypted_changed_cb (ChattyXmppChat *self)
{
  g_assert (CHATTY_IS_XMPP_CHAT (self));

  g_object_notify (G_OBJECT (self), "encrypt");
}

static void
xmpp_chat_name_changed_cb (ChattyXmppChat *self)
{
  g_assert (CHATTY_IS_XMPP_CHAT (self));

  g_clear_pointer (&self->name, g_free);
  self->name = chatty_dino_conversation_get_name (self->conversation);

  g_object_notify (G_OBJECT (self), "name");
  g_signal_emit_by_name (self, "changed", 0);
}

static void
xmpp_chat_topic_changed_cb (ChattyXmppChat *self)
{
  g_assert (CHATTY_IS_XMPP_CHAT (self));

  g_clear_pointer (&self->topic, g_free);
  self->topic = chatty_dino_conversation_get_topic (self->conversation);

  g_signal_emit_by_name (self, "changed", 0);
}

/* Who is in the group chat right now */
static void
xmpp_chat_members_changed_cb (ChattyXmppChat *self,
                              guint           position,
                              guint           removed,
                              guint           added,
                              GListModel     *model)
{
  g_autoptr(GPtrArray) items = NULL;

  g_assert (CHATTY_IS_XMPP_CHAT (self));
  g_assert (G_IS_LIST_MODEL (model));

  for (guint i = position; i < position + added; i++) {
    g_autoptr(ChattyDinoMember) member = NULL;
    ChattyXmppBuddy *buddy;

    if (!items)
      items = g_ptr_array_new_with_free_func (g_object_unref);

    member = g_list_model_get_item (model, i);
    buddy = chatty_xmpp_buddy_new (chatty_dino_member_get_jid (member),
                                   chatty_dino_member_get_name (member));
    g_object_set_data (G_OBJECT (buddy), "is-self",
                       GINT_TO_POINTER (chatty_dino_member_get_is_self (member)));
    g_object_set_data_full (G_OBJECT (buddy), "real-address",
                            g_strdup (chatty_dino_member_get_real_jid (member)), g_free);
    if (self->account)
      chatty_xmpp_buddy_set_dino_account (buddy,
                                          chatty_xmpp_account_get_dino_account (CHATTY_XMPP_ACCOUNT (self->account)));
    g_ptr_array_add (items, buddy);
  }

  g_list_store_splice (self->buddy_list, position, removed,
                       items ? items->pdata : NULL, added);
}

static void
xmpp_chat_message_notification_cb (ChattyXmppChat *self)
{
  GApplication *app;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  app = g_application_get_default ();

  /* The user is looking at the chat, so the message is read */
  if (CHATTY_IS_APPLICATION (app) &&
      chatty_application_get_active_chat (CHATTY_APPLICATION (app)) == CHATTY_CHAT (self)) {
    chatty_chat_set_unread_count (CHATTY_CHAT (self), 0);
    return;
  }

  chatty_chat_show_notification (CHATTY_CHAT (self), self->name);
}

static void
xmpp_chat_withdraw_notification_cb (ChattyXmppChat *self)
{
  g_assert (CHATTY_IS_XMPP_CHAT (self));

  chatty_chat_withdraw_notification (CHATTY_CHAT (self));
}

static gboolean
chatty_xmpp_chat_is_im (ChattyChat *chat)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  return !chatty_dino_conversation_get_is_groupchat (self->conversation);
}

static const char *
chatty_xmpp_chat_get_chat_name (ChattyChat *chat)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  return self->chat_id;
}

static ChattyAccount *
chatty_xmpp_chat_get_account (ChattyChat *chat)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  return self->account;
}

static GListModel *
chatty_xmpp_chat_get_messages (ChattyChat *chat)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  return G_LIST_MODEL (self->message_list);
}

static GListModel *
chatty_xmpp_chat_get_users (ChattyChat *chat)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  return G_LIST_MODEL (self->buddy_list);
}

static const char *
chatty_xmpp_chat_get_last_message (ChattyChat *chat)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;
  g_autoptr(ChattyMessage) message = NULL;
  GListModel *model;
  guint n_items;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  model = G_LIST_MODEL (self->message_list);
  n_items = g_list_model_get_n_items (model);

  if (n_items == 0)
    return "";

  message = g_list_model_get_item (model, n_items - 1);

  return chatty_message_get_text (message);
}

static gboolean
chatty_xmpp_chat_has_file_upload (ChattyChat *chat)
{
  /* Whether the server takes files is only known some time after
   * connecting.  Most do, and sending tells if this one doesn't. */
  return TRUE;
}

static void
chatty_xmpp_chat_get_files_async (ChattyChat          *chat,
                                  ChattyMessage       *message,
                                  GAsyncReadyCallback  callback,
                                  gpointer             user_data)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;
  g_autoptr(GTask) task = NULL;
  ChattyDinoMessage *dino_message;

  g_assert (CHATTY_IS_XMPP_CHAT (self));
  g_assert (CHATTY_IS_MESSAGE (message));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_chat_get_files_async);

  dino_message = g_object_get_data (G_OBJECT (message), "dino-message");

  if (!dino_message || !chatty_dino_message_get_is_file (dino_message)) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED,
                             "No file found in message");
    return;
  }

  /* The state of the file tells how the download goes */
  chatty_dino_message_download_file (dino_message);
  g_task_return_boolean (task, TRUE);
}

static gboolean
chatty_xmpp_chat_get_files_finish (ChattyChat    *chat,
                                   GAsyncResult  *result,
                                   GError       **error)
{
  g_assert (CHATTY_IS_XMPP_CHAT (chat));
  g_assert (G_IS_TASK (result));

  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
chatty_xmpp_chat_load_past_messages (ChattyChat *chat,
                                     int         count)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));
  g_return_if_fail (count > 0);

  /* The messages show up via xmpp_chat_messages_changed_cb() */
  chatty_dino_conversation_load_older (self->conversation, count);
}

static gboolean
chatty_xmpp_chat_is_loading_history (ChattyChat *chat)
{
  /* The history is loaded from the database right away */
  return FALSE;
}

static guint
chatty_xmpp_chat_get_unread_count (ChattyChat *chat)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  return MAX (chatty_dino_conversation_get_unread_count (self->conversation), 0);
}

static void
chatty_xmpp_chat_set_unread_count (ChattyChat *chat,
                                   guint       unread_count)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  /* libdino counts the unread messages, we only tell when they are read */
  if (unread_count == 0)
    chatty_dino_conversation_mark_read (self->conversation);
}

static void
xmpp_chat_send_file_cb (GObject      *object,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  g_autoptr(GTask) task = user_data;
  GError *error = NULL;

  g_assert (G_IS_TASK (task));

  chatty_dino_conversation_send_file_finish (CHATTY_DINO_CONVERSATION (object), result, &error);

  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

static void
xmpp_chat_send_text_cb (GObject      *object,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  g_autoptr(GTask) task = user_data;
  GError *error = NULL;

  g_assert (G_IS_TASK (task));

  chatty_dino_conversation_send_text_finish (CHATTY_DINO_CONVERSATION (object), result, &error);

  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

static void
chatty_xmpp_chat_send_message_async (ChattyChat          *chat,
                                     ChattyMessage       *message,
                                     GAsyncReadyCallback  callback,
                                     gpointer             user_data)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;
  g_autoptr(GTask) task = NULL;
  const char *text;
  GList *files;

  g_assert (CHATTY_IS_XMPP_CHAT (self));
  g_assert (CHATTY_IS_MESSAGE (message));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_chat_send_message_async);

  files = chatty_message_get_files (message);

  /* Like for Matrix it's either a file or text: the message bar doesn't
   * take text once a file is attached */
  if (files && files->data && chatty_file_get_path (files->data)) {
    g_autoptr(GFile) file = NULL;

    file = g_file_new_for_path (chatty_file_get_path (files->data));
    chatty_dino_conversation_send_file (self->conversation, file,
                                        xmpp_chat_send_file_cb,
                                        g_steal_pointer (&task));
    return;
  }

  text = chatty_message_get_text (message);

  if (!text || !*text) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                             "Can't send an empty message");
    return;
  }

  /* libdino stores the message and sends it, now or when the account is
   * back online.  It shows up in the message list with its own state,
   * so @message isn't needed any further. */
  chatty_dino_conversation_send_text (self->conversation, text,
                                      xmpp_chat_send_text_cb,
                                      g_steal_pointer (&task));
}

static gboolean
chatty_xmpp_chat_send_message_finish (ChattyChat    *chat,
                                      GAsyncResult  *result,
                                      GError       **error)
{
  g_assert (CHATTY_IS_XMPP_CHAT (chat));
  g_assert (G_IS_TASK (result));

  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
chatty_xmpp_chat_delete_message_async (ChattyChat          *chat,
                                       ChattyMessage       *message,
                                       GAsyncReadyCallback  callback,
                                       gpointer             user_data)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;
  g_autoptr(GTask) task = NULL;
  ChattyDinoMessage *dino_message;
  GError *error = NULL;

  g_assert (CHATTY_IS_XMPP_CHAT (self));
  g_assert (CHATTY_IS_MESSAGE (message));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_chat_delete_message_async);

  dino_message = g_object_get_data (G_OBJECT (message), "dino-message");

  if (!dino_message) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                             "The message isn't one of this chat");
    return;
  }

  /* The message follows when libdino removed it */
  chatty_dino_conversation_delete_message (self->conversation, dino_message, &error);

  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

static gboolean
chatty_xmpp_chat_delete_message_finish (ChattyChat    *chat,
                                        GAsyncResult  *result,
                                        GError       **error)
{
  g_assert (CHATTY_IS_XMPP_CHAT (chat));
  g_assert (G_IS_TASK (result));

  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
xmpp_chat_edit_text_cb (GObject      *object,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  g_autoptr(GTask) task = user_data;
  GError *error = NULL;

  g_assert (G_IS_TASK (task));

  chatty_dino_conversation_edit_text_finish (CHATTY_DINO_CONVERSATION (object), result, &error);

  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

static void
chatty_xmpp_chat_edit_message_async (ChattyChat          *chat,
                                     ChattyMessage       *message,
                                     const char          *text,
                                     GAsyncReadyCallback  callback,
                                     gpointer             user_data)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;
  g_autoptr(GTask) task = NULL;
  ChattyDinoMessage *dino_message;

  g_assert (CHATTY_IS_XMPP_CHAT (self));
  g_assert (CHATTY_IS_MESSAGE (message));
  g_assert (text && *text);

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_chat_edit_message_async);

  dino_message = g_object_get_data (G_OBJECT (message), "dino-message");

  if (!dino_message) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                             "The message isn't one of this chat");
    return;
  }

  /* libdino stores the correction and sends it, now or when the account
   * is back online.  The message follows on its own. */
  chatty_dino_conversation_edit_text (self->conversation, dino_message, text,
                                      xmpp_chat_edit_text_cb,
                                      g_steal_pointer (&task));
}

static gboolean
chatty_xmpp_chat_edit_message_finish (ChattyChat    *chat,
                                      GAsyncResult  *result,
                                      GError       **error)
{
  g_assert (CHATTY_IS_XMPP_CHAT (chat));
  g_assert (G_IS_TASK (result));

  return g_task_propagate_boolean (G_TASK (result), error);
}

static ChattyEncryption
chatty_xmpp_chat_get_encryption (ChattyChat *chat)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  if (chatty_dino_conversation_get_encrypted (self->conversation))
    return CHATTY_ENCRYPTION_ENABLED;

  if (chatty_dino_conversation_get_can_encrypt (self->conversation))
    return CHATTY_ENCRYPTION_DISABLED;

  return CHATTY_ENCRYPTION_UNSUPPORTED;
}

static void
chatty_xmpp_chat_set_encryption (ChattyChat *chat,
                                 gboolean    enable)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  chatty_dino_conversation_set_encrypted (self->conversation, !!enable);
}

static void
chatty_xmpp_chat_set_encryption_async (ChattyChat          *chat,
                                       gboolean             enable,
                                       GAsyncReadyCallback  callback,
                                       gpointer             user_data)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;
  g_autoptr(GTask) task = NULL;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_chat_set_encryption_async);

  chatty_dino_conversation_set_encrypted (self->conversation, !!enable);

  if (chatty_dino_conversation_get_encrypted (self->conversation) == !!enable)
    g_task_return_boolean (task, TRUE);
  else
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                             "This chat can't be encrypted");
}

static gboolean
chatty_xmpp_chat_set_encryption_finish (ChattyChat    *chat,
                                        GAsyncResult  *result,
                                        GError       **error)
{
  g_assert (CHATTY_IS_XMPP_CHAT (chat));
  g_assert (G_IS_TASK (result));

  return g_task_propagate_boolean (G_TASK (result), error);
}

static gboolean
chatty_xmpp_chat_get_buddy_typing (ChattyChat *chat)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  return chatty_dino_conversation_get_counterpart_typing (self->conversation);
}

static void
chatty_xmpp_chat_set_typing (ChattyChat *chat,
                             gboolean    is_typing)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  chatty_dino_conversation_set_typing (self->conversation, !!is_typing);
}

static ChattyProtocol
chatty_xmpp_chat_get_protocols (ChattyItem *item)
{
  return CHATTY_PROTOCOL_XMPP;
}

static const char *
chatty_xmpp_chat_get_name (ChattyItem *item)
{
  ChattyXmppChat *self = (ChattyXmppChat *)item;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  if (self->name && *self->name)
    return self->name;

  return self->chat_id;
}

static const char *
chatty_xmpp_chat_get_username (ChattyItem *item)
{
  ChattyXmppChat *self = (ChattyXmppChat *)item;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  if (!self->account)
    return "";

  /* The account the chat belongs to, like the other chat types do */
  return chatty_item_get_username (CHATTY_ITEM (self->account));
}

static ChattyItemState
chatty_xmpp_chat_get_state (ChattyItem *item)
{
  ChattyXmppChat *self = (ChattyXmppChat *)item;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  return self->visibility_state;
}

static void
chatty_xmpp_chat_set_state (ChattyItem      *item,
                            ChattyItemState  state)
{
  ChattyXmppChat *self = (ChattyXmppChat *)item;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  self->visibility_state = state;
}

static const char *
chatty_xmpp_chat_get_topic (ChattyChat *chat)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  return self->topic ? self->topic : "";
}

static void
chatty_xmpp_chat_set_topic (ChattyChat *chat,
                            const char *topic)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;
  g_autoptr(GError) error = NULL;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  /* The topic we show changes if the group chat agrees */
  chatty_dino_conversation_change_topic (self->conversation, topic ? topic : "", &error);

  if (error)
    g_warning ("Failed to set topic: %s", error->message);
}

static void
chatty_xmpp_chat_invite_async (ChattyChat          *chat,
                               const char          *username,
                               const char          *invite_msg,
                               GCancellable        *cancellable,
                               GAsyncReadyCallback  callback,
                               gpointer             user_data)
{
  ChattyXmppChat *self = (ChattyXmppChat *)chat;
  g_autoptr(GTask) task = NULL;
  GError *error = NULL;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  task = g_task_new (self, cancellable, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_chat_invite_async);

  /* The group chat passes the invitation on, without a text */
  chatty_dino_conversation_invite (self->conversation, username, &error);

  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

static gboolean
chatty_xmpp_chat_invite_finish (ChattyChat    *chat,
                                GAsyncResult  *result,
                                GError       **error)
{
  g_assert (CHATTY_IS_XMPP_CHAT (chat));
  g_assert (G_IS_TASK (result));

  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
xmpp_chat_avatar_changed_cb (ChattyXmppChat *self)
{
  g_assert (CHATTY_IS_XMPP_CHAT (self));

  g_signal_emit_by_name (self, "avatar-changed", 0);
}

static GdkPixbuf *
chatty_xmpp_chat_get_avatar (ChattyItem *item)
{
  ChattyXmppChat *self = (ChattyXmppChat *)item;

  g_assert (CHATTY_IS_XMPP_CHAT (self));

  if (!self->avatar_buddy && self->account) {
    self->avatar_buddy = chatty_xmpp_buddy_new (self->chat_id, NULL);
    chatty_xmpp_buddy_set_dino_account (self->avatar_buddy,
                                        chatty_xmpp_account_get_dino_account (CHATTY_XMPP_ACCOUNT (self->account)));
    g_signal_connect_object (self->avatar_buddy, "avatar-changed",
                             G_CALLBACK (xmpp_chat_avatar_changed_cb),
                             self, G_CONNECT_SWAPPED);
  }

  if (!self->avatar_buddy)
    return NULL;

  return chatty_item_get_avatar (CHATTY_ITEM (self->avatar_buddy));
}

static void
chatty_xmpp_chat_finalize (GObject *object)
{
  ChattyXmppChat *self = (ChattyXmppChat *)object;

  g_list_store_remove_all (self->message_list);
  g_list_store_remove_all (self->buddy_list);

  g_clear_object (&self->message_list);
  g_clear_object (&self->buddy_list);
  g_clear_pointer (&self->buddies, g_hash_table_unref);
  g_clear_object (&self->avatar_buddy);
  g_clear_object (&self->conversation);
  g_clear_weak_pointer (&self->account);
  g_clear_pointer (&self->chat_id, g_free);
  g_clear_pointer (&self->name, g_free);
  g_clear_pointer (&self->topic, g_free);

  G_OBJECT_CLASS (chatty_xmpp_chat_parent_class)->finalize (object);
}

static void
chatty_xmpp_chat_class_init (ChattyXmppChatClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  ChattyItemClass *item_class = CHATTY_ITEM_CLASS (klass);
  ChattyChatClass *chat_class = CHATTY_CHAT_CLASS (klass);

  object_class->finalize = chatty_xmpp_chat_finalize;

  item_class->get_protocols = chatty_xmpp_chat_get_protocols;
  item_class->get_name = chatty_xmpp_chat_get_name;
  item_class->get_username = chatty_xmpp_chat_get_username;
  item_class->get_state = chatty_xmpp_chat_get_state;
  item_class->set_state = chatty_xmpp_chat_set_state;
  item_class->get_avatar = chatty_xmpp_chat_get_avatar;

  chat_class->is_im = chatty_xmpp_chat_is_im;
  chat_class->get_chat_name = chatty_xmpp_chat_get_chat_name;
  chat_class->get_account = chatty_xmpp_chat_get_account;
  chat_class->get_messages = chatty_xmpp_chat_get_messages;
  chat_class->get_users = chatty_xmpp_chat_get_users;
  chat_class->get_topic = chatty_xmpp_chat_get_topic;
  chat_class->set_topic = chatty_xmpp_chat_set_topic;
  chat_class->invite_async = chatty_xmpp_chat_invite_async;
  chat_class->invite_finish = chatty_xmpp_chat_invite_finish;
  chat_class->get_last_message = chatty_xmpp_chat_get_last_message;
  chat_class->has_file_upload = chatty_xmpp_chat_has_file_upload;
  chat_class->get_files_async = chatty_xmpp_chat_get_files_async;
  chat_class->get_files_finish = chatty_xmpp_chat_get_files_finish;
  chat_class->load_past_messages = chatty_xmpp_chat_load_past_messages;
  chat_class->is_loading_history = chatty_xmpp_chat_is_loading_history;
  chat_class->get_unread_count = chatty_xmpp_chat_get_unread_count;
  chat_class->set_unread_count = chatty_xmpp_chat_set_unread_count;
  chat_class->send_message_async = chatty_xmpp_chat_send_message_async;
  chat_class->send_message_finish = chatty_xmpp_chat_send_message_finish;
  chat_class->delete_message_async = chatty_xmpp_chat_delete_message_async;
  chat_class->delete_message_finish = chatty_xmpp_chat_delete_message_finish;
  chat_class->edit_message_async = chatty_xmpp_chat_edit_message_async;
  chat_class->edit_message_finish = chatty_xmpp_chat_edit_message_finish;
  chat_class->get_encryption = chatty_xmpp_chat_get_encryption;
  chat_class->set_encryption = chatty_xmpp_chat_set_encryption;
  chat_class->set_encryption_async = chatty_xmpp_chat_set_encryption_async;
  chat_class->set_encryption_finish = chatty_xmpp_chat_set_encryption_finish;
  chat_class->get_buddy_typing = chatty_xmpp_chat_get_buddy_typing;
  chat_class->set_typing = chatty_xmpp_chat_set_typing;
}

static void
chatty_xmpp_chat_init (ChattyXmppChat *self)
{
  self->message_list = g_list_store_new (CHATTY_TYPE_MESSAGE);
  self->buddy_list = g_list_store_new (CHATTY_TYPE_XMPP_BUDDY);
  self->buddies = g_hash_table_new_full (g_str_hash, g_str_equal,
                                         g_free, g_object_unref);
}

/**
 * chatty_xmpp_chat_new:
 * @account: The account the chat belongs to
 * @conversation: A #ChattyDinoConversation
 *
 * Returns: (transfer full): A new #ChattyXmppChat for @conversation.
 */
ChattyXmppChat *
chatty_xmpp_chat_new (ChattyAccount          *account,
                      ChattyDinoConversation *conversation)
{
  ChattyXmppChat *self;
  GListModel *messages, *members;

  g_return_val_if_fail (CHATTY_IS_ACCOUNT (account), NULL);
  g_return_val_if_fail (CHATTY_DINO_IS_CONVERSATION (conversation), NULL);

  self = g_object_new (CHATTY_TYPE_XMPP_CHAT, NULL);
  self->conversation = g_object_ref (conversation);
  g_set_weak_pointer (&self->account, account);
  self->chat_id = chatty_dino_conversation_get_jid (conversation);
  self->name = chatty_dino_conversation_get_name (conversation);

  messages = G_LIST_MODEL (chatty_dino_conversation_get_messages (conversation));
  g_signal_connect_object (messages, "items-changed",
                           G_CALLBACK (xmpp_chat_messages_changed_cb),
                           self, G_CONNECT_SWAPPED);
  xmpp_chat_messages_changed_cb (self, 0, 0, g_list_model_get_n_items (messages), messages);

  g_signal_connect_object (conversation, "notify::unread-count",
                           G_CALLBACK (xmpp_chat_unread_changed_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (conversation, "notify::counterpart-typing",
                           G_CALLBACK (xmpp_chat_typing_changed_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (conversation, "notify::encrypted",
                           G_CALLBACK (xmpp_chat_encrypted_changed_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (conversation, "notify::can-encrypt",
                           G_CALLBACK (xmpp_chat_encrypted_changed_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (conversation, "notify::name",
                           G_CALLBACK (xmpp_chat_name_changed_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (conversation, "notify::topic",
                           G_CALLBACK (xmpp_chat_topic_changed_cb),
                           self, G_CONNECT_SWAPPED);
  self->topic = chatty_dino_conversation_get_topic (conversation);

  members = G_LIST_MODEL (chatty_dino_conversation_get_members (conversation));
  g_signal_connect_object (members, "items-changed",
                           G_CALLBACK (xmpp_chat_members_changed_cb),
                           self, G_CONNECT_SWAPPED);
  xmpp_chat_members_changed_cb (self, 0, 0, g_list_model_get_n_items (members), members);

  g_signal_connect_object (conversation, "message-notification",
                           G_CALLBACK (xmpp_chat_message_notification_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (conversation, "withdraw-notification",
                           G_CALLBACK (xmpp_chat_withdraw_notification_cb),
                           self, G_CONNECT_SWAPPED);

  return self;
}

ChattyDinoConversation *
chatty_xmpp_chat_get_conversation (ChattyXmppChat *self)
{
  g_return_val_if_fail (CHATTY_IS_XMPP_CHAT (self), NULL);

  return self->conversation;
}

/**
 * chatty_xmpp_chat_matches_id:
 * @self: A #ChattyXmppChat
 * @chat_id: The XMPP address of a contact or a group chat
 *
 * Returns: %TRUE if @self is the chat with @chat_id.
 */
gboolean
chatty_xmpp_chat_matches_id (ChattyXmppChat *self,
                             const char     *chat_id)
{
  g_return_val_if_fail (CHATTY_IS_XMPP_CHAT (self), FALSE);

  return g_strcmp0 (self->chat_id, chat_id) == 0;
}

/**
 * chatty_xmpp_chat_get_fingerprints:
 * @self: A #ChattyXmppChat
 *
 * Get the OMEMO fingerprints of the devices the contact
 * currently uses.  The items are #GtkStringObject with the
 * device id set as "device-id" data, like #ChattyFpRow
 * wants them.
 *
 * Returns: (transfer full): A #GListModel
 */
GListModel *
chatty_xmpp_chat_get_fingerprints (ChattyXmppChat *self)
{
  g_autoptr(GListStore) devices = NULL;
  ChattyDinoAccount *dino_account;
  GListStore *fingerprints;
  guint n_items;

  g_return_val_if_fail (CHATTY_IS_XMPP_CHAT (self), NULL);

  fingerprints = g_list_store_new (GTK_TYPE_STRING_OBJECT);
  dino_account = chatty_dino_conversation_get_account (self->conversation);

  if (!dino_account)
    return G_LIST_MODEL (fingerprints);

  devices = chatty_dino_account_get_omemo_devices (dino_account, self->chat_id);
  n_items = g_list_model_get_n_items (G_LIST_MODEL (devices));

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyDinoOmemoDevice) device = NULL;
    g_autoptr(GtkStringObject) fingerprint = NULL;

    device = g_list_model_get_item (G_LIST_MODEL (devices), i);

    if (!chatty_dino_omemo_device_get_active (device))
      continue;

    fingerprint = gtk_string_object_new (chatty_dino_omemo_device_get_fingerprint (device));
    g_object_set_data_full (G_OBJECT (fingerprint), "device-id",
                            g_strdup_printf ("%d", chatty_dino_omemo_device_get_device_id (device)),
                            g_free);
    g_list_store_append (fingerprints, fingerprint);
  }

  return G_LIST_MODEL (fingerprints);
}

/**
 * chatty_xmpp_chat_delete:
 * @self: A #ChattyXmppChat
 *
 * Remove the chat from the chat list.  Group chats are left.
 */
void
chatty_xmpp_chat_delete (ChattyXmppChat *self)
{
  g_return_if_fail (CHATTY_IS_XMPP_CHAT (self));

  chatty_dino_conversation_close (self->conversation);
}
