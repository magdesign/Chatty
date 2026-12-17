/* chatty-xmpp-account.c
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-xmpp-account"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <glib/gi18n.h>
#include <adwaita.h>

#include "chatty-manager.h"
#include "chatty-utils.h"
#include "chatty-xmpp-buddy.h"
#include "chatty-xmpp-chat.h"
#include "chatty-xmpp-account.h"
#include "chatty-log.h"

/**
 * SECTION: chatty-xmpp-account
 * @title: ChattyXmppAccount
 * @short_description: An XMPP account
 *
 * The account itself is handled by libdino, this wraps the
 * #ChattyDinoAccount of the glue code in a #ChattyAccount.
 */

struct _ChattyXmppAccount
{
  ChattyAccount      parent_instance;

  ChattyDinoAccount *dino_account;
  char              *username;

  GListStore        *chat_list;
  GListStore        *buddy_list;
  /* Has the picture of the account */
  ChattyXmppBuddy   *avatar_buddy;

  /* Whether the user was asked about the password that's wrong now */
  gboolean           password_asked;

  /* OMEMO fingerprints: of this device and of the account's other ones */
  GtkStringObject   *device_fp;
  GListStore        *fp_list;
};

G_DEFINE_TYPE (ChattyXmppAccount, chatty_xmpp_account, CHATTY_TYPE_ACCOUNT)

/* The chat lists built on ours are sorted by the time of the last message,
 * tell them to have a look at the chat again */
static void
xmpp_account_chat_time_changed_cb (ChattyXmppAccount *self,
                                   GParamSpec        *pspec,
                                   ChattyChat        *chat)
{
  guint position;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));
  g_assert (CHATTY_IS_CHAT (chat));

  if (chatty_utils_get_item_position (G_LIST_MODEL (self->chat_list), chat, &position))
    g_list_model_items_changed (G_LIST_MODEL (self->chat_list), position, 1, 1);
}

static void
xmpp_account_conversations_changed_cb (ChattyXmppAccount *self,
                                       guint              position,
                                       guint              removed,
                                       guint              added,
                                       GListModel        *model)
{
  g_autoptr(GPtrArray) items = NULL;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));
  g_assert (G_IS_LIST_MODEL (model));

  for (guint i = position; i < position + added; i++) {
    g_autoptr(ChattyDinoConversation) conversation = NULL;
    ChattyXmppChat *chat;

    if (!items)
      items = g_ptr_array_new_with_free_func (g_object_unref);

    conversation = g_list_model_get_item (model, i);
    chat = chatty_xmpp_chat_new (CHATTY_ACCOUNT (self), conversation);
    g_signal_connect_object (chat, "notify::last-message-time",
                             G_CALLBACK (xmpp_account_chat_time_changed_cb),
                             self, G_CONNECT_SWAPPED);
    g_ptr_array_add (items, chat);
  }

  g_list_store_splice (self->chat_list, position, removed,
                       items ? items->pdata : NULL, added);
}

static void
xmpp_account_contact_name_changed_cb (ChattyXmppBuddy   *buddy,
                                      GParamSpec        *pspec,
                                      ChattyDinoContact *contact)
{
  g_assert (CHATTY_IS_XMPP_BUDDY (buddy));
  g_assert (CHATTY_DINO_IS_CONTACT (contact));

  chatty_xmpp_buddy_set_name (buddy, chatty_dino_contact_get_name (contact));
}

static void
xmpp_account_contacts_changed_cb (ChattyXmppAccount *self,
                                  guint              position,
                                  guint              removed,
                                  guint              added,
                                  GListModel        *model)
{
  g_autoptr(GPtrArray) items = NULL;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));
  g_assert (G_IS_LIST_MODEL (model));

  for (guint i = position; i < position + added; i++) {
    g_autoptr(ChattyDinoContact) contact = NULL;
    ChattyXmppBuddy *buddy;

    if (!items)
      items = g_ptr_array_new_with_free_func (g_object_unref);

    contact = g_list_model_get_item (model, i);
    buddy = chatty_xmpp_buddy_new_contact (CHATTY_ACCOUNT (self),
                                           chatty_dino_contact_get_jid (contact),
                                           chatty_dino_contact_get_name (contact));
    g_signal_connect_object (contact, "notify::name",
                             G_CALLBACK (xmpp_account_contact_name_changed_cb),
                             buddy, G_CONNECT_SWAPPED);
    g_ptr_array_add (items, buddy);
  }

  g_list_store_splice (self->buddy_list, position, removed,
                       items ? items->pdata : NULL, added);
}

static void
xmpp_account_contact_request_response_cb (AdwAlertDialog *dialog,
                                          const char     *response,
                                          gpointer        user_data)
{
  ChattyXmppAccount *self = user_data;
  g_autoptr(GError) error = NULL;
  const char *username;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  /* Closing the dialog leaves the request for later */
  if (g_strcmp0 (response, "accept") != 0 && g_strcmp0 (response, "deny") != 0)
    return;

  username = g_object_get_data (G_OBJECT (dialog), "username");
  chatty_dino_account_answer_contact_request (self->dino_account, username,
                                              g_strcmp0 (response, "accept") == 0,
                                              &error);
  if (error)
    g_warning ("Failed to answer contact request: %s", error->message);
}

static void
xmpp_account_contact_request_cb (ChattyXmppAccount *self,
                                 const char        *username)
{
  AdwDialog *dialog;
  GtkWindow *window;
  GApplication *app;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));
  g_assert (username && *username);

  app = g_application_get_default ();
  window = GTK_IS_APPLICATION (app) ? gtk_application_get_active_window (GTK_APPLICATION (app)) : NULL;

  /* Without a window to ask in, the server asks again on the next login */
  if (!window)
    return;

  CHATTY_DEBUG (username, "Contact request from");

  dialog = adw_alert_dialog_new (_("Contact Request"), NULL);
  adw_alert_dialog_format_body (ADW_ALERT_DIALOG (dialog),
                                /* TRANSLATORS: The first %s is the XMPP address of somebody else,
                                 * the second %s is the address of the user's account */
                                _("%s wants to add you (%s) as contact. "
                                  "Contacts can see when you are online."),
                                username, self->username);
  adw_alert_dialog_add_responses (ADW_ALERT_DIALOG (dialog),
                                  "later", _("_Later"),
                                  "deny", _("_Deny"),
                                  "accept", _("_Accept"),
                                  NULL);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (dialog), "deny", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (dialog), "accept", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (dialog), "later");
  adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (dialog), "later");

  g_object_set_data_full (G_OBJECT (dialog), "username", g_strdup (username), g_free);
  g_signal_connect_object (dialog, "response",
                           G_CALLBACK (xmpp_account_contact_request_response_cb),
                           self, 0);

  adw_dialog_present (dialog, GTK_WIDGET (window));
}

static void
xmpp_account_accept_invitation_cb (GObject      *object,
                                   GAsyncResult *result,
                                   gpointer      user_data)
{
  g_autoptr(ChattyXmppAccount) self = user_data;
  g_autoptr(ChattyDinoConversation) conversation = NULL;
  g_autoptr(GError) error = NULL;
  g_autofree char *chat_id = NULL;
  GtkWindow *window = NULL;
  GApplication *app;
  ChattyChat *chat;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  conversation = chatty_dino_account_accept_invitation_finish (CHATTY_DINO_ACCOUNT (object),
                                                              result, &error);

  if (conversation) {
    /* The conversation is in our chat list by now */
    chat_id = chatty_dino_conversation_get_jid (conversation);
    chat = chatty_xmpp_account_find_chat (self, chat_id);

    if (chat)
      chatty_manager_open_chat (chatty_manager_get_default (), chat);
    return;
  }

  g_warning ("Failed to join group chat: %s", error->message);

  app = g_application_get_default ();
  if (GTK_IS_APPLICATION (app))
    window = gtk_application_get_active_window (GTK_APPLICATION (app));

  if (window) {
    AdwDialog *dialog;

    dialog = adw_alert_dialog_new (_("Failed to Join Group Chat"), error->message);
    adw_alert_dialog_add_response (ADW_ALERT_DIALOG (dialog), "close", _("Close"));
    adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (dialog), "close");
    adw_dialog_present (dialog, GTK_WIDGET (window));
  }
}

static void
xmpp_account_invitation_response_cb (AdwAlertDialog *dialog,
                                     const char     *response,
                                     gpointer        user_data)
{
  ChattyXmppAccount *self = user_data;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  if (g_strcmp0 (response, "join") != 0)
    return;

  chatty_dino_account_accept_invitation (self->dino_account,
                                         g_object_get_data (G_OBJECT (dialog), "room"),
                                         xmpp_account_accept_invitation_cb,
                                         g_object_ref (self));
}

static void
xmpp_account_invitation_cb (ChattyXmppAccount *self,
                            const char        *room,
                            const char        *inviter,
                            const char        *reason)
{
  g_autoptr(GString) body = NULL;
  AdwDialog *dialog;
  GtkWindow *window;
  GApplication *app;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));
  g_assert (room && *room);
  g_assert (inviter && *inviter);

  app = g_application_get_default ();
  window = GTK_IS_APPLICATION (app) ? gtk_application_get_active_window (GTK_APPLICATION (app)) : NULL;

  /* Nobody to ask: whoever invited can do so again */
  if (!window)
    return;

  CHATTY_DEBUG (room, "Invitation from %s to", inviter);

  body = g_string_new (NULL);
  /* TRANSLATORS: The first %s is the XMPP address of somebody else, the second
   * %s is the address of the user's account, the third %s is the address of
   * a group chat */
  g_string_append_printf (body, _("%s invites you (%s) to the group chat %s."),
                          inviter, self->username, room);
  if (reason && *reason)
    g_string_append_printf (body, "\n\n“%s”", reason);

  /* The text comes from somebody else and is shown as it is, not as markup */
  dialog = adw_alert_dialog_new (_("Group Chat Invitation"), body->str);
  adw_alert_dialog_add_responses (ADW_ALERT_DIALOG (dialog),
                                  "ignore", _("_Ignore"),
                                  "join", _("_Join"),
                                  NULL);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (dialog), "join", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (dialog), "ignore");
  adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (dialog), "ignore");

  g_object_set_data_full (G_OBJECT (dialog), "room", g_strdup (room), g_free);
  g_signal_connect_object (dialog, "response",
                           G_CALLBACK (xmpp_account_invitation_response_cb),
                           self, 0);

  adw_dialog_present (dialog, GTK_WIDGET (window));
}

static void
xmpp_account_new_password_cb (GObject      *object,
                              GAsyncResult *result,
                              gpointer      user_data)
{
  ChattyXmppAccount *self = CHATTY_XMPP_ACCOUNT (object);
  g_autoptr(GError) error = NULL;

  /* If it's wrong again, the account says so again */
  if (!chatty_xmpp_account_set_password_finish (self, result, &error))
    g_warning ("Failed to save the password of %s: %s", self->username, error->message);
}

static void
xmpp_account_password_response_cb (AdwAlertDialog *dialog,
                                   const char     *response,
                                   gpointer        user_data)
{
  ChattyXmppAccount *self = user_data;
  GtkEditable *entry;
  const char *password;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  if (g_strcmp0 (response, "login") != 0)
    return;

  entry = g_object_get_data (G_OBJECT (dialog), "entry");
  password = gtk_editable_get_text (entry);

  if (!password || !*password)
    return;

  /* Ask again if this one is wrong as well */
  self->password_asked = FALSE;
  chatty_xmpp_account_set_password_async (self, password,
                                          xmpp_account_new_password_cb, NULL);
}

static void
xmpp_account_password_entry_changed_cb (AdwAlertDialog *dialog,
                                        GtkEditable    *entry)
{
  const char *password;

  g_assert (ADW_IS_ALERT_DIALOG (dialog));

  password = gtk_editable_get_text (entry);
  adw_alert_dialog_set_response_enabled (dialog, "login", password && *password);
}

/* The server refused the password: it was changed elsewhere, or it's gone
 * from the keyring.  Ask for it once, the account details have it as well. */
static void
xmpp_account_error_changed_cb (ChattyXmppAccount *self)
{
  GtkWidget *entry;
  AdwDialog *dialog;
  GtkWindow *window;
  GApplication *app;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  if (chatty_dino_account_get_error (self->dino_account) != CHATTY_DINO_ACCOUNT_ERROR_AUTHENTICATION) {
    if (chatty_dino_account_get_error (self->dino_account) == CHATTY_DINO_ACCOUNT_ERROR_NONE &&
        chatty_dino_account_get_state (self->dino_account) == CHATTY_DINO_ACCOUNT_STATE_CONNECTED)
      self->password_asked = FALSE;
    return;
  }

  if (self->password_asked || !chatty_dino_account_get_enabled (self->dino_account))
    return;

  app = g_application_get_default ();
  window = GTK_IS_APPLICATION (app) ? gtk_application_get_active_window (GTK_APPLICATION (app)) : NULL;

  if (!window)
    return;

  self->password_asked = TRUE;

  dialog = adw_alert_dialog_new (_("Wrong Password"), NULL);
  adw_alert_dialog_format_body (ADW_ALERT_DIALOG (dialog),
                                /* TRANSLATORS: %s is the address of an XMPP account */
                                _("The password of %s wasn't accepted. "
                                  "Enter the password of the account to log in."),
                                self->username);
  adw_alert_dialog_add_responses (ADW_ALERT_DIALOG (dialog),
                                  "cancel", _("_Cancel"),
                                  "login", _("_Log In"),
                                  NULL);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (dialog), "login", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_response_enabled (ADW_ALERT_DIALOG (dialog), "login", FALSE);
  adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (dialog), "login");
  adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (dialog), "cancel");

  entry = gtk_password_entry_new ();
  gtk_password_entry_set_show_peek_icon (GTK_PASSWORD_ENTRY (entry), TRUE);
  g_object_set (entry, "activates-default", TRUE, NULL);
  adw_alert_dialog_set_extra_child (ADW_ALERT_DIALOG (dialog), entry);
  adw_dialog_set_focus (dialog, entry);

  g_object_set_data (G_OBJECT (dialog), "entry", entry);
  g_signal_connect_object (entry, "changed",
                           G_CALLBACK (xmpp_account_password_entry_changed_cb),
                           dialog, G_CONNECT_SWAPPED);
  g_signal_connect_object (dialog, "response",
                           G_CALLBACK (xmpp_account_password_response_cb),
                           self, 0);

  adw_dialog_present (dialog, GTK_WIDGET (window));
}

static void
xmpp_account_state_changed_cb (ChattyXmppAccount *self)
{
  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  CHATTY_TRACE (self->username, "status changed to %d, user:",
                chatty_account_get_status (CHATTY_ACCOUNT (self)));
  g_object_notify (G_OBJECT (self), "status");
}

static void
xmpp_account_enabled_changed_cb (ChattyXmppAccount *self)
{
  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  g_object_notify (G_OBJECT (self), "enabled");
}

static void
xmpp_account_alias_changed_cb (ChattyXmppAccount *self)
{
  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  g_object_notify (G_OBJECT (self), "name");
}

static const char *
chatty_xmpp_account_get_protocol_name (ChattyAccount *account)
{
  return "XMPP";
}

static ChattyStatus
chatty_xmpp_account_get_status (ChattyAccount *account)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)account;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  switch (chatty_dino_account_get_state (self->dino_account)) {
  case CHATTY_DINO_ACCOUNT_STATE_CONNECTED:
    return CHATTY_CONNECTED;

  case CHATTY_DINO_ACCOUNT_STATE_CONNECTING:
    return CHATTY_CONNECTING;

  case CHATTY_DINO_ACCOUNT_STATE_DISCONNECTED:
  default:
    return CHATTY_DISCONNECTED;
  }
}

static gboolean
chatty_xmpp_account_get_enabled (ChattyAccount *account)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)account;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  return chatty_dino_account_get_enabled (self->dino_account);
}

static void
chatty_xmpp_account_set_enabled (ChattyAccount *account,
                                 gboolean       enable)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)account;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  CHATTY_DEBUG (self->username, "%s account", enable ? "Enabling" : "Disabling");
  chatty_dino_account_set_enabled (self->dino_account, !!enable);
}

static void
chatty_xmpp_account_connect (ChattyAccount *account,
                             gboolean       delay)
{
  chatty_xmpp_account_set_enabled (account, TRUE);
}

static void
chatty_xmpp_account_disconnect (ChattyAccount *account)
{
  chatty_xmpp_account_set_enabled (account, FALSE);
}

static const char *
chatty_xmpp_account_get_password (ChattyAccount *account)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)account;
  const char *password;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  password = chatty_dino_account_get_password (self->dino_account);

  return password ? password : "";
}

static void
xmpp_account_set_password_cb (GObject      *object,
                              GAsyncResult *result,
                              gpointer      user_data)
{
  g_autoptr(GTask) task = user_data;
  GError *error = NULL;

  g_assert (G_IS_TASK (task));

  chatty_dino_account_set_password_finish (CHATTY_DINO_ACCOUNT (object), result, &error);

  if (error)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

static void
xmpp_account_password_saved_cb (GObject      *object,
                                GAsyncResult *result,
                                gpointer      user_data)
{
  ChattyXmppAccount *self = CHATTY_XMPP_ACCOUNT (object);
  g_autoptr(GError) error = NULL;

  if (!chatty_xmpp_account_set_password_finish (self, result, &error))
    g_warning ("Failed to save the password of %s: %s", self->username, error->message);
}

static void
chatty_xmpp_account_set_password (ChattyAccount *account,
                                  const char    *password)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)account;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  if (!password || !*password ||
      g_strcmp0 (password, chatty_dino_account_get_password (self->dino_account)) == 0)
    return;

  chatty_xmpp_account_set_password_async (self, password,
                                          xmpp_account_password_saved_cb, NULL);
}

static gboolean
chatty_xmpp_account_get_remember_password (ChattyAccount *account)
{
  /* The password is always kept in the keyring */
  return TRUE;
}

static GtkStringObject *
xmpp_account_fingerprint_new (ChattyDinoOmemoDevice *device)
{
  GtkStringObject *object;

  g_assert (CHATTY_DINO_IS_OMEMO_DEVICE (device));

  object = gtk_string_object_new (chatty_dino_omemo_device_get_fingerprint (device));
  g_object_set_data_full (G_OBJECT (object), "device-id",
                          g_strdup_printf ("%d", chatty_dino_omemo_device_get_device_id (device)),
                          g_free);

  return object;
}

static GtkStringObject *
chatty_xmpp_account_get_device_fp (ChattyAccount *account)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)account;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  return self->device_fp;
}

static GListModel *
chatty_xmpp_account_get_fp_list (ChattyAccount *account)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)account;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  return G_LIST_MODEL (self->fp_list);
}

static void
chatty_xmpp_account_load_fp_async (ChattyAccount       *account,
                                   GAsyncReadyCallback  callback,
                                   gpointer             user_data)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)account;
  g_autoptr(ChattyDinoOmemoDevice) own_device = NULL;
  g_autoptr(GListStore) devices = NULL;
  g_autoptr(GTask) task = NULL;
  guint n_items;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_account_load_fp_async);

  g_clear_object (&self->device_fp);
  g_list_store_remove_all (self->fp_list);

  /* The keys are in a local database, no need to wait for anything */
  own_device = chatty_dino_account_get_own_omemo_device (self->dino_account);
  if (own_device)
    self->device_fp = xmpp_account_fingerprint_new (own_device);

  devices = chatty_dino_account_get_omemo_devices (self->dino_account, self->username);
  n_items = g_list_model_get_n_items (G_LIST_MODEL (devices));

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyDinoOmemoDevice) device = NULL;
    g_autoptr(GtkStringObject) fingerprint = NULL;

    device = g_list_model_get_item (G_LIST_MODEL (devices), i);

    /* Devices that are gone can't read anything we send */
    if (!chatty_dino_omemo_device_get_active (device))
      continue;

    fingerprint = xmpp_account_fingerprint_new (device);
    g_list_store_append (self->fp_list, fingerprint);
  }

  g_task_return_boolean (task, TRUE);
}

static gboolean
chatty_xmpp_account_load_fp_finish (ChattyAccount  *account,
                                    GAsyncResult   *result,
                                    GError        **error)
{
  g_assert (CHATTY_IS_XMPP_ACCOUNT (account));
  g_assert (G_IS_TASK (result));

  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
chatty_xmpp_account_leave_chat_async (ChattyAccount       *account,
                                      ChattyChat          *chat,
                                      GAsyncReadyCallback  callback,
                                      gpointer             user_data)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)account;
  g_autoptr(GTask) task = NULL;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));
  g_assert (CHATTY_IS_XMPP_CHAT (chat));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_account_leave_chat_async);

  /* Removes the chat from the chat list as well */
  chatty_xmpp_chat_delete (CHATTY_XMPP_CHAT (chat));
  g_task_return_boolean (task, TRUE);
}

static gboolean
chatty_xmpp_account_leave_chat_finish (ChattyAccount  *account,
                                       GAsyncResult   *result,
                                       GError        **error)
{
  g_assert (CHATTY_IS_XMPP_ACCOUNT (account));
  g_assert (G_IS_TASK (result));

  return g_task_propagate_boolean (G_TASK (result), error);
}

static GListModel *
chatty_xmpp_account_get_buddies (ChattyAccount *account)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)account;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  return G_LIST_MODEL (self->buddy_list);
}

static gboolean
chatty_xmpp_account_buddy_exists (ChattyAccount *account,
                                  const char    *buddy_username)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)account;
  guint n_items;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  if (!buddy_username || !*buddy_username)
    return FALSE;

  n_items = g_list_model_get_n_items (G_LIST_MODEL (self->buddy_list));

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyItem) buddy = NULL;

    buddy = g_list_model_get_item (G_LIST_MODEL (self->buddy_list), i);

    if (g_ascii_strcasecmp (chatty_item_get_username (buddy), buddy_username) == 0)
      return TRUE;
  }

  return FALSE;
}

static void
chatty_xmpp_account_start_direct_chat_async (ChattyAccount       *account,
                                             GPtrArray           *buddies,
                                             GAsyncReadyCallback  callback,
                                             gpointer             user_data)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)account;
  g_autoptr(GPtrArray) buddy_list = buddies;
  g_autoptr(ChattyDinoConversation) conversation = NULL;
  g_autoptr(GTask) task = NULL;
  g_autofree char *chat_id = NULL;
  ChattyChat *chat;
  GError *error = NULL;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_account_start_direct_chat_async);

  if (!buddy_list || buddy_list->len != 1) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                             "XMPP chats are started with exactly one contact");
    return;
  }

  conversation = chatty_dino_account_start_chat (self->dino_account,
                                                 buddy_list->pdata[0], &error);
  if (error) {
    g_task_return_error (task, error);
    return;
  }

  /* The conversation is in our chat list by now */
  chat_id = chatty_dino_conversation_get_jid (conversation);
  chat = chatty_xmpp_account_find_chat (self, chat_id);

  if (!chat) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED,
                             "Chat with “%s” vanished", chat_id);
    return;
  }

  chatty_manager_open_chat (chatty_manager_get_default (), chat);
  g_task_return_boolean (task, TRUE);
}

static gboolean
chatty_xmpp_account_start_direct_chat_finish (ChattyAccount  *account,
                                              GAsyncResult   *result,
                                              GError        **error)
{
  g_assert (CHATTY_IS_XMPP_ACCOUNT (account));
  g_assert (G_IS_TASK (result));

  return g_task_propagate_boolean (G_TASK (result), error);
}

static ChattyProtocol
chatty_xmpp_account_get_protocols (ChattyItem *item)
{
  return CHATTY_PROTOCOL_XMPP;
}

static const char *
chatty_xmpp_account_get_name (ChattyItem *item)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)item;
  const char *alias;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  alias = chatty_dino_account_get_alias (self->dino_account);

  return alias ? alias : "";
}

static void
chatty_xmpp_account_set_name (ChattyItem *item,
                              const char *name)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)item;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  chatty_dino_account_set_alias (self->dino_account, name);
}

static void
xmpp_account_avatar_changed_cb (ChattyXmppAccount *self)
{
  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  g_signal_emit_by_name (self, "avatar-changed", 0);
}

static GdkPixbuf *
chatty_xmpp_account_get_avatar (ChattyItem *item)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)item;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  if (!self->avatar_buddy) {
    self->avatar_buddy = chatty_xmpp_buddy_new (self->username, NULL);
    chatty_xmpp_buddy_set_dino_account (self->avatar_buddy, self->dino_account);
    g_signal_connect_object (self->avatar_buddy, "avatar-changed",
                             G_CALLBACK (xmpp_account_avatar_changed_cb),
                             self, G_CONNECT_SWAPPED);
  }

  return chatty_item_get_avatar (CHATTY_ITEM (self->avatar_buddy));
}

static const char *
chatty_xmpp_account_get_username (ChattyItem *item)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)item;

  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  return self->username;
}

static void
chatty_xmpp_account_finalize (GObject *object)
{
  ChattyXmppAccount *self = (ChattyXmppAccount *)object;

  g_list_store_remove_all (self->chat_list);
  g_list_store_remove_all (self->fp_list);

  g_clear_object (&self->chat_list);
  g_clear_object (&self->buddy_list);
  g_clear_object (&self->avatar_buddy);
  g_clear_object (&self->fp_list);
  g_clear_object (&self->device_fp);
  g_clear_object (&self->dino_account);
  g_clear_pointer (&self->username, g_free);

  G_OBJECT_CLASS (chatty_xmpp_account_parent_class)->finalize (object);
}

static void
chatty_xmpp_account_class_init (ChattyXmppAccountClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  ChattyItemClass *item_class = CHATTY_ITEM_CLASS (klass);
  ChattyAccountClass *account_class = CHATTY_ACCOUNT_CLASS (klass);

  object_class->finalize = chatty_xmpp_account_finalize;

  item_class->get_protocols = chatty_xmpp_account_get_protocols;
  item_class->get_name = chatty_xmpp_account_get_name;
  item_class->set_name = chatty_xmpp_account_set_name;
  item_class->get_username = chatty_xmpp_account_get_username;
  item_class->get_avatar = chatty_xmpp_account_get_avatar;

  account_class->get_protocol_name = chatty_xmpp_account_get_protocol_name;
  account_class->get_status = chatty_xmpp_account_get_status;
  account_class->get_enabled = chatty_xmpp_account_get_enabled;
  account_class->set_enabled = chatty_xmpp_account_set_enabled;
  account_class->connect = chatty_xmpp_account_connect;
  account_class->disconnect = chatty_xmpp_account_disconnect;
  account_class->get_password = chatty_xmpp_account_get_password;
  account_class->set_password = chatty_xmpp_account_set_password;
  account_class->get_remember_password = chatty_xmpp_account_get_remember_password;
  account_class->get_device_fp = chatty_xmpp_account_get_device_fp;
  account_class->get_fp_list = chatty_xmpp_account_get_fp_list;
  account_class->load_fp_async = chatty_xmpp_account_load_fp_async;
  account_class->load_fp_finish = chatty_xmpp_account_load_fp_finish;
  account_class->leave_chat_async = chatty_xmpp_account_leave_chat_async;
  account_class->leave_chat_finish = chatty_xmpp_account_leave_chat_finish;
  account_class->get_buddies = chatty_xmpp_account_get_buddies;
  account_class->buddy_exists = chatty_xmpp_account_buddy_exists;
  account_class->start_direct_chat_async = chatty_xmpp_account_start_direct_chat_async;
  account_class->start_direct_chat_finish = chatty_xmpp_account_start_direct_chat_finish;
}

static void
chatty_xmpp_account_init (ChattyXmppAccount *self)
{
  self->chat_list = g_list_store_new (CHATTY_TYPE_XMPP_CHAT);
  self->buddy_list = g_list_store_new (CHATTY_TYPE_XMPP_BUDDY);
  self->fp_list = g_list_store_new (GTK_TYPE_STRING_OBJECT);
}

ChattyXmppAccount *
chatty_xmpp_account_new (ChattyDinoAccount *dino_account)
{
  ChattyXmppAccount *self;
  GListModel *conversations, *contacts;

  g_return_val_if_fail (CHATTY_DINO_IS_ACCOUNT (dino_account), NULL);

  self = g_object_new (CHATTY_TYPE_XMPP_ACCOUNT, NULL);
  self->dino_account = g_object_ref (dino_account);
  self->username = chatty_dino_account_get_jid (dino_account);

  conversations = G_LIST_MODEL (chatty_dino_account_get_conversations (dino_account));
  g_signal_connect_object (conversations, "items-changed",
                           G_CALLBACK (xmpp_account_conversations_changed_cb),
                           self, G_CONNECT_SWAPPED);
  xmpp_account_conversations_changed_cb (self, 0, 0,
                                         g_list_model_get_n_items (conversations),
                                         conversations);

  contacts = G_LIST_MODEL (chatty_dino_account_get_contacts (dino_account));
  g_signal_connect_object (contacts, "items-changed",
                           G_CALLBACK (xmpp_account_contacts_changed_cb),
                           self, G_CONNECT_SWAPPED);
  xmpp_account_contacts_changed_cb (self, 0, 0,
                                    g_list_model_get_n_items (contacts),
                                    contacts);

  g_signal_connect_object (dino_account, "notify::state",
                           G_CALLBACK (xmpp_account_state_changed_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (dino_account, "notify::enabled",
                           G_CALLBACK (xmpp_account_enabled_changed_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (dino_account, "notify::error",
                           G_CALLBACK (xmpp_account_error_changed_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (dino_account, "notify::state",
                           G_CALLBACK (xmpp_account_error_changed_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (dino_account, "invitation",
                           G_CALLBACK (xmpp_account_invitation_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (dino_account, "contact-request",
                           G_CALLBACK (xmpp_account_contact_request_cb),
                           self, G_CONNECT_SWAPPED);
  g_signal_connect_object (dino_account, "notify::alias",
                           G_CALLBACK (xmpp_account_alias_changed_cb),
                           self, G_CONNECT_SWAPPED);

  return self;
}

ChattyDinoAccount *
chatty_xmpp_account_get_dino_account (ChattyXmppAccount *self)
{
  g_return_val_if_fail (CHATTY_IS_XMPP_ACCOUNT (self), NULL);

  return self->dino_account;
}

/**
 * chatty_xmpp_account_get_chat_list:
 * @self: A #ChattyXmppAccount
 *
 * Returns: (transfer none): The open chats of the account.
 * The items are #ChattyXmppChat.
 */
GListModel *
chatty_xmpp_account_get_chat_list (ChattyXmppAccount *self)
{
  g_return_val_if_fail (CHATTY_IS_XMPP_ACCOUNT (self), NULL);

  return G_LIST_MODEL (self->chat_list);
}

/**
 * chatty_xmpp_account_find_chat:
 * @self: A #ChattyXmppAccount
 * @chat_id: The XMPP address of a contact or a group chat
 *
 * Returns: (transfer none) (nullable): The open chat with @chat_id.
 */
ChattyChat *
chatty_xmpp_account_find_chat (ChattyXmppAccount *self,
                               const char        *chat_id)
{
  GListModel *chat_list;
  guint n_items;

  g_return_val_if_fail (CHATTY_IS_XMPP_ACCOUNT (self), NULL);
  g_return_val_if_fail (chat_id && *chat_id, NULL);

  chat_list = G_LIST_MODEL (self->chat_list);
  n_items = g_list_model_get_n_items (chat_list);

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyXmppChat) chat = NULL;

    chat = g_list_model_get_item (chat_list, i);

    if (chatty_xmpp_chat_matches_id (chat, chat_id))
      return CHATTY_CHAT (chat);
  }

  return NULL;
}

/**
 * chatty_xmpp_account_add_contact:
 * @self: A #ChattyXmppAccount
 * @username: The XMPP address of the contact
 * @name: (nullable): The name to show for the contact
 * @error: (nullable): A #GError
 *
 * Add @username to the contact list of the account and ask
 * the contact to share the online status.  The account has to
 * be connected.
 *
 * Returns: %TRUE on success, %FALSE with @error set otherwise.
 */
gboolean
chatty_xmpp_account_add_contact (ChattyXmppAccount  *self,
                                 const char         *username,
                                 const char         *name,
                                 GError            **error)
{
  GError *local_error = NULL;

  g_return_val_if_fail (CHATTY_IS_XMPP_ACCOUNT (self), FALSE);
  g_return_val_if_fail (username && *username, FALSE);

  chatty_dino_account_add_contact (self->dino_account, username, name, &local_error);

  if (local_error) {
    g_propagate_error (error, local_error);
    return FALSE;
  }

  return TRUE;
}

static void
xmpp_account_join_room_cb (GObject      *object,
                           GAsyncResult *result,
                           gpointer      user_data)
{
  ChattyXmppAccount *self;
  g_autoptr(GTask) task = user_data;
  g_autoptr(ChattyDinoConversation) conversation = NULL;
  g_autofree char *chat_id = NULL;
  ChattyChat *chat;
  GError *error = NULL;

  g_assert (G_IS_TASK (task));

  self = g_task_get_source_object (task);
  g_assert (CHATTY_IS_XMPP_ACCOUNT (self));

  conversation = chatty_dino_account_join_room_finish (self->dino_account, result, &error);

  if (error) {
    g_task_return_error (task, error);
    return;
  }

  /* The conversation is in our chat list by now */
  chat_id = chatty_dino_conversation_get_jid (conversation);
  chat = chatty_xmpp_account_find_chat (self, chat_id);

  if (chat)
    g_task_return_pointer (task, g_object_ref (chat), g_object_unref);
  else
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED,
                             "Group chat “%s” vanished", chat_id);
}

/**
 * chatty_xmpp_account_join_room_async:
 * @self: A #ChattyXmppAccount
 * @room: The address of the group chat
 * @nick: (nullable): The nickname to use
 * @password: (nullable): The password of the group chat
 * @callback: A #GAsyncReadyCallback
 * @user_data: The user data for @callback
 *
 * Join the group chat @room.  It's created if it doesn't
 * exist and the server allows that.
 */
void
chatty_xmpp_account_join_room_async (ChattyXmppAccount   *self,
                                     const char          *room,
                                     const char          *nick,
                                     const char          *password,
                                     GAsyncReadyCallback  callback,
                                     gpointer             user_data)
{
  GTask *task;

  g_return_if_fail (CHATTY_IS_XMPP_ACCOUNT (self));
  g_return_if_fail (room && *room);

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_account_join_room_async);

  CHATTY_DEBUG (room, "Joining group chat");
  chatty_dino_account_join_room (self->dino_account, room, nick, password,
                                 xmpp_account_join_room_cb, task);
}

/**
 * chatty_xmpp_account_join_room_finish:
 * @self: A #ChattyXmppAccount
 * @result: A #GAsyncResult
 * @error: (nullable): A #GError
 *
 * Returns: (transfer full): The chat of the group chat or
 * %NULL on error.
 */
ChattyChat *
chatty_xmpp_account_join_room_finish (ChattyXmppAccount  *self,
                                      GAsyncResult       *result,
                                      GError            **error)
{
  g_return_val_if_fail (CHATTY_IS_XMPP_ACCOUNT (self), NULL);
  g_return_val_if_fail (G_IS_TASK (result), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

/**
 * chatty_xmpp_account_set_password_async:
 * @self: A #ChattyXmppAccount
 * @password: The new password
 * @callback: A #GAsyncReadyCallback
 * @user_data: The user data for @callback
 *
 * Use @password to log in.  The password is stored in the
 * keyring and the account reconnects if it's enabled.  This
 * doesn't change the password on the server.
 */
void
chatty_xmpp_account_set_password_async (ChattyXmppAccount   *self,
                                        const char          *password,
                                        GAsyncReadyCallback  callback,
                                        gpointer             user_data)
{
  GTask *task;

  g_return_if_fail (CHATTY_IS_XMPP_ACCOUNT (self));
  g_return_if_fail (password && *password);

  task = g_task_new (self, NULL, callback, user_data);
  g_task_set_source_tag (task, chatty_xmpp_account_set_password_async);

  chatty_dino_account_set_password (self->dino_account, password,
                                    xmpp_account_set_password_cb, task);
}

gboolean
chatty_xmpp_account_set_password_finish (ChattyXmppAccount  *self,
                                         GAsyncResult       *result,
                                         GError            **error)
{
  g_return_val_if_fail (CHATTY_IS_XMPP_ACCOUNT (self), FALSE);
  g_return_val_if_fail (G_IS_TASK (result), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}
