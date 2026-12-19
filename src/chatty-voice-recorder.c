/* chatty-voice-recorder.c
 *
 * Copyright 2026 Phosh.mobi e.V.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-voice-recorder"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <gst/gst.h>

#include "chatty-voice-recorder.h"

/**
 * ChattyVoiceRecorder:
 *
 * Records the microphone to an Opus file in an Ogg container, the format
 * for voice messages of both Matrix and XMPP clients.
 *
 * An object makes one recording: start it, stop it and wait for ::finished,
 * or discard it. The file stays in the cache directory until it's discarded
 * or chatty_voice_recorder_clean_up() runs at the next start.
 */

#define LEVEL_INTERVAL  (100 * GST_MSECOND)
#define STOP_TIMEOUT    5       /* seconds */
#define MAX_WAVEFORM    100
#define WAVEFORM_TOP    1024
#define SILENCE_DB      -50.0

/* The encoder is mono and made for speech: about 190 kB per minute */
#define PIPELINE                                          \
  "%s name=source ! queue ! audioconvert ! audioresample " \
  "! audio/x-raw,rate=48000,channels=1 "                  \
  "! level name=level interval=%" G_GUINT64_FORMAT " "    \
  "! opusenc bitrate=24000 audio-type=voice "             \
  "! oggmux ! filesink name=sink"

typedef enum {
  STATE_NEW,
  STATE_RECORDING,
  STATE_STOPPING,
  STATE_FINISHED,
  STATE_GONE,
} RecorderState;

struct _ChattyVoiceRecorder
{
  GObject        parent_instance;

  char          *source;
  char          *path;
  GstElement    *pipeline;
  guint          bus_id;
  guint          stop_id;

  RecorderState  state;
  GArray        *peaks;         /* one per LEVEL_INTERVAL, 0 to WAVEFORM_TOP */
  GstClockTime   duration;
  double         level;
};

G_DEFINE_TYPE (ChattyVoiceRecorder, chatty_voice_recorder, G_TYPE_OBJECT)

enum {
  PROGRESS,
  FINISHED,
  FAILED,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

static char *
recorder_get_dir (void)
{
  return g_build_filename (g_get_user_cache_dir (), "chatty", "voice", NULL);
}

static void
recorder_close (ChattyVoiceRecorder *self)
{
  g_clear_handle_id (&self->stop_id, g_source_remove);
  g_clear_handle_id (&self->bus_id, g_source_remove);

  /* This also lets go of the microphone */
  if (self->pipeline)
    gst_element_set_state (self->pipeline, GST_STATE_NULL);
  gst_clear_object (&self->pipeline);
}

static void
recorder_fail (ChattyVoiceRecorder *self,
               const GError        *error)
{
  g_autoptr(ChattyVoiceRecorder) ref = g_object_ref (self);

  g_debug ("Recording failed: %s", error->message);
  chatty_voice_recorder_discard (self);
  g_signal_emit (self, signals[FAILED], 0, error);
}

static void
recorder_update_level (ChattyVoiceRecorder *self,
                       const GstStructure  *structure)
{
  const GValue *value;
  GstClockTime end;
  double peak = -G_MAXDOUBLE;
  guint16 point;

  if (gst_structure_get_clock_time (structure, "stream-time", &end)) {
    GstClockTime duration = 0;

    gst_structure_get_clock_time (structure, "duration", &duration);
    self->duration = MAX (self->duration, end + duration);
  }

  value = gst_structure_get_value (structure, "peak");
  if (value) {
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GValueArray *array = g_value_get_boxed (value);

    if (array && array->n_values)
      peak = g_value_get_double (g_value_array_get_nth (array, 0));
    G_GNUC_END_IGNORE_DEPRECATIONS
  }

  /* Loudness is perceived logarithmically */
  self->level = CLAMP ((peak - SILENCE_DB) / -SILENCE_DB, 0.0, 1.0);
  point = self->level * WAVEFORM_TOP;
  g_array_append_val (self->peaks, point);
}

static gboolean
recorder_bus_cb (GstBus     *bus,
                 GstMessage *message,
                 gpointer    user_data)
{
  ChattyVoiceRecorder *self = user_data;

  if (gst_message_has_name (message, "level")) {
    recorder_update_level (self, gst_message_get_structure (message));
    g_signal_emit (self, signals[PROGRESS], 0);
  } else if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_ERROR) {
    g_autoptr(GError) error = NULL;

    gst_message_parse_error (message, &error, NULL);
    /* The watch is gone after this */
    self->bus_id = 0;
    recorder_fail (self, error);

    return G_SOURCE_REMOVE;
  } else if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_EOS) {
    self->bus_id = 0;
    recorder_close (self);
    self->state = STATE_FINISHED;
    self->level = 0;
    g_signal_emit (self, signals[FINISHED], 0);

    return G_SOURCE_REMOVE;
  }

  return G_SOURCE_CONTINUE;
}

static gboolean
recorder_stop_timeout_cb (gpointer user_data)
{
  ChattyVoiceRecorder *self = user_data;
  g_autoptr(GError) error = NULL;

  self->stop_id = 0;
  error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_TIMED_OUT,
                               _("The recording could not be finished"));
  recorder_fail (self, error);

  return G_SOURCE_REMOVE;
}

static void
chatty_voice_recorder_finalize (GObject *object)
{
  ChattyVoiceRecorder *self = (ChattyVoiceRecorder *)object;

  recorder_close (self);
  g_clear_pointer (&self->peaks, g_array_unref);
  g_clear_pointer (&self->source, g_free);
  g_clear_pointer (&self->path, g_free);

  G_OBJECT_CLASS (chatty_voice_recorder_parent_class)->finalize (object);
}

static void
chatty_voice_recorder_class_init (ChattyVoiceRecorderClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->finalize = chatty_voice_recorder_finalize;

  /**
   * ChattyVoiceRecorder::progress:
   *
   * Emitted some times per second while recording, the duration and the
   * level changed.
   */
  signals[PROGRESS] =
    g_signal_new ("progress",
                  G_TYPE_FROM_CLASS (klass),
                  G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL,
                  G_TYPE_NONE, 0);

  /**
   * ChattyVoiceRecorder::finished:
   *
   * The recording was stopped and the file is complete.
   */
  signals[FINISHED] =
    g_signal_new ("finished",
                  G_TYPE_FROM_CLASS (klass),
                  G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL,
                  G_TYPE_NONE, 0);

  /**
   * ChattyVoiceRecorder::failed:
   * @error: What went wrong
   *
   * There is no recording.
   */
  signals[FAILED] =
    g_signal_new ("failed",
                  G_TYPE_FROM_CLASS (klass),
                  G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL,
                  G_TYPE_NONE, 1, G_TYPE_ERROR);
}

static void
chatty_voice_recorder_init (ChattyVoiceRecorder *self)
{
  self->peaks = g_array_new (FALSE, FALSE, sizeof (guint16));
}

/**
 * chatty_voice_recorder_new:
 * @source: (nullable): The GStreamer source to record from, %NULL for
 *   the microphone
 */
ChattyVoiceRecorder *
chatty_voice_recorder_new (const char *source)
{
  ChattyVoiceRecorder *self;

  self = g_object_new (CHATTY_TYPE_VOICE_RECORDER, NULL);
  self->source = g_strdup (source ? source : "autoaudiosrc");

  return self;
}

gboolean
chatty_voice_recorder_start (ChattyVoiceRecorder  *self,
                             GError              **error)
{
  g_autoptr(GstElement) sink = NULL;
  g_autoptr(GstBus) bus = NULL;
  g_autoptr(GDateTime) now = NULL;
  g_autofree char *description = NULL;
  g_autofree char *name = NULL;
  g_autofree char *dir = NULL;

  g_return_val_if_fail (CHATTY_IS_VOICE_RECORDER (self), FALSE);
  g_return_val_if_fail (self->state == STATE_NEW, FALSE);

  if (!gst_init_check (NULL, NULL, error))
    return FALSE;

  dir = recorder_get_dir ();
  if (g_mkdir_with_parents (dir, 0700) != 0) {
    g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                 _("Can't create “%s”"), dir);
    return FALSE;
  }

  /* A parse error is also a missing plugin */
  description = g_strdup_printf (PIPELINE, self->source, (guint64)LEVEL_INTERVAL);
  self->pipeline = gst_parse_launch_full (description, NULL,
                                          GST_PARSE_FLAG_FATAL_ERRORS, error);
  if (!self->pipeline)
    return FALSE;
  gst_object_ref_sink (self->pipeline);

  now = g_date_time_new_now_local ();
  name = g_date_time_format (now, "voice-%Y%m%d-%H%M%S-%f.opus");
  self->path = g_build_filename (dir, name, NULL);

  sink = gst_bin_get_by_name (GST_BIN (self->pipeline), "sink");
  g_object_set (sink, "location", self->path, NULL);

  bus = gst_element_get_bus (self->pipeline);
  self->bus_id = gst_bus_add_watch (bus, recorder_bus_cb, self);
  self->state = STATE_RECORDING;

  if (gst_element_set_state (self->pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    chatty_voice_recorder_discard (self);
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                         _("The microphone can't be used"));
    return FALSE;
  }

  return TRUE;
}

/**
 * chatty_voice_recorder_stop:
 *
 * Stop recording, ::finished follows when the file is complete.
 */
void
chatty_voice_recorder_stop (ChattyVoiceRecorder *self)
{
  g_return_if_fail (CHATTY_IS_VOICE_RECORDER (self));

  if (self->state != STATE_RECORDING)
    return;

  self->state = STATE_STOPPING;
  self->stop_id = g_timeout_add_seconds (STOP_TIMEOUT, recorder_stop_timeout_cb, self);
  gst_element_send_event (self->pipeline, gst_event_new_eos ());
}

/**
 * chatty_voice_recorder_discard:
 *
 * Stop recording if necessary and delete the file.
 */
void
chatty_voice_recorder_discard (ChattyVoiceRecorder *self)
{
  g_return_if_fail (CHATTY_IS_VOICE_RECORDER (self));

  recorder_close (self);
  self->state = STATE_GONE;

  if (self->path && g_unlink (self->path) != 0 && errno != ENOENT)
    g_warning ("Can't delete the recording: %s", g_strerror (errno));
  g_clear_pointer (&self->path, g_free);
}

gboolean
chatty_voice_recorder_is_recording (ChattyVoiceRecorder *self)
{
  g_return_val_if_fail (CHATTY_IS_VOICE_RECORDER (self), FALSE);

  return self->state == STATE_RECORDING;
}

gboolean
chatty_voice_recorder_is_finished (ChattyVoiceRecorder *self)
{
  g_return_val_if_fail (CHATTY_IS_VOICE_RECORDER (self), FALSE);

  return self->state == STATE_FINISHED;
}

const char *
chatty_voice_recorder_get_path (ChattyVoiceRecorder *self)
{
  g_return_val_if_fail (CHATTY_IS_VOICE_RECORDER (self), NULL);

  return self->path;
}

/**
 * chatty_voice_recorder_get_duration:
 *
 * Returns: The length of the recording in milliseconds
 */
guint
chatty_voice_recorder_get_duration (ChattyVoiceRecorder *self)
{
  g_return_val_if_fail (CHATTY_IS_VOICE_RECORDER (self), 0);

  return GST_TIME_AS_MSECONDS (self->duration);
}

/**
 * chatty_voice_recorder_get_level:
 *
 * Returns: How loud it is at the moment, from 0 to 1
 */
double
chatty_voice_recorder_get_level (ChattyVoiceRecorder *self)
{
  g_return_val_if_fail (CHATTY_IS_VOICE_RECORDER (self), 0);

  return self->level;
}

/**
 * chatty_voice_recorder_dup_waveform:
 *
 * Returns: (transfer full): The loudness over time as at most 100
 *   #guint16 from 0 to 1024, as Matrix wants it
 */
GArray *
chatty_voice_recorder_dup_waveform (ChattyVoiceRecorder *self)
{
  GArray *waveform;
  guint n_points;

  g_return_val_if_fail (CHATTY_IS_VOICE_RECORDER (self), NULL);

  n_points = MIN (self->peaks->len, MAX_WAVEFORM);
  waveform = g_array_sized_new (FALSE, FALSE, sizeof (guint16), n_points);

  for (guint i = 0; i < n_points; i++) {
    guint first = (guint64)i * self->peaks->len / n_points;
    guint last = (guint64)(i + 1) * self->peaks->len / n_points;
    guint16 point = 0;

    for (guint j = first; j < last; j++)
      point = MAX (point, g_array_index (self->peaks, guint16, j));
    g_array_append_val (waveform, point);
  }

  return waveform;
}

/**
 * chatty_voice_recorder_clean_up:
 *
 * Delete the recordings of earlier runs. Those that were sent are kept
 * until then: the upload reads the file, and it can be played in the chat.
 */
void
chatty_voice_recorder_clean_up (void)
{
  g_autofree char *path = recorder_get_dir ();
  g_autoptr(GDir) dir = NULL;
  const char *name;

  dir = g_dir_open (path, 0, NULL);
  if (!dir)
    return;

  while ((name = g_dir_read_name (dir))) {
    g_autofree char *file = g_build_filename (path, name, NULL);

    if (g_str_has_prefix (name, "voice-") && g_unlink (file) != 0)
      g_warning ("Can't delete “%s”: %s", file, g_strerror (errno));
  }
}
