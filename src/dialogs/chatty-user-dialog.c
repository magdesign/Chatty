/* -*- mode: c; c-basic-offset: 2; indent-tabs-mode: nil; -*- */
/* chatty-user-dialog.c
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-user-dialog"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <glib/gi18n.h>

#include "chatty-avatar.h"
#include "chatty-mm-buddy.h"
#include "chatty-user-dialog.h"

static void
user_dialog_copy_clicked_cb (GtkButton *button)
{
  const char *text = g_object_get_data (G_OBJECT (button), "text");

  gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (button)), text);
  /* Tell that it's done */
  gtk_button_set_icon_name (button, "object-select-symbolic");
}

static GtkWidget *
user_dialog_row_new (const char *title,
                     const char *value)
{
  GtkWidget *row, *button;

  row = adw_action_row_new ();
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  adw_action_row_set_subtitle (ADW_ACTION_ROW (row), value);
  adw_action_row_set_subtitle_selectable (ADW_ACTION_ROW (row), TRUE);
  gtk_widget_add_css_class (row, "property");

  button = gtk_button_new_from_icon_name ("edit-copy-symbolic");
  gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text (button, _("Copy"));
  gtk_widget_add_css_class (button, "flat");
  g_object_set_data_full (G_OBJECT (button), "text", g_strdup (value), g_free);
  g_signal_connect (button, "clicked", G_CALLBACK (user_dialog_copy_clicked_cb), NULL);
  adw_action_row_add_suffix (ADW_ACTION_ROW (row), button);

  return row;
}

/**
 * chatty_user_dialog_new:
 * @user: Somebody in a chat
 * @name: (nullable): The name that's shown for @user in the chat
 * @real_address: (nullable): The address of @user if it's another one
 *   than the one in the chat, as in XMPP group chats
 *
 * Returns: (transfer floating): A dialog that tells who @user is
 */
AdwDialog *
chatty_user_dialog_new (ChattyItem *user,
                        const char *name,
                        const char *real_address)
{
  GtkWidget *view, *page, *group, *box, *avatar, *label;
  const char *address, *title;
  ChattyProtocol protocol;
  AdwDialog *dialog;

  g_return_val_if_fail (CHATTY_IS_ITEM (user), NULL);

  protocol = chatty_item_get_protocols (user);
  address = chatty_item_get_username (user);
  if (chatty_item_get_name (user) && *chatty_item_get_name (user))
    name = chatty_item_get_name (user);

  if (CHATTY_IS_MM_BUDDY (user)) {
    address = chatty_mm_buddy_get_number (CHATTY_MM_BUDDY (user));
    title = _("Phone Number");
  } else if (protocol == CHATTY_PROTOCOL_MATRIX) {
    title = _("Matrix ID");
  } else {
    title = real_address ? _("XMPP Address") : _("Address in the Group Chat");
    if (real_address)
      address = real_address;
  }

  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  avatar = g_object_new (CHATTY_TYPE_AVATAR, "size", 96, NULL);
  gtk_widget_set_halign (avatar, GTK_ALIGN_CENTER);
  chatty_avatar_set_item (CHATTY_AVATAR (avatar), user);
  gtk_box_append (GTK_BOX (box), avatar);

  label = gtk_label_new (name);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_justify (GTK_LABEL (label), GTK_JUSTIFY_CENTER);
  gtk_label_set_selectable (GTK_LABEL (label), TRUE);
  gtk_widget_set_focusable (label, FALSE);
  gtk_widget_add_css_class (label, "title-1");
  gtk_box_append (GTK_BOX (box), label);

  page = adw_preferences_page_new ();
  group = adw_preferences_group_new ();
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), box);
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (group));

  if (address && *address) {
    group = adw_preferences_group_new ();
    adw_preferences_group_add (ADW_PREFERENCES_GROUP (group),
                               user_dialog_row_new (title, address));
    adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (group));
  }

  view = adw_toolbar_view_new ();
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (view), adw_header_bar_new ());
  adw_toolbar_view_set_content (ADW_TOOLBAR_VIEW (view), page);

  dialog = adw_dialog_new ();
  adw_dialog_set_title (dialog, _("Contact Details"));
  adw_dialog_set_content_width (dialog, 360);
  adw_dialog_set_child (dialog, view);

  return dialog;
}
