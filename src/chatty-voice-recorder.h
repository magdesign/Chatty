/* chatty-voice-recorder.h
 *
 * Copyright 2026 Phosh.mobi e.V.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

#define CHATTY_TYPE_VOICE_RECORDER (chatty_voice_recorder_get_type ())

G_DECLARE_FINAL_TYPE (ChattyVoiceRecorder, chatty_voice_recorder, CHATTY, VOICE_RECORDER, GObject)

ChattyVoiceRecorder *chatty_voice_recorder_new           (const char          *source);
gboolean             chatty_voice_recorder_start         (ChattyVoiceRecorder *self,
                                                          GError             **error);
void                 chatty_voice_recorder_stop          (ChattyVoiceRecorder *self);
void                 chatty_voice_recorder_discard       (ChattyVoiceRecorder *self);
gboolean             chatty_voice_recorder_is_recording  (ChattyVoiceRecorder *self);
gboolean             chatty_voice_recorder_is_finished   (ChattyVoiceRecorder *self);
const char          *chatty_voice_recorder_get_path      (ChattyVoiceRecorder *self);
guint                chatty_voice_recorder_get_duration  (ChattyVoiceRecorder *self);
double               chatty_voice_recorder_get_level     (ChattyVoiceRecorder *self);
GArray              *chatty_voice_recorder_dup_waveform  (ChattyVoiceRecorder *self);
void                 chatty_voice_recorder_clean_up      (void);

G_END_DECLS
