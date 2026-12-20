/* chatty-mentions.h
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <gio/gio.h>

#include "chatty-item.h"

G_BEGIN_DECLS

GPtrArray *chatty_mentions_find     (GListModel  *users,
                                     const char  *query,
                                     const char  *own_username,
                                     guint        max_users);
char      *chatty_mentions_get_text (GListModel  *users,
                                     ChattyItem  *user);
GStrv      chatty_mentions_parse    (GListModel  *users,
                                     const char  *text,
                                     char       **html);

G_END_DECLS
