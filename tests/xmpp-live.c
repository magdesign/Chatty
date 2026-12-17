/* xmpp-live.c
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Tests the XMPP glue code against a real server.  As that needs
 * accounts, the test is skipped unless these are set:
 *
 *   CHATTY_TEST_XMPP_USER_A, CHATTY_TEST_XMPP_PASSWORD_A
 *   CHATTY_TEST_XMPP_USER_B, CHATTY_TEST_XMPP_PASSWORD_B
 *
 * Optionally CHATTY_TEST_XMPP_MUC_SERVICE is the address of a group chat
 * service the accounts may create group chats at, like conference.example.org.
 *
 * Optionally CHATTY_TEST_XMPP_USER_NO_OMEMO is the address of
 * an account that never used OMEMO, to test that nothing is
 * sent to it from an encrypted chat.
 *
 * The two accounts must be able to message each other and the
 * server has to support PEP (for OMEMO).  A running secret
 * service (e.g. gnome-keyring) with an unlocked default
 * collection is needed too.  The accounts' server side data
 * (OMEMO devices) is changed by the test, don't use real ones.
 */

#undef NDEBUG
#undef G_DISABLE_ASSERT
#undef G_DISABLE_CHECKS
#undef G_DISABLE_CAST_CHECKS
#undef G_LOG_DOMAIN

#include <glib.h>
#include <glib/gstdio.h>
#include <gio/gio.h>

#include "chatty-dino.h"

#define TIMEOUT_SECONDS 60

typedef gboolean (*CheckFunc) (gpointer user_data);

static ChattyDinoClient *client;

static gboolean
timeout_cb (gpointer user_data)
{
  gboolean *timed_out = user_data;

  *timed_out = TRUE;

  return G_SOURCE_REMOVE;
}

/* Run the main loop until @check is true, fail if that takes too long */
static void
wait_until (CheckFunc   check,
            gpointer    user_data,
            const char *what)
{
  gboolean timed_out = FALSE;
  guint id;

  id = g_timeout_add_seconds (TIMEOUT_SECONDS, timeout_cb, &timed_out);

  while (!check (user_data) && !timed_out)
    g_main_context_iteration (NULL, TRUE);

  if (timed_out)
    g_error ("Timeout waiting for: %s", what);

  g_source_remove (id);
}

static gboolean
stop_waiting_cb (gpointer user_data)
{
  gboolean *done = user_data;

  *done = TRUE;

  return G_SOURCE_REMOVE;
}

/* Run the main loop for some time */
static void
wait_seconds (guint seconds)
{
  gboolean done = FALSE;

  g_timeout_add_seconds (seconds, stop_waiting_cb, &done);

  while (!done)
    g_main_context_iteration (NULL, TRUE);
}

static void
async_result_cb (GObject      *object,
                 GAsyncResult *result,
                 gpointer      user_data)
{
  GAsyncResult **out = user_data;

  *out = g_object_ref (result);
}

static gboolean
has_result (gpointer user_data)
{
  GAsyncResult **result = user_data;

  return *result != NULL;
}

static gboolean
account_is_connected (gpointer user_data)
{
  return chatty_dino_account_get_state (user_data) == CHATTY_DINO_ACCOUNT_STATE_CONNECTED;
}

static gboolean
account_is_disconnected (gpointer user_data)
{
  return chatty_dino_account_get_state (user_data) == CHATTY_DINO_ACCOUNT_STATE_DISCONNECTED;
}

static gboolean
account_has_auth_error (gpointer user_data)
{
  return chatty_dino_account_get_error (user_data) == CHATTY_DINO_ACCOUNT_ERROR_AUTHENTICATION;
}

static ChattyDinoAccount *
add_account (const char *user,
             const char *password)
{
  g_autoptr(GAsyncResult) result = NULL;
  g_autoptr(GError) error = NULL;
  ChattyDinoAccount *account;
  g_autofree char *jid = NULL;

  chatty_dino_client_add_account (client, user, password, async_result_cb, &result);
  wait_until (has_result, &result, "adding account");

  account = chatty_dino_client_add_account_finish (client, result, &error);
  g_assert_no_error (error);
  g_assert_true (CHATTY_DINO_IS_ACCOUNT (account));

  jid = chatty_dino_account_get_jid (account);
  g_assert_cmpstr (jid, ==, user);
  g_assert_false (chatty_dino_account_get_enabled (account));
  g_assert_cmpint (chatty_dino_account_get_state (account), ==, CHATTY_DINO_ACCOUNT_STATE_DISCONNECTED);
  g_assert_cmpstr (chatty_dino_account_get_password (account), ==, password);

  return account;
}

static void
delete_account (ChattyDinoAccount *account)
{
  g_autoptr(GAsyncResult) result = NULL;
  g_autoptr(GError) error = NULL;

  chatty_dino_client_delete_account (client, account, async_result_cb, &result);
  wait_until (has_result, &result, "deleting account");
  chatty_dino_client_delete_account_finish (client, result, &error);
  g_assert_no_error (error);
}

static void
send_text (ChattyDinoConversation *conversation,
           const char             *text)
{
  g_autoptr(GAsyncResult) result = NULL;
  g_autoptr(GError) error = NULL;

  chatty_dino_conversation_send_text (conversation, text, async_result_cb, &result);
  wait_until (has_result, &result, "sending message");
  chatty_dino_conversation_send_text_finish (conversation, result, &error);
  g_assert_no_error (error);
}

typedef struct {
  ChattyDinoConversation *conversation;
  const char             *text;
} SendWait;

static gboolean
text_was_sent (gpointer user_data)
{
  SendWait *wait = user_data;
  g_autoptr(GAsyncResult) result = NULL;
  g_autoptr(GError) error = NULL;

  chatty_dino_conversation_send_text (wait->conversation, wait->text, async_result_cb, &result);

  while (!result)
    g_main_context_iteration (NULL, TRUE);

  chatty_dino_conversation_send_text_finish (wait->conversation, result, &error);

  if (!error)
    return TRUE;

  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);

  return FALSE;
}

/* Send once the contact has published its OMEMO device.  An account
 * that just connected for the first time needs a moment to do so. */
static void
send_first_text (ChattyDinoConversation *conversation,
                 const char             *text)
{
  SendWait wait = { conversation, text };

  wait_until (text_was_sent, &wait, "contact publishing its OMEMO device");
}

static ChattyDinoConversation *
find_conversation (ChattyDinoAccount *account,
                   const char        *jid)
{
  GListModel *conversations;
  guint n_items;

  conversations = G_LIST_MODEL (chatty_dino_account_get_conversations (account));
  n_items = g_list_model_get_n_items (conversations);

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyDinoConversation) conversation = NULL;
    g_autofree char *conversation_jid = NULL;

    conversation = g_list_model_get_item (conversations, i);
    conversation_jid = chatty_dino_conversation_get_jid (conversation);

    if (g_strcmp0 (conversation_jid, jid) == 0)
      return g_steal_pointer (&conversation);
  }

  return NULL;
}

typedef struct {
  ChattyDinoAccount *account;
  const char        *jid;
  const char        *body;
  ChattyDinoMessage *message;
} MessageWait;

static gboolean
has_message (gpointer user_data)
{
  MessageWait *wait = user_data;
  g_autoptr(ChattyDinoConversation) conversation = NULL;
  GListModel *messages;
  guint n_items;

  conversation = find_conversation (wait->account, wait->jid);
  if (!conversation)
    return FALSE;

  messages = G_LIST_MODEL (chatty_dino_conversation_get_messages (conversation));
  n_items = g_list_model_get_n_items (messages);

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyDinoMessage) message = g_list_model_get_item (messages, i);

    if (g_strcmp0 (chatty_dino_message_get_body (message), wait->body) == 0) {
      g_set_object (&wait->message, message);
      return TRUE;
    }
  }

  return FALSE;
}

/* Wait until @account has the message @body in the chat with @jid */
static ChattyDinoMessage *
wait_for_message (ChattyDinoAccount *account,
                  const char        *jid,
                  const char        *body)
{
  MessageWait wait = { account, jid, body, NULL };

  wait_until (has_message, &wait, body);

  return wait.message;
}

typedef struct {
  ChattyDinoMessage      *message;
  ChattyDinoMessageState  state;
} StateWait;

static gboolean
message_has_state (gpointer user_data)
{
  StateWait *wait = user_data;

  return chatty_dino_message_get_state (wait->message) == wait->state;
}

static gboolean
message_is_deleted (gpointer user_data)
{
  return chatty_dino_message_get_deleted (user_data);
}

typedef struct {
  ChattyDinoMessage *message;
  const char        *body;
} BodyWait;

static gboolean
message_has_body (gpointer user_data)
{
  BodyWait *wait = user_data;

  return g_strcmp0 (chatty_dino_message_get_body (wait->message), wait->body) == 0;
}

static guint
count_messages (ChattyDinoConversation *conversation,
                const char             *body)
{
  GListModel *messages;
  guint n_items, count = 0;

  messages = G_LIST_MODEL (chatty_dino_conversation_get_messages (conversation));
  n_items = g_list_model_get_n_items (messages);

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyDinoMessage) message = g_list_model_get_item (messages, i);

    if (g_strcmp0 (chatty_dino_message_get_body (message), body) == 0)
      count++;
  }

  return count;
}

static void
edit_text (ChattyDinoConversation  *conversation,
           ChattyDinoMessage       *message,
           const char              *text,
           GError                 **error)
{
  g_autoptr(GAsyncResult) result = NULL;

  chatty_dino_conversation_edit_text (conversation, message, text, async_result_cb, &result);
  wait_until (has_result, &result, "editing message");
  chatty_dino_conversation_edit_text_finish (conversation, result, error);
}

typedef struct {
  ChattyDinoAccount *account;
  const char        *jid;
  const char        *file_name;
  ChattyDinoMessage *message;
} FileWait;

static gboolean
has_file (gpointer user_data)
{
  FileWait *wait = user_data;
  g_autoptr(ChattyDinoConversation) conversation = NULL;
  GListModel *messages;
  guint n_items;

  conversation = find_conversation (wait->account, wait->jid);
  if (!conversation)
    return FALSE;

  messages = G_LIST_MODEL (chatty_dino_conversation_get_messages (conversation));
  n_items = g_list_model_get_n_items (messages);

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyDinoMessage) message = g_list_model_get_item (messages, i);

    if (chatty_dino_message_get_is_file (message) &&
        g_strcmp0 (chatty_dino_message_get_file_name (message), wait->file_name) == 0) {
      g_set_object (&wait->message, message);
      return TRUE;
    }
  }

  return FALSE;
}

/* Wait until @account has the file @file_name in the chat with @jid */
static ChattyDinoMessage *
wait_for_file (ChattyDinoAccount *account,
               const char        *jid,
               const char        *file_name)
{
  FileWait wait = { account, jid, file_name, NULL };

  wait_until (has_file, &wait, file_name);

  return wait.message;
}

static gboolean
file_is_complete (gpointer user_data)
{
  return chatty_dino_message_get_file_state (user_data) == CHATTY_DINO_FILE_STATE_COMPLETE;
}

typedef struct {
  ChattyDinoAccount *account;
  const char        *jid;
  const char        *name;
  gboolean           present;
} ContactWait;

/* Whether @jid is (or isn't) in the contact list, with the name asked for */
static gboolean
contact_is_as_expected (gpointer user_data)
{
  ContactWait *wait = user_data;
  GListModel *contacts;
  guint n_items;

  contacts = G_LIST_MODEL (chatty_dino_account_get_contacts (wait->account));
  n_items = g_list_model_get_n_items (contacts);

  for (guint i = 0; i < n_items; i++) {
    g_autoptr(ChattyDinoContact) contact = g_list_model_get_item (contacts, i);

    if (g_strcmp0 (chatty_dino_contact_get_jid (contact), wait->jid) == 0)
      return wait->present &&
        g_strcmp0 (chatty_dino_contact_get_name (contact), wait->name) == 0;
  }

  return !wait->present;
}

typedef struct {
  ChattyDinoAccount *account;
  const char        *jid;
  GBytes            *image;
  gboolean           changed;
} AvatarWait;

static void
avatar_changed_cb (ChattyDinoAccount *account,
                   const char        *jid,
                   AvatarWait        *wait)
{
  if (account == wait->account && g_strcmp0 (jid, wait->jid) == 0)
    wait->changed = TRUE;
}

/* Whether the picture @account has for @jid is @image */
static gboolean
has_avatar (gpointer user_data)
{
  AvatarWait *wait = user_data;
  g_autofree char *path = NULL;
  g_autofree char *content = NULL;
  gsize length;

  /* Like the application, look again only when told about a change */
  if (!wait->changed)
    return FALSE;

  wait->changed = FALSE;

  /* Asks for the download if there's none yet */
  path = chatty_dino_account_get_avatar_path (wait->account, wait->jid);

  if (!path || !g_file_get_contents (path, &content, &length, NULL))
    return FALSE;

  return length == g_bytes_get_size (wait->image) &&
    memcmp (content, g_bytes_get_data (wait->image, NULL), length) == 0;
}

typedef struct {
  char *room;
  char *inviter;
} Invitation;

static void
invitation_cb (ChattyDinoAccount *account,
               const char        *room,
               const char        *inviter,
               const char        *reason,
               Invitation        *invitation)
{
  g_free (invitation->room);
  g_free (invitation->inviter);
  invitation->room = g_strdup (room);
  invitation->inviter = g_strdup (inviter);
}

static gboolean
has_invitation (gpointer user_data)
{
  Invitation *invitation = user_data;

  return invitation->room != NULL;
}

typedef struct {
  ChattyDinoConversation *conversation;
  guint                   n_members;
} MemberWait;

static gboolean
has_n_members (gpointer user_data)
{
  MemberWait *wait = user_data;
  GListModel *members;

  members = G_LIST_MODEL (chatty_dino_conversation_get_members (wait->conversation));

  return g_list_model_get_n_items (members) == wait->n_members;
}

typedef struct {
  ChattyDinoConversation *conversation;
  const char             *topic;
} TopicWait;

static gboolean
has_topic (gpointer user_data)
{
  TopicWait *wait = user_data;
  g_autofree char *topic = NULL;

  topic = chatty_dino_conversation_get_topic (wait->conversation);

  return g_strcmp0 (topic, wait->topic) == 0;
}

static void
contact_request_cb (ChattyDinoAccount  *account,
                    const char         *jid,
                    char              **requester)
{
  g_free (*requester);
  *requester = g_strdup (jid);
}

static gboolean
has_string (gpointer user_data)
{
  char **string = user_data;

  return *string != NULL;
}

static gboolean
conversation_is_read (gpointer user_data)
{
  return chatty_dino_conversation_get_unread_count (user_data) == 0;
}

static gboolean
conversation_is_unread (gpointer user_data)
{
  return chatty_dino_conversation_get_unread_count (user_data) > 0;
}

static void
test_xmpp_live_wrong_password (void)
{
  g_autoptr(ChattyDinoAccount) account = NULL;
  const char *user;

  user = g_getenv ("CHATTY_TEST_XMPP_USER_A");
  account = add_account (user, "certainly not the password");

  chatty_dino_account_set_enabled (account, TRUE);
  g_assert_true (chatty_dino_account_get_enabled (account));
  wait_until (account_has_auth_error, account, "authentication error");
  g_assert_cmpint (chatty_dino_account_get_state (account), !=, CHATTY_DINO_ACCOUNT_STATE_CONNECTED);

  /* The right password makes it connect */
  {
    g_autoptr(GAsyncResult) result = NULL;
    g_autoptr(GError) error = NULL;

    chatty_dino_account_set_password (account, g_getenv ("CHATTY_TEST_XMPP_PASSWORD_A"),
                                      async_result_cb, &result);
    wait_until (has_result, &result, "setting password");
    chatty_dino_account_set_password_finish (account, result, &error);
    g_assert_no_error (error);
  }

  wait_until (account_is_connected, account, "connecting with the right password");
  g_assert_cmpint (chatty_dino_account_get_error (account), ==, CHATTY_DINO_ACCOUNT_ERROR_NONE);

  delete_account (account);
  g_assert_null (chatty_dino_client_find_account_by_jid (client, user));
}

static void
test_xmpp_live_chat (void)
{
  g_autoptr(ChattyDinoAccount) alice = NULL;
  g_autoptr(ChattyDinoAccount) bob = NULL;
  g_autoptr(ChattyDinoConversation) alice_chat = NULL;
  g_autoptr(ChattyDinoConversation) bob_chat = NULL;
  g_autoptr(ChattyDinoMessage) sent = NULL;
  g_autoptr(ChattyDinoMessage) received = NULL;
  g_autoptr(ChattyDinoMessage) reply = NULL;
  g_autoptr(GError) error = NULL;
  g_autofree char *run_id = NULL;
  g_autofree char *hello_bob = NULL;
  g_autofree char *hello_alice = NULL;
  g_autofree char *plain_text = NULL;
  const char *user_a, *user_b;
  StateWait state_wait;
  g_autofree char *bob_asked = NULL;

  user_a = g_getenv ("CHATTY_TEST_XMPP_USER_A");
  user_b = g_getenv ("CHATTY_TEST_XMPP_USER_B");

  /* The server's archive may have the messages of earlier runs */
  run_id = g_uuid_string_random ();
  hello_bob = g_strdup_printf ("Hello Bob, this is encrypted (%s)", run_id);
  hello_alice = g_strdup_printf ("Hello Alice (%s)", run_id);
  plain_text = g_strdup_printf ("This is plain text (%s)", run_id);

  alice = add_account (user_a, g_getenv ("CHATTY_TEST_XMPP_PASSWORD_A"));
  bob = add_account (user_b, g_getenv ("CHATTY_TEST_XMPP_PASSWORD_B"));
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (chatty_dino_client_get_accounts (client))), ==, 2);

  /* Chats can't be started on disabled accounts */
  alice_chat = chatty_dino_account_start_chat (alice, user_b, &error);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED);
  g_assert_null (alice_chat);
  g_clear_error (&error);

  chatty_dino_account_set_enabled (alice, TRUE);
  chatty_dino_account_set_enabled (bob, TRUE);
  wait_until (account_is_connected, alice, "connecting account A");
  wait_until (account_is_connected, bob, "connecting account B");

  /* libdino sets up OMEMO right after connecting: it publishes the device
   * and creates a session with itself.  A message that is encrypted in the
   * middle of that waits for a session that's never reported and is only
   * sent after the next reconnect.  Nobody types that fast, but we do. */
  wait_seconds (3);

  /* They may be contacts from an earlier run, start as strangers */
  chatty_dino_account_remove_contact (alice, user_b, &error);
  g_assert_no_error (error);
  chatty_dino_account_remove_contact (bob, user_a, &error);
  g_assert_no_error (error);
  {
    ContactWait gone = { alice, user_b, NULL, FALSE };

    wait_until (contact_is_as_expected, &gone, "contact of Alice removed");
    gone.account = bob;
    gone.jid = user_a;
    wait_until (contact_is_as_expected, &gone, "contact of Bob removed");
  }

  alice_chat = chatty_dino_account_start_chat (alice, "not a jid@@", &error);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_assert_null (alice_chat);
  g_clear_error (&error);

  alice_chat = chatty_dino_account_start_chat (alice, user_b, &error);
  g_assert_no_error (error);
  g_assert_true (CHATTY_DINO_IS_CONVERSATION (alice_chat));
  g_assert_false (chatty_dino_conversation_get_is_groupchat (alice_chat));
  g_assert_true (chatty_dino_conversation_get_can_encrypt (alice_chat));

  /* New chats are end-to-end encrypted without doing anything */
  g_assert_true (chatty_dino_conversation_get_encrypted (alice_chat));

  /* Starting the same chat again gives the same conversation */
  {
    g_autoptr(ChattyDinoConversation) same = NULL;

    same = chatty_dino_account_start_chat (alice, user_b, &error);
    g_assert_no_error (error);
    g_assert_true (same == alice_chat);
  }

  send_first_text (alice_chat, hello_bob);
  sent = wait_for_message (alice, user_b, hello_bob);
  g_assert_true (chatty_dino_message_get_outgoing (sent));
  g_assert_true (chatty_dino_message_get_encrypted (sent));

  received = wait_for_message (bob, user_a, hello_bob);
  g_assert_false (chatty_dino_message_get_outgoing (received));
  g_assert_true (chatty_dino_message_get_encrypted (received));
  g_assert_cmpint (chatty_dino_message_get_state (received), ==, CHATTY_DINO_MESSAGE_STATE_RECEIVED);
  g_assert_cmpint (chatty_dino_message_get_time (received), >, 0);

  /* Bob's side of the chat got created by the message, encrypted as well */
  bob_chat = find_conversation (bob, user_a);
  g_assert_nonnull (bob_chat);
  g_assert_true (chatty_dino_conversation_get_encrypted (bob_chat));
  wait_until (conversation_is_unread, bob_chat, "unread message");

  /* Reading the message tells Alice so */
  chatty_dino_conversation_mark_read (bob_chat);
  wait_until (conversation_is_read, bob_chat, "marking read");
  state_wait.message = sent;
  state_wait.state = CHATTY_DINO_MESSAGE_STATE_READ;
  wait_until (message_has_state, &state_wait, "read receipt");

  send_text (bob_chat, hello_alice);
  reply = wait_for_message (alice, user_b, hello_alice);
  g_assert_true (chatty_dino_message_get_encrypted (reply));
  g_assert_false (chatty_dino_message_get_outgoing (reply));

  /* Alice can edit the last message she sent, Bob sees the new text in
   * place of the old one */
  {
    g_autofree char *edited = g_strdup_printf ("Hello Bob, edited (%s)", run_id);
    g_autofree char *edited_again = g_strdup_printf ("Hello Bob, edited twice (%s)", run_id);
    BodyWait body_wait;

    g_assert_true (chatty_dino_message_get_can_edit (sent));
    g_assert_false (chatty_dino_message_get_edited (sent));
    g_assert_false (chatty_dino_message_get_can_edit (reply));
    g_assert_false (chatty_dino_message_get_can_edit (received));

    edit_text (alice_chat, sent, edited, &error);
    g_assert_no_error (error);
    g_assert_cmpstr (chatty_dino_message_get_body (sent), ==, edited);
    g_assert_true (chatty_dino_message_get_edited (sent));
    g_assert_true (chatty_dino_message_get_encrypted (sent));

    body_wait.message = received;
    body_wait.body = edited;
    wait_until (message_has_body, &body_wait, "edited message");
    g_assert_true (chatty_dino_message_get_edited (received));
    g_assert_true (chatty_dino_message_get_encrypted (received));

    /* and once more */
    g_assert_true (chatty_dino_message_get_can_edit (sent));
    edit_text (alice_chat, sent, edited_again, &error);
    g_assert_no_error (error);
    body_wait.body = edited_again;
    wait_until (message_has_body, &body_wait, "message edited again");

    /* An edit is no new message: there's one with the new text and
     * none with an old one */
    g_assert_cmpuint (count_messages (alice_chat, edited_again), ==, 1);
    g_assert_cmpuint (count_messages (bob_chat, edited_again), ==, 1);
    g_assert_cmpuint (count_messages (alice_chat, edited), ==, 0);
    g_assert_cmpuint (count_messages (bob_chat, edited), ==, 0);
    g_assert_cmpuint (count_messages (alice_chat, hello_bob), ==, 0);
    g_assert_cmpuint (count_messages (bob_chat, hello_bob), ==, 0);

    /* Nobody can edit what others sent, and a message can't become empty */
    edit_text (alice_chat, reply, "Not mine", &error);
    g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
    g_clear_error (&error);
    edit_text (alice_chat, sent, "  ", &error);
    g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
    g_clear_error (&error);
    g_assert_cmpstr (chatty_dino_message_get_body (sent), ==, edited_again);
  }

  /* Alice can delete what she sent, for Bob as well.  Nobody can delete
   * what others sent. */
  {
    g_autoptr(ChattyDinoMessage) alice_copy = NULL;
    g_autoptr(ChattyDinoMessage) bob_copy = NULL;
    g_autofree char *text = g_strdup_printf ("Soon gone (%s)", run_id);

    send_text (alice_chat, text);
    alice_copy = wait_for_message (alice, user_b, text);
    bob_copy = wait_for_message (bob, user_a, text);
    state_wait.message = alice_copy;
    state_wait.state = CHATTY_DINO_MESSAGE_STATE_DELIVERED;
    wait_until (message_has_state, &state_wait, "delivery of the message to delete");

    g_assert_true (chatty_dino_message_get_can_delete (alice_copy));
    g_assert_false (chatty_dino_message_get_can_delete (bob_copy));
    g_assert_false (chatty_dino_message_get_deleted (alice_copy));

    chatty_dino_conversation_delete_message (bob_chat, bob_copy, &error);
    g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
    g_clear_error (&error);
    g_assert_false (chatty_dino_message_get_deleted (bob_copy));

    chatty_dino_conversation_delete_message (alice_chat, alice_copy, &error);
    g_assert_no_error (error);
    g_assert_true (chatty_dino_message_get_deleted (alice_copy));
    g_assert_cmpstr (chatty_dino_message_get_body (alice_copy), ==, "");
    g_assert_false (chatty_dino_message_get_can_delete (alice_copy));
    g_assert_false (chatty_dino_message_get_can_edit (alice_copy));

    wait_until (message_is_deleted, bob_copy, "deleted message");
    g_assert_cmpstr (chatty_dino_message_get_body (bob_copy), ==, "");

    /* Not twice */
    chatty_dino_conversation_delete_message (alice_chat, alice_copy, &error);
    g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
    g_clear_error (&error);
  }

  /* Files are encrypted like text.  Bob has to ask for the download as
   * Alice isn't one of his contacts. */
  {
    g_autoptr(ChattyDinoMessage) sent_file = NULL;
    g_autoptr(ChattyDinoMessage) received_file = NULL;
    g_autoptr(GAsyncResult) result = NULL;
    g_autoptr(GFile) file = NULL;
    g_autofree char *file_name = NULL;
    g_autofree char *path = NULL;
    g_autofree char *received_path = NULL;
    g_autofree char *content = NULL;
    const char *file_content = "The content of the file\n";

    file_name = g_strdup_printf ("chatty-%s.txt", run_id);
    path = g_build_filename (g_get_tmp_dir (), file_name, NULL);
    g_file_set_contents (path, file_content, -1, &error);
    g_assert_no_error (error);
    file = g_file_new_for_path (path);

    chatty_dino_conversation_send_file (alice_chat, file, async_result_cb, &result);
    wait_until (has_result, &result, "sending file");
    chatty_dino_conversation_send_file_finish (alice_chat, result, &error);
    g_assert_no_error (error);

    sent_file = wait_for_file (alice, user_b, file_name);
    g_assert_true (chatty_dino_message_get_outgoing (sent_file));
    g_assert_true (chatty_dino_message_get_encrypted (sent_file));
    wait_until (file_is_complete, sent_file, "uploading file");

    received_file = wait_for_file (bob, user_a, file_name);
    g_assert_false (chatty_dino_message_get_outgoing (received_file));
    g_assert_true (chatty_dino_message_get_encrypted (received_file));
    g_assert_cmpint (chatty_dino_message_get_file_state (received_file), !=, CHATTY_DINO_FILE_STATE_COMPLETE);

    chatty_dino_message_download_file (received_file);
    wait_until (file_is_complete, received_file, "downloading file");

    received_path = chatty_dino_message_get_file_path (received_file);
    g_assert_nonnull (received_path);
    g_file_get_contents (received_path, &content, NULL, &error);
    g_assert_no_error (error);
    g_assert_cmpstr (content, ==, file_content);

    g_unlink (path);
  }

  /* Unencrypted messages work when the user turns encryption off */
  chatty_dino_conversation_set_encrypted (alice_chat, FALSE);
  g_assert_false (chatty_dino_conversation_get_encrypted (alice_chat));
  send_text (alice_chat, plain_text);
  g_clear_object (&received);
  received = wait_for_message (bob, user_a, plain_text);
  g_assert_false (chatty_dino_message_get_encrypted (received));

  /* Messages that weren't encrypted can be deleted as well */
  {
    g_autoptr(ChattyDinoMessage) plain = NULL;

    plain = wait_for_message (alice, user_b, plain_text);
    state_wait.message = plain;
    state_wait.state = CHATTY_DINO_MESSAGE_STATE_DELIVERED;
    wait_until (message_has_state, &state_wait, "delivery of the plain message");
    chatty_dino_conversation_delete_message (alice_chat, plain, &error);
    g_assert_no_error (error);
    wait_until (message_is_deleted, received, "deleted plain message");
  }

  /* The messages are ordered by time */
  {
    GListModel *messages;
    gint64 last = 0;

    messages = G_LIST_MODEL (chatty_dino_conversation_get_messages (bob_chat));
    g_assert_cmpuint (g_list_model_get_n_items (messages), >=, 3);

    for (guint i = 0; i < g_list_model_get_n_items (messages); i++) {
      g_autoptr(ChattyDinoMessage) message = g_list_model_get_item (messages, i);

      g_assert_cmpint (chatty_dino_message_get_time (message), >=, last);
      last = chatty_dino_message_get_time (message);
    }
  }

  /* Nothing is sent to somebody who can't decrypt it, and it's not sent
   * in plain text either unless the user says so */
  if (g_getenv ("CHATTY_TEST_XMPP_USER_NO_OMEMO")) {
    g_autoptr(ChattyDinoConversation) chat = NULL;
    g_autoptr(GAsyncResult) result = NULL;
    GListModel *messages;

    chat = chatty_dino_account_start_chat (alice, g_getenv ("CHATTY_TEST_XMPP_USER_NO_OMEMO"), &error);
    g_assert_no_error (error);
    g_assert_true (chatty_dino_conversation_get_encrypted (chat));

    chatty_dino_conversation_send_text (chat, "Must not be sent", async_result_cb, &result);
    wait_until (has_result, &result, "refusing to send");
    chatty_dino_conversation_send_text_finish (chat, result, &error);
    g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
    g_clear_error (&error);

    messages = G_LIST_MODEL (chatty_dino_conversation_get_messages (chat));
    for (guint i = 0; i < g_list_model_get_n_items (messages); i++) {
      g_autoptr(ChattyDinoMessage) message = g_list_model_get_item (messages, i);

      g_assert_cmpstr (chatty_dino_message_get_body (message), !=, "Must not be sent");
    }

    chatty_dino_conversation_close (chat);
  }

  /* Bob adds Alice as contact, she gets asked and accepts */
  {
    g_autofree char *requester = NULL;
    gulong id;

    id = g_signal_connect (alice, "contact-request", G_CALLBACK (contact_request_cb), &requester);
    g_signal_connect (bob, "contact-request", G_CALLBACK (contact_request_cb), &bob_asked);

    chatty_dino_account_add_contact (bob, user_a, "Alice", &error);
    g_assert_no_error (error);
    wait_until (has_string, &requester, "contact request");
    g_assert_cmpstr (requester, ==, user_b);
    g_signal_handler_disconnect (alice, id);

    chatty_dino_account_answer_contact_request (alice, user_b, TRUE, &error);
    g_assert_no_error (error);

    /* Both have the other one in their contact list now, Bob with the
     * name he gave */
    {
      ContactWait added = { bob, user_a, "Alice", TRUE };

      wait_until (contact_is_as_expected, &added, "Alice in Bob's contacts");
      added.account = alice;
      added.jid = user_b;
      added.name = NULL;
      wait_until (contact_is_as_expected, &added, "Bob in Alice's contacts");
    }

    /* It's answered, so there's nothing to answer anymore */
    chatty_dino_account_answer_contact_request (alice, user_b, TRUE, &error);
    g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
    g_clear_error (&error);
  }

  /* Alice gets the picture of her contact Bob, a new one on every run */
  {
    g_autoptr(GAsyncResult) result = NULL;
    g_autoptr(GdkPixbuf) pixbuf = NULL;
    g_autoptr(GBytes) image = NULL;
    AvatarWait avatar_wait;
    gulong alice_id, bob_id;
    char *buffer;
    gsize size;

    /* The server tells contacts about new pictures, and Bob still has to
     * get and answer the request Alice sent when she accepted his */
    wait_seconds (2);

    pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 16, 16);
    gdk_pixbuf_fill (pixbuf, (g_random_int () << 8) | 0xff);
    gdk_pixbuf_save_to_buffer (pixbuf, &buffer, &size, "png", &error, NULL);
    g_assert_no_error (error);
    image = g_bytes_new_take (buffer, size);

    chatty_dino_account_publish_avatar (bob, image, 16, 16, async_result_cb, &result);
    wait_until (has_result, &result, "publishing picture");
    chatty_dino_account_publish_avatar_finish (bob, result, &error);
    g_assert_no_error (error);

    avatar_wait.account = alice;
    avatar_wait.jid = user_b;
    avatar_wait.image = image;
    avatar_wait.changed = TRUE;
    alice_id = g_signal_connect (alice, "avatar-changed", G_CALLBACK (avatar_changed_cb), &avatar_wait);
    bob_id = g_signal_connect (bob, "avatar-changed", G_CALLBACK (avatar_changed_cb), &avatar_wait);
    wait_until (has_avatar, &avatar_wait, "picture of Bob");

    /* Bob sees his own as well */
    avatar_wait.account = bob;
    avatar_wait.changed = TRUE;
    wait_until (has_avatar, &avatar_wait, "Bob's own picture");
    g_signal_handler_disconnect (alice, alice_id);
    g_signal_handler_disconnect (bob, bob_id);
  }

  /* Bob added Alice himself, so he never got asked about her request */
  g_assert_null (bob_asked);

  /* Alice opens a group chat and invites Bob, who joins */
  if (g_getenv ("CHATTY_TEST_XMPP_MUC_SERVICE")) {
    g_autoptr(ChattyDinoConversation) alice_room = NULL;
    g_autoptr(ChattyDinoConversation) bob_room = NULL;
    g_autoptr(ChattyDinoMessage) room_message = NULL;
    g_autoptr(ChattyDinoMember) first = NULL;
    g_autoptr(ChattyDinoMember) second = NULL;
    g_autoptr(GAsyncResult) result = NULL;
    g_autoptr(GAsyncResult) bob_result = NULL;
    g_autofree char *room = NULL;
    g_autofree char *topic = NULL;
    g_autofree char *text = NULL;
    Invitation invitation = { NULL, NULL };
    MemberWait member_wait;
    TopicWait topic_wait;
    GListModel *members;
    gulong id;

    room = g_strdup_printf ("chatty-test-%s@%s", run_id, g_getenv ("CHATTY_TEST_XMPP_MUC_SERVICE"));
    topic = g_strdup_printf ("Testing (%s)", run_id);
    text = g_strdup_printf ("Hello everybody (%s)", run_id);

    chatty_dino_account_join_room (alice, room, "Alice", NULL, async_result_cb, &result);
    wait_until (has_result, &result, "creating group chat");
    alice_room = chatty_dino_account_join_room_finish (alice, result, &error);
    g_assert_no_error (error);
    g_assert_true (chatty_dino_conversation_get_is_groupchat (alice_room));
    /* It's a private group chat, which can be encrypted and is by default */
    g_assert_true (chatty_dino_conversation_get_can_encrypt (alice_room));
    g_assert_true (chatty_dino_conversation_get_encrypted (alice_room));

    member_wait.conversation = alice_room;
    member_wait.n_members = 1;
    wait_until (has_n_members, &member_wait, "Alice in the group chat");
    members = G_LIST_MODEL (chatty_dino_conversation_get_members (alice_room));
    first = g_list_model_get_item (members, 0);
    g_assert_cmpstr (chatty_dino_member_get_name (first), ==, "Alice");
    g_assert_true (chatty_dino_member_get_is_self (first));
    g_clear_object (&first);

    /* Nobody invited Bob so far */
    chatty_dino_account_accept_invitation (bob, room, async_result_cb, &bob_result);
    wait_until (has_result, &bob_result, "refusing to join uninvited");
    g_assert_null (chatty_dino_account_accept_invitation_finish (bob, bob_result, &error));
    g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
    g_clear_error (&error);
    g_clear_object (&bob_result);

    id = g_signal_connect (bob, "invitation", G_CALLBACK (invitation_cb), &invitation);
    chatty_dino_conversation_invite (alice_room, user_b, &error);
    g_assert_no_error (error);
    wait_until (has_invitation, &invitation, "invitation");
    g_signal_handler_disconnect (bob, id);
    g_assert_cmpstr (invitation.room, ==, room);
    /* The group chat passes it on and tells who it's from, as its
     * members may know the addresses of each other */
    g_assert_cmpstr (invitation.inviter, ==, user_a);

    chatty_dino_account_accept_invitation (bob, room, async_result_cb, &bob_result);
    wait_until (has_result, &bob_result, "joining group chat");
    bob_room = chatty_dino_account_accept_invitation_finish (bob, bob_result, &error);
    g_assert_no_error (error);
    g_assert_true (chatty_dino_conversation_get_is_groupchat (bob_room));

    /* Both see both, sorted by name.  Bob got the user name of his
     * address as name. */
    member_wait.n_members = 2;
    wait_until (has_n_members, &member_wait, "Bob in the group chat, for Alice");
    member_wait.conversation = bob_room;
    wait_until (has_n_members, &member_wait, "Bob in the group chat, for Bob");
    first = g_list_model_get_item (members, 0);
    second = g_list_model_get_item (members, 1);
    g_assert_cmpstr (chatty_dino_member_get_name (first), ==, "Alice");
    g_assert_true (chatty_dino_member_get_is_self (first));
    g_assert_false (chatty_dino_member_get_is_self (second));
    g_assert_true (g_str_has_prefix (user_b, chatty_dino_member_get_name (second)));

    /* The topic Alice sets is the topic for both */
    chatty_dino_conversation_change_topic (alice_room, topic, &error);
    g_assert_no_error (error);
    topic_wait.conversation = alice_room;
    topic_wait.topic = topic;
    wait_until (has_topic, &topic_wait, "topic for Alice");
    topic_wait.conversation = bob_room;
    wait_until (has_topic, &topic_wait, "topic for Bob");

    /* What Bob writes is encrypted for Alice */
    g_assert_true (chatty_dino_conversation_get_encrypted (bob_room));
    send_first_text (bob_room, text);
    room_message = wait_for_message (alice, room, text);
    g_assert_false (chatty_dino_message_get_outgoing (room_message));
    g_assert_true (chatty_dino_message_get_encrypted (room_message));

    /* Closing a group chat leaves it */
    chatty_dino_conversation_close (bob_room);
    member_wait.conversation = alice_room;
    member_wait.n_members = 1;
    wait_until (has_n_members, &member_wait, "Bob left the group chat");
    chatty_dino_conversation_close (alice_room);

    g_free (invitation.room);
    g_free (invitation.inviter);
  }

  /* A message the server can't deliver fails, and we get to know why */
  {
    g_autoptr(ChattyDinoConversation) chat = NULL;
    g_autoptr(ChattyDinoMessage) bounced = NULL;
    g_autofree char *nobody = NULL;
    g_autofree char *text = NULL;

    nobody = g_strdup_printf ("nobody-%s@%s", run_id, strchr (user_a, '@') + 1);
    text = g_strdup_printf ("Is anybody there? (%s)", run_id);

    chat = chatty_dino_account_start_chat (alice, nobody, &error);
    g_assert_no_error (error);
    chatty_dino_conversation_set_encrypted (chat, FALSE);
    send_text (chat, text);

    bounced = wait_for_message (alice, nobody, text);
    state_wait.message = bounced;
    state_wait.state = CHATTY_DINO_MESSAGE_STATE_FAILED;
    wait_until (message_has_state, &state_wait, "delivery error");
    g_assert_nonnull (chatty_dino_message_get_error_text (bounced));
    g_assert_cmpstr (chatty_dino_message_get_error_text (bounced), !=, "");

    chatty_dino_conversation_close (chat);
  }

  /* Closing removes the chat from the list */
  chatty_dino_conversation_close (alice_chat);
  {
    g_autoptr(ChattyDinoConversation) closed = find_conversation (alice, user_b);

    g_assert_null (closed);
  }

  /* Disabling disconnects */
  chatty_dino_account_set_enabled (bob, FALSE);
  g_assert_false (chatty_dino_account_get_enabled (bob));
  wait_until (account_is_disconnected, bob, "disconnecting account B");

  delete_account (alice);
  delete_account (bob);
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (chatty_dino_client_get_accounts (client))), ==, 0);
}

int
main (int   argc,
      char *argv[])
{
  g_autoptr(ChattyDinoApplication) app = NULL;
  g_autoptr(GError) error = NULL;
  g_autofree char *dir = NULL;
  g_autofree char *data_dir = NULL;
  g_autofree char *cache_dir = NULL;
  int ret;

  g_test_init (&argc, &argv, NULL);

  /* What the server has, e.g. stale OMEMO devices of the accounts,
   * makes libdino warn.  That's out of our hands. */
  g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

  if (!g_getenv ("CHATTY_TEST_XMPP_USER_A") || !g_getenv ("CHATTY_TEST_XMPP_PASSWORD_A") ||
      !g_getenv ("CHATTY_TEST_XMPP_USER_B") || !g_getenv ("CHATTY_TEST_XMPP_PASSWORD_B")) {
    g_test_message ("No XMPP test accounts configured");
    return 77;
  }

  dir = g_dir_make_tmp ("chatty-xmpp-XXXXXX", &error);
  g_assert_no_error (error);
  data_dir = g_build_filename (dir, "data", NULL);
  cache_dir = g_build_filename (dir, "cache", NULL);

  /* libdino looks its services up in the default application */
  app = g_object_new (CHATTY_DINO_TYPE_APPLICATION,
                      "application-id", "sm.puri.Chatty.Test",
                      "flags", G_APPLICATION_NON_UNIQUE,
                      NULL);
  g_assert_true (g_application_get_default () == G_APPLICATION (app));

  client = chatty_dino_client_new (app);
  chatty_dino_client_load (client, data_dir, cache_dir, "sm.puri.Chatty.Test", &error);
  g_assert_no_error (error);
  g_assert_true (chatty_dino_client_get_loaded (client));
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (chatty_dino_client_get_accounts (client))), ==, 0);

  g_test_add_func ("/xmpp/live/wrong-password", test_xmpp_live_wrong_password);
  g_test_add_func ("/xmpp/live/chat", test_xmpp_live_chat);

  ret = g_test_run ();

  g_clear_object (&client);

  return ret;
}
