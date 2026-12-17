/* chatty-dino-contact.vala
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace ChattyDino {

/**
 * An entry of the contact list ("roster") of an account.
 */
public class Contact : Object {
    /** The XMPP address of the contact */
    public string jid { get; private set; }
    /** The name the user gave the contact, if any */
    public string? name { get; internal set; }

    internal Contact(string jid, string? name) {
        this.jid = jid;
        this.name = name;
    }
}

}
