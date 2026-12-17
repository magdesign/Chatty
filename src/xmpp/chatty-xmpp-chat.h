/* chatty-xmpp-chat.h
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <glib-object.h>

#include "chatty-account.h"
#include "chatty-chat.h"
#include "chatty-dino.h"

G_BEGIN_DECLS

#define CHATTY_TYPE_XMPP_CHAT (chatty_xmpp_chat_get_type ())

G_DECLARE_FINAL_TYPE (ChattyXmppChat, chatty_xmpp_chat, CHATTY, XMPP_CHAT, ChattyChat)

ChattyXmppChat         *chatty_xmpp_chat_new              (ChattyAccount          *account,
                                                           ChattyDinoConversation *conversation);
ChattyDinoConversation *chatty_xmpp_chat_get_conversation (ChattyXmppChat         *self);
gboolean                chatty_xmpp_chat_matches_id       (ChattyXmppChat         *self,
                                                           const char             *chat_id);
GListModel             *chatty_xmpp_chat_get_fingerprints (ChattyXmppChat         *self);
void                    chatty_xmpp_chat_delete           (ChattyXmppChat         *self);

G_END_DECLS
