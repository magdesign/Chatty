/* message-bar.c
 *
 * Copyright 2026 Phosh.mobi e.V.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* Records voice messages with the message bar, in a chat that is fake and
 * with a tone in place of the microphone. */

#undef NDEBUG
#undef G_DISABLE_ASSERT
#undef G_DISABLE_CHECKS
#undef G_DISABLE_CAST_CHECKS
#undef G_LOG_DOMAIN

#include <adwaita.h>

#include "chatty-chat.h"
#include "chatty-voice-recorder.h"
#include "chatty-xmpp-buddy.h"
#include "chatty-xmpp-chat.h"

static gboolean is_fake_xmpp_chat (gpointer chat);

#define CHATTY_IS_XMPP_CHAT(chat) is_fake_xmpp_chat (chat)
#define chatty_voice_recorder_new(source) chatty_voice_recorder_new ("audiotestsrc is-live=true")
#include "chatty-message-bar.c"

/* --- the fake account and chat --- */

#define TEST_TYPE_ACCOUNT (test_account_get_type ())
G_DECLARE_FINAL_TYPE (TestAccount, test_account, TEST, ACCOUNT, ChattyAccount)

struct _TestAccount
{
  ChattyAccount parent_instance;
  ChattyStatus  status;
};

G_DEFINE_TYPE (TestAccount, test_account, CHATTY_TYPE_ACCOUNT)

static ChattyStatus
test_account_get_status (ChattyAccount *account)
{
  return TEST_ACCOUNT (account)->status;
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
  self->status = CHATTY_CONNECTED;
}

static void
test_account_set_status (TestAccount  *self,
                         ChattyStatus  status)
{
  self->status = status;
  g_object_notify (G_OBJECT (self), "status");
}

#define TEST_TYPE_CHAT (test_chat_get_type ())
G_DECLARE_FINAL_TYPE (TestChat, test_chat, TEST, CHAT, ChattyChat)

struct _TestChat
{
  ChattyChat     parent_instance;
  TestAccount   *account;
  ChattyMessage *sent;
  GListStore    *users;
  guint          n_sent;
  gboolean       is_sms;
  gboolean       fail;
};

G_DEFINE_TYPE (TestChat, test_chat, CHATTY_TYPE_CHAT)

static gboolean
is_fake_xmpp_chat (gpointer chat)
{
  return TEST_IS_CHAT (chat) && !TEST_CHAT (chat)->is_sms;
}

static ChattyAccount *
test_chat_get_account (ChattyChat *chat)
{
  return CHATTY_ACCOUNT (TEST_CHAT (chat)->account);
}

static gboolean
test_chat_has_file_upload (ChattyChat *chat)
{
  return TRUE;
}

static const char *
test_chat_get_chat_name (ChattyChat *chat)
{
  return "test@example.org";
}

static void
test_chat_send_message_async (ChattyChat          *chat,
                              ChattyMessage       *message,
                              GAsyncReadyCallback  callback,
                              gpointer             user_data)
{
  g_autoptr(GTask) task = g_task_new (chat, NULL, callback, user_data);
  TestChat *self = TEST_CHAT (chat);

  g_set_object (&self->sent, message);
  self->n_sent++;

  if (self->fail)
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED, "Can't upload");
  else
    g_task_return_boolean (task, TRUE);
}

static gboolean
test_chat_send_message_finish (ChattyChat    *chat,
                               GAsyncResult  *result,
                               GError       **error)
{
  return g_task_propagate_boolean (G_TASK (result), error);
}

/* Any item with a name does */
static GListModel *
test_chat_get_users (ChattyChat *chat)
{
  TestChat *self = TEST_CHAT (chat);

  if (!self->users)
    self->users = g_list_store_new (CHATTY_TYPE_ITEM);

  return G_LIST_MODEL (self->users);
}

static void
test_chat_finalize (GObject *object)
{
  TestChat *self = TEST_CHAT (object);

  g_clear_object (&self->account);
  g_clear_object (&self->sent);
  g_clear_object (&self->users);
  G_OBJECT_CLASS (test_chat_parent_class)->finalize (object);
}

static void
test_chat_class_init (TestChatClass *klass)
{
  ChattyChatClass *chat_class = CHATTY_CHAT_CLASS (klass);

  G_OBJECT_CLASS (klass)->finalize = test_chat_finalize;
  CHATTY_ITEM_CLASS (klass)->get_username = test_item_get_username;
  CHATTY_ITEM_CLASS (klass)->get_protocols = test_item_get_protocols;
  chat_class->get_account = test_chat_get_account;
  chat_class->has_file_upload = test_chat_has_file_upload;
  chat_class->get_chat_name = test_chat_get_chat_name;
  chat_class->get_users = test_chat_get_users;
  chat_class->send_message_async = test_chat_send_message_async;
  chat_class->send_message_finish = test_chat_send_message_finish;
}

static void
test_chat_init (TestChat *self)
{
  self->account = g_object_new (TEST_TYPE_ACCOUNT, NULL);
}

/* --- the tests --- */

typedef struct {
  GtkWidget        *window;
  ChattyMessageBar *bar;
  ChattyHistory    *history;
  TestChat         *chat;
} Fixture;

static void
wait_ms (guint duration)
{
  gint64 end = g_get_monotonic_time () + duration * G_TIME_SPAN_MILLISECOND;

  while (g_get_monotonic_time () < end)
    if (!g_main_context_iteration (NULL, FALSE))
      g_usleep (1000);
}

static void
click (GtkWidget *button)
{
  g_assert_true (gtk_widget_is_visible (button));
  g_assert_true (gtk_widget_is_sensitive (button));
  g_signal_emit_by_name (button, "clicked");
}

/* The buttons in the bar for voice messages: delete, send */
static GtkWidget *
get_delete_button (Fixture *fixture)
{
  return gtk_widget_get_first_child (fixture->bar->voice_box);
}

static void
save_picture (Fixture    *fixture,
              const char *name)
{
  const char *dir = g_getenv ("CHATTY_TEST_PICTURES");
  g_autofree char *path = NULL;
  g_autoptr(GdkPaintable) paintable = NULL;
  g_autoptr(GtkSnapshot) snapshot = NULL;
  g_autoptr(GskRenderNode) node = NULL;
  g_autoptr(GdkTexture) texture = NULL;

  if (!dir)
    return;

  path = g_strdup_printf ("%s/%s.png", dir, name);
  paintable = gtk_widget_paintable_new (fixture->window);
  snapshot = gtk_snapshot_new ();
  gdk_paintable_snapshot (paintable, snapshot,
                          gdk_paintable_get_intrinsic_width (paintable),
                          gdk_paintable_get_intrinsic_height (paintable));
  node = gtk_snapshot_free_to_node (g_steal_pointer (&snapshot));
  texture = gsk_renderer_render_texture (gtk_native_get_renderer (GTK_NATIVE (fixture->window)), node, NULL);
  gdk_texture_save_to_png (texture, path);
}

static void
set_up (Fixture       *fixture,
        gconstpointer  unused)
{
  g_autofree char *dir = g_dir_make_tmp (NULL, NULL);

  fixture->history = chatty_history_new ();
  chatty_history_open (fixture->history, g_strdup (dir), "test.db");
  fixture->chat = g_object_new (TEST_TYPE_CHAT, NULL);
  fixture->bar = g_object_ref_sink (g_object_new (CHATTY_TYPE_MESSAGE_BAR, "valign", GTK_ALIGN_END, NULL));
  fixture->window = adw_window_new ();
  gtk_window_set_default_size (GTK_WINDOW (fixture->window), 360, 120);
  adw_window_set_content (ADW_WINDOW (fixture->window), GTK_WIDGET (fixture->bar));

  chatty_message_bar_set_db (fixture->bar, fixture->history);
  chatty_message_bar_set_chat (fixture->bar, CHATTY_CHAT (fixture->chat));
  gtk_window_present (GTK_WINDOW (fixture->window));
  wait_ms (300);
}

static void
tear_down (Fixture       *fixture,
           gconstpointer  unused)
{
  gtk_window_destroy (GTK_WINDOW (fixture->window));
  wait_ms (100);
  g_clear_object (&fixture->bar);
  g_clear_object (&fixture->chat);
  chatty_history_close (fixture->history);
  g_clear_object (&fixture->history);
}

static void
test_buttons (Fixture       *fixture,
              gconstpointer  unused)
{
  g_autoptr(TestChat) sms = g_object_new (TEST_TYPE_CHAT, NULL);
  ChattyMessageBar *bar = fixture->bar;

  g_assert_true (gtk_widget_get_visible (bar->record_button));
  g_assert_false (gtk_widget_get_visible (bar->send_message_button));
  g_assert_false (gtk_widget_get_visible (bar->voice_box));
  save_picture (fixture, "empty");

  /* Text is sent with the usual button */
  gtk_text_buffer_set_text (GTK_TEXT_BUFFER (bar->message_buffer), "Hello", -1);
  g_assert_false (gtk_widget_get_visible (bar->record_button));
  g_assert_true (gtk_widget_get_visible (bar->send_message_button));
  click (bar->send_message_button);
  wait_ms (50);
  g_assert_cmpint (fixture->chat->n_sent, ==, 1);
  g_assert_true (gtk_widget_get_visible (bar->record_button));
  g_assert_false (gtk_widget_get_visible (bar->send_message_button));

  test_account_set_status (fixture->chat->account, CHATTY_DISCONNECTED);
  g_assert_false (gtk_widget_get_sensitive (bar->record_button));
  test_account_set_status (fixture->chat->account, CHATTY_CONNECTED);
  g_assert_true (gtk_widget_get_sensitive (bar->record_button));

  /* No voice messages for SMS */
  sms->is_sms = TRUE;
  chatty_message_bar_set_chat (bar, CHATTY_CHAT (sms));
  g_assert_false (gtk_widget_get_visible (bar->record_button));
}

static void
test_send (Fixture       *fixture,
           gconstpointer  unused)
{
  ChattyMessageBar *bar = fixture->bar;
  ChattyFile *file;

  click (bar->record_button);
  g_assert_true (gtk_widget_get_visible (bar->voice_box));
  g_assert_false (gtk_widget_get_visible (bar->input_box));
  /* A double tap doesn't send */
  g_assert_false (gtk_widget_get_sensitive (bar->send_voice_button));

  wait_ms (2500);
  g_assert_true (chatty_voice_recorder_is_recording (bar->recorder));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (bar->voice_time)), ==, "0:02");
  save_picture (fixture, "recording");

  click (bar->send_voice_button);
  wait_ms (500);

  g_assert_null (bar->recorder);
  g_assert_false (gtk_widget_get_visible (bar->voice_box));
  g_assert_true (gtk_widget_get_visible (bar->input_box));
  g_assert_cmpint (fixture->chat->n_sent, ==, 1);
  g_assert_cmpint (chatty_message_get_msg_type (fixture->chat->sent), ==, CHATTY_MESSAGE_AUDIO);

  file = chatty_message_get_files (fixture->chat->sent)->data;
  g_assert_cmpint (chatty_file_get_duration (file), >, 1500);
  g_assert_cmpint (chatty_file_get_duration (file), <, 4000);
  g_assert_nonnull (chatty_file_get_waveform (file));
  /* Still there for the upload */
  g_assert_true (g_file_test (chatty_file_get_path (file), G_FILE_TEST_EXISTS));
}

static void
test_delete (Fixture       *fixture,
             gconstpointer  unused)
{
  ChattyMessageBar *bar = fixture->bar;
  g_autofree char *path = NULL;

  click (bar->record_button);
  path = g_strdup (chatty_voice_recorder_get_path (bar->recorder));
  wait_ms (700);
  g_assert_true (g_file_test (path, G_FILE_TEST_EXISTS));

  click (get_delete_button (fixture));
  wait_ms (300);
  g_assert_null (bar->recorder);
  g_assert_true (gtk_widget_get_visible (bar->record_button));
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  g_assert_cmpint (fixture->chat->n_sent, ==, 0);
}

static void
test_send_again (Fixture       *fixture,
                 gconstpointer  unused)
{
  ChattyMessageBar *bar = fixture->bar;

  fixture->chat->fail = TRUE;
  click (bar->record_button);
  wait_ms (1000);
  click (bar->send_voice_button);
  wait_ms (500);

  /* The recording is back */
  g_assert_cmpint (fixture->chat->n_sent, ==, 1);
  g_assert_true (chatty_voice_recorder_is_finished (bar->recorder));
  g_assert_true (gtk_widget_get_visible (bar->voice_box));

  fixture->chat->fail = FALSE;
  click (bar->send_voice_button);
  wait_ms (200);
  g_assert_cmpint (fixture->chat->n_sent, ==, 2);
  g_assert_null (bar->recorder);
}

static void
test_leave (Fixture       *fixture,
            gconstpointer  unused)
{
  g_autoptr(TestChat) other = g_object_new (TEST_TYPE_CHAT, NULL);
  ChattyMessageBar *bar = fixture->bar;
  g_autofree char *path = NULL;

  /* Hidden: the recording ends, but can be sent */
  click (bar->record_button);
  wait_ms (1000);
  gtk_widget_set_visible (GTK_WIDGET (bar), FALSE);
  wait_ms (400);
  g_assert_true (chatty_voice_recorder_is_finished (bar->recorder));
  gtk_widget_set_visible (GTK_WIDGET (bar), TRUE);
  wait_ms (100);
  g_assert_true (gtk_widget_get_visible (bar->voice_box));
  save_picture (fixture, "stopped");
  click (bar->send_voice_button);
  wait_ms (100);
  g_assert_cmpint (fixture->chat->n_sent, ==, 1);

  /* Another window in front */
  click (bar->record_button);
  wait_ms (700);
  if (gtk_window_is_active (GTK_WINDOW (fixture->window)))
    gtk_widget_set_visible (fixture->window, FALSE);
  else
    g_object_notify (G_OBJECT (fixture->window), "is-active");
  wait_ms (400);
  g_assert_true (chatty_voice_recorder_is_finished (bar->recorder));
  gtk_widget_set_visible (fixture->window, TRUE);

  /* Another chat must not get it */
  path = g_strdup (chatty_voice_recorder_get_path (bar->recorder));
  chatty_message_bar_set_chat (bar, CHATTY_CHAT (other));
  g_assert_null (bar->recorder);
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  g_assert_true (gtk_widget_get_visible (bar->input_box));
  wait_ms (200);
  g_assert_cmpint (other->n_sent, ==, 0);
}

static char *
get_text (ChattyMessageBar *bar)
{
  char *text;

  g_object_get (bar->message_buffer, "text", &text, NULL);

  return text;
}

static void
assert_quote (ChattyMessageBar *bar,
              const char       *before,
              const char       *quoted,
              const char       *expected)
{
  g_autofree char *text = NULL;

  gtk_text_buffer_set_text (GTK_TEXT_BUFFER (bar->message_buffer), before, -1);
  chatty_message_bar_add_quote (bar, quoted);
  text = get_text (bar);
  g_assert_cmpstr (text, ==, expected);
}

static void
test_quote (Fixture       *fixture,
            gconstpointer  unused)
{
  ChattyMessageBar *bar = fixture->bar;
  GtkTextBuffer *buffer = GTK_TEXT_BUFFER (bar->message_buffer);
  g_autofree char *text = NULL;
  GtkTextIter iter;

  assert_quote (bar, "", "hello", "> hello\n");
  g_assert_true (gtk_widget_get_visible (bar->send_message_button));
  /* The answer goes below */
  gtk_text_buffer_insert_at_cursor (buffer, "hi", -1);
  text = get_text (bar);
  g_assert_cmpstr (text, ==, "> hello\nhi");

  assert_quote (bar, "", "one\n\ntwo\n", "> one\n>\n> two\n");
  /* Percent signs and markup are text */
  assert_quote (bar, "", "100%s <b>ä</b>", "> 100%s <b>ä</b>\n");
  /* Old quotes are left out, unless there is nothing else */
  assert_quote (bar, "", "> old\n> older\n\nnew", "> new\n");
  assert_quote (bar, "", "> old", "> > old\n");
  /* Nothing to quote */
  assert_quote (bar, "", " \n", "");
  assert_quote (bar, "", NULL, "");

  /* Text that's there already stays */
  gtk_text_buffer_set_text (buffer, "firstlast", -1);
  gtk_text_buffer_get_iter_at_offset (buffer, &iter, strlen ("first"));
  gtk_text_buffer_place_cursor (buffer, &iter);
  chatty_message_bar_add_quote (bar, "hello");
  g_free (text);
  text = get_text (bar);
  g_assert_cmpstr (text, ==, "first\n> hello\nlast");

  /* The draft has to be saved before the history gets closed */
  wait_ms (SAVE_TIMEOUT + 200);
}

static guint
count_mentions (ChattyMessageBar *bar)
{
  guint n = 0;

  if (!gtk_widget_get_visible (bar->mention_list))
    return 0;

  while (gtk_list_box_get_row_at_index (GTK_LIST_BOX (bar->mention_list), n))
    n++;

  return n;
}

static void
test_mention (Fixture       *fixture,
              gconstpointer  unused)
{
  ChattyMessageBar *bar = fixture->bar;
  GtkTextBuffer *buffer = GTK_TEXT_BUFFER (bar->message_buffer);
  GListModel *users = chatty_chat_get_users (CHATTY_CHAT (fixture->chat));
  const char *names[] = { "Ann", "Ann Lee", "Bob", "Carl", "Dora" };
  g_autofree char *text = NULL;

  /* Nobody is there yet */
  gtk_text_buffer_set_text (buffer, "hi @", -1);
  g_assert_cmpuint (count_mentions (bar), ==, 0);

  for (guint i = 0; i < G_N_ELEMENTS (names); i++) {
    g_autofree char *address = g_strconcat ("room@example.org/", names[i], NULL);
    g_autoptr(ChattyXmppBuddy) buddy = chatty_xmpp_buddy_new (address, names[i]);

    g_list_store_append (G_LIST_STORE (users), buddy);
  }
  g_assert_cmpuint (count_mentions (bar), ==, MAX_MENTIONS);
  wait_ms (200);
  save_picture (fixture, "mention");

  gtk_text_buffer_insert_at_cursor (buffer, "ann", -1);
  g_assert_cmpuint (count_mentions (bar), ==, 2);
  gtk_text_buffer_insert_at_cursor (buffer, " l", -1);
  g_assert_cmpuint (count_mentions (bar), ==, 1);
  g_signal_emit_by_name (bar->mention_list, "row-activated",
                         gtk_list_box_get_row_at_index (GTK_LIST_BOX (bar->mention_list), 0));
  g_assert_cmpuint (count_mentions (bar), ==, 0);
  text = get_text (bar);
  g_assert_cmpstr (text, ==, "hi @Ann Lee ");

  /* Not while entering something else */
  gtk_text_buffer_set_text (buffer, "mail@", -1);
  g_assert_cmpuint (count_mentions (bar), ==, 0);
  gtk_text_buffer_set_text (buffer, "@nobody", -1);
  g_assert_cmpuint (count_mentions (bar), ==, 0);
  gtk_text_buffer_set_text (buffer, "@Ann\nnext", -1);
  g_assert_cmpuint (count_mentions (bar), ==, 0);

  /* Gone with the message */
  gtk_text_buffer_set_text (buffer, "@b", -1);
  g_assert_cmpuint (count_mentions (bar), ==, 1);
  click (bar->send_message_button);
  g_assert_cmpuint (count_mentions (bar), ==, 0);

  /* The draft has to be saved before the history gets closed */
  wait_ms (SAVE_TIMEOUT + 200);
}

int
main (int   argc,
      char *argv[])
{
  /* Warnings are fatal, and there are some if the GPU can't be used */
  g_setenv ("GSK_RENDERER", "cairo", TRUE);
  g_setenv ("GDK_DISABLE", "vulkan,gl", TRUE);

  g_test_init (&argc, &argv, NULL);

  if (!gtk_init_check ())
    return 77;
  adw_init ();

#define ADD(name, func) g_test_add ("/message-bar/" name, Fixture, NULL, set_up, func, tear_down)
  ADD ("buttons", test_buttons);
  ADD ("send", test_send);
  ADD ("delete", test_delete);
  ADD ("send-again", test_send_again);
  ADD ("leave", test_leave);
  ADD ("quote", test_quote);
  ADD ("mention", test_mention);

  return g_test_run ();
}
