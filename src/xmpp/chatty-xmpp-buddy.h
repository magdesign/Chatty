/* chatty-xmpp-buddy.h
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <glib-object.h>

#include "chatty-item.h"

G_BEGIN_DECLS

#define CHATTY_TYPE_XMPP_BUDDY (chatty_xmpp_buddy_get_type ())

G_DECLARE_FINAL_TYPE (ChattyXmppBuddy, chatty_xmpp_buddy, CHATTY, XMPP_BUDDY, ChattyItem)

ChattyXmppBuddy *chatty_xmpp_buddy_new (const char *address,
                                        const char *name);

G_END_DECLS
