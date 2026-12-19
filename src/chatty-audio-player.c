/* chatty-audio-player.c
 *
 * Copyright 2026 Phosh.mobi e.V.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-audio-player"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <glib/gi18n.h>
#include <gst/gst.h>

#include "chatty-audio-player.h"

/**
 * ChattyAudioPlayer:
 *
 * Plays a sound file like a voice message inside of the chat: a button to
 * play and pause, the position, and the time.
 *
 * There may be many of them in a chat, so nothing is loaded before the user
 * wants to listen. Only one plays at a time.
 */

#define UPDATE_INTERVAL   100           /* milliseconds */
#define LAST_PAGE_SIZE    (64 * 1024)   /* An Ogg page is never larger */
#define OPUS_RATE         48000

struct _ChattyAudioPlayer
{
  GtkBox         parent_instance;

  GtkWidget     *play_button;
  GtkWidget     *scale;
  GtkWidget     *time_label;
  GtkAdjustment *adjustment;

  GFile         *file;
  GstElement    *playbin;
  guint          bus_id;
  guint          update_id;

  double         duration;      /* seconds, 0 if unknown */
  double         seek_to;       /* seconds, < 0 if there is nothing to do */
  gboolean       playing;
};

G_DEFINE_TYPE (ChattyAudioPlayer, chatty_audio_player, GTK_TYPE_BOX)

/* The one that plays */
static ChattyAudioPlayer *current;

/*
 * Get the length of Opus in Ogg, what voice messages are, without decoding:
 * the last page tells how many samples there are up to its end.
 */
static double
get_opus_duration (GFile *file)
{
  g_autoptr(GFileInputStream) stream = NULL;
  g_autofree guint8 *data = NULL;
  guint8 head[48];
  gsize length;
  goffset size;
  guint16 skip;

  stream = g_file_read (file, NULL, NULL);
  if (!stream ||
      !g_input_stream_read_all (G_INPUT_STREAM (stream), head, sizeof (head), &length, NULL, NULL) ||
      length != sizeof (head) ||
      memcmp (head, "OggS", 4) != 0 || memcmp (head + 28, "OpusHead", 8) != 0)
    return 0;

  /* Samples at the start that aren't played */
  memcpy (&skip, head + 38, sizeof (skip));
  skip = GUINT16_FROM_LE (skip);

  if (!g_seekable_seek (G_SEEKABLE (stream), 0, G_SEEK_END, NULL, NULL))
    return 0;
  size = g_seekable_tell (G_SEEKABLE (stream));
  if (!g_seekable_seek (G_SEEKABLE (stream), MAX (0, size - LAST_PAGE_SIZE), G_SEEK_SET, NULL, NULL))
    return 0;

  data = g_malloc (LAST_PAGE_SIZE);
  if (!g_input_stream_read_all (G_INPUT_STREAM (stream), data, LAST_PAGE_SIZE, &length, NULL, NULL))
    return 0;

  for (gssize i = (gssize)length - 27; i >= 0; i--) {
    gint64 samples;

    if (memcmp (data + i, "OggS", 4) != 0)
      continue;

    memcpy (&samples, data + i + 6, sizeof (samples));
    samples = GINT64_FROM_LE (samples);

    return samples > skip ? (double)(samples - skip) / OPUS_RATE : 0;
  }

  return 0;
}

/* While it plays the time that has passed, otherwise the length */
static void
audio_player_update (ChattyAudioPlayer *self)
{
  g_autofree char *time = NULL;
  double position;
  guint seconds;

  position = gtk_adjustment_get_value (self->adjustment);

  if (self->playbin)
    seconds = position;
  else
    seconds = self->duration + 0.5;

  if (self->playbin || self->duration > 0)
    time = g_strdup_printf ("%u:%02u", seconds / 60, seconds % 60);
  gtk_label_set_text (GTK_LABEL (self->time_label), time ? time : "");

  gtk_button_set_icon_name (GTK_BUTTON (self->play_button),
                            self->playing ? "media-playback-pause-symbolic" : "media-playback-start-symbolic");
  gtk_widget_set_tooltip_text (self->play_button, self->playing ? _("Pause") : _("Play"));
  gtk_widget_set_sensitive (self->scale, self->duration > 0);
}

static void
audio_player_set_duration (ChattyAudioPlayer *self,
                           double             duration)
{
  self->duration = duration;
  gtk_adjustment_set_upper (self->adjustment, MAX (duration, 0.1));
}

static void
audio_player_stop (ChattyAudioPlayer *self)
{
  g_clear_handle_id (&self->update_id, g_source_remove);
  g_clear_handle_id (&self->bus_id, g_source_remove);

  if (self->playbin)
    gst_element_set_state (self->playbin, GST_STATE_NULL);
  gst_clear_object (&self->playbin);

  self->playing = FALSE;
  self->seek_to = -1;
  if (current == self)
    current = NULL;
}

static void
audio_player_seek (ChattyAudioPlayer *self,
                   double             position)
{
  /* Not possible before it's loaded, see audio_player_bus_cb() */
  if (gst_element_get_state (self->playbin, NULL, NULL, 0) == GST_STATE_CHANGE_ASYNC) {
    self->seek_to = position;
    return;
  }

  self->seek_to = -1;
  gst_element_seek_simple (self->playbin, GST_FORMAT_TIME,
                           GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE,
                           position * GST_SECOND);
}

static gboolean
audio_player_update_cb (gpointer user_data)
{
  ChattyAudioPlayer *self = user_data;
  gint64 value;

  if (gst_element_query_duration (self->playbin, GST_FORMAT_TIME, &value) && value > 0)
    audio_player_set_duration (self, (double)value / GST_SECOND);

  if (self->seek_to < 0 &&
      gst_element_query_position (self->playbin, GST_FORMAT_TIME, &value))
    gtk_adjustment_set_value (self->adjustment, (double)value / GST_SECOND);

  audio_player_update (self);

  return G_SOURCE_CONTINUE;
}

static gboolean
audio_player_bus_cb (GstBus     *bus,
                     GstMessage *message,
                     gpointer    user_data)
{
  ChattyAudioPlayer *self = user_data;

  if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_ASYNC_DONE) {
    /* Loaded, now the position the user chose before can be used */
    if (self->seek_to >= 0)
      audio_player_seek (self, self->seek_to);
  } else if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_EOS ||
             GST_MESSAGE_TYPE (message) == GST_MESSAGE_ERROR) {
    gboolean failed = GST_MESSAGE_TYPE (message) == GST_MESSAGE_ERROR;

    if (failed) {
      g_autoptr(GError) error = NULL;

      gst_message_parse_error (message, &error, NULL);
      g_debug ("Can't play: %s", error->message);
    }

    /* The watch is gone after this */
    self->bus_id = 0;
    audio_player_stop (self);
    gtk_adjustment_set_value (self->adjustment, 0);
    audio_player_update (self);
    if (failed)
      gtk_label_set_text (GTK_LABEL (self->time_label), _("Can't play"));

    return G_SOURCE_REMOVE;
  }

  return G_SOURCE_CONTINUE;
}

static void
audio_player_pause (ChattyAudioPlayer *self)
{
  if (!self->playing)
    return;

  self->playing = FALSE;
  g_clear_handle_id (&self->update_id, g_source_remove);
  gst_element_set_state (self->playbin, GST_STATE_PAUSED);
  if (current == self)
    current = NULL;
  audio_player_update (self);
}

static void
audio_player_play (ChattyAudioPlayer *self)
{
  if (!self->file || self->playing)
    return;

  if (!self->playbin) {
    g_autoptr(GstBus) bus = NULL;
    g_autofree char *uri = NULL;
    GstElement *sink;

    if (gst_init_check (NULL, NULL, NULL))
      self->playbin = gst_element_factory_make ("playbin3", NULL);
    if (!self->playbin) {
      gtk_label_set_text (GTK_LABEL (self->time_label), _("Can't play"));
      return;
    }
    gst_object_ref_sink (self->playbin);

    /* A cover picture must not open a window */
    sink = gst_element_factory_make ("fakesink", NULL);
    uri = g_file_get_uri (self->file);
    g_object_set (self->playbin, "uri", uri, "video-sink", sink, NULL);

    /* Videos in chats are muted, and sound servers remember that for the
     * application: without this, nothing would be heard afterwards */
    g_object_set (self->playbin, "volume", 1.0, "mute", FALSE, NULL);

    bus = gst_element_get_bus (self->playbin);
    self->bus_id = gst_bus_add_watch (bus, audio_player_bus_cb, self);
    self->seek_to = gtk_adjustment_get_value (self->adjustment);
    if (self->seek_to <= 0)
      self->seek_to = -1;
  }

  chatty_audio_player_pause_all ();
  current = self;
  self->playing = TRUE;
  self->update_id = g_timeout_add (UPDATE_INTERVAL, audio_player_update_cb, self);
  gst_element_set_state (self->playbin, GST_STATE_PLAYING);
  audio_player_update (self);
}

static void
audio_player_play_button_clicked_cb (ChattyAudioPlayer *self)
{
  g_assert (CHATTY_IS_AUDIO_PLAYER (self));

  if (self->playing)
    audio_player_pause (self);
  else
    audio_player_play (self);
}

static gboolean
audio_player_change_value_cb (ChattyAudioPlayer *self,
                              GtkScrollType      type,
                              double             value)
{
  g_assert (CHATTY_IS_AUDIO_PLAYER (self));

  value = CLAMP (value, 0, self->duration);
  gtk_adjustment_set_value (self->adjustment, value);

  /* Otherwise it's where it starts to play */
  if (self->playbin)
    audio_player_seek (self, value);
  audio_player_update (self);

  return GDK_EVENT_STOP;
}

/* The chat was left */
static void
chatty_audio_player_unmap (GtkWidget *widget)
{
  audio_player_pause (CHATTY_AUDIO_PLAYER (widget));

  GTK_WIDGET_CLASS (chatty_audio_player_parent_class)->unmap (widget);
}

static void
chatty_audio_player_dispose (GObject *object)
{
  ChattyAudioPlayer *self = (ChattyAudioPlayer *)object;

  audio_player_stop (self);
  g_clear_object (&self->file);

  G_OBJECT_CLASS (chatty_audio_player_parent_class)->dispose (object);
}

static void
chatty_audio_player_class_init (ChattyAudioPlayerClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = chatty_audio_player_dispose;
  widget_class->unmap = chatty_audio_player_unmap;

  gtk_widget_class_set_template_from_resource (widget_class,
                                               "/sm/puri/Chatty/"
                                               "ui/chatty-audio-player.ui");

  gtk_widget_class_bind_template_child (widget_class, ChattyAudioPlayer, play_button);
  gtk_widget_class_bind_template_child (widget_class, ChattyAudioPlayer, scale);
  gtk_widget_class_bind_template_child (widget_class, ChattyAudioPlayer, time_label);
  gtk_widget_class_bind_template_child (widget_class, ChattyAudioPlayer, adjustment);

  gtk_widget_class_bind_template_callback (widget_class, audio_player_play_button_clicked_cb);
  gtk_widget_class_bind_template_callback (widget_class, audio_player_change_value_cb);
}

static void
chatty_audio_player_init (ChattyAudioPlayer *self)
{
  self->seek_to = -1;
  gtk_widget_init_template (GTK_WIDGET (self));
}

GtkWidget *
chatty_audio_player_new (void)
{
  return g_object_new (CHATTY_TYPE_AUDIO_PLAYER, NULL);
}

void
chatty_audio_player_set_file (ChattyAudioPlayer *self,
                              GFile             *file)
{
  g_return_if_fail (CHATTY_IS_AUDIO_PLAYER (self));
  g_return_if_fail (G_IS_FILE (file));

  if (self->file && g_file_equal (self->file, file))
    return;

  audio_player_stop (self);
  g_set_object (&self->file, file);
  gtk_adjustment_set_value (self->adjustment, 0);
  audio_player_set_duration (self, get_opus_duration (file));
  audio_player_update (self);
}

/**
 * chatty_audio_player_pause_all:
 *
 * Be quiet, e.g. because something is recorded
 */
void
chatty_audio_player_pause_all (void)
{
  if (current)
    audio_player_pause (current);
}
