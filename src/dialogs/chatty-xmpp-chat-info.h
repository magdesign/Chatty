/* chatty-xmpp-chat-info.h
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <gtk/gtk.h>

#include "chatty-chat-info.h"

G_BEGIN_DECLS

#define CHATTY_TYPE_XMPP_CHAT_INFO (chatty_xmpp_chat_info_get_type ())

G_DECLARE_FINAL_TYPE (ChattyXmppChatInfo, chatty_xmpp_chat_info, CHATTY, XMPP_CHAT_INFO, ChattyChatInfo)

GtkWidget *chatty_xmpp_chat_info_new (void);

G_END_DECLS
