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

#include "chatty-xmpp-account.h"
#include "chatty-xmpp-buddy.h"

/**
 * SECTION: chatty-xmpp-buddy
 * @title: ChattyXmppBuddy
 * @short_description: An XMPP contact or group chat occupant
 */

struct _ChattyXmppBuddy
{
  ChattyItem  parent_instance;

  ChattyAccount     *account;
  char              *address;
  char              *name;

  /* Where the picture comes from */
  ChattyDinoAccount *dino_account;
  GCancellable      *cancellable;
  GdkPixbuf         *avatar;
  char              *avatar_path;
  gboolean           avatar_requested;
};

/* Avatars are shown small, no need to keep them in the size they were published */
#define AVATAR_SIZE 192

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
xmpp_buddy_avatar_loaded_cb (GObject      *object,
                             GAsyncResult *result,
                             gpointer      user_data)
{
  g_autoptr(ChattyXmppBuddy) self = user_data;
  g_autoptr(GdkPixbuf) pixbuf = NULL;
  g_autoptr(GError) error = NULL;

  g_assert (CHATTY_IS_XMPP_BUDDY (self));

  pixbuf = gdk_pixbuf_new_from_stream_finish (result, &error);

  /* Cancelled means that the picture changed again, or that we are gone */
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;

  if (error) {
    g_debug ("Failed to load avatar: %s", error->message);
    return;
  }

  g_set_object (&self->avatar, pixbuf);
  g_signal_emit_by_name (self, "avatar-changed", 0);
}

static void
xmpp_buddy_avatar_opened_cb (GObject      *object,
                             GAsyncResult *result,
                             gpointer      user_data)
{
  g_autoptr(ChattyXmppBuddy) self = user_data;
  g_autoptr(GFileInputStream) stream = NULL;
  g_autoptr(GError) error = NULL;
  GCancellable *cancellable;

  g_assert (CHATTY_IS_XMPP_BUDDY (self));

  stream = g_file_read_finish (G_FILE (object), result, &error);

  if (!stream) {
    if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      g_debug ("Failed to open avatar: %s", error->message);
    return;
  }

  /* The reference to @self is handed over, so get this first */
  cancellable = self->cancellable;
  gdk_pixbuf_new_from_stream_at_scale_async (G_INPUT_STREAM (stream),
                                             AVATAR_SIZE, AVATAR_SIZE, TRUE,
                                             cancellable,
                                             xmpp_buddy_avatar_loaded_cb,
                                             g_steal_pointer (&self));
}

/* Load the picture again if it's another one than the one we have */
static void
xmpp_buddy_update_avatar (ChattyXmppBuddy *self)
{
  g_autofree char *path = NULL;
  g_autoptr(GFile) file = NULL;

  g_assert (CHATTY_IS_XMPP_BUDDY (self));

  if (!self->dino_account)
    return;

  /* The files are named after the hash of their content */
  path = chatty_dino_account_get_avatar_path (self->dino_account, self->address);

  if (g_strcmp0 (path, self->avatar_path) == 0)
    return;

  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  g_free (self->avatar_path);
  self->avatar_path = g_steal_pointer (&path);

  if (!self->avatar_path) {
    if (self->avatar) {
      g_clear_object (&self->avatar);
      g_signal_emit_by_name (self, "avatar-changed", 0);
    }
    return;
  }

  self->cancellable = g_cancellable_new ();
  file = g_file_new_for_path (self->avatar_path);
  g_file_read_async (file, G_PRIORITY_DEFAULT, self->cancellable,
                     xmpp_buddy_avatar_opened_cb,
                     g_object_ref (self));
}

static void
xmpp_buddy_avatar_changed_cb (ChattyXmppBuddy *self,
                              const char      *address)
{
  g_assert (CHATTY_IS_XMPP_BUDDY (self));

  /* Nobody looks at the pictures of most buddies */
  if (!self->avatar_requested || g_strcmp0 (address, self->address) != 0)
    return;

  xmpp_buddy_update_avatar (self);
}

static GdkPixbuf *
chatty_xmpp_buddy_get_avatar (ChattyItem *item)
{
  ChattyXmppBuddy *self = (ChattyXmppBuddy *)item;

  g_assert (CHATTY_IS_XMPP_BUDDY (self));

  if (!self->avatar_requested) {
    self->avatar_requested = TRUE;
    xmpp_buddy_update_avatar (self);
  }

  return self->avatar;
}

static void
chatty_xmpp_buddy_finalize (GObject *object)
{
  ChattyXmppBuddy *self = (ChattyXmppBuddy *)object;

  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  g_clear_object (&self->dino_account);
  g_clear_object (&self->avatar);
  g_clear_pointer (&self->avatar_path, g_free);

  g_clear_weak_pointer (&self->account);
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
  item_class->get_avatar = chatty_xmpp_buddy_get_avatar;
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

/**
 * chatty_xmpp_buddy_new_contact:
 * @account: The account that has @address in its contact list
 * @address: The XMPP address of the contact
 * @name: (nullable): The name to show
 *
 * Returns: (transfer full): A new #ChattyXmppBuddy that knows
 * the account to chat from.
 */
ChattyXmppBuddy *
chatty_xmpp_buddy_new_contact (ChattyAccount *account,
                               const char    *address,
                               const char    *name)
{
  ChattyXmppBuddy *self;

  g_return_val_if_fail (CHATTY_IS_ACCOUNT (account), NULL);

  self = chatty_xmpp_buddy_new (address, name);
  g_set_weak_pointer (&self->account, account);

  if (CHATTY_IS_XMPP_ACCOUNT (account))
    chatty_xmpp_buddy_set_dino_account (self, chatty_xmpp_account_get_dino_account (CHATTY_XMPP_ACCOUNT (account)));

  return self;
}

/**
 * chatty_xmpp_buddy_get_account:
 * @self: A #ChattyXmppBuddy
 *
 * Returns: (transfer none) (nullable): The account @self is a
 * contact of, %NULL for group chat occupants and strangers.
 */
ChattyAccount *
chatty_xmpp_buddy_get_account (ChattyXmppBuddy *self)
{
  g_return_val_if_fail (CHATTY_IS_XMPP_BUDDY (self), NULL);

  return self->account;
}

void
chatty_xmpp_buddy_set_name (ChattyXmppBuddy *self,
                            const char      *name)
{
  g_return_if_fail (CHATTY_IS_XMPP_BUDDY (self));

  if (g_strcmp0 (self->name, name) == 0)
    return;

  g_free (self->name);
  self->name = g_strdup (name);
  g_object_notify (G_OBJECT (self), "name");
}

/**
 * chatty_xmpp_buddy_set_dino_account:
 * @self: A #ChattyXmppBuddy
 * @dino_account: The account that knows @self
 *
 * Let @self have a picture: the one @dino_account has for the
 * address of @self.  Can be set once.
 */
void
chatty_xmpp_buddy_set_dino_account (ChattyXmppBuddy   *self,
                                    ChattyDinoAccount *dino_account)
{
  g_return_if_fail (CHATTY_IS_XMPP_BUDDY (self));
  g_return_if_fail (CHATTY_DINO_IS_ACCOUNT (dino_account));
  g_return_if_fail (!self->dino_account);

  self->dino_account = g_object_ref (dino_account);
  g_signal_connect_object (dino_account, "avatar-changed",
                           G_CALLBACK (xmpp_buddy_avatar_changed_cb),
                           self, G_CONNECT_SWAPPED);
}
