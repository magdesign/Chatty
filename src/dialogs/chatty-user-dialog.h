/* chatty-user-dialog.h
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <adwaita.h>

#include "chatty-item.h"

G_BEGIN_DECLS

AdwDialog *chatty_user_dialog_new (ChattyItem *user,
                                   const char *name,
                                   const char *real_address);

G_END_DECLS
