/* chatty-dino-application.vala
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace ChattyDino {

/**
 * The base class of ChattyApplication.
 *
 * libdino finds its database, settings and services via the default
 * GApplication which thus has to implement Dino.Application.
 */
public class Application : Adw.Application, Dino.Application {
    public Dino.Database db { get; set; }
    public Dino.Entities.Settings settings { get; set; }
    public Dino.StreamInteractor stream_interactor { get; set; }
    public Dino.Plugins.Registry plugin_registry { get; set; default = new Dino.Plugins.Registry(); }
    public Dino.SearchPathGenerator? search_path_generator { get; set; }

    /**
     * Emitted when libdino asks to open the chat with @jid.
     */
    public signal void open_xmpp_chat(string jid);

    public void handle_uri(string jid, string query, Gee.Map<string, string> options) {
        open_xmpp_chat(jid);
    }
}

}
