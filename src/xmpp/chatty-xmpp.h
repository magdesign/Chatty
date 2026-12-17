/* chatty-xmpp.h
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <glib-object.h>
#include <gio/gio.h>

#include "chatty-account.h"
#include "chatty-chat.h"
#include "chatty-enums.h"

G_BEGIN_DECLS

#define CHATTY_TYPE_XMPP (chatty_xmpp_get_type ())

G_DECLARE_FINAL_TYPE (ChattyXmpp, chatty_xmpp, CHATTY, XMPP, GObject)

ChattyXmpp     *chatty_xmpp_new                     (gboolean             disable_auto_login);
void            chatty_xmpp_load                    (ChattyXmpp          *self);
gboolean        chatty_xmpp_is_connected            (ChattyXmpp          *self);
GListModel     *chatty_xmpp_get_account_list        (ChattyXmpp          *self);
GListModel     *chatty_xmpp_get_chat_list           (ChattyXmpp          *self);
GListModel     *chatty_xmpp_get_contact_list        (ChattyXmpp          *self);
void            chatty_xmpp_add_account_async       (ChattyXmpp          *self,
                                                     const char          *username,
                                                     const char          *password,
                                                     GCancellable        *cancellable,
                                                     GAsyncReadyCallback  callback,
                                                     gpointer             user_data);
ChattyAccount  *chatty_xmpp_add_account_finish      (ChattyXmpp          *self,
                                                     GAsyncResult        *result,
                                                     GError             **error);
void            chatty_xmpp_delete_account_async    (ChattyXmpp          *self,
                                                     ChattyAccount       *account,
                                                     GCancellable        *cancellable,
                                                     GAsyncReadyCallback  callback,
                                                     gpointer             user_data);
gboolean        chatty_xmpp_delete_account_finish   (ChattyXmpp          *self,
                                                     GAsyncResult        *result,
                                                     GError             **error);
ChattyAccount  *chatty_xmpp_find_account_with_name  (ChattyXmpp          *self,
                                                     const char          *account_id);
ChattyChat     *chatty_xmpp_find_chat_with_name     (ChattyXmpp          *self,
                                                     const char          *account_id,
                                                     const char          *chat_id);

G_END_DECLS
