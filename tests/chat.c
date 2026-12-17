/* -*- mode: c; c-basic-offset: 2; indent-tabs-mode: nil; -*- */
/* chat.c
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#undef NDEBUG
#undef G_DISABLE_ASSERT
#undef G_DISABLE_CHECKS
#undef G_DISABLE_CAST_CHECKS
#undef G_LOG_DOMAIN

#include "chatty-chat.h"

static void
result_cb (GObject      *object,
           GAsyncResult *result,
           gpointer      user_data)
{
  GAsyncResult **res = user_data;

  *res = g_object_ref (result);
}

static void
test_chat_delete_message_unsupported (void)
{
  g_autoptr(ChattyChat) chat = chatty_chat_new ("user", "chat", TRUE);
  g_autoptr(ChattyMessage) message = NULL;
  g_autoptr(GAsyncResult) result = NULL;
  g_autoptr(GError) error = NULL;

  message = chatty_message_new (NULL, "hi", "id", 0, CHATTY_MESSAGE_TEXT,
                                CHATTY_DIRECTION_OUT, CHATTY_STATUS_SENT);

  /* Only some protocols can delete messages */
  chatty_chat_delete_message_async (chat, message, result_cb, &result);
  while (!result)
    g_main_context_iteration (NULL, TRUE);

  g_assert_false (chatty_chat_delete_message_finish (chat, result, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
}

static void
test_chat_edit_message_unsupported (void)
{
  g_autoptr(ChattyChat) chat = chatty_chat_new ("user", "chat", TRUE);
  g_autoptr(ChattyMessage) message = NULL;
  g_autoptr(GAsyncResult) result = NULL;
  g_autoptr(GError) error = NULL;

  message = chatty_message_new (NULL, "hi", "id", 0, CHATTY_MESSAGE_TEXT,
                                CHATTY_DIRECTION_OUT, CHATTY_STATUS_SENT);

  /* Only some protocols can edit messages */
  chatty_chat_edit_message_async (chat, message, "hello", result_cb, &result);
  while (!result)
    g_main_context_iteration (NULL, TRUE);

  g_assert_false (chatty_chat_edit_message_finish (chat, result, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
}

int
main (int argc, char *argv[])
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/chat/delete-message/unsupported", test_chat_delete_message_unsupported);
  g_test_add_func ("/chat/edit-message/unsupported", test_chat_edit_message_unsupported);

  return g_test_run ();
}
