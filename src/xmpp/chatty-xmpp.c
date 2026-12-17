/* chatty-xmpp.c
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-xmpp"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <gtk/gtk.h>

#include "chatty-dino.h"
#include "chatty-settings.h"
#include "chatty-utils.h"
#include "chatty-xmpp-account.h"
#include "chatty-xmpp.h"
#include "chatty-log.h"

/**
 * SECTION: chatty-xmpp
 * @title: ChattyXmpp
 * @short_description: The XMPP protocol, implemented with libdino
 *
 * Owns the #ChattyDinoClient which runs libdino and provides
 * the XMPP accounts as #ChattyXmppAccount.
 */

struct _ChattyXmpp
{
  GObject           parent_instance;

  GListStore       *account_list;
  GListStore       *list_of_chat_list;
  GtkFlattenListModel *chat_list;
  GListStore       *list_of_contact_list;
  GtkFlattenListModel *contact_list;

  ChattyDinoClient *client;

  gboolean          disable_auto_login;
  gboolean          connected;
};

G_DEFINE_TYPE (ChattyXmpp, chatty_xmpp, G_TYPE_OBJECT)

enum {
  PROP_0,
  PROP_CONNECTED,
  N_PROPS
};

static GParamSpec *properties[N_PROPS];

static void
xmpp_update_connected (ChattyXmpp *self)
{
  GListModel *accounts;
  gboolean connected = FALSE;
  guint n_items;

  g_assert (CHATTY_IS_XMPP (self));

  accounts = G_LIST_MODEL (self->account_list);
  n_items = g_list_model_get_n_items (accounts);

  for (guint i = 0; i < n_items && !connected; i++) {
    g_autoptr(ChattyAccount) account = g_list_model_get_item (accounts, i);

    connected = chatty_account_get_status (account) == CHATTY_CONNECTED;
  }

  if (connected == self->connected)
    return;

  self->connected = connected;
  g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_CONNECTED]);
}

/* Whether chats are shown depends on the status of their account */
static void
xmpp_account_status_changed_cb (ChattyXmpp        *self,
                                GParamSpec        *pspec,
                                ChattyXmppAccount *account)
{
  guint position;

  g_assert (CHATTY_IS_XMPP (self));
  g_assert (CHATTY_IS_XMPP_ACCOUNT (account));

  if (chatty_utils_get_item_position (G_LIST_MODEL (self->list_of_chat_list),
                                      chatty_xmpp_account_get_chat_list (account),
                                      &position))
    g_list_model_items_changed (G_LIST_MODEL (self->list_of_chat_list), position, 1, 1);

  xmpp_update_connected (self);
}

static void
xmpp_account_list_changed_cb (ChattyXmpp *self,
                              guint       position,
                              guint       removed,
                              guint       added,
                              GListModel *model)
{
  g_autoptr(GPtrArray) items = NULL;
  g_autoptr(GPtrArray) chat_lists = NULL;
  g_autoptr(GPtrArray) contact_lists = NULL;

  g_assert (CHATTY_IS_XMPP (self));
  g_assert (G_IS_LIST_MODEL (model));

  for (guint i = position; i < position + added; i++) {
    g_autoptr(ChattyDinoAccount) dino_account = NULL;
    ChattyXmppAccount *account;

    if (!items) {
      items = g_ptr_array_new_with_free_func (g_object_unref);
      chat_lists = g_ptr_array_new ();
      contact_lists = g_ptr_array_new ();
    }

    dino_account = g_list_model_get_item (model, i);
    account = chatty_xmpp_account_new (dino_account);
    g_signal_connect_object (account, "notify::status",
                             G_CALLBACK (xmpp_account_status_changed_cb),
                             self, G_CONNECT_SWAPPED);
    g_ptr_array_add (items, account);
    g_ptr_array_add (chat_lists, chatty_xmpp_account_get_chat_list (account));
    g_ptr_array_add (contact_lists, chatty_account_get_buddies (CHATTY_ACCOUNT (account)));
  }

  /* All lists have the accounts in the order of the client's list */
  g_list_store_splice (self->list_of_chat_list, position, removed,
                       chat_lists ? chat_lists->pdata : NULL, added);
  g_list_store_splice (self->list_of_contact_list, position, removed,
                       contact_lists ? contact_lists->pdata : NULL, added);
  g_list_store_splice (self->account_list, position, removed,
                       items ? items->pdata : NULL, added);

  xmpp_update_connected (self);
}

static void
chatty_xmpp_get_property (GObject    *object,
                          guint       prop_id,
                          GValue     *value,
                          GParamSpec *pspec)
{
  ChattyXmpp *self = (ChattyXmpp *)object;

  switch (prop_id)
    {
    case PROP_CONNECTED:
      g_value_set_boolean (value, self->connected);
      break;

    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
chatty_xmpp_finalize (GObject *object)
{
  ChattyXmpp *self = (ChattyXmpp *)object;

  g_list_store_remove_all (self->list_of_chat_list);
  g_list_store_remove_all (self->list_of_contact_list);
  g_list_store_remove_all (self->account_list);

  g_clear_object (&self->chat_list);
  g_clear_object (&self->list_of_chat_list);
  g_clear_object (&self->contact_list);
  g_clear_object (&self->list_of_contact_list);
  g_clear_object (&self->account_list);
  g_clear_object (&self->client);

  G_OBJECT_CLASS (chatty_xmpp_parent_class)->finalize (object);
}

static void
chatty_xmpp_class_init (ChattyXmppClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->get_property = chatty_xmpp_get_property;
  object_class->finalize = chatty_xmpp_finalize;

  /**
   * ChattyXmpp:connected:
   *
   * Whether at least one XMPP account is connected
   */
  properties[PROP_CONNECTED] =
    g_param_spec_boolean ("connected",
                          "Connected",
                          "Whether an XMPP account is connected",
                          FALSE,
                          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

  g_object_class_install_properties (object_class, N_PROPS, properties);
}

static void
chatty_xmpp_init (ChattyXmpp *self)
{
  GListModel *model;

  self->account_list = g_list_store_new (CHATTY_TYPE_ACCOUNT);
  self->list_of_chat_list = g_list_store_new (G_TYPE_LIST_MODEL);

  model = G_LIST_MODEL (self->list_of_chat_list);
  self->chat_list = gtk_flatten_list_model_new (g_object_ref (model));

  self->list_of_contact_list = g_list_store_new (G_TYPE_LIST_MODEL);
  model = G_LIST_MODEL (self->list_of_contact_list);
  self->contact_list = gtk_flatten_list_model_new (g_object_ref (model));
}

ChattyXmpp *
chatty_xmpp_new (gboolean disable_auto_login)
{
  ChattyXmpp *self;

  self = g_object_new (CHATTY_TYPE_XMPP, NULL);
  self->disable_auto_login = !!disable_auto_login;

  return self;
}

/**
 * chatty_xmpp_load:
 * @self: A #ChattyXmpp
 *
 * Start libdino, load the accounts and connect the enabled
 * ones unless auto login is disabled.  Does nothing if the
 * default #GApplication isn't a #ChattyDinoApplication, which
 * libdino needs to work.
 */
void
chatty_xmpp_load (ChattyXmpp *self)
{
  g_autofree char *data_path = NULL;
  g_autofree char *cache_path = NULL;
  g_autoptr(GError) error = NULL;
  GApplication *app;
  GListModel *accounts;
  guint n_items;

  g_return_if_fail (CHATTY_IS_XMPP (self));

  if (self->client)
    return;

  app = g_application_get_default ();
  if (!CHATTY_DINO_IS_APPLICATION (app)) {
    g_warning ("XMPP needs the application to be a ChattyDinoApplication");
    return;
  }

  self->client = chatty_dino_client_new (CHATTY_DINO_APPLICATION (app));

  data_path = g_build_filename (g_get_user_data_dir (), "chatty", "xmpp", NULL);
  cache_path = g_build_filename (g_get_user_cache_dir (), "chatty", "xmpp", NULL);
  chatty_dino_client_load (self->client, data_path, cache_path, CHATTY_APP_ID, &error);

  if (error) {
    g_warning ("Error starting XMPP: %s", error->message);
    g_clear_object (&self->client);
    return;
  }

  /* libdino has its own settings for these, ours are the ones that count */
  g_object_bind_property (chatty_settings_get_default (), "send-typing",
                          self->client, "send-typing",
                          G_BINDING_SYNC_CREATE);
  g_object_bind_property (chatty_settings_get_default (), "send-receipts",
                          self->client, "send-read-receipts",
                          G_BINDING_SYNC_CREATE);

  accounts = G_LIST_MODEL (chatty_dino_client_get_accounts (self->client));
  g_signal_connect_object (accounts, "items-changed",
                           G_CALLBACK (xmpp_account_list_changed_cb),
                           self, G_CONNECT_SWAPPED);
  n_items = g_list_model_get_n_items (accounts);
  xmpp_account_list_changed_cb (self, 0, 0, n_items, accounts);

  if (self->disable_auto_login)
    return;

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyAccount) account = NULL;

    account = g_list_model_get_item (G_LIST_MODEL (self->account_list), i);

    if (chatty_account_get_enabled (account))
      chatty_account_set_enabled (account, TRUE);
  }
}

/**
 * chatty_xmpp_is_connected:
 * @self: A #ChattyXmpp
 *
 * Returns: %TRUE if at least one XMPP account is connected.
 */
gboolean
chatty_xmpp_is_connected (ChattyXmpp *self)
{
  g_return_val_if_fail (CHATTY_IS_XMPP (self), FALSE);

  return self->connected;
}

GListModel *
chatty_xmpp_get_account_list (ChattyXmpp *self)
{
  g_return_val_if_fail (CHATTY_IS_XMPP (self), NULL);

  return G_LIST_MODEL (self->account_list);
}

/**
 * chatty_xmpp_get_chat_list:
 * @self: A #ChattyXmpp
 *
 * Returns: (transfer none): The open chats of all XMPP accounts.
 */
GListModel *
chatty_xmpp_get_chat_list (ChattyXmpp *self)
{
  g_return_val_if_fail (CHATTY_IS_XMPP (self), NULL);

  return G_LIST_MODEL (self->chat_list);
}

/**
 * chatty_xmpp_get_contact_list:
 * @self: A #ChattyXmpp
 *
 * Returns: (transfer none): The contacts of all XMPP accounts.
 * The items are #ChattyXmppBuddy.
 */
GListModel *
chatty_xmpp_get_contact_list (ChattyXmpp *self)
{
  g_return_val_if_fail (CHATTY_IS_XMPP (self), NULL);

  return G_LIST_MODEL (self->contact_list);
}

static void
xmpp_add_account_cb (GObject      *object,
                     GAsyncResult *result,
                     gpointer      user_data)
{
  ChattyXmpp *self;
  g_autoptr(GTask) task = user_data;
  g_autoptr(ChattyDinoAccount) dino_account = NULL;
  ChattyAccount *account;
  GError *error = NULL;
  g_autofree char *username = NULL;

  g_assert (G_IS_TASK (task));

  self = g_task_get_source_object (task);
  g_assert (CHATTY_IS_XMPP (self));

  dino_account = chatty_dino_client_add_account_finish (self->client, result, &error);
  CHATTY_DEBUG_DETAILED (g_task_get_task_data (task), "Adding %s, account:",
                         CHATTY_LOG_SUCESS (!error));

  if (error) {
    g_task_return_error (task, error);
    return;
  }

  /* The account list got the new account when it was added to the client */
  username = chatty_dino_account_get_jid (dino_account);
  account = chatty_xmpp_find_account_with_name (self, username);

  if (account)
    g_task_return_pointer (task, g_object_ref (account), g_object_unref);
  else
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED,
                             "Account “%s” vanished", username);
}

/**
 * chatty_xmpp_add_account_async:
 * @self: A #ChattyXmpp
 * @username: The XMPP address, like user@example.com
 * @password: The password of the account
 * @cancellable: (nullable): A #GCancellable
 * @callback: A #GAsyncReadyCallback
 * @user_data: The user data for @callback
 *
 * Add an XMPP account.  The password is stored in the keyring.
 * The new account isn't enabled.
 */
void
chatty_xmpp_add_account_async (ChattyXmpp          *self,
                               const char          *username,
                               const char          *password,
                               GCancellable        *cancellable,
                               GAsyncReadyCallback  callback,
                               gpointer             user_data)
{
  GTask *task;

  g_return_if_fail (CHATTY_IS_XMPP (self));
  g_return_if_fail (username && *username);
  g_return_if_fail (password && *password);

  task = g_task_new (self, cancellable, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_add_account_async);
  g_task_set_task_data (task, g_strdup (username), g_free);

  if (!self->client) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_NOT_INITIALIZED,
                             "XMPP isn't available");
    g_object_unref (task);
    return;
  }

  CHATTY_DEBUG (username, "Adding account");
  chatty_dino_client_add_account (self->client, username, password,
                                  xmpp_add_account_cb, task);
}

/**
 * chatty_xmpp_add_account_finish:
 * @self: A #ChattyXmpp
 * @result: A #GAsyncResult
 * @error: (nullable): A #GError
 *
 * Returns: (transfer full): The new account or %NULL on error.
 */
ChattyAccount *
chatty_xmpp_add_account_finish (ChattyXmpp    *self,
                                GAsyncResult  *result,
                                GError       **error)
{
  g_return_val_if_fail (CHATTY_IS_XMPP (self), NULL);
  g_return_val_if_fail (G_IS_TASK (result), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

static void
xmpp_delete_account_cb (GObject      *object,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  ChattyXmpp *self;
  ChattyAccount *account;
  g_autoptr(GTask) task = user_data;
  GError *error = NULL;

  g_assert (G_IS_TASK (task));

  self = g_task_get_source_object (task);
  account = g_task_get_task_data (task);
  g_assert (CHATTY_IS_XMPP (self));
  g_assert (CHATTY_IS_XMPP_ACCOUNT (account));

  chatty_dino_client_delete_account_finish (self->client, result, &error);
  CHATTY_DEBUG_DETAILED (chatty_item_get_username (CHATTY_ITEM (account)),
                         "Deleting %s, account:", CHATTY_LOG_SUCESS (!error));

  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

void
chatty_xmpp_delete_account_async (ChattyXmpp          *self,
                                  ChattyAccount       *account,
                                  GCancellable        *cancellable,
                                  GAsyncReadyCallback  callback,
                                  gpointer             user_data)
{
  GTask *task;

  g_return_if_fail (CHATTY_IS_XMPP (self));
  g_return_if_fail (CHATTY_IS_XMPP_ACCOUNT (account));
  g_return_if_fail (self->client);

  task = g_task_new (self, cancellable, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_delete_account_async);
  g_task_set_task_data (task, g_object_ref (account), g_object_unref);

  CHATTY_DEBUG (chatty_item_get_username (CHATTY_ITEM (account)), "Deleting account");
  chatty_dino_client_delete_account (self->client,
                                     chatty_xmpp_account_get_dino_account (CHATTY_XMPP_ACCOUNT (account)),
                                     xmpp_delete_account_cb, task);
}

gboolean
chatty_xmpp_delete_account_finish (ChattyXmpp    *self,
                                   GAsyncResult  *result,
                                   GError       **error)
{
  g_return_val_if_fail (CHATTY_IS_XMPP (self), FALSE);
  g_return_val_if_fail (G_IS_TASK (result), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}

/**
 * chatty_xmpp_find_account_with_name:
 * @self: A #ChattyXmpp
 * @account_id: The XMPP address of the account
 *
 * Returns: (transfer none) (nullable): The account with the
 * address @account_id.
 */
ChattyAccount *
chatty_xmpp_find_account_with_name (ChattyXmpp *self,
                                    const char *account_id)
{
  GListModel *account_list;
  guint n_items;

  g_return_val_if_fail (CHATTY_IS_XMPP (self), NULL);
  g_return_val_if_fail (account_id && *account_id, NULL);

  account_list = G_LIST_MODEL (self->account_list);
  n_items = g_list_model_get_n_items (account_list);

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyAccount) account = NULL;

    account = g_list_model_get_item (account_list, i);

    if (g_strcmp0 (chatty_item_get_username (CHATTY_ITEM (account)), account_id) == 0)
      return account;
  }

  return NULL;
}

/**
 * chatty_xmpp_find_chat_with_name:
 * @self: A #ChattyXmpp
 * @account_id: The XMPP address of the account
 * @chat_id: The XMPP address of the contact or the group chat
 *
 * Returns: (transfer none) (nullable): The open chat with @chat_id
 * of the account @account_id.
 */
ChattyChat *
chatty_xmpp_find_chat_with_name (ChattyXmpp *self,
                                 const char *account_id,
                                 const char *chat_id)
{
  ChattyAccount *account;

  g_return_val_if_fail (CHATTY_IS_XMPP (self), NULL);
  g_return_val_if_fail (account_id && *account_id, NULL);
  g_return_val_if_fail (chat_id && *chat_id, NULL);

  account = chatty_xmpp_find_account_with_name (self, account_id);

  if (!account)
    return NULL;

  return chatty_xmpp_account_find_chat (CHATTY_XMPP_ACCOUNT (account), chat_id);
}
