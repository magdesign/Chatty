/* chatty-xmpp-buddy.h
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <glib-object.h>

#include "chatty-account.h"
#include "chatty-dino.h"
#include "chatty-item.h"

G_BEGIN_DECLS

#define CHATTY_TYPE_XMPP_BUDDY (chatty_xmpp_buddy_get_type ())

G_DECLARE_FINAL_TYPE (ChattyXmppBuddy, chatty_xmpp_buddy, CHATTY, XMPP_BUDDY, ChattyItem)

ChattyXmppBuddy *chatty_xmpp_buddy_new         (const char      *address,
                                                const char      *name);
ChattyXmppBuddy *chatty_xmpp_buddy_new_contact (ChattyAccount   *account,
                                                const char      *address,
                                                const char      *name);
ChattyAccount   *chatty_xmpp_buddy_get_account (ChattyXmppBuddy *self);
void             chatty_xmpp_buddy_set_name    (ChattyXmppBuddy *self,
                                                const char      *name);
void             chatty_xmpp_buddy_set_dino_account (ChattyXmppBuddy   *self,
                                                     ChattyDinoAccount *dino_account);

G_END_DECLS
