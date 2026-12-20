/* chatty-settings.h
 *
 * Copyright 2019 Purism SPC
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 * Author(s):
 *   Mohammed Sadiq <sadiq@sadiqpk.org>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define CHATTY_TYPE_SETTINGS (chatty_settings_get_type ())

G_DECLARE_FINAL_TYPE (ChattySettings, chatty_settings, CHATTY, SETTINGS, GObject)

ChattySettings *chatty_settings_get_default                  (void);
gboolean        chatty_settings_get_first_start              (ChattySettings *self);
gboolean        chatty_settings_get_send_receipts            (ChattySettings *self);
gboolean        chatty_settings_get_send_typing              (ChattySettings *self);
gboolean        chatty_settings_get_strip_url_tracking_ids   (ChattySettings *self);
gboolean        chatty_settings_get_strip_url_tracking_ids_dialog   (ChattySettings *self);
void            chatty_settings_set_strip_url_tracking_ids_dialog   (ChattySettings *self,
                                                                     gboolean shown);
int             chatty_settings_get_text_size                (ChattySettings *self);
gboolean        chatty_settings_get_render_attachments       (ChattySettings *self);
gboolean        chatty_settings_get_indicate_unknown_contacts (ChattySettings *self);
gboolean        chatty_settings_get_convert_emoticons        (ChattySettings *self);
gboolean        chatty_settings_get_return_sends_message     (ChattySettings *self);
gboolean        chatty_settings_get_window_maximized         (ChattySettings *self);
void            chatty_settings_set_window_maximized         (ChattySettings *self,
                                                              gboolean        maximized);
void            chatty_settings_get_window_geometry          (ChattySettings *self,
                                                              GdkRectangle   *geometry);
void            chatty_settings_set_window_geometry          (ChattySettings *self,
                                                              GdkRectangle   *geometry);
const char     *chatty_settings_get_country_iso_code         (ChattySettings *self);
void            chatty_settings_set_country_iso_code         (ChattySettings *self,
                                                              const char     *iso_code);
const char     *chatty_settings_get_pgp_user_id              (ChattySettings *self);
void            chatty_settings_set_pgp_user_id              (ChattySettings *self,
                                                              const char     *pgp_signing_id);
const char     *chatty_settings_get_pgp_public_key_fingerprint    (ChattySettings *self);
void            chatty_settings_set_pgp_public_key_fingerprint    (ChattySettings *self,
                                                                   const char     *pgp_key_id);
gboolean        chatty_settings_request_sms_delivery_reports (ChattySettings *self);
gboolean        chatty_settings_get_clear_out_stuck_sms      (ChattySettings *self);
void            chatty_settings_set_clear_out_stuck_sms      (ChattySettings *self,
                                                              gboolean clear_sms);
gboolean        chatty_settings_get_experimental_features    (ChattySettings *self);
void            chatty_settings_enable_experimental_features (ChattySettings *self,
                                                              gboolean        enable);

G_END_DECLS
