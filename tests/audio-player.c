/* audio-player.c
 *
 * Copyright 2026 Phosh.mobi e.V.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* Listens to a voice message made of a tone */

#undef NDEBUG
#undef G_DISABLE_ASSERT
#undef G_DISABLE_CHECKS
#undef G_DISABLE_CAST_CHECKS
#undef G_LOG_DOMAIN

#include <adwaita.h>
#include <glib/gstdio.h>

#include "chatty-voice-recorder.h"
#include "chatty-audio-player.c"
#undef G_LOG_DOMAIN
#include "chatty-file-item.c"

#define LENGTH 3000 /* milliseconds */

static char *voice_name = "voice.opus";
static GtkWidget *window;
static GtkWidget *box;

static void
wait_ms (guint duration)
{
  gint64 end = g_get_monotonic_time () + duration * G_TIME_SPAN_MILLISECOND;

  while (g_get_monotonic_time () < end)
    if (!g_main_context_iteration (NULL, FALSE))
      g_usleep (1000);
}

static const char *
get_time (ChattyAudioPlayer *player)
{
  return gtk_label_get_text (GTK_LABEL (player->time_label));
}

static void
click (ChattyAudioPlayer *player)
{
  g_signal_emit_by_name (player->play_button, "clicked");
}

static void
save_picture (const char *name)
{
  const char *dir = g_getenv ("CHATTY_TEST_PICTURES");
  g_autofree char *path = NULL;
  g_autoptr(GdkPaintable) paintable = NULL;
  g_autoptr(GskRenderNode) node = NULL;
  g_autoptr(GdkTexture) texture = NULL;
  GtkSnapshot *snapshot;

  if (!dir)
    return;

  path = g_strdup_printf ("%s/%s.png", dir, name);
  paintable = gtk_widget_paintable_new (window);
  snapshot = gtk_snapshot_new ();
  gdk_paintable_snapshot (paintable, snapshot,
                          gdk_paintable_get_intrinsic_width (paintable),
                          gdk_paintable_get_intrinsic_height (paintable));
  node = gtk_snapshot_free_to_node (snapshot);
  texture = gsk_renderer_render_texture (gtk_native_get_renderer (GTK_NATIVE (window)), node, NULL);
  gdk_texture_save_to_png (texture, path);
}

/* The message as it is in a chat, of the type that was received */
static ChattyAudioPlayer *
add_item (ChattyMsgType     type,
          const char       *mime_type,
          ChattyFileStatus  status,
          ChattyFile      **out_file)
{
  g_autoptr(ChattyMessage) message = NULL;
  ChattyFile *file;
  GtkWidget *item;

  message = chatty_message_new (NULL, "", NULL, time (NULL), type, CHATTY_DIRECTION_IN, 0);
  file = chatty_file_new_full (voice_name, NULL, voice_name, mime_type, 0, 0, 0, 0);
  chatty_file_set_status (file, status);
  chatty_message_set_files (message, g_list_append (NULL, file));

  item = chatty_file_item_new (message, file, mime_type);
  gtk_box_append (GTK_BOX (box), item);
  wait_ms (200);

  if (out_file)
    *out_file = file;

  return CHATTY_AUDIO_PLAYER (CHATTY_FILE_ITEM (item)->audio_player);
}

static void
set_up (void)
{
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_halign (box, GTK_ALIGN_START);
  window = adw_window_new ();
  gtk_window_set_default_size (GTK_WINDOW (window), 360, 160);
  adw_window_set_content (ADW_WINDOW (window), box);
  gtk_window_present (GTK_WINDOW (window));
  wait_ms (200);
}

static void
tear_down (void)
{
  gtk_window_destroy (GTK_WINDOW (window));
  wait_ms (100);
  g_assert_null (current);
}

static void
test_play (void)
{
  ChattyAudioPlayer *player;

  set_up ();
  player = add_item (CHATTY_MESSAGE_AUDIO, "audio/x-opus+ogg", CHATTY_FILE_DOWNLOADED, NULL);

  /* The length is known, but nothing loaded */
  g_assert_true (gtk_widget_get_mapped (GTK_WIDGET (player)));
  g_assert_cmpfloat (player->duration, >, LENGTH / 1000.0 - 0.2);
  g_assert_cmpfloat (player->duration, <, LENGTH / 1000.0 + 0.5);
  g_assert_cmpstr (get_time (player), ==, "0:03");
  g_assert_null (player->playbin);
  save_picture ("player-ready");

  click (player);
  wait_ms (1500);
  g_assert_true (player->playing);
  g_assert_cmpstr (get_time (player), ==, "0:01");
  save_picture ("player-playing");

  click (player);
  g_assert_false (player->playing);
  {
    double position = gtk_adjustment_get_value (player->adjustment);

    wait_ms (500);
    g_assert_cmpfloat (gtk_adjustment_get_value (player->adjustment), ==, position);
  }

  /* To the end, then it's as before */
  click (player);
  wait_ms (3000);
  g_assert_false (player->playing);
  g_assert_null (player->playbin);
  g_assert_cmpfloat (gtk_adjustment_get_value (player->adjustment), ==, 0);
  g_assert_cmpstr (get_time (player), ==, "0:03");

  tear_down ();
}

static void
test_position (void)
{
  ChattyAudioPlayer *player;
  gboolean handled;

  set_up ();
  player = add_item (CHATTY_MESSAGE_AUDIO, "audio/x-opus+ogg", CHATTY_FILE_DOWNLOADED, NULL);

  /* Choose where to start */
  g_signal_emit_by_name (player->scale, "change-value", GTK_SCROLL_JUMP, 2.0, &handled);
  g_assert_null (player->playbin);
  click (player);
  wait_ms (500);
  g_assert_cmpfloat (gtk_adjustment_get_value (player->adjustment), >, 1.9);

  /* And while it plays */
  g_signal_emit_by_name (player->scale, "change-value", GTK_SCROLL_JUMP, 0.5, &handled);
  wait_ms (400);
  g_assert_true (player->playing);
  g_assert_cmpfloat (gtk_adjustment_get_value (player->adjustment), >, 0.4);
  g_assert_cmpfloat (gtk_adjustment_get_value (player->adjustment), <, 1.5);

  tear_down ();
}

static void
test_one_at_a_time (void)
{
  ChattyAudioPlayer *a, *b;

  set_up ();
  a = add_item (CHATTY_MESSAGE_AUDIO, "audio/x-opus+ogg", CHATTY_FILE_DOWNLOADED, NULL);
  b = add_item (CHATTY_MESSAGE_AUDIO, "audio/x-opus+ogg", CHATTY_FILE_DOWNLOADED, NULL);

  click (a);
  wait_ms (300);
  click (b);
  wait_ms (300);
  g_assert_false (a->playing);
  g_assert_true (b->playing);

  /* Like when something is recorded */
  chatty_audio_player_pause_all ();
  g_assert_false (b->playing);

  /* The chat is left */
  click (a);
  wait_ms (300);
  g_assert_true (a->playing);
  gtk_widget_set_visible (box, FALSE);
  g_assert_false (a->playing);

  tear_down ();
}

static void
test_types (void)
{
  ChattyAudioPlayer *player;
  ChattyFile *file;

  set_up ();

  /* The type isn't always sent, then the name tells */
  player = add_item (CHATTY_MESSAGE_FILE, "application/octet-stream", CHATTY_FILE_DOWNLOADED, NULL);
  g_assert_true (gtk_widget_get_visible (GTK_WIDGET (player)));

  player = add_item (CHATTY_MESSAGE_FILE, "application/pdf", CHATTY_FILE_DOWNLOADED, NULL);
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (player)));

  /* Nothing to play before it's there */
  player = add_item (CHATTY_MESSAGE_AUDIO, "audio/ogg", CHATTY_FILE_UNKNOWN, &file);
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (player)));
  chatty_file_set_status (file, CHATTY_FILE_DOWNLOADED);
  wait_ms (200);
  g_assert_true (gtk_widget_get_visible (GTK_WIDGET (player)));

  tear_down ();
}

static void
test_broken (void)
{
  g_autofree char *path = g_build_filename (g_get_user_data_dir (), "chatty", "broken.opus", NULL);
  g_autoptr(GFile) file = g_file_new_for_path (path);
  GtkWidget *player;

  g_assert_true (g_file_set_contents (path, "OggS", 4, NULL));
  set_up ();
  player = chatty_audio_player_new ();
  gtk_box_append (GTK_BOX (box), player);
  chatty_audio_player_set_file (CHATTY_AUDIO_PLAYER (player), file);
  g_assert_cmpfloat (CHATTY_AUDIO_PLAYER (player)->duration, ==, 0);

  click (CHATTY_AUDIO_PLAYER (player));
  wait_ms (1000);
  g_assert_false (CHATTY_AUDIO_PLAYER (player)->playing);
  g_assert_cmpstr (get_time (CHATTY_AUDIO_PLAYER (player)), ==, "Can't play");

  tear_down ();
}

static void
finished_cb (gboolean *finished)
{
  *finished = TRUE;
}

static void
make_voice (void)
{
  g_autoptr(ChattyVoiceRecorder) recorder = chatty_voice_recorder_new ("audiotestsrc is-live=true");
  g_autoptr(GError) error = NULL;
  g_autoptr(GFile) from = NULL;
  g_autoptr(GFile) to = NULL;
  g_autofree char *dir = NULL;
  gboolean finished = FALSE;

  g_signal_connect_swapped (recorder, "finished", G_CALLBACK (finished_cb), &finished);
  chatty_voice_recorder_start (recorder, &error);
  g_assert_no_error (error);
  while (chatty_voice_recorder_get_duration (recorder) < LENGTH)
    g_main_context_iteration (NULL, TRUE);
  chatty_voice_recorder_stop (recorder);
  while (!finished)
    g_main_context_iteration (NULL, TRUE);

  dir = g_build_filename (g_get_user_data_dir (), "chatty", NULL);
  g_mkdir_with_parents (dir, 0700);
  from = g_file_new_for_path (chatty_voice_recorder_get_path (recorder));
  to = g_file_new_build_filename (dir, voice_name, NULL);
  g_file_copy (from, to, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, &error);
  g_assert_no_error (error);
  chatty_voice_recorder_discard (recorder);
}

int
main (int   argc,
      char *argv[])
{
  g_autofree char *dir = g_dir_make_tmp (NULL, NULL);

  /* Warnings are fatal, and there are some if the GPU can't be used */
  g_setenv ("GSK_RENDERER", "cairo", TRUE);
  g_setenv ("GDK_DISABLE", "vulkan,gl", TRUE);
  g_setenv ("XDG_DATA_HOME", dir, TRUE);
  g_setenv ("XDG_CACHE_HOME", dir, TRUE);

  g_test_init (&argc, &argv, NULL);

  if (!gtk_init_check ())
    return 77;
  adw_init ();
  make_voice ();

  g_test_add_func ("/audio-player/play", test_play);
  g_test_add_func ("/audio-player/position", test_position);
  g_test_add_func ("/audio-player/one-at-a-time", test_one_at_a_time);
  g_test_add_func ("/audio-player/types", test_types);
  g_test_add_func ("/audio-player/broken", test_broken);

  return g_test_run ();
}
