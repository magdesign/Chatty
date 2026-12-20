/* -*- mode: c; c-basic-offset: 2; indent-tabs-mode: nil; -*- */
/* message-text-item.c
 *
 * Copyright 2021 Purism SPC
 *
 * Author(s):
 *   Mohammed Sadiq <sadiq@sadiqpk.org>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#undef NDEBUG
#undef G_DISABLE_ASSERT
#undef G_DISABLE_CHECKS
#undef G_DISABLE_CAST_CHECKS
#undef G_LOG_DOMAIN

#include <json-glib/json-glib.h>
#include "chatty-chat.h"
#include "chatty-message-row.c"

static void
test_message_text_markup (void)
{
  typedef struct data {
    char *text;
    char *markup;
  } data;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wbidi-chars"
  data array[] = {
    {"",""},
    {"abc","abc"},
    {".abc",".abc"},
    {"www.","www."},
    {"www. ","www. "},
    {"www.a ","<a href=\"www.a\">www.a</a> "},
    {"http:// ","http:// "},
    {"http://w ","<a href=\"http://w\">http://w</a> "},
    {"::: ","::: "},
    {
     "അത് http://www.example.com/മലയാളം ആണ്",
     "അത് <a href=\"http://www.example.com/മലയാളം\">http://www.example.com/മലയാളം</a> ആണ്"},
    {
     "http://www.example.com/user's-image.png",
     "<a href=\"http://www.example.com/user&apos;s-image.png\">http://www.example.com/user&apos;s-image.png</a>"},
    {
     "www.puri.sm www.gnu.org www.fsf.org ",
     "<a href=\"www.puri.sm\">www.puri.sm</a> "
     "<a href=\"www.gnu.org\">www.gnu.org</a> "
     "<a href=\"www.fsf.org\">www.fsf.org</a> "
    },
    {
     "www.puri.sm\n",
     "<a href=\"www.puri.sm\">www.puri.sm</a>\n"
    },
    {
     "www.puri.sm\nwww.gnu.org",
     "<a href=\"www.puri.sm\">www.puri.sm</a>\n"
     "<a href=\"www.gnu.org\">www.gnu.org</a>"
    },
    {
     "www.puri.sm, ",
     "<a href=\"www.puri.sm\">www.puri.sm</a>, "
    },
    {
     "file:///home/user/good&bad-file.png ",
     "<a href=\"file:///home/user/good&amp;bad-file.png\">"
     "file:///home/user/good&amp;bad-file.png</a> "
    },
    {
     "http://www.example.com/user's-image.png?blah",
     "<a href=\"http://www.example.com/user&apos;s-image.png?blah\">http://www.example.com/user&apos;s-image.png?blah</a>"},
    {
     "https://en.wikipedia.org/wiki/Sphere_(venue)",
     "<a href=\"https://en.wikipedia.org/wiki/Sphere_(venue)\">https://en.wikipedia.org/wiki/Sphere_(venue)</a>"
    },
    {
     "https://example.com(venue hi hi hi)",
     "<a href=\"https://example.com\">https://example.com</a>(venue hi hi hi)"
    },
    {
     "Open some example website (eg: https://www.example.com)",
     "Open some example website (eg: <a href=\"https://www.example.com\">https://www.example.com</a>)"
    },
    {
     "https://en.wikipedia.org/wiki/Sphere_(venue) You should check this out",
     "<a href=\"https://en.wikipedia.org/wiki/Sphere_(venue)\">https://en.wikipedia.org/wiki/Sphere_(venue)</a> You should check this out"
    },
    {
     "https://www.google.com/maps/place/Carnegie+Mellon+University/@40.4432027,-79.9454248,17z/data=!3m1!4b1!4m6!3m5!1s0x8834f21f58679a9f:0x88716b461fc4daf4!8m2!3d40.4432027!4d-79.9428499!16zL20vMGN3eF8?entry=ttu",
     "<a href=\"https://www.google.com/maps/place/Carnegie+Mellon+University/@40.4432027,-79.9454248,17z/data=!3m1!4b1!4m6!3m5!1s0x8834f21f58679a9f:0x88716b461fc4daf4!8m2!3d40.4432027!4d-79.9428499!16zL20vMGN3eF8?entry=ttu\">https://www.google.com/maps/place/Carnegie+Mellon+University/@40.4432027,-79.9454248,17z/data=!3m1!4b1!4m6!3m5!1s0x8834f21f58679a9f:0x88716b461fc4daf4!8m2!3d40.4432027!4d-79.9428499!16zL20vMGN3eF8?entry=ttu</a>"
    },
    {
     "https://www.google.com/maps/place/Carnegie+Mellon+University/@40.4432027,-79.9454248,17z/data=!3m1!4b1!4m6!3m5!1s0x8834f21f58679a9f:0x88716b461fc4daf4!8m2!3d40.4432027!4d-79.9428499!16zL20vMGN3eF8?entry=ttu This is the spot",
     "<a href=\"https://www.google.com/maps/place/Carnegie+Mellon+University/@40.4432027,-79.9454248,17z/data=!3m1!4b1!4m6!3m5!1s0x8834f21f58679a9f:0x88716b461fc4daf4!8m2!3d40.4432027!4d-79.9428499!16zL20vMGN3eF8?entry=ttu\">https://www.google.com/maps/place/Carnegie+Mellon+University/@40.4432027,-79.9454248,17z/data=!3m1!4b1!4m6!3m5!1s0x8834f21f58679a9f:0x88716b461fc4daf4!8m2!3d40.4432027!4d-79.9428499!16zL20vMGN3eF8?entry=ttu</a> This is the spot"
    },
    {//https://00xbyte.github.io/posts/Don%27t-Believe-Your-Eyes-A-WhatsApp-Clickjacking-Vulnerability/ Make sure that Chatty isn't vulnerable to this
     "‮https://moc.margatsni.nl//:sptth",
     "‮https://moc.margatsni.nl//:sptth"},
  };
#pragma GCC diagnostic pop
  for (guint i = 0; i < G_N_ELEMENTS (array); i++) {
    g_autofree char *content = NULL;
    GtkLabel *label;
    const char *str;

    label = GTK_LABEL (gtk_label_new (""));
    content = text_item_linkify (array[i].text);

    if (content && *content)
      gtk_label_set_markup (label, content);
    else
      gtk_label_set_text (label, array[i].text);

    str = gtk_label_get_text (label);
    g_assert_cmpstr (str, ==, array[i].text);

    str = gtk_label_get_label (label);
    g_assert_cmpstr (str, ==, array[i].markup);
  }
}

/* Private libcmatrix API to be able to create events */
CmEvent *cm_event_new_from_json (JsonObject *root,
                                 JsonObject *encrypted);
void     cm_event_set_state     (CmEvent      *self,
                                 CmEventState  state);
void     cm_event_set_redacted  (CmEvent      *self);

static ChattyMessage *
new_sent_message (const char *event_id)
{
  g_autoptr(JsonObject) root = json_object_new ();
  g_autoptr(JsonObject) content = json_object_new ();
  g_autoptr(ChattyChat) user = chatty_chat_new ("user", "chat", FALSE);
  g_autoptr(CmEvent) event = NULL;

  json_object_set_string_member (root, "type", "m.room.message");
  if (event_id)
    json_object_set_string_member (root, "event_id", event_id);
  json_object_set_string_member (root, "sender", "@alice:example.org");
  json_object_set_string_member (content, "msgtype", "m.text");
  json_object_set_string_member (content, "body", "hello");
  json_object_set_object_member (root, "content", g_steal_pointer (&content));

  event = cm_event_new_from_json (root, NULL);
  cm_event_set_state (event, CM_EVENT_STATE_SENT);

  return chatty_message_new_from_event (CHATTY_ITEM (user), event);
}

/* Private */
void cm_event_set_key_from_backup (CmEvent  *self,
                                   gboolean  from_backup);

static void
test_message_row_backup (void)
{
  g_autoptr(ChattyMessage) message = NULL;
  GtkWidget *row, *footer;

  message = new_sent_message ("$event");
  row = g_object_ref_sink (chatty_message_row_new (message, CHATTY_PROTOCOL_MATRIX, TRUE));
  footer = CHATTY_MESSAGE_ROW (row)->footer_label;
  g_assert_null (strstr (gtk_label_get_text (GTK_LABEL (footer)), "From backup"));
  chatty_message_row_hide_footer (CHATTY_MESSAGE_ROW (row));
  g_assert_false (gtk_widget_get_visible (footer));
  g_object_unref (row);

  /* Nobody knows who those are from, so that's always shown */
  cm_event_set_key_from_backup (chatty_message_get_cm_event (message), TRUE);
  row = g_object_ref_sink (chatty_message_row_new (message, CHATTY_PROTOCOL_MATRIX, TRUE));
  footer = CHATTY_MESSAGE_ROW (row)->footer_label;
  g_assert_nonnull (strstr (gtk_label_get_text (GTK_LABEL (footer)), "From backup"));
  chatty_message_row_hide_footer (CHATTY_MESSAGE_ROW (row));
  g_assert_true (gtk_widget_get_visible (footer));
  g_object_unref (row);
}

static void
delete_requested_cb (ChattyMessageRow *row,
                     ChattyMessage    *message,
                     gpointer          user_data)
{
  ChattyMessage **out = user_data;

  g_assert_nonnull (message);
  *out = g_object_ref (message);
}

static void
test_message_row_edit (void)
{
  g_autoptr(ChattyMessage) sent = NULL;
  g_autoptr(ChattyMessage) received = NULL;
  g_autoptr(ChattyMessage) requested = NULL;
  GtkWidget *row, *received_row;

  sent = chatty_message_new (NULL, "hi", "uid", 0, CHATTY_MESSAGE_TEXT,
                             CHATTY_DIRECTION_OUT, CHATTY_STATUS_SENT);
  row = g_object_ref_sink (chatty_message_row_new (sent, CHATTY_PROTOCOL_XMPP, TRUE));
  g_signal_connect (row, "edit-requested", G_CALLBACK (delete_requested_cb), &requested);

  /* Messages can't be edited unless the chat says so */
  g_assert_false (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (row)->edit_button));
  gtk_widget_activate_action (row, "win.edit-message", NULL);
  g_assert_null (requested);

  chatty_message_set_can_edit (sent, TRUE);
  g_assert_true (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (row)->edit_button));
  gtk_widget_activate_action (row, "win.edit-message", NULL);
  g_assert_true (requested == sent);

  chatty_message_set_can_edit (sent, FALSE);
  g_assert_false (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (row)->edit_button));

  /* The row follows the text */
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (CHATTY_MESSAGE_ROW (row)->message_body)), ==, "hi");
  chatty_message_set_text (sent, "> quoted\nhello");
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (CHATTY_MESSAGE_ROW (row)->message_body)), ==, "> quoted\nhello");
  chatty_message_set_text (sent, "hello https://example.com");
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (CHATTY_MESSAGE_ROW (row)->message_body)), ==, "hello https://example.com");

  /* An edited message says so */
  g_assert_null (strstr (gtk_label_get_text (GTK_LABEL (CHATTY_MESSAGE_ROW (row)->footer_label)), "Edited"));
  chatty_message_set_edited (sent, TRUE);
  g_assert_nonnull (strstr (gtk_label_get_text (GTK_LABEL (CHATTY_MESSAGE_ROW (row)->footer_label)), "Edited"));
  g_object_unref (row);

  /* Only own messages can be edited */
  received = chatty_message_new (NULL, "hi", "uid2", 0, CHATTY_MESSAGE_TEXT,
                                 CHATTY_DIRECTION_IN, CHATTY_STATUS_RECEIVED);
  chatty_message_set_can_edit (received, TRUE);
  received_row = g_object_ref_sink (chatty_message_row_new (received, CHATTY_PROTOCOL_XMPP, TRUE));
  g_assert_false (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (received_row)->edit_button));
  g_object_unref (received_row);
}

static void
test_message_row_delete (void)
{
  g_autoptr(ChattyMessage) sent = new_sent_message ("$sent");
  g_autoptr(ChattyMessage) no_id = new_sent_message (NULL);
  g_autoptr(ChattyMessage) plain = NULL;
  g_autoptr(ChattyMessage) requested = NULL;
  GtkWidget *row, *no_id_row, *plain_row;

  /* Own messages with an event id can be deleted */
  row = g_object_ref_sink (chatty_message_row_new (sent, CHATTY_PROTOCOL_MATRIX, FALSE));
  g_assert_true (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (row)->delete_button));
  g_signal_connect (row, "delete-requested", G_CALLBACK (delete_requested_cb), &requested);
  gtk_widget_activate_action (row, "win.delete-message", NULL);
  g_assert_true (requested == sent);

  /* but not twice */
  cm_event_set_redacted (chatty_message_get_cm_event (sent));
  g_assert_false (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (row)->delete_button));
  g_clear_object (&requested);
  gtk_widget_activate_action (row, "win.delete-message", NULL);
  g_assert_null (requested);
  g_object_unref (row);

  /* Not yet sent messages and messages without matrix event can't */
  no_id_row = g_object_ref_sink (chatty_message_row_new (no_id, CHATTY_PROTOCOL_MATRIX, FALSE));
  g_assert_false (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (no_id_row)->delete_button));
  g_object_unref (no_id_row);

  plain = chatty_message_new (NULL, "sms", "uid", 0, CHATTY_MESSAGE_TEXT,
                              CHATTY_DIRECTION_OUT, CHATTY_STATUS_SENT);
  plain_row = g_object_ref_sink (chatty_message_row_new (plain, CHATTY_PROTOCOL_MMS_SMS, FALSE));
  g_assert_false (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (plain_row)->delete_button));

  /* unless their chat says that they can, until they are deleted */
  chatty_message_set_can_delete (plain, TRUE);
  g_assert_true (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (plain_row)->delete_button));
  g_signal_connect (plain_row, "delete-requested", G_CALLBACK (delete_requested_cb), &requested);
  gtk_widget_activate_action (plain_row, "win.delete-message", NULL);
  g_assert_true (requested == plain);
  chatty_message_set_redacted (plain);
  g_assert_false (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (plain_row)->delete_button));
  g_object_unref (plain_row);
}

static void
test_message_row_quote (void)
{
  ChattyProtocol protocols[] = {
    CHATTY_PROTOCOL_MMS_SMS, CHATTY_PROTOCOL_MMS,
    CHATTY_PROTOCOL_XMPP, CHATTY_PROTOCOL_MATRIX,
  };

  for (guint i = 0; i < G_N_ELEMENTS (protocols); i++) {
    g_autoptr(ChattyMessage) message = NULL;
    g_autoptr(ChattyMessage) empty = NULL;
    g_autoptr(ChattyMessage) requested = NULL;
    GtkWidget *row;

    message = chatty_message_new (NULL, "hello", "id", 0, CHATTY_MESSAGE_TEXT,
                                  i % 2 ? CHATTY_DIRECTION_IN : CHATTY_DIRECTION_OUT,
                                  CHATTY_STATUS_SENT);
    row = g_object_ref_sink (chatty_message_row_new (message, protocols[i], FALSE));
    g_assert_true (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (row)->quote_button));
    g_signal_connect (row, "quote-requested", G_CALLBACK (delete_requested_cb), &requested);
    gtk_widget_activate_action (row, "win.quote-message", NULL);
    g_assert_true (requested == message);

    /* Nothing left to quote */
    chatty_message_set_redacted (message);
    g_assert_false (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (row)->quote_button));
    g_object_unref (row);

    empty = chatty_message_new (NULL, "", "id2", 0, CHATTY_MESSAGE_IMAGE,
                                CHATTY_DIRECTION_IN, CHATTY_STATUS_RECEIVED);
    row = g_object_ref_sink (chatty_message_row_new (empty, protocols[i], FALSE));
    g_assert_false (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (row)->quote_button));
    g_object_unref (row);
  }
}

static void
test_message_row_user (void)
{
  g_autoptr(ChattyChat) user = chatty_chat_new ("user", "chat", FALSE);
  g_autoptr(ChattyMessage) message = NULL;
  g_autoptr(ChattyMessage) activated = NULL;
  GtkWidget *row;

  message = chatty_message_new (CHATTY_ITEM (user), "hello", "id", 0, CHATTY_MESSAGE_TEXT,
                                CHATTY_DIRECTION_IN, CHATTY_STATUS_RECEIVED);
  row = g_object_ref_sink (chatty_message_row_new (message, CHATTY_PROTOCOL_MATRIX, FALSE));
  g_signal_connect (row, "user-activated", G_CALLBACK (delete_requested_cb), &activated);
  message_row_avatar_clicked_cb (CHATTY_MESSAGE_ROW (row));
  g_assert_true (activated == message);
  g_object_unref (row);
}

static void
test_message_row_redacted (void)
{
  g_autoptr(ChattyMessage) message = NULL;
  g_autoptr(ChattyMessage) redacted = NULL;
  GtkWidget *row, *redacted_row;

  message = chatty_message_new (NULL, "secret", "$id", 0, CHATTY_MESSAGE_TEXT,
                                CHATTY_DIRECTION_OUT, CHATTY_STATUS_SENT);
  row = g_object_ref_sink (chatty_message_row_new (message, CHATTY_PROTOCOL_MATRIX, FALSE));
  g_assert_false (chatty_message_is_redacted (message));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (CHATTY_MESSAGE_ROW (row)->message_body)),
                   ==, "secret");

  /* Gets redacted while being shown */
  chatty_message_set_redacted (message);
  g_assert_true (chatty_message_is_redacted (message));
  g_assert_cmpstr (chatty_message_get_text (message), ==, "");
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (CHATTY_MESSAGE_ROW (row)->message_body)),
                   ==, "Message deleted");
  g_assert_true (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (row)->message_body));
  g_assert_false (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (row)->files_box));
  g_assert_false (gtk_widget_get_visible (CHATTY_MESSAGE_ROW (row)->message_title));
  g_object_unref (row);

  /* Already redacted when the row is created */
  redacted = chatty_message_new (NULL, "", "$id2", 0, CHATTY_MESSAGE_UNKNOWN,
                                 CHATTY_DIRECTION_OUT, CHATTY_STATUS_SENT);
  chatty_message_set_redacted (redacted);
  redacted_row = g_object_ref_sink (chatty_message_row_new (redacted, CHATTY_PROTOCOL_MATRIX, FALSE));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (CHATTY_MESSAGE_ROW (redacted_row)->message_body)),
                   ==, "Message deleted");
  g_object_unref (redacted_row);
}

int
main (int   argc,
      char *argv[])
{
  gtk_test_init (&argc, &argv, NULL);

  g_test_add_func ("/message-text/markup", test_message_text_markup);
  g_test_add_func ("/message-row/redacted", test_message_row_redacted);
  g_test_add_func ("/message-row/delete", test_message_row_delete);
  g_test_add_func ("/message-row/backup", test_message_row_backup);
  g_test_add_func ("/message-row/edit", test_message_row_edit);
  g_test_add_func ("/message-row/quote", test_message_row_quote);
  g_test_add_func ("/message-row/user", test_message_row_user);

  return g_test_run ();
}
