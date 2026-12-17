/* chatty-xmpp-chat-info.c
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-xmpp-chat-info"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <glib/gi18n.h>

#include "chatty-avatar.h"
#include "chatty-fp-row.h"
#include "chatty-xmpp-chat.h"
#include "chatty-xmpp-chat-info.h"

/**
 * SECTION: chatty-xmpp-chat-info
 * @title: ChattyXmppChatInfo
 * @short_description: The details of an XMPP chat
 *
 * Shows who the chat is with, lets the user turn the
 * end-to-end encryption on and off and lists the OMEMO
 * fingerprints of the contact's devices so they can be
 * compared.
 */

struct _ChattyXmppChatInfo
{
  ChattyChatInfo  parent_instance;

  GtkWidget      *avatar;
  GtkWidget      *name_row;
  GtkWidget      *address_row;
  GtkWidget      *account_row;
  GtkWidget      *topic_row;
  GtkWidget      *member_group;
  GtkWidget      *member_list;
  GtkWidget      *encryption_row;
  GtkWidget      *key_group;
  GtkWidget      *key_list;

  ChattyChat     *chat;
  gulong          encrypt_id;
  gulong          name_id;
  gulong          changed_id;
  gulong          members_id;
};

G_DEFINE_TYPE (ChattyXmppChatInfo, chatty_xmpp_chat_info, CHATTY_TYPE_CHAT_INFO)

static void
xmpp_chat_info_encrypt_changed_cb (ChattyXmppChatInfo *self)
{
  ChattyEncryption encryption;

  g_assert (CHATTY_IS_XMPP_CHAT_INFO (self));

  encryption = chatty_chat_get_encryption (self->chat);

  /* xmpp_chat_info_encryption_row_changed_cb() does nothing if the
   * switch shows what the chat has */
  adw_switch_row_set_active (ADW_SWITCH_ROW (self->encryption_row),
                             encryption == CHATTY_ENCRYPTION_ENABLED);

  gtk_widget_set_sensitive (self->encryption_row,
                            encryption != CHATTY_ENCRYPTION_UNSUPPORTED);

  if (encryption == CHATTY_ENCRYPTION_UNSUPPORTED)
    adw_action_row_set_subtitle (ADW_ACTION_ROW (self->encryption_row),
                                 _("Public group chats can't be encrypted"));
  else if (encryption == CHATTY_ENCRYPTION_ENABLED)
    adw_action_row_set_subtitle (ADW_ACTION_ROW (self->encryption_row),
                                 _("Messages are end-to-end encrypted"));
  else
    adw_action_row_set_subtitle (ADW_ACTION_ROW (self->encryption_row),
                                 _("Messages are not end-to-end encrypted"));
}

static void
xmpp_chat_info_encryption_row_changed_cb (ChattyXmppChatInfo *self)
{
  gboolean active;

  g_assert (CHATTY_IS_XMPP_CHAT_INFO (self));

  if (!self->chat)
    return;

  active = adw_switch_row_get_active (ADW_SWITCH_ROW (self->encryption_row));

  if (active == (chatty_chat_get_encryption (self->chat) == CHATTY_ENCRYPTION_ENABLED))
    return;

  chatty_chat_set_encryption (self->chat, active);
  /* Show what the chat made of it */
  xmpp_chat_info_encrypt_changed_cb (self);
}

static void
xmpp_chat_info_name_changed_cb (ChattyXmppChatInfo *self)
{
  g_assert (CHATTY_IS_XMPP_CHAT_INFO (self));

  adw_action_row_set_subtitle (ADW_ACTION_ROW (self->name_row),
                               chatty_item_get_name (CHATTY_ITEM (self->chat)));
}

static void
xmpp_chat_info_changed_cb (ChattyXmppChatInfo *self)
{
  const char *topic;

  g_assert (CHATTY_IS_XMPP_CHAT_INFO (self));

  topic = chatty_chat_get_topic (self->chat);
  gtk_widget_set_visible (self->topic_row, topic && *topic);
  adw_action_row_set_subtitle (ADW_ACTION_ROW (self->topic_row), topic ? topic : "");
}

static void
xmpp_chat_info_members_changed_cb (ChattyXmppChatInfo *self)
{
  g_autofree char *title = NULL;
  GListModel *members;
  guint n_items;

  g_assert (CHATTY_IS_XMPP_CHAT_INFO (self));

  members = chatty_chat_get_users (self->chat);
  n_items = members ? g_list_model_get_n_items (members) : 0;

  /* TRANSLATORS: %u is the number of people in a group chat */
  title = g_strdup_printf (ngettext ("%u Member", "%u Members", n_items), n_items);
  adw_preferences_group_set_title (ADW_PREFERENCES_GROUP (self->member_group), title);
  gtk_widget_set_visible (self->member_group,
                          !chatty_chat_is_im (self->chat) && n_items > 0);
}

static GtkWidget *
xmpp_chat_info_member_row_new (ChattyItem *member)
{
  GtkWidget *row, *avatar;

  g_assert (CHATTY_IS_ITEM (member));

  row = adw_action_row_new ();
  /* Names are chosen by the members, don't let them use markup */
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), chatty_item_get_name (member));

  avatar = g_object_new (CHATTY_TYPE_AVATAR, "size", 36, NULL);
  gtk_widget_set_valign (avatar, GTK_ALIGN_CENTER);
  chatty_avatar_set_item (CHATTY_AVATAR (avatar), member);
  adw_action_row_add_prefix (ADW_ACTION_ROW (row), avatar);

  return row;
}

static void
chatty_xmpp_chat_info_set_item (ChattyChatInfo *info,
                                ChattyChat     *chat)
{
  ChattyXmppChatInfo *self = (ChattyXmppChatInfo *)info;
  g_autoptr(GListModel) fingerprints = NULL;
  ChattyAccount *account;

  g_assert (CHATTY_IS_XMPP_CHAT_INFO (self));
  g_assert (!chat || CHATTY_IS_XMPP_CHAT (chat));

  if (self->chat && self->chat != chat) {
    g_clear_signal_handler (&self->encrypt_id, self->chat);
    g_clear_signal_handler (&self->name_id, self->chat);
    g_clear_signal_handler (&self->changed_id, self->chat);
    if (chatty_chat_get_users (self->chat))
      g_clear_signal_handler (&self->members_id, chatty_chat_get_users (self->chat));
    gtk_list_box_bind_model (GTK_LIST_BOX (self->key_list), NULL, NULL, NULL, NULL);
    gtk_list_box_bind_model (GTK_LIST_BOX (self->member_list), NULL, NULL, NULL, NULL);
  }

  if (!g_set_object (&self->chat, chat) || !chat)
    return;

  chatty_avatar_set_item (CHATTY_AVATAR (self->avatar), CHATTY_ITEM (chat));
  adw_action_row_set_subtitle (ADW_ACTION_ROW (self->address_row),
                               chatty_chat_get_chat_name (chat));

  account = chatty_chat_get_account (chat);
  adw_action_row_set_subtitle (ADW_ACTION_ROW (self->account_row),
                               account ? chatty_item_get_username (CHATTY_ITEM (account)) : "");

  if (chatty_chat_is_im (chat))
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (self->address_row), _("XMPP ID"));
  else
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (self->address_row), _("Group Chat"));

  self->name_id = g_signal_connect_object (chat, "notify::name",
                                           G_CALLBACK (xmpp_chat_info_name_changed_cb),
                                           self, G_CONNECT_SWAPPED);
  self->encrypt_id = g_signal_connect_object (chat, "notify::encrypt",
                                              G_CALLBACK (xmpp_chat_info_encrypt_changed_cb),
                                              self, G_CONNECT_SWAPPED);
  self->changed_id = g_signal_connect_object (chat, "changed",
                                              G_CALLBACK (xmpp_chat_info_changed_cb),
                                              self, G_CONNECT_SWAPPED);
  self->members_id = g_signal_connect_object (chatty_chat_get_users (chat), "items-changed",
                                              G_CALLBACK (xmpp_chat_info_members_changed_cb),
                                              self, G_CONNECT_SWAPPED);
  xmpp_chat_info_name_changed_cb (self);
  xmpp_chat_info_encrypt_changed_cb (self);
  xmpp_chat_info_changed_cb (self);
  xmpp_chat_info_members_changed_cb (self);

  gtk_list_box_bind_model (GTK_LIST_BOX (self->member_list), chatty_chat_get_users (chat),
                           (GtkListBoxCreateWidgetFunc)xmpp_chat_info_member_row_new,
                           NULL, NULL);

  /* In group chats every member has devices, that's too much to show here */
  if (chatty_chat_is_im (chat))
    fingerprints = chatty_xmpp_chat_get_fingerprints (CHATTY_XMPP_CHAT (chat));

  gtk_widget_set_visible (self->key_group,
                          fingerprints && g_list_model_get_n_items (fingerprints) > 0);
  gtk_list_box_bind_model (GTK_LIST_BOX (self->key_list), fingerprints,
                           (GtkListBoxCreateWidgetFunc)chatty_fp_row_new,
                           NULL, NULL);
}

static void
chatty_xmpp_chat_info_finalize (GObject *object)
{
  ChattyXmppChatInfo *self = (ChattyXmppChatInfo *)object;

  g_clear_object (&self->chat);

  G_OBJECT_CLASS (chatty_xmpp_chat_info_parent_class)->finalize (object);
}

static void
chatty_xmpp_chat_info_class_init (ChattyXmppChatInfoClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);
  ChattyChatInfoClass *info_class = CHATTY_CHAT_INFO_CLASS (klass);

  object_class->finalize = chatty_xmpp_chat_info_finalize;

  info_class->set_item = chatty_xmpp_chat_info_set_item;

  gtk_widget_class_set_template_from_resource (widget_class,
                                               "/sm/puri/Chatty/"
                                               "ui/chatty-xmpp-chat-info.ui");

  gtk_widget_class_bind_template_child (widget_class, ChattyXmppChatInfo, avatar);
  gtk_widget_class_bind_template_child (widget_class, ChattyXmppChatInfo, name_row);
  gtk_widget_class_bind_template_child (widget_class, ChattyXmppChatInfo, address_row);
  gtk_widget_class_bind_template_child (widget_class, ChattyXmppChatInfo, account_row);
  gtk_widget_class_bind_template_child (widget_class, ChattyXmppChatInfo, topic_row);
  gtk_widget_class_bind_template_child (widget_class, ChattyXmppChatInfo, member_group);
  gtk_widget_class_bind_template_child (widget_class, ChattyXmppChatInfo, member_list);
  gtk_widget_class_bind_template_child (widget_class, ChattyXmppChatInfo, encryption_row);
  gtk_widget_class_bind_template_child (widget_class, ChattyXmppChatInfo, key_group);
  gtk_widget_class_bind_template_child (widget_class, ChattyXmppChatInfo, key_list);

  gtk_widget_class_bind_template_callback (widget_class, xmpp_chat_info_encryption_row_changed_cb);
}

static void
chatty_xmpp_chat_info_init (ChattyXmppChatInfo *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
}

GtkWidget *
chatty_xmpp_chat_info_new (void)
{
  return g_object_new (CHATTY_TYPE_XMPP_CHAT_INFO, NULL);
}
