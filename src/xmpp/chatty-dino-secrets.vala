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
    /* gnome-keyring doesn't find items by the name of their schema while the
     * keyring is locked, it tells that there are none. This one leaves the
     * name out. */
    private Secret.Schema search_schema;
    private HashTable<string, Cancellable> pending_clears = new HashTable<string, Cancellable>(str_hash, str_equal);

    public Secrets(string schema_name) {
        var attributes = new HashTable<string, Secret.SchemaAttributeType>(str_hash, str_equal);
        attributes["protocol"] = Secret.SchemaAttributeType.STRING;
        attributes["username"] = Secret.SchemaAttributeType.STRING;
        schema = new Secret.Schema.newv(schema_name, Secret.SchemaFlags.NONE, attributes);
        search_schema = new Secret.Schema.newv(schema_name, Secret.SchemaFlags.DONT_MATCH_NAME, attributes);
    }

    private HashTable<string, string> attributes_for(string jid) {
        var attributes = new HashTable<string, string>(str_hash, str_equal);
        attributes["protocol"] = PROTOCOL;
        attributes["username"] = jid;
        return attributes;
    }

    /**
     * Get the password of @jid, or null if there's none in the keyring.
     *
     * If the keyring is locked the user is asked once to unlock it, and this
     * waits until it's unlocked, no matter by whom: at login others ask for
     * it at the same time, and a request may get no useful answer if the
     * keyring is unlocked by another one.
     */
    public async string? lookup(string jid, Cancellable cancellable) throws Error {
        uint tries = 0;

        while (true) {
            bool locked;
            string? password = yield search(jid, cancellable, out locked);
            if (password != null || !locked) return password;

            if (tries == 0) {
                message("The keyring is locked, waiting for the password of %s", jid);
                ask_to_unlock.begin(jid, cancellable);
            }

            /* The user may take a while, or not want to unlock it at all */
            yield wait(tries < 60 ? 2 : 30, cancellable);
            tries++;
        }
    }

    /* This never asks the user for anything */
    private async string? search(string jid, Cancellable cancellable, out bool locked) throws Error {
        locked = false;

        var items = yield Secret.password_searchv(search_schema, attributes_for(jid),
                                                  Secret.SearchFlags.ALL | Secret.SearchFlags.LOAD_SECRETS,
                                                  cancellable);
        foreach (Secret.Retrievable retrievable in items) {
            var item = retrievable as Secret.Item;
            if (item != null && item.get_locked()) {
                locked = true;
                continue;
            }

            /* Another application may use the same attributes */
            string? name = retrievable.get_attributes()["xdg:schema"];
            if (name != null && name != schema.name) continue;

            Secret.Value? value = yield retrievable.retrieve_secret(cancellable);
            string? password = value != null ? value.get_text() : null;
            if (password != null) return password;
        }

        return null;
    }

    private async void ask_to_unlock(string jid, Cancellable cancellable) {
        try {
            /* Not cancellable: libsecret returns twice if a request to
             * unlock is cancelled, and the user may want to answer it anyway */
            yield Secret.password_searchv(search_schema, attributes_for(jid),
                                          Secret.SearchFlags.ALL | Secret.SearchFlags.UNLOCK, null);
        } catch (Error e) {
            if (!(e is IOError.CANCELLED)) warning("Failed to unlock the keyring: %s", e.message);
        }
    }

    private static async void wait(uint seconds, Cancellable cancellable) throws IOError {
        var timeout = new TimeoutSource.seconds(seconds);
        timeout.set_callback(() => {
            wait.callback();
            return Source.REMOVE;
        });
        timeout.attach();

        var cancelled = new CancellableSource(cancellable);
        cancelled.set_callback(() => {
            wait.callback();
            return Source.REMOVE;
        });
        cancelled.attach();

        yield;

        timeout.destroy();
        cancelled.destroy();
        cancellable.set_error_if_cancelled();
    }

    public async void store(string jid, string password) throws Error {
        /* A removal that waits for the keyring would take the new password */
        Cancellable? pending = pending_clears[jid];
        if (pending != null) {
            pending.cancel();
            pending_clears.remove(jid);
        }

        /* TRANSLATORS: %s is an XMPP address like user@example.com */
        string label = _("Chatty password for XMPP account %s").printf(jid);
        yield Secret.password_storev(schema, attributes_for(jid), Secret.COLLECTION_DEFAULT,
                                     label, password, null);
    }

    /**
     * Remove the password of @jid. If the keyring is locked the user is
     * asked to unlock it, and the password is removed once that's done,
     * which can be after this returned.
     */
    public async void clear(string jid) throws Error {
        if (yield delete_items(jid, Secret.SearchFlags.ALL, null)) return;

        Cancellable? pending = pending_clears[jid];
        if (pending != null) pending.cancel();

        var cancellable = new Cancellable();
        pending_clears[jid] = cancellable;
        clear_locked.begin(jid, cancellable);
    }

    /* The request to unlock may never be answered */
    private async void clear_locked(string jid, Cancellable cancellable) {
        try {
            if (!(yield delete_items(jid, Secret.SearchFlags.ALL | Secret.SearchFlags.UNLOCK, cancellable))) {
                warning("The password of %s stays in the keyring, as it's locked", jid);
            }
        } catch (Error e) {
            if (!(e is IOError.CANCELLED)) {
                warning("Failed to remove the password of %s from the keyring: %s", jid, e.message);
            }
        }

        if (pending_clears[jid] == cancellable) pending_clears.remove(jid);
    }

    /* Returns false if a password may be left, as the keyring is locked */
    private async bool delete_items(string jid, Secret.SearchFlags flags, Cancellable? cancellable) throws Error {
        bool done = true;

        /* Requests to unlock aren't cancelled, see ask_to_unlock() */
        var items = yield Secret.password_searchv(search_schema, attributes_for(jid), flags, null);
        if (cancellable != null) cancellable.set_error_if_cancelled();
        foreach (Secret.Retrievable retrievable in items) {
            var item = retrievable as Secret.Item;
            if (item == null) continue;

            /* What it's for is only known once it's unlocked */
            if (item.get_locked()) {
                done = false;
                continue;
            }

            /* Another application may use the same attributes */
            if (item.get_attributes()["xdg:schema"] != schema.name) continue;

            if (cancellable != null) cancellable.set_error_if_cancelled();
            yield item.@delete(cancellable);
        }

        return done;
    }
}

}
