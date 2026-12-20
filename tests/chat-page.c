/* -*- mode: c; c-basic-offset: 2; indent-tabs-mode: nil; -*- */
/* chat-page.c
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#undef NDEBUG
#undef G_DISABLE_ASSERT
#undef G_DISABLE_CHECKS
#undef G_DISABLE_CAST_CHECKS
#undef G_LOG_DOMAIN

#include <glib/gstdio.h>

#include "chatty-chat-page.c"

#define TEST_TYPE_ACCOUNT (test_account_get_type ())
G_DECLARE_FINAL_TYPE (TestAccount, test_account, TEST, ACCOUNT, ChattyAccount)

struct _TestAccount
{
  ChattyAccount parent_instance;
};

G_DEFINE_TYPE (TestAccount, test_account, CHATTY_TYPE_ACCOUNT)

static ChattyStatus
test_account_get_status (ChattyAccount *account)
{
  return CHATTY_CONNECTED;
}

static const char *
test_item_get_username (ChattyItem *item)
{
  return "me@example.org";
}

static ChattyProtocol
test_item_get_protocols (ChattyItem *item)
{
  return CHATTY_PROTOCOL_XMPP;
}

static void
test_account_class_init (TestAccountClass *klass)
{
  CHATTY_ITEM_CLASS (klass)->get_username = test_item_get_username;
  CHATTY_ITEM_CLASS (klass)->get_protocols = test_item_get_protocols;
  CHATTY_ACCOUNT_CLASS (klass)->get_status = test_account_get_status;
}

static void
test_account_init (TestAccount *self)
{
}

#define TEST_TYPE_CHAT (test_chat_get_type ())
G_DECLARE_FINAL_TYPE (TestChat, test_chat, TEST, CHAT, ChattyChat)

struct _TestChat
{
  ChattyChat   parent_instance;
  TestAccount *account;
  GListStore  *messages;
  GListStore  *users;
};

G_DEFINE_TYPE (TestChat, test_chat, CHATTY_TYPE_CHAT)

static GListModel *
test_chat_get_messages (ChattyChat *chat)
{
  return G_LIST_MODEL (TEST_CHAT (chat)->messages);
}

static ChattyAccount *
test_chat_get_account (ChattyChat *chat)
{
  return CHATTY_ACCOUNT (TEST_CHAT (chat)->account);
}

static const char *
test_chat_get_chat_name (ChattyChat *chat)
{
  return "test@example.org";
}

static GListModel *
test_chat_get_users (ChattyChat *chat)
{
  return G_LIST_MODEL (TEST_CHAT (chat)->users);
}

static void
test_chat_load_past_messages (ChattyChat *chat,
                              int         count)
{
}

static void
test_chat_finalize (GObject *object)
{
  g_clear_object (&TEST_CHAT (object)->account);
  g_clear_object (&TEST_CHAT (object)->messages);
  g_clear_object (&TEST_CHAT (object)->users);

  G_OBJECT_CLASS (test_chat_parent_class)->finalize (object);
}

static void
test_chat_class_init (TestChatClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = test_chat_finalize;
  CHATTY_ITEM_CLASS (klass)->get_username = test_item_get_username;
  CHATTY_ITEM_CLASS (klass)->get_protocols = test_item_get_protocols;
  CHATTY_CHAT_CLASS (klass)->get_account = test_chat_get_account;
  CHATTY_CHAT_CLASS (klass)->get_chat_name = test_chat_get_chat_name;
  CHATTY_CHAT_CLASS (klass)->get_users = test_chat_get_users;
  CHATTY_CHAT_CLASS (klass)->get_messages = test_chat_get_messages;
  CHATTY_CHAT_CLASS (klass)->load_past_messages = test_chat_load_past_messages;
}

static void
test_chat_init (TestChat *self)
{
  self->account = g_object_new (TEST_TYPE_ACCOUNT, NULL);
  self->messages = g_list_store_new (CHATTY_TYPE_MESSAGE);
  self->users = g_list_store_new (CHATTY_TYPE_ITEM);
}

static void
test_chat_add (TestChat *self,
               guint     count,
               gboolean  past)
{
  for (guint i = 0; i < count; i++)
    {
      g_autoptr(ChattyMessage) message = NULL;
      g_autofree char *text = NULL;

      text = g_strdup_printf ("Message %u\nwith\n%s", i, i % 3 ? "some lines" : "some\nmore\nlines");
      message = chatty_message_new (NULL, text, NULL, 1000000 + i * 600, CHATTY_MESSAGE_TEXT,
                                    i % 2 ? CHATTY_DIRECTION_OUT : CHATTY_DIRECTION_IN,
                                    CHATTY_STATUS_SENT);
      if (past)
        g_list_store_insert (self->messages, 0, message);
      else
        g_list_store_append (self->messages, message);
    }
}

static void
timeout_cb (gpointer user_data)
{
  *(gboolean *)user_data = TRUE;
}

static void
wait_for (guint ms)
{
  gboolean done = FALSE;

  g_timeout_add_once (ms, timeout_cb, &done);
  while (!done)
    g_main_context_iteration (NULL, TRUE);
}

static void
assert_bottom (ChattyChatPage *page)
{
  g_assert_cmpfloat (gtk_adjustment_get_upper (page->vadjustment), >,
                     gtk_adjustment_get_page_size (page->vadjustment));
  g_assert_true (chatty_chat_page_scroll_is_bottom (page));
}

static void
history_cb (GObject      *object,
            GAsyncResult *result,
            gpointer      user_data)
{
  *(gboolean *)user_data = g_task_propagate_boolean (G_TASK (result), NULL);
}

static void
test_chat_page_newest (void)
{
  g_autoptr(ChattyHistory) history = chatty_history_new ();
  g_autofree char *dir = NULL, *file = NULL;
  gboolean done = FALSE;
  g_autoptr(TestChat) a = g_object_new (TEST_TYPE_CHAT, NULL);
  g_autoptr(TestChat) b = g_object_new (TEST_TYPE_CHAT, NULL);
  ChattyChatPage *page;
  GtkWidget *window;
  double value;

  dir = g_dir_make_tmp ("chatty-XXXXXX", NULL);
  chatty_history_open_async (history, g_strdup (dir), "test.db", history_cb, &done);
  while (!done)
    g_main_context_iteration (NULL, TRUE);

  test_chat_add (a, 30, FALSE);
  test_chat_add (b, 90, FALSE);

  window = gtk_window_new ();
  gtk_window_set_default_size (GTK_WINDOW (window), 360, 600);
  page = CHATTY_CHAT_PAGE (chatty_chat_page_new ());
  chatty_chat_page_set_db (page, history);
  gtk_window_set_child (GTK_WINDOW (window), GTK_WIDGET (page));
  gtk_window_present (GTK_WINDOW (window));

  chatty_chat_page_set_chat (page, CHATTY_CHAT (a));
  wait_for (500);
  assert_bottom (page);

  /* A longer one, and back */
  chatty_chat_page_set_chat (page, CHATTY_CHAT (b));
  wait_for (500);
  assert_bottom (page);
  chatty_chat_page_set_chat (page, CHATTY_CHAT (a));
  wait_for (500);
  assert_bottom (page);

  /* Many messages that arrive later, e.g. from the server */
  test_chat_add (a, 60, FALSE);
  wait_for (500);
  assert_bottom (page);
  test_chat_add (a, 30, TRUE);
  wait_for (500);
  assert_bottom (page);

  /* Don't move when the user reads older messages */
  gtk_adjustment_set_value (page->vadjustment, 300);
  wait_for (200);
  value = gtk_adjustment_get_value (page->vadjustment);
  g_assert_cmpfloat (value, ==, 300);
  test_chat_add (a, 5, FALSE);
  wait_for (500);
  g_assert_cmpfloat (gtk_adjustment_get_value (page->vadjustment), ==, 300);
  g_assert_true (gtk_revealer_get_reveal_child (page->scroll_down_revealer));

  /* Opened again: the other chat, then the same one */
  chatty_chat_page_set_chat (page, CHATTY_CHAT (b));
  wait_for (500);
  assert_bottom (page);
  gtk_adjustment_set_value (page->vadjustment, 300);
  wait_for (200);
  g_assert_false (chatty_chat_page_scroll_is_bottom (page));
  gtk_widget_set_visible (GTK_WIDGET (page), FALSE);
  wait_for (100);
  gtk_widget_set_visible (GTK_WIDGET (page), TRUE);
  wait_for (500);
  assert_bottom (page);

  chatty_chat_page_set_chat (page, NULL);
  wait_for (100);
  gtk_window_destroy (GTK_WINDOW (window));
  wait_for (100);

  done = FALSE;
  chatty_history_close_async (history, history_cb, &done);
  while (!done)
    g_main_context_iteration (NULL, TRUE);
  file = g_build_filename (dir, "test.db", NULL);
  g_unlink (file);
  g_rmdir (dir);
}

int
main (int   argc,
      char *argv[])
{
  g_setenv ("GSK_RENDERER", "cairo", TRUE);
  g_setenv ("GDK_DISABLE", "vulkan,gl", TRUE);

  g_test_init (&argc, &argv, NULL);

  /* GTK warns about the size of rows while they are added */
  g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

  if (!gtk_init_check ())
    return 77;
  adw_init ();

  g_test_add_func ("/chat-page/newest", test_chat_page_newest);

  return g_test_run ();
}
