/*
 * Copyright (C) 2018 Purism SPC
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "chatty-utils"

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <glib/gi18n.h>
#include <glib.h>

#include "chatty-manager.h"
#include "chatty-settings.h"
#include "chatty-phone-utils.h"
#include "chatty-utils.h"
#include <libebook-contacts/libebook-contacts.h>
#include <ctype.h>
#define GNOME_DESKTOP_USE_UNSTABLE_API
#include <libgnome-desktop/gnome-desktop-thumbnail.h>

#include "chatty-log.h"

#define DIGITS      "0123456789"
#define ASCII_CAPS  "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
#define ASCII_SMALL "abcdefghijklmnopqrstuvwxyz"

#define URL_WWW "www"
#define URL_HTTP "http"
#define URL_HTTPS "https"
#define URL_FILE "file"

#define get_url_start(_start, _match, _type, _suffix, _out)             \
  do {                                                                  \
    const char *_uri = _match - strlen (_type);                         \
    size_t len = strlen (_type _suffix);                                \
                                                                        \
    if (*_out)                                                          \
      break;                                                            \
                                                                        \
    if (_match - _start >= strlen (_type) &&                            \
        g_ascii_strncasecmp (_uri, _type _suffix, len) == 0 &&          \
        (isalnum ((guchar)_uri[len]) || _uri[len] == '/' ||             \
         (guchar)_uri[len] >= 0x80))                                    \
      *_out = _match - strlen (_type);                                  \
  } while (0)

const char *
chatty_utils_find_url (const char  *buffer,
                       const char **end)
{
  const char *start, *match, *url = NULL;

  start = buffer;

  /*
   * linkify http://,  https://, file://, and www.
   */
  while ((match = strpbrk (start, ":."))) {
    get_url_start (start, match, URL_HTTP, "://", &url);
    get_url_start (start, match, URL_HTTPS, "://", &url);
    get_url_start (start, match, URL_FILE, "://", &url);
    get_url_start (start, match, URL_WWW, ".", &url);

    start = match + 1;

    if (url && url > buffer &&
        !isspace ((guchar)url[-1]) && !ispunct ((guchar)url[-1]))
      url = NULL;

    if (url)
      break;
  }

  if (url) {
    size_t url_end;

    url_end = strcspn (url, " \n()[],\t\r");
    if (url_end == strlen (url))
      *end = url + url_end;
    else {
      /* The end of the text. What follows must not be read. */
      const char *limit = url + strlen (url);
      const char *ptr = url + url_end + 1;

      while (ptr <= limit && ptr[-1] == '(') {
        size_t count = 0;
        size_t other_count = 0;

        count = strcspn (ptr, ")");
        other_count = strcspn (ptr, " \n([],\t\r");
        if (count < strlen (ptr) && count < other_count)
          ptr += count + 2;
        else
          break;
      }

      while (ptr <= limit &&
             !isspace ((guchar)ptr[-1]) && !isspace ((guchar)ptr[0]) &&
             ptr[-1] != '(' && ptr[-1] != ')') {
        size_t count = 0;

        count = strcspn (ptr, " \n()[],\t\r");
        ptr += count + 1;
        if (count == strlen (ptr - count - 1))
          break;
      }
      *end = ptr - 1;
    }
  }

  return url;
}

static char **
load_tracking_ids (void)
{
  GBytes *resource_data;
  char **lines;
  g_autoptr(GError) error = NULL;
  resource_data = g_resources_lookup_data ("/sm/puri/Chatty/tracking_ids/tracking_ids.txt",
                                          G_RESOURCE_LOOKUP_FLAGS_NONE,
                                          &error);
  if (error) {
    g_warning ("Failed to load resource %s", error->message);
    return NULL;
  }

  lines = g_strsplit_set (g_bytes_get_data (resource_data, NULL), "\r\n", 0);

  g_bytes_unref(resource_data);

  return lines;
}

/*
 * https://datatracker.ietf.org/doc/html/rfc1738#section-3.3
 * An URL takes the form: http://<host>:<port>/<path>?<searchpart>
 *
 */
char *
chatty_utils_strip_utm_from_url (const char *url_to_parse)
{
  g_autoptr(GError) error = NULL;
  g_autoptr(GUri) url = NULL;
  GString *str = NULL;
  char *stripped_url, *unowned_attr, *unowned_value;
  GUriParamsIter iter;
  char **tracking_ids = NULL;

  if (!url_to_parse || !strstr (url_to_parse, "?"))
    return g_strdup (url_to_parse);

  url = g_uri_parse (url_to_parse, G_URI_FLAGS_NONE, NULL);
  if (!url || !g_uri_get_query (url))
    return g_strdup (url_to_parse);

  tracking_ids = load_tracking_ids ();
  if (!tracking_ids)
    return g_strdup (url_to_parse);

  str = g_string_new (NULL);
  g_uri_params_iter_init (&iter, g_uri_get_query (url), -1, "&", G_URI_PARAMS_NONE);
  while (g_uri_params_iter_next (&iter, &unowned_attr, &unowned_value, &error)) {
    g_autofree char *attr = g_steal_pointer (&unowned_attr);
    g_autofree char *value = g_steal_pointer (&unowned_value);
    gboolean tracking_id = FALSE;

    for (unsigned int j = 0; tracking_ids[j] != NULL; j++) {
       /* The g_resource has "//" as comments, ignore those */
       if (g_str_has_prefix (tracking_ids[j], "//"))
          continue;

       if (g_strcmp0 ((char *) attr, tracking_ids[j]) == 0) {
         tracking_id = TRUE;
         break;
       }
    }

    if (!tracking_id) {
      str = g_string_append (str, attr);
      str = g_string_append (str, "=");
      str = g_string_append (str, value);
      str = g_string_append (str, "&");
    }

  }
  if (error)
    str = g_string_append (str, g_uri_get_query (url));

  /* Remove trailing "&" */
  if (str->len > 1 && str->str[str->len - 1] == '&')
    g_string_truncate (str, str->len - 1);

  stripped_url = g_uri_join (G_URI_FLAGS_NONE,
                             g_uri_get_scheme (url),
                             g_uri_get_userinfo (url),
                             g_uri_get_host (url),
                             g_uri_get_port (url),
                             g_uri_get_path (url),
                             (str->len ? str->str : NULL),
                             g_uri_get_fragment (url));

  g_string_free (str, TRUE);
  g_strfreev (tracking_ids);

  return stripped_url;
}

char *
chatty_utils_strip_utm_from_message (const char *message)
{
  GString *str = NULL;
  const char *start, *end, *url;

  if (!message)
    return NULL;

  if (!*message)
    return g_strdup ("");

  str = g_string_sized_new (256);
  start = end = (char *)message;

  while ((url = chatty_utils_find_url (start, &end))) {
    g_autofree char *link = NULL;
    g_autofree char *escaped_link = NULL;
    g_autofree char *utm_stripped_link = NULL;

    link = g_strndup (start, url - start);
    g_string_append (str, link);
    g_free (link);

    link = g_strndup (url, end - url);
    utm_stripped_link = chatty_utils_strip_utm_from_url (link);
    g_string_append (str, utm_stripped_link);
    start = end;
  }

  if (start && *start) {
    g_string_append (str, start);
  }

  return g_string_free (str, FALSE);
}

char *
chatty_utils_vcard_get_contact_title (GFile* vcard)
{
  char *contact_title = NULL;
  g_autofree char *contents = NULL;
  g_autoptr(GError) error = NULL;
  g_auto(GStrv) lines = NULL;
  gsize length;

  g_file_load_contents (vcard,
                        NULL,
                        &contents,
                        &length,
                        NULL,
                        &error);

  if (error) {
    g_warning ("error opening file: %s", error->message);
    return NULL;
  }

  lines = g_strsplit_set (contents, "\r\n", -1);
  for (int i = 0; lines[i] != NULL; i++) {
     if (g_str_has_prefix (lines[i], "FN:")) {
       g_clear_pointer (&contact_title, g_free);

       contact_title = g_strdup (lines[i] + 3);

       /*
        * Formatted name ("FN:") is better formatted and required in later versions
        * of vCals vs. Name ("N:"). Since we found it, we can be done searching.
        */
       break;
     }
     if (g_str_has_prefix (lines[i], "N:")) {
       g_auto(GStrv) tokens = NULL;
       unsigned int token_length = 0;

       if (g_strcmp0 (lines[i], "N:;;;;") == 0)
         continue;

       g_clear_pointer (&contact_title, g_free);

       tokens = g_strsplit_set (lines[i] + 2, ";", 5);
       token_length = g_strv_length (tokens);
       /* https://www.rfc-editor.org/rfc/rfc2426#section-3.1.2  This should be a length of 5, but let's not risk it*/
       /* Translators: Order is: Family Name, Given Name, Additional/Middle Names, Honorific Prefixes, and Honorific Suffixes */
       if (token_length == 5) {
         if (*tokens[3])
           contact_title = g_strdup_printf (_("%s %s %s %s"), tokens[3], tokens[1], tokens[0], tokens[4]);
         else
           contact_title = g_strdup_printf (_("%s %s %s"), tokens[1], tokens[0], tokens[4]);

       } else if (token_length == 4) {
         if (*tokens[3])
           contact_title = g_strdup_printf (_("%s %s %s"), tokens[3], tokens[1], tokens[0]);
         else
           contact_title = g_strdup_printf (_("%s %s"), tokens[1], tokens[0]);

       } else if (token_length == 3 || token_length == 2)
         contact_title = g_strdup_printf (_("%s %s"), tokens[1], tokens[0]);
       else
         contact_title = g_strdup (tokens[0]);

       /*
        * Formatted name ("FN:") is better formatted and required in later versions
        * of vCals vs. Name ("N:"). So if we find Name ("N:"), let's keep
        * searching for formatted name.
        */
       continue;
     }
     if (g_str_has_prefix (lines[i], "ORG:")) {
       g_auto(GStrv) tokens = NULL;

       /* Only process this if we cannot find FN or N */
       if (contact_title != NULL)
         continue;

       if (g_strcmp0 (lines[i], "ORG:;") == 0)
         continue;

       if (g_strcmp0 (lines[i], "ORG:") == 0)
         continue;

       tokens = g_strsplit_set (lines[i] + 4, ";", 2);

       contact_title = g_strdup (tokens[0]);
       continue;
     }
  }

 if (contact_title)
   g_strstrip (contact_title);

 /* The file is made by somebody else, and it's shown to the user */
 if (contact_title && !g_utf8_validate (contact_title, -1, NULL)) {
   char *valid = g_utf8_make_valid (contact_title, -1);

   g_free (contact_title);
   contact_title = valid;
 }

 return contact_title;
}

char *
chatty_utils_vcal_get_event_title (GFile* vcal)
{
  char *event_title = NULL;
  g_autofree char *contents = NULL;
  g_autoptr(GError) error = NULL;
  g_auto(GStrv) lines = NULL;
  gsize length;

  g_file_load_contents (vcal,
                        NULL,
                        &contents,
                        &length,
                        NULL,
                        &error);

  if (error) {
    g_warning ("error opening file: %s", error->message);
    return NULL;
  }

  lines = g_strsplit_set (contents, "\r\n", -1);
  for (int i = 0; lines[i] != NULL; i++) {
     if (g_str_has_prefix (lines[i], "SUMMARY")) {
       g_auto(GStrv) tokens = NULL;
       unsigned int token_length = 0;

       tokens = g_strsplit_set (lines[i] + 2, ":", 2);
       token_length = g_strv_length (tokens);
       /* https://www.rfc-editor.org/rfc/rfc5545#section-3.8.1.12  This should be a length of 2, but let's not risk it*/
       if (token_length == 2)
         event_title = g_strdup (tokens[1]);

       break;
     }
  }

  if (event_title && !g_utf8_validate (event_title, -1, NULL)) {
    char *valid = g_utf8_make_valid (event_title, -1);

    g_free (event_title);
    event_title = valid;
  }

  return event_title;
}

/*
 * matrix_id_is_valid:
 * @name: A string
 * @prefix: The allowed prefix
 *
 * Check if @name is a valid username
 * or channel name
 *
 * @prefix should be one of ‘#’ or ‘@’.
 *
 * See https://matrix.org/docs/spec/appendices#id12
 */
static gboolean
matrix_id_is_valid (const char *name,
                    char        prefix)
{
  guint len;

  if (!name || !*name)
    return FALSE;

  if (prefix != '@' && prefix != '#')
    return FALSE;

  if (*(name + 1) == ':')
    return FALSE;

  if (prefix == '@' && *name != '@')
    return FALSE;

  /* Group name can have '#' or '!' (Group id) as prefix */
  if (prefix == '#' && *name != '#' && *name != '!')
    return FALSE;

  len = strlen (name);

  if (len > 255)
    return FALSE;

  if (strspn (name + 1, DIGITS ASCII_CAPS ASCII_SMALL ":._=/-") != len - 1)
    return FALSE;

  if (len >= 4 &&
      *(name + len - 1) != ':' &&
      !strchr (name + 1, prefix) &&
      strchr (name, ':'))
    return TRUE;

  return FALSE;
}

char *
chatty_utils_check_phonenumber (const char *phone_number,
                                const char *country)
{
  EPhoneNumber      *number;
  g_autofree char   *raw = NULL;
  char              *stripped;
  char              *result;
  g_autoptr(GError)  err = NULL;

  CHATTY_DEBUG (phone_number, "checking number");

  if (!phone_number || !*phone_number)
    return NULL;

  raw = g_uri_unescape_string (phone_number, NULL);

  /* Not escaped, like the name of a sender with a '%' in it */
  if (!raw)
    raw = g_strdup (phone_number);

  if (g_str_has_prefix (raw, "sms:"))
    stripped = raw + strlen ("sms:");
  else
    stripped = raw;

  /* Skip sms:// */
  while (*stripped == '/')
    stripped++;

  if (strspn (stripped, "+()- 0123456789") != strlen (stripped))
    return NULL;

  if (!e_phone_number_is_supported ()) {
    g_warning ("evolution-data-server built without libphonenumber support");
    return NULL;
  }

  number = e_phone_number_from_string (stripped, country, &err);

  if (!number) {
    g_debug ("Error parsing ‘%s’ for country ‘%s’: %s", phone_number, country, err->message);

    return NULL;
  }

  if (*phone_number != '+' &&
      !chatty_phone_utils_is_valid (phone_number, country))
    result = e_phone_number_to_string (number, E_PHONE_NUMBER_FORMAT_NATIONAL);
  else
    result = e_phone_number_to_string (number, E_PHONE_NUMBER_FORMAT_E164);

  e_phone_number_free (number);

  return result;
}

/**
 * chatty_utils_username_is_valid:
 * @name: A string
 * @protocol: A #ChattyProtocol flag
 *
 * Check if @name is a valid username for the given
 * @protocol(s). Please note that only rudimentary
 * checks are done for the validation process.
 *
 * Currently, %CHATTY_PROTOCOL_XMPP, %CHATTY_PROTOCOL_SMS
 * and %CHATTY_PROTOCOL_MATRIX or their combinations are
 * supported for @protocol.
 *
 * Returns: A #ChattyProtocol with all valid protocols
 * set.
 */
ChattyProtocol
chatty_utils_username_is_valid (const char     *name,
                                ChattyProtocol  protocol)
{
  ChattyProtocol valid = 0;
  guint len;

  if (!name)
    return valid;

  len = strlen (name);
  if (len < 3)
    return valid;

  if (protocol & (CHATTY_PROTOCOL_XMPP | CHATTY_PROTOCOL_EMAIL)) {
    const char *at_char, *at_char_end;

    at_char = strchr (name, '@');
    at_char_end = strrchr (name, '@');

    /* Consider valid if @name has only one ‘@’ and @name
     * doesn’t start nor end with a ‘@’
     * See https://xmpp.org/rfcs/rfc3920.html#addressing
     */
    /* XXX: We are ignoring one valid case.  ie, domain alone
     * or domain/resource */
    if (at_char &&
        /* Should not begin with ‘@’ */
        *name != '@' &&
        /* should not end with ‘@’ */
        *(at_char + 1) &&
        /* We require exact one ‘@’ */
        at_char == at_char_end)
      valid |= ((CHATTY_PROTOCOL_XMPP | CHATTY_PROTOCOL_EMAIL) & protocol);
  }

  if (protocol & CHATTY_PROTOCOL_MATRIX) {
    if (matrix_id_is_valid (name, '@'))
      valid |= CHATTY_PROTOCOL_MATRIX;
  }

  if (protocol & CHATTY_PROTOCOL_TELEGRAM && *name == '+') {
    /* country code doesn't matter as we use international format numbers */
    if (chatty_phone_utils_is_valid (name, "US"))
      valid |= CHATTY_PROTOCOL_TELEGRAM;
  }

  if (protocol & CHATTY_PROTOCOL_MMS_SMS && len < 20) {
    const char *end;
    guint end_len;

    end = name;
    if (*end == '+')
      end++;

    end_len = strspn (end, "0123456789- ()");

    if (*name == '+')
      end_len++;

    if (end_len == len)
      valid |= CHATTY_PROTOCOL_MMS_SMS;
  }

  return valid;
}

/**
 * chatty_utils_groupname_is_valid:
 * @name: A string
 * @protocol: A #ChattyProtocol flag
 *
 * Check if @name is a valid group name for the given
 * @protocol(s).  Please note that only rudimentary checks
 * are done for the validation process.
 *
 * Currently %CHATTY_PROTOCOL_XMPP and %CHATTY_PROTOCOL_MATRIX
 * or their combinations are supported for @protocol.
 *
 * Returns: A #ChattyProtocol with all valid protocols
 * set.
 */
ChattyProtocol
chatty_utils_groupname_is_valid (const char     *name,
                                 ChattyProtocol  protocol)
{
  ChattyProtocol valid = 0;
  guint len;

  if (!name)
    return valid;

  len = strlen (name);
  if (len < 3)
    return valid;

  if (protocol & CHATTY_PROTOCOL_XMPP) {
    if (chatty_utils_username_is_valid (name, CHATTY_PROTOCOL_XMPP))
      valid |= CHATTY_PROTOCOL_XMPP;
  }

  if (protocol & CHATTY_PROTOCOL_MATRIX) {
    /* Consider valid if @name starts with ‘#’ and has only one
     * ‘#’, has ‘:’, and has atleast 4 chars*/
    if (matrix_id_is_valid (name, '#'))
      valid |= CHATTY_PROTOCOL_MATRIX;
  }

  return valid;
}

/* Take the server of a room from the query of a link */
static char *
matrix_link_get_via (const char *query)
{
  g_auto(GStrv) params = g_strsplit (query, "&", -1);

  for (guint i = 0; params[i]; i++)
    if (g_str_has_prefix (params[i], "via="))
      return g_uri_unescape_string (params[i] + strlen ("via="), NULL);

  return NULL;
}

/**
 * chatty_utils_parse_matrix_id:
 * @text: What the user entered
 * @via: (out) (optional) (nullable): A server that knows the room, if
 *   @text is a link that has one
 *
 * Get the ID of a Matrix user (@name:server), or the alias or ID of
 * a room (#name:server, !id:server) from @text, which may also be a
 * link to them (https://matrix.to/#/… or matrix:…).
 *
 * Returns: (transfer full) (nullable): The ID, or %NULL if @text
 * isn't a valid one
 */
char *
chatty_utils_parse_matrix_id (const char  *text,
                              char       **via)
{
  g_autofree char *stripped = NULL;
  g_autofree char *id = NULL;
  g_autofree char *server = NULL;
  char *rest, *query, *colon;
  const char *sigil = "";

  if (via)
    *via = NULL;

  if (!text)
    return NULL;

  stripped = g_strstrip (g_strdup (text));

  if (g_str_has_prefix (stripped, "https://matrix.to/#/")) {
    rest = stripped + strlen ("https://matrix.to/#/");
  } else if (g_str_has_prefix (stripped, "matrix:u/")) {
    rest = stripped + strlen ("matrix:u/");
    sigil = "@";
  } else if (g_str_has_prefix (stripped, "matrix:r/")) {
    rest = stripped + strlen ("matrix:r/");
    sigil = "#";
  } else if (g_str_has_prefix (stripped, "matrix:roomid/")) {
    rest = stripped + strlen ("matrix:roomid/");
    sigil = "!";
  } else {
    rest = NULL;
    id = g_strdup (stripped);
  }

  if (rest) {
    g_autofree char *unescaped = NULL;
    char *event;

    query = strchr (rest, '?');
    if (query) {
      *query = '\0';
      server = matrix_link_get_via (query + 1);
    }

    /* Links to a message have it after the room */
    event = *sigil ? strstr (rest, "/e/") : strchr (rest, '/');
    if (event)
      *event = '\0';

    unescaped = g_uri_unescape_string (rest, NULL);
    if (!unescaped)
      return NULL;

    id = g_strconcat (sigil, unescaped, NULL);
  }

  if (!strchr ("@#!", *id) || strlen (id) < 4 || strlen (id) > 255 ||
      !g_utf8_validate (id, -1, NULL))
    return NULL;

  for (const char *c = id; *c; c = g_utf8_next_char (c))
    if (g_unichar_isspace (g_utf8_get_char (c)) || g_unichar_iscntrl (g_utf8_get_char (c)))
      return NULL;

  /* The IDs of new rooms are without server */
  colon = strchr (id, ':');
  if (*id != '!' || colon)
    if (!colon || colon == id + 1 || !colon[1])
      return NULL;

  if (via && server && *server)
    *via = g_steal_pointer (&server);

  return g_steal_pointer (&id);
}

char *
chatty_utils_get_purple_dir (void)
{
  return g_build_filename (g_get_home_dir (), ".purple", NULL);
}

char *
chatty_utils_jabber_id_strip (const char *name)
{
  char ** split;
  char *  stripped;

  split = g_strsplit (name, "/", -1);
  stripped = g_strdup (split[0]);

  g_strfreev (split);

  return stripped;
}
/*
 * chatty_utils_sanitize_filename:
 * @filename: the filename to sanitize
 *
 * Sanitizes a filename by modifying the passed in string in place.
 * It's basically the reverse of `ChattyTextItem.find_url()`.
 */
void
chatty_utils_sanitize_filename (char *filename)
{
  g_strdelimit (filename, " ()[],", '_');
}


gboolean
chatty_utils_get_item_position (GListModel *list,
                                gpointer    item,
                                guint      *position)
{
  guint n_items;

  g_return_val_if_fail (G_IS_LIST_MODEL (list), FALSE);
  g_return_val_if_fail (item != NULL, FALSE);

  n_items = g_list_model_get_n_items (list);

  for (guint i = 0; i < n_items; i++)
    {
      g_autoptr(GObject) object = NULL;

      object = g_list_model_get_item (list, i);

      if (object == item)
        {
          if (position)
            *position = i;

          return TRUE;
        }
    }

  return FALSE;
}

/**
 * chatty_utils_remove_list_item:
 * @store: a #GListStore
 * @item: A #GObject derived object
 *
 * Remove first found @item from @store.
 *
 * Returns: %TRUE if found and removed. %FALSE otherwise.
 */
gboolean
chatty_utils_remove_list_item (GListStore *store,
                               gpointer    item)
{
  GListModel *model;
  guint n_items;

  g_return_val_if_fail (G_IS_LIST_STORE (store), FALSE);
  g_return_val_if_fail (item, FALSE);

  model = G_LIST_MODEL (store);
  n_items = g_list_model_get_n_items (model);

  for (guint i = 0; i < n_items; i++)
    {
      g_autoptr(GObject) object = NULL;

      object = g_list_model_get_item (model, i);

      if (object == item)
        {
          g_list_store_remove (store, i);

          return TRUE;
        }
    }

  return FALSE;
}

static void
pixbuf_size_prepared_cb (GdkPixbufLoader *loader,
                         int              width,
                         int              height)
{
  int scale;

  g_assert (GDK_IS_PIXBUF_LOADER (loader));

  scale = width / 384;

  /* Scale down the image as we show them only as thumbnails */
  if (scale)
    gdk_pixbuf_loader_set_size (loader, width / scale, height / scale);
}

GdkPixbuf *
chatty_utils_get_pixbuf_from_data (const guchar *buf,
                                   gsize         count)
{
  g_autoptr(GdkPixbufLoader) loader = NULL;
  g_autoptr(GError) error = NULL;
  GdkPixbuf *pixbuf;

  if (!buf || !count)
    return NULL;

  loader = gdk_pixbuf_loader_new ();
  g_signal_connect_object (loader, "size-prepared",
                           G_CALLBACK (pixbuf_size_prepared_cb),
                           loader, 0);
  gdk_pixbuf_loader_write (loader, buf, count, &error);

  if (!error)
    gdk_pixbuf_loader_close (loader, &error);

  if (error) {
    CHATTY_TRACE_MSG ("%s", error->message);
    return NULL;
  }

  pixbuf = gdk_pixbuf_loader_get_pixbuf (loader);

  if (!pixbuf) {
    CHATTY_TRACE_MSG ("pixbuf creation failed");
    return NULL;
  }

  return g_object_ref (pixbuf);
}

static void
utils_create_thumbnail (GTask        *task,
                        gpointer      source_object,
                        gpointer      task_data,
                        GCancellable *cancellable)
{
  g_autoptr(GnomeDesktopThumbnailFactory) factory = NULL;
  g_autoptr(GdkPixbuf) thumbnail = NULL;
  g_autoptr(GFileInfo) file_info = NULL;
  g_autofree char *uri = NULL;
  GFile *file = task_data;
  const char *content_type;
  GError *error = NULL;
  gboolean thumbnail_valid, thumbnail_failed;
  time_t mtime;

  file_info = g_file_query_info (file,
                                 G_FILE_ATTRIBUTE_THUMBNAIL_IS_VALID ","
                                 G_FILE_ATTRIBUTE_THUMBNAILING_FAILED ","
                                 G_FILE_ATTRIBUTE_TIME_MODIFIED ","
                                 G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE,
                                 G_FILE_QUERY_INFO_NONE,
                                 NULL, &error);
  if (error) {
    g_task_return_error (task, error);
    return;
  }

  thumbnail_valid = g_file_info_get_attribute_boolean (file_info, G_FILE_ATTRIBUTE_THUMBNAIL_IS_VALID);
  thumbnail_failed = g_file_info_get_attribute_boolean (file_info, G_FILE_ATTRIBUTE_THUMBNAILING_FAILED);

  if (thumbnail_valid && thumbnail_failed) {
    g_task_return_boolean (task, TRUE);
    return;
  }

  uri = g_file_get_uri (file);
  factory = gnome_desktop_thumbnail_factory_new (GNOME_DESKTOP_THUMBNAIL_SIZE_LARGE);
  content_type = g_file_info_get_attribute_string (file_info, G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE);
  mtime = g_file_info_get_attribute_uint64 (file_info, G_FILE_ATTRIBUTE_TIME_MODIFIED);

  if (!gnome_desktop_thumbnail_factory_can_thumbnail (factory, uri, content_type, mtime)) {
    g_task_return_boolean (task, FALSE);
    return;
  }

  if (gnome_desktop_thumbnail_factory_has_valid_failed_thumbnail (factory, uri, mtime)) {
    g_task_return_boolean (task, FALSE);
    return;
  }

  if (!content_type) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                             "NULL content type");
    return;
  }

  thumbnail = gnome_desktop_thumbnail_factory_generate_thumbnail (factory, uri, content_type, NULL, &error);
  if (!thumbnail) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED, "Failed to create thumbnail for file: %s (%s)", uri, error->message);

    g_warning ("Failed to create thumbnail for file: %s", uri);

    g_error_free (error);
    return;
  }

  gnome_desktop_thumbnail_factory_save_thumbnail (factory, thumbnail, uri, mtime, NULL, &error);
  if (error) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED, "Failed to create thumbnail for file: %s (%s)", uri, error->message);
    g_error_free (error);
    return;
  }

  g_task_return_boolean (task, TRUE);
}

void
chatty_utils_create_thumbnail_async (GFile               *file,
                                     GCancellable        *cancellable,
                                     GAsyncReadyCallback  callback,
                                     gpointer             user_data)
{
  g_autoptr(GTask) task = NULL;

  g_return_if_fail (G_IS_FILE (file));
  g_return_if_fail (callback);

  task = g_task_new (NULL, cancellable, callback, user_data);
  g_task_set_task_data (task, g_object_ref (file), g_object_unref);

  g_task_run_in_thread (task, utils_create_thumbnail);
}

gboolean
chatty_utils_create_thumbnail_finish (GAsyncResult  *result,
                                      GError       **error)
{
  g_return_val_if_fail (G_IS_TASK (result), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}
