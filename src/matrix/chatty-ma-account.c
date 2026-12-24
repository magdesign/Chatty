/* chatty-ma-account.c
 *
 * Copyright 2020, 2022 Purism SPC
 *
 * Author(s):
 *   Mohammed Sadiq <sadiq@sadiqpk.org>
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-ma-account"

#include <glib/gi18n.h>

#include "chatty-history.h"
#include "chatty-manager.h"
#include "chatty-utils.h"
#include "chatty-ma-chat.h"
#include "chatty-ma-key-chat.h"
#include "chatty-ma-account.h"
#include "chatty-log.h"
#include "dialogs/chatty-wrong-pw-dialog.h"

/**
 * SECTION: chatty-mat-account
 * @title: ChattyMaAccount
 * @short_description: An abstraction for Matrix accounts
 * @include: "chatty-mat-account.h"
 */

struct _ChattyMaAccount
{
  ChattyAccount   parent_instance;

  char           *name;

  CmMatrix       *cm_matrix;
  CmClient       *cm_client;

  GtkStringObject *device_fp;

  GListStore     *chat_list;
  /* The chats with one other person: what Matrix has for contacts */
  GListStore     *direct_chats;
  gboolean        contacts_requested;
  /* The rooms the user is leaving: their chats are gone from the list
   * already while the server still has the user in the room */
  GHashTable     *leaving_rooms;
  GdkPixbuf      *avatar;

  ChattyStatus   status;
};

G_DEFINE_TYPE (ChattyMaAccount, chatty_ma_account, CHATTY_TYPE_ACCOUNT)

/* We use macro here so that the debug logs has the right line info */
#define ma_account_update_status(self, _status)                         \
  do {                                                                  \
    if (self->status != _status) {                                      \
      self->status = _status;                                           \
      g_object_notify (G_OBJECT (self), "status");                      \
      CHATTY_TRACE (cm_client_get_user_id (self->cm_client),            \
                    "status changed, connected: %s, user:",             \
                    _status == CHATTY_CONNECTING ? "connecting" :       \
                    CHATTY_LOG_BOOL (_status == CHATTY_CONNECTED));     \
    }                                                                   \
  } while (0)

static void
handle_password_login (ChattyMaAccount *self,
                       GError          *error)
{
  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  /* If no error, Api is informing us that logging in succeeded.
   * Let’s update matrix_enc & set device keys to upload */
  if (g_error_matches (error, CM_ERROR, CM_ERROR_BAD_PASSWORD)) {
    GtkWidget *pw_window;
    GtkWindow *app_window;
    g_autofree char *message = NULL;
    CmAccount *cm_account;

    cm_account = cm_client_get_account (self->cm_client);
    message = g_strdup_printf (_("Please enter password for “%s”, homeserver: %s"),
                               cm_account_get_login_id (cm_account),
                               cm_client_get_homeserver (self->cm_client));

    app_window = gtk_application_get_active_window (GTK_APPLICATION (g_application_get_default ()));
    pw_window = chatty_wrong_pw_dialog_new (app_window);
    chatty_wrong_pw_dialog_set_description (CHATTY_WRONG_PW_DIALOG (pw_window), message);
    chatty_wrong_pw_dialog_set_ma_account (CHATTY_WRONG_PW_DIALOG (pw_window), self);
    chatty_wrong_pw_dialog_set_cm_client (CHATTY_WRONG_PW_DIALOG (pw_window), self->cm_client);
    gtk_window_present (GTK_WINDOW (pw_window));
  }

  if (!error)
    ma_account_update_status (self, CHATTY_CONNECTED);
}

static void
chatty_cm_account_sync_cb (CmClient  *cm_client,
                           CmRoom    *cm_room,
                           GPtrArray *events,
                           GError    *error,
                           gpointer   user_data)
{
  ChattyMaAccount *self = user_data;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));
  g_assert (CM_IS_CLIENT (self->cm_client));
  g_assert (self->cm_client == cm_client);

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;

  if (error)
    g_debug ("%s Error %d: %s", g_quark_to_string (error->domain),
             error->code, error->message);

  if (g_error_matches (error, CM_ERROR, CM_ERROR_BAD_PASSWORD))
    {
      handle_password_login (self, error);
      return;
    }
}

static const char *
chatty_ma_account_get_protocol_name (ChattyAccount *account)
{
  return "Matrix";
}

static ChattyStatus
chatty_ma_account_get_status (ChattyAccount *account)
{
  ChattyMaAccount *self = (ChattyMaAccount *)account;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  return self->status;
}

static gboolean
chatty_ma_account_get_enabled (ChattyAccount *account)
{
  ChattyMaAccount *self = (ChattyMaAccount *)account;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  return cm_client_get_enabled (self->cm_client);
}

static void
chatty_ma_account_set_enabled (ChattyAccount *account,
                               gboolean       enable)
{
  ChattyMaAccount *self = (ChattyMaAccount *)account;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));
  g_assert (self->cm_client);

  cm_client_set_enabled (self->cm_client, enable);

  g_object_notify (G_OBJECT (self), "enabled");
  g_object_notify (G_OBJECT (self), "status");
}

static const char *
chatty_ma_account_get_password (ChattyAccount *account)
{
  const char *password;
  ChattyMaAccount *self = (ChattyMaAccount *)account;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  password = cm_client_get_password (self->cm_client);

  if (password)
    return password;

  return "";
}

static void
chatty_ma_account_set_password (ChattyAccount *account,
                                const char    *password)
{
  ChattyMaAccount *self = (ChattyMaAccount *)account;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));


  if (self->cm_client)
    {
      if (cm_client_get_logging_in (self->cm_client) ||
          cm_client_get_logged_in (self->cm_client))
        return;
    }

  if (g_strcmp0 (password, cm_client_get_password (self->cm_client)) == 0)
    return;

  cm_client_set_password (self->cm_client, password);
}

static gboolean
chatty_ma_account_get_remember_password (ChattyAccount *self)
{
  /* password is always remembered */
  return TRUE;
}

static GtkStringObject *
chatty_ma_account_get_device_fp (ChattyAccount *account)
{
  ChattyMaAccount *self = (ChattyMaAccount *)account;
  const char *device_id;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  device_id = cm_client_get_device_id (self->cm_client);
  g_clear_object (&self->device_fp);

  if (device_id) {
    g_autoptr(GString) fp = NULL;
    const char *str;

    fp = g_string_new (NULL);
    str = cm_client_get_ed25519_key (self->cm_client);

    while (str && *str) {
      g_autofree char *chunk = g_strndup (str, 4);

      g_string_append_printf (fp, "%s ", chunk);
      str = str + strlen (chunk);
    }

    self->device_fp = gtk_string_object_new (fp->str);
    g_object_set_data_full (G_OBJECT (self->device_fp), "device-id",
                            g_strdup (device_id), g_free);
  }

  return self->device_fp;
}

static void
ma_account_leave_chat_cb (GObject      *object,
                          GAsyncResult *result,
                          gpointer      user_data)
{
  ChattyMaAccount *self;
  g_autoptr(GTask) task = user_data;
  ChattyChat *chat;
  GError *error = NULL;
  gboolean success;

  g_assert (G_IS_TASK (task));

  self = g_task_get_source_object (task);
  chat = g_task_get_task_data (task);
  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  success = cm_room_leave_finish (CM_ROOM (object), result, &error);
  CHATTY_TRACE_MSG ("Leaving chat: %s(%s), success: %d",
                    chatty_item_get_name (CHATTY_ITEM (chat)),
                    chatty_chat_get_chat_name (chat),
                    success);

  if (error && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_warning ("Error deleting chat: %s", error->message);

  /* Failed deleting from server, re-add in local chat list */
  if (!success) {
    ChattyItemState old_state;

    g_hash_table_remove (self->leaving_rooms,
                         chatty_ma_chat_get_cm_room (CHATTY_MA_CHAT (chat)));
    g_list_store_append (self->chat_list, chat);
    chatty_item_set_state (CHATTY_ITEM (chat), CHATTY_ITEM_HIDDEN);

    old_state = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (task), "state"));
    chatty_item_set_state (CHATTY_ITEM (chat), old_state);
  }

  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, success);
}

static void
chatty_ma_account_leave_chat_async (ChattyAccount       *account,
                                    ChattyChat          *chat,
                                    GAsyncReadyCallback  callback,
                                    gpointer             user_data)
{
  ChattyMaAccount *self = (ChattyMaAccount *)account;
  g_autoptr(GTask) task = NULL;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_task_data (task, g_object_ref (chat), g_object_unref);

  /* Remove the item so that it’s no longer listed in chat list */
  /* TODO: Handle edge case where the item was deleted from two
   * different sessions the same time */
  if (!chatty_utils_remove_list_item (self->chat_list, chat))
    g_return_if_reached ();

  g_hash_table_add (self->leaving_rooms,
                    g_object_ref (chatty_ma_chat_get_cm_room (CHATTY_MA_CHAT (chat))));

  CHATTY_TRACE_MSG ("Leaving chat: %s(%s)",
                    chatty_item_get_name (CHATTY_ITEM (chat)),
                    chatty_chat_get_chat_name (chat));

  g_object_set_data (G_OBJECT (task), "state",
                     GINT_TO_POINTER (chatty_item_get_state (CHATTY_ITEM (chat))));
  chatty_item_set_state (CHATTY_ITEM (chat), CHATTY_ITEM_HIDDEN);
  cm_room_leave_async (chatty_ma_chat_get_cm_room (CHATTY_MA_CHAT (chat)),
                       NULL,
                       ma_account_leave_chat_cb,
                       g_steal_pointer (&task));
}

/* How long the server may take to tell about a room we are in, in seconds */
#define NEW_CHAT_TIMEOUT 60

typedef struct {
  char  *room_id;
  gulong changed_id;
  guint  timeout_id;
  guint  found_id;
} NewChatData;

static void
new_chat_data_free (gpointer user_data)
{
  NewChatData *data = user_data;

  g_free (data->room_id);
  g_free (data);
}

static ChattyChat *
ma_account_find_joined_chat (ChattyMaAccount *self,
                             const char      *room_id)
{
  GListModel *model = G_LIST_MODEL (self->chat_list);
  guint n_items = g_list_model_get_n_items (model);

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyChat) chat = g_list_model_get_item (model, i);

    if (CHATTY_IS_MA_CHAT (chat) &&
        chatty_chat_get_chat_state (chat) == CHATTY_CHAT_JOINED &&
        g_strcmp0 (chatty_chat_get_chat_name (chat), room_id) == 0)
      return g_steal_pointer (&chat);
  }

  return NULL;
}

static void
ma_account_stop_waiting (ChattyMaAccount *self,
                         NewChatData     *data)
{
  g_clear_signal_handler (&data->changed_id, self->chat_list);
  g_clear_handle_id (&data->timeout_id, g_source_remove);
  g_clear_handle_id (&data->found_id, g_source_remove);
}

static gboolean
ma_account_new_chat_found_cb (gpointer user_data)
{
  GTask *task = user_data;
  ChattyMaAccount *self = g_task_get_source_object (task);
  NewChatData *data = g_task_get_task_data (task);
  ChattyChat *chat;

  data->found_id = 0;
  chat = ma_account_find_joined_chat (self, data->room_id);

  /* Gone again */
  if (!chat)
    return G_SOURCE_REMOVE;

  ma_account_stop_waiting (self, data);
  g_task_return_pointer (task, chat, g_object_unref);
  g_object_unref (task);

  return G_SOURCE_REMOVE;
}

static gboolean
ma_account_new_chat_timeout_cb (gpointer user_data)
{
  GTask *task = user_data;
  NewChatData *data = g_task_get_task_data (task);

  data->timeout_id = 0;
  ma_account_stop_waiting (g_task_get_source_object (task), data);
  g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_TIMED_OUT,
                           _("The server takes long, the chat will be in the list later"));
  g_object_unref (task);

  return G_SOURCE_REMOVE;
}

static void
ma_account_check_new_chat (GTask *task)
{
  ChattyMaAccount *self = g_task_get_source_object (task);
  NewChatData *data = g_task_get_task_data (task);
  g_autoptr(ChattyChat) chat = NULL;

  if (data->found_id)
    return;

  /* Not now, the list may be in the middle of being changed */
  chat = ma_account_find_joined_chat (self, data->room_id);
  if (chat)
    data->found_id = g_idle_add (ma_account_new_chat_found_cb, task);
}

/*
 * Complete @task with the chat of @room_id. The server has the user in the
 * room, but we get the room with one of the next syncs only.
 */
static void
ma_account_wait_for_chat (ChattyMaAccount *self,
                          GTask           *task,
                          const char      *room_id)
{
  NewChatData *data;

  data = g_new0 (NewChatData, 1);
  data->room_id = g_strdup (room_id);
  g_task_set_task_data (task, data, new_chat_data_free);

  g_object_ref (task);
  data->changed_id = g_signal_connect_swapped (self->chat_list, "items-changed",
                                               G_CALLBACK (ma_account_check_new_chat), task);
  data->timeout_id = g_timeout_add_seconds (NEW_CHAT_TIMEOUT,
                                            ma_account_new_chat_timeout_cb, task);
  ma_account_check_new_chat (task);
}

static void
ma_account_join_room_cb (GObject      *object,
                         GAsyncResult *result,
                         gpointer      user_data)
{
  g_autoptr(GTask) task = user_data;
  const char *room_id;
  GError *error = NULL;

  if (!cm_client_join_room_finish (CM_CLIENT (object), result, &error)) {
    g_task_return_error (task, error);
    return;
  }

  room_id = cm_client_join_room_get_room_id (CM_CLIENT (object), result);
  if (!room_id) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                             "The server didn't tell the ID of the room");
    return;
  }

  ma_account_wait_for_chat (g_task_get_source_object (task), task, room_id);
}

/**
 * chatty_ma_account_join_room_async:
 * @self: A #ChattyMaAccount
 * @address: The address of a room, or a link to it, see
 *   chatty_utils_parse_matrix_id()
 * @callback: A #GAsyncReadyCallback
 * @user_data: The user data for @callback
 *
 * Join a room that's open to everybody, or that the user is
 * invited to.
 */
void
chatty_ma_account_join_room_async (ChattyMaAccount     *self,
                                   const char          *address,
                                   GAsyncReadyCallback  callback,
                                   gpointer             user_data)
{
  g_autoptr(GTask) task = NULL;
  g_autofree char *room = NULL;
  g_autofree char *via = NULL;

  g_return_if_fail (CHATTY_IS_MA_ACCOUNT (self));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_ma_account_join_room_async);

  room = chatty_utils_parse_matrix_id (address, &via);
  if (!room || *room == '@') {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                             _("That's not the address of a room"));
    return;
  }

  CHATTY_DEBUG (room, "Joining room");
  cm_client_join_room_via_async (self->cm_client, room, via, NULL,
                                 ma_account_join_room_cb,
                                 g_steal_pointer (&task));
}

/**
 * chatty_ma_account_join_room_finish:
 * @self: A #ChattyMaAccount
 * @result: A #GAsyncResult
 * @error: (nullable): A #GError
 *
 * Returns: (transfer full): The chat of the room or %NULL
 * on error.
 */
ChattyChat *
chatty_ma_account_join_room_finish (ChattyMaAccount  *self,
                                    GAsyncResult     *result,
                                    GError          **error)
{
  g_return_val_if_fail (CHATTY_IS_MA_ACCOUNT (self), NULL);
  g_return_val_if_fail (g_task_is_valid (result, self), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

static void
ma_account_direct_chat_ready_cb (GObject      *object,
                                 GAsyncResult *result,
                                 gpointer      user_data)
{
  g_autoptr(GTask) task = user_data;
  g_autoptr(ChattyChat) chat = NULL;
  GError *error = NULL;

  chat = g_task_propagate_pointer (G_TASK (result), &error);
  if (error) {
    g_task_return_error (task, error);
    return;
  }

  chatty_manager_open_chat (chatty_manager_get_default (), chat);
  g_task_return_boolean (task, TRUE);
}

static void
ma_account_start_direct_chat_cb (GObject      *object,
                                 GAsyncResult *result,
                                 gpointer      user_data)
{
  g_autoptr(GTask) task = user_data;
  g_autoptr(GTask) wait_task = NULL;
  g_autofree char *room_id = NULL;
  ChattyMaAccount *self = g_task_get_source_object (task);
  GError *error = NULL;

  room_id = cm_client_start_direct_chat_finish (CM_CLIENT (object), result, &error);
  if (error) {
    g_task_return_error (task, error);
    return;
  }

  wait_task = g_task_new (self, NULL, ma_account_direct_chat_ready_cb, g_object_ref (task));
  ma_account_wait_for_chat (self, wait_task, room_id);
}

static void
chatty_ma_account_start_direct_chat_async (ChattyAccount       *account,
                                           GPtrArray           *buddies,
                                           GAsyncReadyCallback  callback,
                                           gpointer             user_data)
{
  ChattyMaAccount *self = (ChattyMaAccount *)account;
  g_autoptr(GPtrArray) buddy_list = buddies;
  g_autoptr(GTask) task = NULL;
  g_autofree char *user_id = NULL;
  GListModel *model;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_ma_account_start_direct_chat_async);

  if (buddy_list && buddy_list->len == 1)
    user_id = chatty_utils_parse_matrix_id (buddy_list->pdata[0], NULL);

  if (!user_id || *user_id != '@') {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                             _("That's not the address of a person"));
    return;
  }

  /* Not all clients mark their chats as direct, so the server may not
   * know about one that we take for it */
  model = G_LIST_MODEL (self->direct_chats);
  for (guint i = 0; i < g_list_model_get_n_items (model); i++) {
    g_autoptr(ChattyChat) chat = g_list_model_get_item (model, i);
    ChattyItem *other = chatty_ma_chat_get_other_buddy (CHATTY_MA_CHAT (chat));

    if (other && g_strcmp0 (chatty_item_get_username (other), user_id) == 0) {
      chatty_manager_open_chat (chatty_manager_get_default (), chat);
      g_task_return_boolean (task, TRUE);
      return;
    }
  }

  CHATTY_DEBUG (user_id, "Starting chat with");
  cm_client_start_direct_chat_async (self->cm_client, user_id, NULL,
                                     ma_account_start_direct_chat_cb,
                                     g_steal_pointer (&task));
}

static gboolean
chatty_ma_account_start_direct_chat_finish (ChattyAccount  *account,
                                            GAsyncResult   *result,
                                            GError        **error)
{
  g_assert (CHATTY_IS_MA_ACCOUNT (account));
  g_assert (G_IS_TASK (result));

  return g_task_propagate_boolean (G_TASK (result), error);
}

static ChattyProtocol
chatty_ma_account_get_protocols (ChattyItem *item)
{
  return CHATTY_PROTOCOL_MATRIX;
}

static const char *
chatty_ma_account_get_name (ChattyItem *item)
{
  ChattyMaAccount *self = (ChattyMaAccount *)item;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  if (self->name)
    return self->name;

  return "";
}

static void
chatty_ma_account_set_name (ChattyItem *item,
                            const char *name)
{
  ChattyMaAccount *self = (ChattyMaAccount *)item;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  g_free (self->name);
  self->name = g_strdup (name);
}

static const char *
chatty_ma_account_get_username (ChattyItem *item)
{
  ChattyMaAccount *self = (ChattyMaAccount *)item;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  if (self->cm_client && cm_client_get_user_id (self->cm_client))
    return cm_client_get_user_id (self->cm_client);

  return "";
}

static void
ma_account_get_avatar_cb (GObject      *object,
                          GAsyncResult *result,
                          gpointer      user_data)
{
  g_autoptr(ChattyMaAccount) self = user_data;
  g_autoptr(GInputStream) stream = NULL;
  g_autoptr(GError) error = NULL;

  if (self->avatar)
    return;

  stream = cm_user_get_avatar_finish (CM_USER (object), result, &error);

  if (error || !stream)
    return;

  self->avatar = gdk_pixbuf_new_from_stream (stream, NULL, NULL);
  g_signal_emit_by_name (self, "avatar-changed", 0);
}

static GdkPixbuf *
chatty_ma_account_get_avatar (ChattyItem *item)
{
  ChattyMaAccount *self = (ChattyMaAccount *)item;
  CmAccount *account;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  if (self->avatar)
    return self->avatar;

  account = cm_client_get_account (self->cm_client);

  cm_user_get_avatar_async (CM_USER (account), NULL,
                            ma_account_get_avatar_cb,
                            g_object_ref (self));
  return NULL;
}

static void
ma_account_set_user_avatar_cb (GObject      *object,
                               GAsyncResult *result,
                               gpointer      user_data)
{
  ChattyMaAccount *self;
  g_autoptr(GTask) task = user_data;
  GError *error = NULL;

  g_assert (G_IS_TASK (task));

  self = g_task_get_source_object (task);
  g_assert (CHATTY_MA_ACCOUNT (self));

  cm_account_set_user_avatar_finish (CM_ACCOUNT (object), result, &error);

  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);

  if (!error) {
    g_clear_object (&self->avatar);
    g_signal_emit_by_name (self, "avatar-changed");
  }
}

static void
chatty_ma_account_set_avatar_async (ChattyItem          *item,
                                    const char          *file_name,
                                    GCancellable        *cancellable,
                                    GAsyncReadyCallback  callback,
                                    gpointer             user_data)
{
  ChattyMaAccount *self = (ChattyMaAccount *)item;
  g_autoptr(GTask) task = NULL;
  GFile *file;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  task = g_task_new (self, cancellable, callback, user_data);

  if (!file_name)
    {
      g_task_return_boolean (task, TRUE);
      return;
    }

  file = g_file_new_for_path (file_name);
  cm_account_set_user_avatar_async (cm_client_get_account (self->cm_client),
                                    file, cancellable,
                                    ma_account_set_user_avatar_cb,
                                    g_steal_pointer (&task));
}

static void
chatty_ma_account_finalize (GObject *object)
{
  ChattyMaAccount *self = (ChattyMaAccount *)object;

  g_list_store_remove_all (self->chat_list);

  g_clear_object (&self->device_fp);
  g_clear_object (&self->chat_list);
  g_clear_object (&self->direct_chats);
  g_clear_pointer (&self->leaving_rooms, g_hash_table_unref);
  g_clear_object (&self->avatar);

  g_free (self->name);

  G_OBJECT_CLASS (chatty_ma_account_parent_class)->finalize (object);
}

static void
chatty_ma_account_class_init (ChattyMaAccountClass *klass)
{
  GObjectClass *object_class  = G_OBJECT_CLASS (klass);
  ChattyItemClass *item_class = CHATTY_ITEM_CLASS (klass);
  ChattyAccountClass *account_class = CHATTY_ACCOUNT_CLASS (klass);

  object_class->finalize = chatty_ma_account_finalize;

  item_class->get_protocols = chatty_ma_account_get_protocols;
  item_class->get_name = chatty_ma_account_get_name;
  item_class->set_name = chatty_ma_account_set_name;
  item_class->get_username = chatty_ma_account_get_username;
  item_class->get_avatar = chatty_ma_account_get_avatar;
  item_class->set_avatar_async = chatty_ma_account_set_avatar_async;

  account_class->get_protocol_name = chatty_ma_account_get_protocol_name;
  account_class->get_status   = chatty_ma_account_get_status;
  account_class->get_enabled  = chatty_ma_account_get_enabled;
  account_class->set_enabled  = chatty_ma_account_set_enabled;
  account_class->get_password = chatty_ma_account_get_password;
  account_class->set_password = chatty_ma_account_set_password;
  account_class->get_remember_password = chatty_ma_account_get_remember_password;
  account_class->get_device_fp = chatty_ma_account_get_device_fp;
  account_class->leave_chat_async = chatty_ma_account_leave_chat_async;
  account_class->start_direct_chat_async = chatty_ma_account_start_direct_chat_async;
  account_class->start_direct_chat_finish = chatty_ma_account_start_direct_chat_finish;
}

static void
chatty_ma_account_init (ChattyMaAccount *self)
{
  self->chat_list = g_list_store_new (CHATTY_TYPE_CHAT);
  self->direct_chats = g_list_store_new (CHATTY_TYPE_CHAT);
  self->leaving_rooms = g_hash_table_new_full (NULL, NULL, g_object_unref, NULL);
}

/* Whether @chat belongs to the chats with one other person changed */
static void
ma_account_update_direct_chat (ChattyMaAccount *self,
                               ChattyChat      *chat)
{
  gboolean is_direct = FALSE, listed;
  ChattyItem *other;
  guint position;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));
  g_assert (CHATTY_IS_MA_CHAT (chat));

  other = chatty_ma_chat_get_other_buddy (CHATTY_MA_CHAT (chat));

  if (other &&
      chatty_chat_get_chat_state (chat) == CHATTY_CHAT_JOINED &&
      chatty_utils_get_item_position (G_LIST_MODEL (self->chat_list), chat, NULL)) {
    const char *name = chatty_item_get_name (CHATTY_ITEM (chat));

    /* What the user's clients marked as chats with somebody.  The name
     * says nothing then: it's kept when the other one changes theirs.
     * Else a room that was given a name of its own is a room that happens
     * to have two members, and chats with somebody are named after them. */
    is_direct = cm_room_is_direct (chatty_ma_chat_get_cm_room (CHATTY_MA_CHAT (chat))) ||
      g_strcmp0 (name, chatty_item_get_name (other)) == 0 ||
      g_strcmp0 (name, chatty_item_get_username (other)) == 0;
  }

  listed = chatty_utils_get_item_position (G_LIST_MODEL (self->direct_chats), chat, &position);

  if (is_direct && !listed)
    g_list_store_append (self->direct_chats, chat);
  else if (!is_direct && listed)
    g_list_store_remove (self->direct_chats, position);
}

static void
ma_account_chat_name_changed_cb (ChattyMaAccount *self,
                                 GParamSpec      *pspec,
                                 ChattyChat      *chat)
{
  ma_account_update_direct_chat (self, chat);
}

/* The chat lists built on ours are sorted by the time of the last message,
 * tell them to have a look at the chat again */
static void
ma_account_chat_time_changed_cb (ChattyMaAccount *self,
                                 GParamSpec      *pspec,
                                 ChattyChat      *chat)
{
  guint position;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));
  g_assert (CHATTY_IS_CHAT (chat));

  if (chatty_utils_get_item_position (G_LIST_MODEL (self->chat_list), chat, &position))
    g_list_model_items_changed (G_LIST_MODEL (self->chat_list), position, 1, 1);
}

/* The room or the key verification @chat is for */
static gpointer
ma_account_chat_get_source (ChattyChat *chat)
{
  if (CHATTY_IS_MA_KEY_CHAT (chat))
    return chatty_ma_key_chat_get_event (CHATTY_MA_KEY_CHAT (chat));

  if (CHATTY_IS_MA_CHAT (chat))
    return chatty_ma_chat_get_cm_room (CHATTY_MA_CHAT (chat));

  return NULL;
}

/*
 * Our chats are the joined rooms, the rooms the user is invited to and
 * the pending key verifications of the client.  Those are three lists,
 * and chats are also removed on their own when the user leaves one, so
 * the positions in the lists of the client say nothing about the
 * positions in ours.  Go by what's in the lists instead.
 */
static void
ma_account_sync_chats (ChattyMaAccount *self)
{
  g_autoptr(GHashTable) sources = NULL;
  g_autoptr(GPtrArray) ordered = NULL;
  GHashTableIter iter;
  GListModel *models[3];
  gpointer room;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  if (!self->cm_client)
    return;

  models[0] = cm_client_get_joined_rooms (self->cm_client);
  models[1] = cm_client_get_invited_rooms (self->cm_client);
  models[2] = cm_client_get_key_verifications (self->cm_client);

  sources = g_hash_table_new (NULL, NULL);
  ordered = g_ptr_array_new_with_free_func (g_object_unref);

  for (guint m = 0; m < G_N_ELEMENTS (models); m++) {
    guint n_items = g_list_model_get_n_items (models[m]);

    for (guint i = 0; i < n_items; i++) {
      gpointer source = g_list_model_get_item (models[m], i);

      if (g_hash_table_add (sources, source))
        g_ptr_array_add (ordered, source);
      else
        g_object_unref (source);
    }
  }

  /* The rooms the user has left by now */
  g_hash_table_iter_init (&iter, self->leaving_rooms);
  while (g_hash_table_iter_next (&iter, &room, NULL))
    if (!g_hash_table_contains (sources, room))
      g_hash_table_iter_remove (&iter);

  /* Drop the chats that are gone, what's left in @sources is new */
  for (guint i = g_list_model_get_n_items (G_LIST_MODEL (self->chat_list)); i > 0; i--) {
    g_autoptr(ChattyChat) chat = NULL;
    gpointer source;

    chat = g_list_model_get_item (G_LIST_MODEL (self->chat_list), i - 1);
    source = ma_account_chat_get_source (chat);

    if (source && g_hash_table_contains (sources, source)) {
      ChattyChatState state = chatty_chat_get_chat_state (chat);

      g_hash_table_remove (sources, source);

      /* An invitation that got accepted is the same room in another list.
       * The chat list is sorted by state, so tell that the chat changed. */
      if (GPOINTER_TO_INT (g_object_get_data (G_OBJECT (chat), "ma-chat-state")) != (int)state) {
        g_object_set_data (G_OBJECT (chat), "ma-chat-state", GINT_TO_POINTER (state));
        g_list_model_items_changed (G_LIST_MODEL (self->chat_list), i - 1, 1, 1);

        /* The members of an invitation weren't asked for */
        if (self->contacts_requested && CHATTY_IS_MA_CHAT (chat))
          chatty_ma_chat_load_members (CHATTY_MA_CHAT (chat));
      }
    } else {
      g_list_store_remove (self->chat_list, i - 1);
    }

    if (CHATTY_IS_MA_CHAT (chat))
      ma_account_update_direct_chat (self, chat);
  }

  for (guint i = 0; i < ordered->len; i++) {
    g_autoptr(ChattyChat) chat = NULL;
    gpointer source = ordered->pdata[i];

    if (!g_hash_table_contains (sources, source) ||
        g_hash_table_contains (self->leaving_rooms, source))
      continue;

    if (CM_IS_VERIFICATION_EVENT (source)) {
      chat = CHATTY_CHAT (chatty_ma_key_chat_new (self, source));
    } else {
      chat = CHATTY_CHAT (chatty_ma_chat_new_with_room (source));
      chatty_ma_chat_set_data (CHATTY_MA_CHAT (chat), CHATTY_ACCOUNT (self), self->cm_client);
      g_signal_connect_object (chat, "other-buddy-changed",
                               G_CALLBACK (ma_account_update_direct_chat),
                               self, G_CONNECT_SWAPPED);
      g_signal_connect_object (chat, "notify::name",
                               G_CALLBACK (ma_account_chat_name_changed_cb),
                               self, G_CONNECT_SWAPPED);
      g_signal_connect_object (chat, "notify::last-message-time",
                               G_CALLBACK (ma_account_chat_time_changed_cb),
                               self, G_CONNECT_SWAPPED);
      if (self->contacts_requested)
        chatty_ma_chat_load_members (CHATTY_MA_CHAT (chat));
    }

    g_object_set_data (G_OBJECT (chat), "ma-chat-state",
                       GINT_TO_POINTER (chatty_chat_get_chat_state (chat)));
    g_list_store_append (self->chat_list, chat);

    if (CHATTY_IS_MA_CHAT (chat))
      ma_account_update_direct_chat (self, chat);
  }
}

static void
client_status_changed_cb (ChattyMaAccount *self)
{
  ChattyStatus status = CHATTY_DISCONNECTED;

  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  if (!cm_client_get_enabled (self->cm_client))
    status = CHATTY_DISCONNECTED;
  else if (cm_client_is_sync (self->cm_client))
    status = CHATTY_CONNECTED;
  else if (cm_client_get_logging_in (self->cm_client) ||
           cm_client_get_logged_in (self->cm_client))
    status = CHATTY_CONNECTING;

  ma_account_update_status (self, status);
}

static void
ma_account_set_client (ChattyMaAccount *self,
                       CmClient        *client)
{
  GListModel *models[3];

  g_assert (CHATTY_IS_MA_ACCOUNT (self));
  g_assert (CM_IS_CLIENT (client));
  g_assert (!self->cm_client);

  self->cm_client = client;
  cm_client_set_device_name (client, "Chatty");
  cm_client_set_sync_callback (client,
                               chatty_cm_account_sync_cb,
                               self, NULL);

  g_signal_connect_object (self->cm_client, "status-changed",
                           G_CALLBACK (client_status_changed_cb),
                           self, G_CONNECT_SWAPPED);

  models[0] = cm_client_get_joined_rooms (client);
  models[1] = cm_client_get_invited_rooms (client);
  models[2] = cm_client_get_key_verifications (client);

  for (guint i = 0; i < G_N_ELEMENTS (models); i++)
    g_signal_connect_object (models[i], "items-changed",
                             G_CALLBACK (ma_account_sync_chats), self,
                             G_CONNECT_SWAPPED);
  ma_account_sync_chats (self);
}

static void
ma_account_changed_cb (ChattyMaAccount *self)
{
  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  g_clear_object (&self->avatar);
  g_object_notify (G_OBJECT (self), "name");
  g_signal_emit_by_name (self, "avatar-changed", 0);
}

ChattyMaAccount *
chatty_ma_account_new_from_client (CmClient *cm_client)
{
  ChattyMaAccount *self;
  CmAccount *account;

  g_return_val_if_fail (CM_IS_CLIENT (cm_client), NULL);

  self = g_object_new (CHATTY_TYPE_MA_ACCOUNT, NULL);
  ma_account_set_client (self, g_object_ref (cm_client));

  account = cm_client_get_account (cm_client);
  g_signal_connect_object (account, "changed",
                           G_CALLBACK (ma_account_changed_cb),
                           self, G_CONNECT_SWAPPED);

  return self;
}

CmClient *
chatty_ma_account_get_cm_client (ChattyMaAccount *self)
{
  g_return_val_if_fail (CHATTY_IS_MA_ACCOUNT (self), NULL);

  return self->cm_client;
}

/**
 * chatty_ma_account_get_login_username:
 * @self: A #ChattyMaAccount
 *
 * Get the username set when @self was created.  This
 * can be different from chatty_item_get_username().
 *
 * Say for example the user may have logged in using
 * an email address.  So If you want to get the original
 * username (which is the mail) which was used for login,
 * use this method.
 */

const char *
chatty_ma_account_get_login_username (ChattyMaAccount *self)
{
  CmAccount *cm_account;

  g_return_val_if_fail (CHATTY_IS_MA_ACCOUNT (self), "");

  cm_account = cm_client_get_account (self->cm_client);

  return cm_account_get_login_id (cm_account);
}

const char *
chatty_ma_account_get_homeserver (ChattyMaAccount *self)
{
  const char *homeserver;

  g_return_val_if_fail (CHATTY_IS_MA_ACCOUNT (self), "");

  homeserver = cm_client_get_homeserver (self->cm_client);

  if (homeserver)
    return homeserver;

  return "";
}

void
chatty_ma_account_set_homeserver (ChattyMaAccount *self,
                                  const char      *server_url)
{
  g_return_if_fail (CHATTY_IS_MA_ACCOUNT (self));

  cm_client_set_homeserver (self->cm_client, server_url);
}

const char *
chatty_ma_account_get_device_id (ChattyMaAccount *self)
{
  const char *device_id;
  g_return_val_if_fail (CHATTY_IS_MA_ACCOUNT (self), "");

  device_id = cm_client_get_device_id (self->cm_client);

  if (device_id)
    return device_id;

  return "";
}


const char *
chatty_ma_account_get_access_token (ChattyMaAccount *self)
{
  const char *access_token;
  g_return_val_if_fail (CHATTY_IS_MA_ACCOUNT (self), "");

  access_token = cm_client_get_access_token (self->cm_client);

  if (access_token)
    return access_token;

  return "";
}


/**
 * chatty_ma_account_get_direct_chats:
 * @self: A #ChattyMaAccount
 *
 * Matrix has no contact list.  What comes closest are the chats
 * of the user with one other person.
 *
 * Returns: (transfer none): The joined chats that have one other
 * member, as far as the members are known.  The items are
 * #ChattyMaChat.  See chatty_ma_account_load_contacts().
 */
GListModel *
chatty_ma_account_get_direct_chats (ChattyMaAccount *self)
{
  g_return_val_if_fail (CHATTY_IS_MA_ACCOUNT (self), NULL);

  return G_LIST_MODEL (self->direct_chats);
}

/**
 * chatty_ma_account_load_contacts:
 * @self: A #ChattyMaAccount
 *
 * Ask the server for the members of all chats, to know which
 * ones are chats with one other person.  That's one request per
 * chat, so it's only done when somebody wants to see contacts.
 */
void
chatty_ma_account_load_contacts (ChattyMaAccount *self)
{
  guint n_items;

  g_return_if_fail (CHATTY_IS_MA_ACCOUNT (self));

  if (self->contacts_requested)
    return;

  self->contacts_requested = TRUE;
  n_items = g_list_model_get_n_items (G_LIST_MODEL (self->chat_list));

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyChat) chat = NULL;

    chat = g_list_model_get_item (G_LIST_MODEL (self->chat_list), i);

    if (CHATTY_IS_MA_CHAT (chat))
      chatty_ma_chat_load_members (CHATTY_MA_CHAT (chat));
  }
}

GListModel *
chatty_ma_account_get_chat_list (ChattyMaAccount *self)
{
  g_return_val_if_fail (CHATTY_IS_MA_ACCOUNT (self), NULL);

  return G_LIST_MODEL (self->chat_list);
}

void
chatty_ma_account_send_file (ChattyMaAccount *self,
                             ChattyChat      *chat,
                             const char      *file_name)
{
  /* TODO */
}

static void
ma_get_details_cb (GObject      *object,
                   GAsyncResult *result,
                   gpointer      user_data)
{
  ChattyMaAccount *self;
  g_autoptr(GTask) task = user_data;
  GError *error = NULL;

  g_assert (G_IS_TASK (task));

  self = g_task_get_source_object (task);
  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  cm_user_load_info_finish (CM_USER (object),
                            result, &error);

  if (error)
    g_task_return_error (task, error);
  else {
    CHATTY_TRACE_MSG ("Got user info for %s",
                      cm_client_get_user_id (self->cm_client));

    g_free (self->name);
    self->name = g_strdup (cm_user_get_display_name (CM_USER (object)));

    g_object_notify (G_OBJECT (self), "name");
    g_task_return_boolean (task, TRUE);
  }
}

void
chatty_ma_account_get_details_async (ChattyMaAccount     *self,
                                     GCancellable        *cancellable,
                                     GAsyncReadyCallback  callback,
                                     gpointer             user_data)
{
  g_autoptr(GTask) task = NULL;
  CmAccount *account;

  g_return_if_fail (CHATTY_IS_MA_ACCOUNT (self));
  g_return_if_fail (!cancellable || G_IS_CANCELLABLE (cancellable));

  task = g_task_new (self, cancellable, callback, user_data);
  account = cm_client_get_account (self->cm_client);

  if (self->name)
    g_task_return_boolean (task, TRUE);
  else
    cm_user_load_info_async (CM_USER (account), cancellable,
                             ma_get_details_cb,
                             g_steal_pointer (&task));
}

gboolean
chatty_ma_account_get_details_finish (ChattyMaAccount  *self,
                                      GAsyncResult     *result,
                                      GError          **error)
{
  g_return_val_if_fail (CHATTY_IS_MA_ACCOUNT (self), FALSE);
  g_return_val_if_fail (G_IS_TASK (result), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
ma_set_name_cb (GObject      *object,
                GAsyncResult *result,
                gpointer      user_data)
{
  ChattyMaAccount *self;
  g_autoptr(GTask) task = user_data;
  GError *error = NULL;

  g_assert (G_IS_TASK (task));

  self = g_task_get_source_object (task);
  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  cm_account_set_display_name_finish (CM_ACCOUNT (object), result, &error);
  CHATTY_TRACE (chatty_item_get_username (CHATTY_ITEM (self)),
                "Setting name %s user:", CHATTY_LOG_SUCESS (!error));

  if (error)
    g_task_return_error (task, error);
  else {
    char *name;

    name = g_task_get_task_data (task);
    g_free (self->name);
    self->name = g_strdup (name);

    g_object_notify (G_OBJECT (self), "name");
    g_task_return_boolean (task, TRUE);
  }
}

void
chatty_ma_account_set_name_async (ChattyMaAccount     *self,
                                  const char          *name,
                                  GCancellable        *cancellable,
                                  GAsyncReadyCallback  callback,
                                  gpointer             user_data)
{
  GTask *task = NULL;

  g_return_if_fail (CHATTY_IS_MA_ACCOUNT (self));
  g_return_if_fail (!cancellable || G_IS_CANCELLABLE (cancellable));

  task = g_task_new (self, cancellable, callback, user_data);
  g_task_set_task_data (task, g_strdup (name), g_free);

  cm_account_set_display_name_async (cm_client_get_account (self->cm_client),
                                     name, cancellable,
                                     ma_set_name_cb, task);
}

gboolean
chatty_ma_account_set_name_finish (ChattyMaAccount  *self,
                                   GAsyncResult     *result,
                                   GError          **error)
{
  g_return_val_if_fail (CHATTY_IS_MA_ACCOUNT (self), FALSE);
  g_return_val_if_fail (G_IS_TASK (result), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
ma_get_3pid_cb (GObject      *object,
                GAsyncResult *result,
                gpointer      user_data)
{
  ChattyMaAccount *self;
  g_autoptr(GTask) task = user_data;
  GPtrArray *emails, *phones;
  GError *error = NULL;

  g_assert (G_IS_TASK (task));

  self = g_task_get_source_object (task);
  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  cm_account_get_3pids_finish (CM_ACCOUNT (object),
                               &emails, &phones,
                               result, &error);

  if (error)
    g_task_return_error (task, error);
  else {
    g_object_set_data_full (G_OBJECT (task), "email", emails,
                            (GDestroyNotify)g_ptr_array_unref);
    g_object_set_data_full (G_OBJECT (task), "phone", phones,
                            (GDestroyNotify)g_ptr_array_unref);

    g_task_return_boolean (task, TRUE);
  }
}

void
chatty_ma_account_get_3pid_async (ChattyMaAccount     *self,
                                  GCancellable        *cancellable,
                                  GAsyncReadyCallback  callback,
                                  gpointer             user_data)
{
  g_autoptr(GTask) task = NULL;

  g_return_if_fail (CHATTY_IS_MA_ACCOUNT (self));
  g_return_if_fail (!cancellable || G_IS_CANCELLABLE (cancellable));

  task = g_task_new (self, cancellable, callback, user_data);

  cm_account_get_3pids_async (cm_client_get_account (self->cm_client),
                              cancellable,
                              ma_get_3pid_cb,
                              g_steal_pointer (&task));
}

gboolean
chatty_ma_account_get_3pid_finish (ChattyMaAccount  *self,
                                   GPtrArray       **emails,
                                   GPtrArray       **phones,
                                   GAsyncResult     *result,
                                   GError          **error)
{
  g_return_val_if_fail (CHATTY_IS_MA_ACCOUNT (self), FALSE);
  g_return_val_if_fail (G_IS_TASK (result), FALSE);

  if (emails)
    *emails = g_object_steal_data (G_OBJECT (result), "email");
  if (phones)
    *phones = g_object_steal_data (G_OBJECT (result), "phone");

  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
ma_delete_3pid_cb (GObject      *object,
                   GAsyncResult *result,
                   gpointer      user_data)
{
  ChattyMaAccount *self;
  g_autoptr(GTask) task = user_data;
  GError *error = NULL;

  g_assert (G_IS_TASK (task));

  self = g_task_get_source_object (task);
  g_assert (CHATTY_IS_MA_ACCOUNT (self));

  cm_account_delete_3pid_finish (CM_ACCOUNT (object), result, &error);

  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

void
chatty_ma_account_delete_3pid_async (ChattyMaAccount     *self,
                                     const char          *value,
                                     ChattyIdType         type,
                                     GCancellable        *cancellable,
                                     GAsyncReadyCallback  callback,
                                     gpointer             user_data)
{
  GTask *task = NULL;
  const char *type_str = NULL;

  g_return_if_fail (CHATTY_IS_MA_ACCOUNT (self));
  g_return_if_fail (!cancellable || G_IS_CANCELLABLE (cancellable));

  task = g_task_new (self, cancellable, callback, user_data);

  if (type == CHATTY_ID_PHONE)
    type_str = "msisdn";
  else
    type_str = "email";
  cm_account_delete_3pid_async (cm_client_get_account (self->cm_client),
                                value, type_str, cancellable,
                                ma_delete_3pid_cb, task);
}

gboolean
chatty_ma_account_delete_3pid_finish (ChattyMaAccount  *self,
                                      GAsyncResult     *result,
                                      GError          **error)
{
  g_return_val_if_fail (CHATTY_IS_MA_ACCOUNT (self), FALSE);
  g_return_val_if_fail (G_IS_TASK (result), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}
