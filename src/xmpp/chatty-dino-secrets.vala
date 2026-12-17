/* chatty-dino-secrets.vala
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace ChattyDino {

/**
 * Keeps the passwords of the XMPP accounts in the keyring.
 */
internal class Secrets : Object {
    private const string PROTOCOL = "xmpp";

    private Secret.Schema schema;

    public Secrets(string schema_name) {
        var attributes = new HashTable<string, Secret.SchemaAttributeType>(str_hash, str_equal);
        attributes["protocol"] = Secret.SchemaAttributeType.STRING;
        attributes["username"] = Secret.SchemaAttributeType.STRING;
        schema = new Secret.Schema.newv(schema_name, Secret.SchemaFlags.NONE, attributes);
    }

    private HashTable<string, string> attributes_for(string jid) {
        var attributes = new HashTable<string, string>(str_hash, str_equal);
        attributes["protocol"] = PROTOCOL;
        attributes["username"] = jid;
        return attributes;
    }

    public async string? lookup(string jid) throws Error {
        return yield Secret.password_lookupv(schema, attributes_for(jid), null);
    }

    public async void store(string jid, string password) throws Error {
        /* TRANSLATORS: %s is an XMPP address like user@example.com */
        string label = _("Chatty password for XMPP account %s").printf(jid);
        yield Secret.password_storev(schema, attributes_for(jid), Secret.COLLECTION_DEFAULT,
                                     label, password, null);
    }

    public async void clear(string jid) throws Error {
        yield Secret.password_clearv(schema, attributes_for(jid), null);
    }
}

}
