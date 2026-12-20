/* -*- mode: c; c-basic-offset: 2; indent-tabs-mode: nil; -*- */
/* mentions.c
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#undef NDEBUG
#undef G_DISABLE_ASSERT
#undef G_DISABLE_CHECKS
#undef G_DISABLE_CAST_CHECKS
#undef G_LOG_DOMAIN

#include "chatty-mentions.c"
#include "chatty-xmpp-buddy.h"

static GListModel *
new_members (void)
{
  /* Any item with a name and a username does */
  const char *members[][2] = {
    { "@me:a.org", "Me" },
    { "@ann:a.org", "Ann" },
    { "@lee:a.org", "Ann Lee" },
    { "@bob1:a.org", "Bob" },
    { "@bob2:b.org", "Bob" },
    { "@fake:b.org", "@ann:a.org" },
    { "@odd:b.org", "<b>Österling</b>" },
    { "@ann:a.org", "Ann" },
  };
  GListStore *store = g_list_store_new (CHATTY_TYPE_ITEM);

  for (guint i = 0; i < G_N_ELEMENTS (members); i++) {
    g_autoptr(ChattyXmppBuddy) buddy = NULL;

    buddy = chatty_xmpp_buddy_new (members[i][0], members[i][1]);
    g_list_store_append (store, buddy);
  }

  return G_LIST_MODEL (store);
}

static void
test_find (void)
{
  g_autoptr(GListModel) members = new_members ();
  const struct {
    const char *query;
    const char *found;
  } tests[] = {
    { "", "@ann:a.org @lee:a.org @bob1:a.org @bob2:b.org @fake:b.org @odd:b.org" },
    { "a", "@ann:a.org @lee:a.org @fake:b.org" },
    { "ANN L", "@lee:a.org" },
    { "lee", "@lee:a.org" },
    { "ee", "" },
    { "öster", "@odd:b.org" },
    { "bob2", "@bob2:b.org" },
    { "me", "" },
    { "org", "@fake:b.org" },
    { "Ann Lee ", "" },
  };

  for (guint i = 0; i < G_N_ELEMENTS (tests); i++) {
    g_autoptr(GPtrArray) found = NULL;
    g_autoptr(GString) str = g_string_new (NULL);

    found = chatty_mentions_find (members, tests[i].query, "@me:a.org", 10);
    for (guint j = 0; j < found->len; j++)
      g_string_append_printf (str, "%s%s", j ? " " : "",
                              chatty_item_get_username (found->pdata[j]));
    g_assert_cmpstr (str->str, ==, tests[i].found);
  }
}

static void
test_text (void)
{
  g_autoptr(GListModel) members = new_members ();
  const char *texts[] = {
    "@Me", "@Ann", "@Ann Lee", "@bob1:a.org", "@bob2:b.org", "@fake:b.org",
    "@<b>Österling</b>",
  };

  for (guint i = 0; i < G_N_ELEMENTS (texts); i++) {
    g_autoptr(ChattyItem) user = g_list_model_get_item (members, i);
    g_autofree char *text = chatty_mentions_get_text (members, user);
    g_auto(GStrv) ids = NULL;

    g_assert_cmpstr (text, ==, texts[i]);

    /* What's put into a message is understood when it's sent */
    ids = chatty_mentions_parse (members, text, NULL);
    g_assert_cmpuint (g_strv_length (ids), ==, 1);
    g_assert_cmpstr (ids[0], ==, chatty_item_get_username (user));
  }
}

static void
test_parse (void)
{
  g_autoptr(GListModel) members = new_members ();
#define LINK(id, text) "<a href=\"https://matrix.to/#/" id "\">" text "</a>"
  const struct {
    const char *text;
    const char *ids;
    const char *html;
  } tests[] = {
    { "hello", NULL, NULL },
    { NULL, NULL, NULL },
    { "@", NULL, NULL },
    { "mail@Ann", NULL, NULL },
    { "@Annabel", NULL, NULL },
    /* Who of them? */
    { "@Bob", NULL, NULL },
    { "@Ann", "@ann:a.org", LINK ("@ann:a.org", "@Ann") },
    { "> a<b\n@Ann: hi & bye", "@ann:a.org",
      "&gt; a&lt;b<br>" LINK ("@ann:a.org", "@Ann") ": hi &amp; bye" },
    { "@Ann Lee, @Ann @@Ann", "@lee:a.org @ann:a.org",
      LINK ("@lee:a.org", "@Ann Lee") ", " LINK ("@ann:a.org", "@Ann") " @" LINK ("@ann:a.org", "@Ann") },
    { "@bob2:b.org!", "@bob2:b.org", LINK ("@bob2:b.org", "@bob2:b.org") "!" },
    /* The name of somebody else doesn't win over an ID */
    { "@ann:a.org", "@ann:a.org", LINK ("@ann:a.org", "@ann:a.org") },
    { "@<b>Österling</b>", "@odd:b.org", LINK ("@odd:b.org", "@&lt;b&gt;Österling&lt;/b&gt;") },
  };

  for (guint i = 0; i < G_N_ELEMENTS (tests); i++) {
    g_auto(GStrv) ids = NULL;
    g_autofree char *html = NULL;
    g_autofree char *joined = NULL;

    ids = chatty_mentions_parse (members, tests[i].text, &html);
    joined = ids ? g_strjoinv (" ", ids) : NULL;
    g_assert_cmpstr (joined, ==, tests[i].ids);
    g_assert_cmpstr (html, ==, tests[i].html);
  }
}

int
main (int   argc,
      char *argv[])
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/mentions/find", test_find);
  g_test_add_func ("/mentions/text", test_text);
  g_test_add_func ("/mentions/parse", test_parse);

  return g_test_run ();
}
