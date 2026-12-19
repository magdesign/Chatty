/* chatty-audio-player.h
 *
 * Copyright 2026 Phosh.mobi e.V.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define CHATTY_TYPE_AUDIO_PLAYER (chatty_audio_player_get_type ())

G_DECLARE_FINAL_TYPE (ChattyAudioPlayer, chatty_audio_player, CHATTY, AUDIO_PLAYER, GtkBox)

GtkWidget *chatty_audio_player_new       (void);
void       chatty_audio_player_set_file  (ChattyAudioPlayer *self,
                                          GFile             *file);
void       chatty_audio_player_pause_all (void);

G_END_DECLS
