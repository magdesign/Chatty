/* -*- mode: c; c-basic-offset: 2; indent-tabs-mode: nil; -*- */
/* chatty-mentions.c
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-mentions"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include "chatty-mentions.h"

/*
 * A mention is text: "@" and the name of a member of the chat. If several
 * members share a name it's the Matrix ID, which starts with "@" itself.
 */

/* If @user shouldn't be mentioned by name. As Matrix IDs start with "@",
 * a name that does could pretend to be somebody else. */
static gboolean
mentions_needs_username (GListModel *users,
                         ChattyItem *user)
{
  const char *name = chatty_item_get_name (user);
  const char *username = chatty_item_get_username (user);

  if (!username || *username != '@')
    return FALSE;

  if (!name || !*name || *name == '@' || strchr (name, '\n'))
    return TRUE;

  for (guint i = 0; i < g_list_model_get_n_items (users); i++) {
    g_autoptr(ChattyItem) other = g_list_model_get_item (users, i);

    if (g_strcmp0 (chatty_item_get_name (other), name) == 0 &&
        g_strcmp0 (chatty_item_get_username (other), username) != 0)
      return TRUE;
  }

  return FALSE;
}

/**
 * chatty_mentions_get_text:
 * @users: The members of the chat
 * @user: The member to mention
 *
 * Returns: (transfer full): The text that mentions @user
 */
char *
chatty_mentions_get_text (GListModel *users,
                          ChattyItem *user)
{
  g_return_val_if_fail (G_IS_LIST_MODEL (users), NULL);
  g_return_val_if_fail (CHATTY_IS_ITEM (user), NULL);

  if (mentions_needs_username (users, user))
    return g_strdup (chatty_item_get_username (user));

  return g_strconcat ("@", chatty_item_get_name (user), NULL);
}

/* If a word of @text starts with @needle, both case folded */
static gboolean
mentions_word_matches (const char *text,
                       const char *needle)
{
  const char *match = text;

  while ((match = strstr (match, needle))) {
    if (match == text ||
        !g_unichar_isalnum (g_utf8_get_char (g_utf8_prev_char (match))))
      return TRUE;

    match = g_utf8_next_char (match);
  }

  return FALSE;
}

/**
 * chatty_mentions_find:
 * @users: The members of the chat
 * @query: What the user entered after the "@"
 * @own_username: (nullable): The username of the user, who is left out
 * @max_users: How many members to return
 *
 * Returns: (transfer full) (element-type ChattyItem): The members whose name
 *   or username matches
 */
GPtrArray *
chatty_mentions_find (GListModel *users,
                      const char *query,
                      const char *own_username,
                      guint       max_users)
{
  g_autoptr(GHashTable) seen = NULL;
  g_autofree char *needle = NULL;
  GPtrArray *found;

  g_return_val_if_fail (G_IS_LIST_MODEL (users), NULL);
  g_return_val_if_fail (query, NULL);

  found = g_ptr_array_new_with_free_func (g_object_unref);
  seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  needle = g_utf8_casefold (query, -1);

  for (guint i = 0; i < g_list_model_get_n_items (users) && found->len < max_users; i++) {
    g_autoptr(ChattyItem) user = g_list_model_get_item (users, i);
    const char *username = chatty_item_get_username (user);
    g_autofree char *name = NULL, *id = NULL;

    if (!username || !*username || g_strcmp0 (username, own_username) == 0 ||
        g_object_get_data (G_OBJECT (user), "is-self"))
      continue;

    name = g_utf8_casefold (chatty_item_get_name (user) ?: "", -1);
    /* The server is the same for many, and no name */
    if (*username == '@')
      id = g_strndup (username + 1, strcspn (username + 1, ":"));

    if (!mentions_word_matches (name, needle) &&
        !(id && g_str_has_prefix (id, needle)))
      continue;

    if (g_hash_table_add (seen, g_strdup (username)))
      g_ptr_array_add (found, g_steal_pointer (&user));
  }

  return found;
}

static void
mentions_append_html (GString    *html,
                      const char *text,
                      gsize       length)
{
  g_autofree char *escaped = g_markup_escape_text (text, length);
  g_auto(GStrv) lines = g_strsplit (escaped, "\n", -1);
  g_autofree char *joined = g_strjoinv ("<br>", lines);

  g_string_append (html, joined);
}

/**
 * chatty_mentions_parse:
 * @users: The members of the chat
 * @text: The text of a message
 * @html: (out) (optional): The text as HTML, with links for the mentions
 *
 * Find out who is mentioned in a Matrix message.
 *
 * Returns: (transfer full) (nullable): The Matrix IDs of the mentioned
 *   members, or %NULL if there are none
 */
GStrv
chatty_mentions_parse (GListModel  *users,
                       const char  *text,
                       char       **html)
{
  g_autoptr(GStrvBuilder) builder = NULL;
  g_autoptr(GPtrArray) names = NULL;
  g_autoptr(GHashTable) ids = NULL;
  g_autoptr(GString) content = NULL;
  const char *rest = text, *at = text;
  guint n_users;

  g_return_val_if_fail (G_IS_LIST_MODEL (users), NULL);

  if (html)
    *html = NULL;

  if (!text || !strchr (text, '@'))
    return NULL;

  n_users = g_list_model_get_n_items (users);
  builder = g_strv_builder_new ();
  names = g_ptr_array_new_with_free_func (g_free);
  ids = g_hash_table_new (g_str_hash, g_str_equal);
  content = g_string_new (NULL);

  for (guint i = 0; i < n_users; i++) {
    g_autoptr(ChattyItem) user = g_list_model_get_item (users, i);

    g_ptr_array_add (names, mentions_needs_username (users, user) ? NULL :
                     g_strconcat ("@", chatty_item_get_name (user), NULL));
  }

  while ((at = strchr (at, '@'))) {
    g_autoptr(ChattyItem) mentioned = NULL;
    const char *id;
    gsize length = 0;

    /* That's an address then */
    if (at != text && g_unichar_isalnum (g_utf8_get_char (g_utf8_prev_char (at)))) {
      at++;
      continue;
    }

    /* The longest one, there may be an "Ann" and an "Ann Lee" */
    for (guint i = 0; i < n_users; i++) {
      g_autoptr(ChattyItem) user = g_list_model_get_item (users, i);
      const char *candidates[] = { names->pdata[i], chatty_item_get_username (user) };

      if (!candidates[1] || *candidates[1] != '@')
        continue;

      for (guint j = 0; j < G_N_ELEMENTS (candidates); j++) {
        gsize candidate_length = candidates[j] ? strlen (candidates[j]) : 0;

        if (candidate_length > MAX (length, 1) &&
            g_str_has_prefix (at, candidates[j]) &&
            !g_unichar_isalnum (g_utf8_get_char (at + candidate_length))) {
          length = candidate_length;
          g_set_object (&mentioned, user);
        }
      }
    }

    if (!mentioned) {
      at++;
      continue;
    }

    id = chatty_item_get_username (mentioned);
    mentions_append_html (content, rest, at - rest);
    {
      g_autofree char *link = g_markup_printf_escaped ("<a href=\"https://matrix.to/#/%s\">", id);

      g_string_append (content, link);
      mentions_append_html (content, at, length);
      g_string_append (content, "</a>");
    }

    /* @users keeps the IDs alive */
    if (g_hash_table_add (ids, (gpointer)id))
      g_strv_builder_add (builder, id);

    at += length;
    rest = at;
  }

  if (!g_hash_table_size (ids))
    return NULL;

  mentions_append_html (content, rest, strlen (rest));
  if (html)
    *html = g_string_free (g_steal_pointer (&content), FALSE);

  return g_strv_builder_end (builder);
}
