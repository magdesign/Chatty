/* chatty-xmpp-buddy.c
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-xmpp-buddy"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#define _GNU_SOURCE
#include <string.h>

#include "chatty-xmpp-buddy.h"

/**
 * SECTION: chatty-xmpp-buddy
 * @title: ChattyXmppBuddy
 * @short_description: An XMPP contact or group chat occupant
 */

struct _ChattyXmppBuddy
{
  ChattyItem  parent_instance;

  char       *address;
  char       *name;
};

G_DEFINE_TYPE (ChattyXmppBuddy, chatty_xmpp_buddy, CHATTY_TYPE_ITEM)

static ChattyProtocol
chatty_xmpp_buddy_get_protocols (ChattyItem *item)
{
  return CHATTY_PROTOCOL_XMPP;
}

static gboolean
chatty_xmpp_buddy_matches (ChattyItem     *item,
                           const char     *needle,
                           ChattyProtocol  protocols,
                           gboolean        match_name)
{
  ChattyXmppBuddy *self = (ChattyXmppBuddy *)item;

  g_assert (CHATTY_IS_XMPP_BUDDY (self));

  if (!(protocols & CHATTY_PROTOCOL_XMPP))
    return FALSE;

  if (match_name && self->name && strcasestr (self->name, needle))
    return TRUE;

  return strcasestr (self->address, needle) != NULL;
}

static const char *
chatty_xmpp_buddy_get_name (ChattyItem *item)
{
  ChattyXmppBuddy *self = (ChattyXmppBuddy *)item;

  g_assert (CHATTY_IS_XMPP_BUDDY (self));

  if (self->name && *self->name)
    return self->name;

  return self->address;
}

static const char *
chatty_xmpp_buddy_get_username (ChattyItem *item)
{
  ChattyXmppBuddy *self = (ChattyXmppBuddy *)item;

  g_assert (CHATTY_IS_XMPP_BUDDY (self));

  return self->address;
}

static void
chatty_xmpp_buddy_finalize (GObject *object)
{
  ChattyXmppBuddy *self = (ChattyXmppBuddy *)object;

  g_clear_pointer (&self->address, g_free);
  g_clear_pointer (&self->name, g_free);

  G_OBJECT_CLASS (chatty_xmpp_buddy_parent_class)->finalize (object);
}

static void
chatty_xmpp_buddy_class_init (ChattyXmppBuddyClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  ChattyItemClass *item_class = CHATTY_ITEM_CLASS (klass);

  object_class->finalize = chatty_xmpp_buddy_finalize;

  item_class->get_protocols = chatty_xmpp_buddy_get_protocols;
  item_class->matches = chatty_xmpp_buddy_matches;
  item_class->get_name = chatty_xmpp_buddy_get_name;
  item_class->get_username = chatty_xmpp_buddy_get_username;
}

static void
chatty_xmpp_buddy_init (ChattyXmppBuddy *self)
{
}

/**
 * chatty_xmpp_buddy_new:
 * @address: The XMPP address, of a contact or a group chat occupant
 * @name: (nullable): The name to show
 *
 * Returns: (transfer full): A new #ChattyXmppBuddy
 */
ChattyXmppBuddy *
chatty_xmpp_buddy_new (const char *address,
                       const char *name)
{
  ChattyXmppBuddy *self;

  g_return_val_if_fail (address && *address, NULL);

  self = g_object_new (CHATTY_TYPE_XMPP_BUDDY, NULL);
  self->address = g_strdup (address);
  self->name = g_strdup (name);

  return self;
}
