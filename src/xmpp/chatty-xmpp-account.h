/* chatty-xmpp-account.h
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <glib-object.h>

#include "chatty-account.h"
#include "chatty-dino.h"

G_BEGIN_DECLS

#define CHATTY_TYPE_XMPP_ACCOUNT (chatty_xmpp_account_get_type ())

G_DECLARE_FINAL_TYPE (ChattyXmppAccount, chatty_xmpp_account, CHATTY, XMPP_ACCOUNT, ChattyAccount)

ChattyXmppAccount *chatty_xmpp_account_new              (ChattyDinoAccount *dino_account);
ChattyDinoAccount *chatty_xmpp_account_get_dino_account (ChattyXmppAccount *self);
GListModel        *chatty_xmpp_account_get_chat_list    (ChattyXmppAccount *self);
ChattyChat        *chatty_xmpp_account_find_chat        (ChattyXmppAccount *self,
                                                         const char        *chat_id);
gboolean           chatty_xmpp_account_add_contact      (ChattyXmppAccount *self,
                                                         const char        *username,
                                                         const char        *name,
                                                         GError           **error);
void               chatty_xmpp_account_join_room_async  (ChattyXmppAccount   *self,
                                                         const char          *room,
                                                         const char          *nick,
                                                         const char          *password,
                                                         GAsyncReadyCallback  callback,
                                                         gpointer             user_data);
ChattyChat        *chatty_xmpp_account_join_room_finish (ChattyXmppAccount  *self,
                                                         GAsyncResult       *result,
                                                         GError            **error);
void               chatty_xmpp_account_set_password_async  (ChattyXmppAccount   *self,
                                                            const char          *password,
                                                            GAsyncReadyCallback  callback,
                                                            gpointer             user_data);
gboolean           chatty_xmpp_account_set_password_finish (ChattyXmppAccount  *self,
                                                            GAsyncResult       *result,
                                                            GError            **error);

G_END_DECLS
