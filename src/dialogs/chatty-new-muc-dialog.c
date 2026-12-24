/*
 * Copyright (C) 2020 Purism SPC
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */



#define G_LOG_DOMAIN "chatty-new-muc-dialog"

#include "config.h"

#include <glib.h>
#include <glib/gi18n.h>
#include <glib-object.h>

#include "chatty-window.h"
#include "chatty-utils.h"
#include "chatty-manager.h"
#include "chatty-ma-account.h"
#include "chatty-xmpp-account.h"
#include "chatty-new-muc-dialog.h"


struct _ChattyNewMucDialog
{
  AdwWindow  parent_instance;

  GtkWidget *accounts_list;
  GtkWidget *button_join_chat;
  GtkWidget *entry_group_chat_id;
  GtkWidget *label_group_chat_room_alias;
  GtkWidget *label_group_chat_user_alias;
  GtkWidget *label_pw;
  GtkWidget *entry_group_chat_room_alias;
  GtkWidget *entry_group_chat_user_alias;
  GtkWidget *entry_group_chat_pw;
  GtkWidget *dummy_prefix_radio;

  ChattyAccount *selected_account;
};


G_DEFINE_TYPE (ChattyNewMucDialog, chatty_new_muc_dialog, ADW_TYPE_WINDOW)


static void
muc_dialog_cancel_clicked_cb (ChattyNewMucDialog *self)
{
  g_assert (CHATTY_IS_NEW_MUC_DIALOG (self));

  gtk_window_destroy (GTK_WINDOW (self));
}

static void
muc_dialog_join_room_cb (GObject      *object,
                         GAsyncResult *result,
                         gpointer      user_data)
{
  g_autoptr(ChattyNewMucDialog) self = user_data;
  g_autoptr(ChattyChat) chat = NULL;
  g_autoptr(GError) error = NULL;

  g_assert (CHATTY_IS_NEW_MUC_DIALOG (self));

  if (CHATTY_IS_MA_ACCOUNT (object))
    chat = chatty_ma_account_join_room_finish (CHATTY_MA_ACCOUNT (object), result, &error);
  else
    chat = chatty_xmpp_account_join_room_finish (CHATTY_XMPP_ACCOUNT (object), result, &error);

  if (error) {
    AdwDialog *dialog;

    gtk_widget_set_sensitive (GTK_WIDGET (self), TRUE);

    dialog = adw_alert_dialog_new (_("Error"), NULL);
    adw_alert_dialog_format_body (ADW_ALERT_DIALOG (dialog),
                                  _("Error joining group chat: %s"),
                                  error->message);
    adw_alert_dialog_add_response (ADW_ALERT_DIALOG (dialog), "close", _("Close"));
    adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (dialog), "close");
    adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (dialog), "close");
    adw_dialog_present (dialog, GTK_WIDGET (self));

    return;
  }

  chatty_manager_open_chat (chatty_manager_get_default (), chat);
  gtk_window_destroy (GTK_WINDOW (self));
}

static void
button_join_chat_clicked_cb (ChattyNewMucDialog *self)
{
  g_assert (CHATTY_IS_NEW_MUC_DIALOG (self));

  if (CHATTY_IS_MA_ACCOUNT (self->selected_account)) {
    gtk_widget_set_sensitive (GTK_WIDGET (self), FALSE);
    chatty_ma_account_join_room_async (CHATTY_MA_ACCOUNT (self->selected_account),
                                       gtk_editable_get_text (GTK_EDITABLE (self->entry_group_chat_id)),
                                       muc_dialog_join_room_cb,
                                       g_object_ref (self));
    return;
  }

  if (!CHATTY_IS_XMPP_ACCOUNT (self->selected_account)) {
    gtk_window_destroy (GTK_WINDOW (self));
    return;
  }

  /* Keep the dialog until we know whether joining worked */
  gtk_widget_set_sensitive (GTK_WIDGET (self), FALSE);
  chatty_xmpp_account_join_room_async (CHATTY_XMPP_ACCOUNT (self->selected_account),
                                       gtk_editable_get_text (GTK_EDITABLE (self->entry_group_chat_id)),
                                       gtk_editable_get_text (GTK_EDITABLE (self->entry_group_chat_user_alias)),
                                       gtk_editable_get_text (GTK_EDITABLE (self->entry_group_chat_pw)),
                                       muc_dialog_join_room_cb,
                                       g_object_ref (self));
}


static void
chat_name_changed_cb (ChattyNewMucDialog *self)
{
  const char *name;
  gboolean valid;

  g_assert (CHATTY_IS_NEW_MUC_DIALOG(self));

  name = gtk_editable_get_text (GTK_EDITABLE (self->entry_group_chat_id));

  if (CHATTY_IS_MA_ACCOUNT (self->selected_account)) {
    g_autofree char *room = chatty_utils_parse_matrix_id (name, NULL);

    valid = room && *room != '@';
  } else {
    /* Group chats have addresses like users: room@conference.example.com */
    valid = self->selected_account &&
      chatty_utils_username_is_valid (name, CHATTY_PROTOCOL_XMPP) == CHATTY_PROTOCOL_XMPP &&
      !chatty_account_buddy_exists (self->selected_account, name);
  }
  gtk_widget_set_sensitive (self->button_join_chat, valid);
}


static void
account_list_row_activated_cb (ChattyNewMucDialog *self,
                               GtkListBoxRow      *row,
                               GtkListBox         *box)
{
  ChattyAccount *account;
  GtkWidget       *prefix_radio;
  gboolean         is_matrix;

  g_assert (CHATTY_IS_NEW_MUC_DIALOG(self));

  account = g_object_get_data (G_OBJECT(row), "row-account");
  prefix_radio = g_object_get_data (G_OBJECT(row), "row-prefix");

  self->selected_account = account;

  gtk_check_button_set_active (GTK_CHECK_BUTTON (prefix_radio), TRUE);

  /* Matrix rooms have nothing but an address */
  is_matrix = CHATTY_IS_MA_ACCOUNT (account);
  gtk_widget_set_visible (self->label_group_chat_room_alias, !is_matrix);
  gtk_widget_set_visible (self->entry_group_chat_room_alias, !is_matrix);
  gtk_widget_set_visible (self->label_group_chat_user_alias, !is_matrix);
  gtk_widget_set_visible (self->entry_group_chat_user_alias, !is_matrix);
  gtk_widget_set_visible (self->label_pw, !is_matrix);
  gtk_widget_set_visible (self->entry_group_chat_pw, !is_matrix);
  gtk_entry_set_placeholder_text (GTK_ENTRY (self->entry_group_chat_id),
                                  is_matrix ? "#room:example.org" : "room@conference.example.org");
  chat_name_changed_cb (self);
}


static void
chatty_new_muc_add_account_to_list (ChattyNewMucDialog *self,
                                    ChattyAccount      *account)
{
  AdwActionRow *row;
  GtkWidget *prefix_radio_button;

  g_assert (CHATTY_IS_NEW_MUC_DIALOG (self));
  g_assert (CHATTY_IS_ACCOUNT (account));

  row = ADW_ACTION_ROW (adw_action_row_new ());
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), TRUE);
  g_object_set_data (G_OBJECT (row), "row-account", (gpointer)account);

  prefix_radio_button = gtk_check_button_new ();
  gtk_check_button_set_group (GTK_CHECK_BUTTON (prefix_radio_button),
                              GTK_CHECK_BUTTON (self->dummy_prefix_radio));
  gtk_widget_set_sensitive (prefix_radio_button, FALSE);

  g_object_set_data (G_OBJECT (row), "row-prefix", (gpointer)prefix_radio_button);

  adw_action_row_add_prefix (row, prefix_radio_button);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row),
                                 chatty_item_get_username (CHATTY_ITEM (account)));

  gtk_list_box_append (GTK_LIST_BOX (self->accounts_list), GTK_WIDGET (row));
}

static gboolean
chatty_new_muc_populate_account_list (ChattyNewMucDialog *self)
{
  gboolean       ret = FALSE;
  AdwActionRow  *row;
  GListModel    *accounts;
  guint          n_items;

  g_return_val_if_fail (CHATTY_IS_NEW_MUC_DIALOG(self), FALSE);

  accounts = chatty_manager_get_accounts (chatty_manager_get_default ());
  n_items = g_list_model_get_n_items (accounts);

  /* Group chats can be joined with connected Matrix and XMPP accounts */
  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyAccount) account = NULL;

    account = g_list_model_get_item (accounts, i);

    if ((!CHATTY_IS_XMPP_ACCOUNT (account) && !CHATTY_IS_MA_ACCOUNT (account)) ||
        chatty_account_get_status (account) != CHATTY_CONNECTED)
      continue;

    chatty_new_muc_add_account_to_list (self, account);
    ret = TRUE;
  }

  row = ADW_ACTION_ROW (gtk_list_box_get_row_at_index (GTK_LIST_BOX (self->accounts_list), 0));

  if (row) {
    account_list_row_activated_cb (self,
                                   GTK_LIST_BOX_ROW(row),
                                   GTK_LIST_BOX(self->accounts_list));
  }

  return ret;
}


static void
chatty_new_muc_dialog_class_init (ChattyNewMucDialogClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);

  gtk_widget_class_set_template_from_resource (widget_class,
                                               "/sm/puri/Chatty/"
                                               "ui/chatty-dialog-join-muc.ui");

  gtk_widget_class_bind_template_child (widget_class, ChattyNewMucDialog, accounts_list);
  gtk_widget_class_bind_template_child (widget_class, ChattyNewMucDialog, button_join_chat);
  gtk_widget_class_bind_template_child (widget_class, ChattyNewMucDialog, entry_group_chat_id);
  gtk_widget_class_bind_template_child (widget_class, ChattyNewMucDialog, label_group_chat_room_alias);
  gtk_widget_class_bind_template_child (widget_class, ChattyNewMucDialog, label_group_chat_user_alias);
  gtk_widget_class_bind_template_child (widget_class, ChattyNewMucDialog, label_pw);
  gtk_widget_class_bind_template_child (widget_class, ChattyNewMucDialog, entry_group_chat_room_alias);
  gtk_widget_class_bind_template_child (widget_class, ChattyNewMucDialog, entry_group_chat_user_alias);
  gtk_widget_class_bind_template_child (widget_class, ChattyNewMucDialog, entry_group_chat_pw);

  gtk_widget_class_bind_template_callback (widget_class, chat_name_changed_cb);
  gtk_widget_class_bind_template_callback (widget_class, muc_dialog_cancel_clicked_cb);
  gtk_widget_class_bind_template_callback (widget_class, button_join_chat_clicked_cb);
  gtk_widget_class_bind_template_callback (widget_class, account_list_row_activated_cb);

  gtk_widget_class_add_binding_action (widget_class, GDK_KEY_Escape, 0, "window.close", NULL);
}


static void
chatty_new_muc_dialog_init (ChattyNewMucDialog *self)
{
  gtk_widget_init_template (GTK_WIDGET(self));

  self->dummy_prefix_radio = gtk_check_button_new ();

  chatty_new_muc_populate_account_list (self);
}


GtkWidget *
chatty_new_muc_dialog_new (GtkWindow *parent_window)
{
  g_return_val_if_fail (GTK_IS_WINDOW(parent_window), NULL);

  return g_object_new (CHATTY_TYPE_NEW_MUC_DIALOG,
                       "transient-for", parent_window,
                       NULL);
}
