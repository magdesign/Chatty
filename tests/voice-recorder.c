/* voice-recorder.c
 *
 * Copyright 2026 Phosh.mobi e.V.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#undef NDEBUG
#undef G_DISABLE_ASSERT
#undef G_DISABLE_CHECKS
#undef G_DISABLE_CAST_CHECKS
#undef G_LOG_DOMAIN

#include <glib/gstdio.h>
#include <gst/gst.h>

#include "chatty-voice-recorder.h"

#define TEST_SOURCE "audiotestsrc is-live=true"

static gboolean
timeout_cb (gpointer user_data)
{
  g_assert_not_reached ();
}

static void
finished_cb (gboolean *finished)
{
  *finished = TRUE;
}

static void
failed_cb (ChattyVoiceRecorder *recorder,
           GError              *error,
           gboolean            *failed)
{
  g_assert_nonnull (error);
  *failed = TRUE;
}

static ChattyVoiceRecorder *
record (guint duration)
{
  g_autoptr(ChattyVoiceRecorder) recorder = chatty_voice_recorder_new (TEST_SOURCE);
  g_autoptr(GError) error = NULL;
  gboolean finished = FALSE;
  guint timeout_id;

  g_signal_connect_swapped (recorder, "finished", G_CALLBACK (finished_cb), &finished);
  timeout_id = g_timeout_add_seconds (20, timeout_cb, NULL);

  chatty_voice_recorder_start (recorder, &error);
  g_assert_no_error (error);
  g_assert_true (chatty_voice_recorder_is_recording (recorder));

  while (chatty_voice_recorder_get_duration (recorder) < duration)
    g_main_context_iteration (NULL, TRUE);

  g_assert_cmpfloat (chatty_voice_recorder_get_level (recorder), >, 0.5);

  chatty_voice_recorder_stop (recorder);
  g_assert_false (chatty_voice_recorder_is_recording (recorder));
  while (!finished)
    g_main_context_iteration (NULL, TRUE);

  g_source_remove (timeout_id);
  g_assert_true (chatty_voice_recorder_is_finished (recorder));
  g_signal_handlers_disconnect_by_data (recorder, &finished);

  return g_steal_pointer (&recorder);
}

static void
test_record (void)
{
  g_autoptr(ChattyVoiceRecorder) recorder = record (1000);
  g_autoptr(GArray) waveform = NULL;
  g_autofree char *content = NULL;
  g_autofree char *path = NULL;
  GStatBuf status;
  gsize length, last;

  path = g_strdup (chatty_voice_recorder_get_path (recorder));
  g_assert_true (g_str_has_suffix (path, ".opus"));
  g_assert_cmpint (chatty_voice_recorder_get_duration (recorder), <, 5000);

  /* Complete: Opus in Ogg, with the mark for the end on the last page */
  g_assert_true (g_file_get_contents (path, &content, &length, NULL));
  g_assert_cmpint (length, >, 500);
  g_assert_cmpmem (content, 4, "OggS", 4);
  g_assert_cmpmem (content + 28, 8, "OpusHead", 8);
  for (last = length - 4; memcmp (content + last, "OggS", 4) != 0; last--)
    g_assert_cmpint (last, >, 0);
  g_assert_true (content[last + 5] & 4);

  waveform = chatty_voice_recorder_dup_waveform (recorder);
  g_assert_cmpint (waveform->len, >=, 9);
  g_assert_cmpint (waveform->len, <=, 100);
  for (guint i = 0; i < waveform->len; i++)
    g_assert_cmpint (g_array_index (waveform, guint16, i), <=, 1024);

  /* Nobody else has to hear it */
  g_assert_cmpint (g_stat (path, &status), ==, 0);
  {
    g_autofree char *dir = g_path_get_dirname (path);

    g_assert_cmpint (g_stat (dir, &status), ==, 0);
    g_assert_cmpint (status.st_mode & 0777, ==, 0700);
  }

  chatty_voice_recorder_discard (recorder);
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  g_assert_null (chatty_voice_recorder_get_path (recorder));
}

static void
test_discard_while_recording (void)
{
  g_autoptr(ChattyVoiceRecorder) recorder = chatty_voice_recorder_new (TEST_SOURCE);
  g_autoptr(GError) error = NULL;
  g_autofree char *path = NULL;

  chatty_voice_recorder_start (recorder, &error);
  g_assert_no_error (error);
  path = g_strdup (chatty_voice_recorder_get_path (recorder));

  while (chatty_voice_recorder_get_duration (recorder) < 200)
    g_main_context_iteration (NULL, TRUE);

  chatty_voice_recorder_discard (recorder);
  g_assert_false (chatty_voice_recorder_is_recording (recorder));
  g_assert_false (chatty_voice_recorder_is_finished (recorder));
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
}

static void
test_no_microphone (void)
{
  g_autoptr(ChattyVoiceRecorder) recorder = NULL;
  g_autoptr(GError) error = NULL;
  gboolean failed = FALSE;

  recorder = chatty_voice_recorder_new ("there-is-no-such-source");
  g_assert_false (chatty_voice_recorder_start (recorder, &error));
  g_assert_nonnull (error);
  g_clear_object (&recorder);

  /* A source that fails only later */
  recorder = chatty_voice_recorder_new ("audiotestsrc ! identity error-after=3");
  g_signal_connect (recorder, "failed", G_CALLBACK (failed_cb), &failed);
  g_clear_error (&error);
  chatty_voice_recorder_start (recorder, &error);
  while (!error && !failed)
    g_main_context_iteration (NULL, TRUE);
  g_assert_null (chatty_voice_recorder_get_path (recorder));
}

static void
test_clean_up (void)
{
  g_autoptr(ChattyVoiceRecorder) recorder = record (200);

  g_assert_true (g_file_test (chatty_voice_recorder_get_path (recorder), G_FILE_TEST_EXISTS));
  chatty_voice_recorder_clean_up ();
  g_assert_false (g_file_test (chatty_voice_recorder_get_path (recorder), G_FILE_TEST_EXISTS));
}

int
main (int   argc,
      char *argv[])
{
  g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);

  g_test_add_func ("/voice-recorder/record", test_record);
  g_test_add_func ("/voice-recorder/discard-while-recording", test_discard_while_recording);
  g_test_add_func ("/voice-recorder/no-microphone", test_no_microphone);
  g_test_add_func ("/voice-recorder/clean-up", test_clean_up);

  return g_test_run ();
}
