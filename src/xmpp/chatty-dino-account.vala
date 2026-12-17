/* chatty-dino-account.vala
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace ChattyDino {

public enum AccountState {
    DISCONNECTED,
    CONNECTING,
    CONNECTED
}

public enum AccountError {
    NONE,
    /* The server refused the password or there's none */
    AUTHENTICATION,
    /* The server's certificate isn't trusted */
    TLS,
    NETWORK,
    OTHER
}

/**
 * An XMPP account.
 */
public class Account : Object {
    internal weak Client client;
    internal Dino.Entities.Account dino;

    /* Whether libdino currently manages the connection of the account */
    private bool managed = false;
    private bool applying = false;

    /** The bare JID of the account */
    public string jid { owned get { return dino.bare_jid.to_string(); } }

    public string? alias {
        get { return dino.alias; }
        set {
            dino.alias = (value != null && value.length > 0) ? value : null;
        }
    }

    public bool enabled { get { return dino.enabled; } }
    public string? password { get { return dino.password; } }

    public AccountState state { get; private set; default = AccountState.DISCONNECTED; }
    public AccountError error { get; private set; default = AccountError.NONE; }

    /** The open conversations, items are #ChattyDinoConversation */
    public GLib.ListStore conversations { get; private set; default = new GLib.ListStore(typeof(Conversation)); }

    internal Account(Client client, Dino.Entities.Account dino) {
        this.client = client;
        this.dino = dino;
    }

    /**
     * Connect or disconnect the account and remember the choice.
     */
    public void set_enabled(bool enable) {
        if (dino.enabled != enable) {
            dino.enabled = enable;
            notify_property("enabled");
        }
        apply_enabled.begin();
    }

    /**
     * Use @password to log in from now on. This doesn't change the
     * password on the server.
     */
    public async void set_password(string password) throws Error {
        yield client.secrets.store(jid, password);
        dino.password = password;
        notify_property("password");

        /* The stream modules got the old password when they were created */
        if (managed) {
            yield client.stream_interactor.disconnect_account(dino);
            managed = false;
        }
        yield apply_enabled();
    }

    /*
     * Make libdino's state follow `enabled`. Calls that come in while one is
     * in progress are served by the loop of the first one.
     */
    private async void apply_enabled() {
        if (applying) return;
        applying = true;

        while (managed != dino.enabled) {
            if (!dino.enabled) {
                yield client.stream_interactor.disconnect_account(dino);
                managed = false;
                continue;
            }

            if (dino.password == null) {
                try {
                    dino.password = yield client.secrets.lookup(jid);
                } catch (Error e) {
                    warning("Failed to get the password of %s: %s", jid, e.message);
                }
                notify_property("password");
            }

            if (dino.password == null) {
                error = AccountError.AUTHENTICATION;
                break;
            }

            /* The account may have been disabled while we waited for the password */
            if (!dino.enabled) continue;

            error = AccountError.NONE;
            client.stream_interactor.connect_account(dino);
            managed = true;
        }

        applying = false;
    }

    /*
     * Disable the account and wait until libdino let go of it.
     */
    internal async void shut_down() {
        if (dino.enabled) {
            dino.enabled = false;
            notify_property("enabled");
        }

        while (true) {
            yield apply_enabled();
            if (!applying && !managed) break;

            /* Another call of apply_enabled() is at work, let it finish */
            Idle.add(shut_down.callback);
            yield;
        }
    }

    /**
     * Open the chat with the contact @jid, creating it if needed.
     */
    public Conversation start_chat(string jid) throws Error {
        Xmpp.Jid parsed;

        try {
            parsed = Xmpp.Jid.from_string(jid).bare_jid;
        } catch (Xmpp.InvalidJidError e) {
            throw new IOError.INVALID_ARGUMENT("“%s” isn't a valid XMPP address: %s", jid, e.message);
        }
        if (parsed.localpart == null) {
            throw new IOError.INVALID_ARGUMENT("“%s” isn't a valid XMPP address", jid);
        }
        /* libdino only knows the conversations of accounts it manages */
        if (!managed) {
            throw new IOError.NOT_CONNECTED("The account %s is disabled", this.jid);
        }

        var conversation_manager = client.stream_interactor.get_module(Dino.ConversationManager.IDENTITY);
        var dino_conversation = conversation_manager.create_conversation(parsed, dino, Dino.Entities.Conversation.Type.CHAT);
        conversation_manager.start_conversation(dino_conversation);

        Conversation? conversation = find_conversation(dino_conversation);
        if (conversation == null) {
            throw new IOError.FAILED("Failed to open the chat with %s", parsed.to_string());
        }
        return conversation;
    }

    /**
     * The OMEMO device of this account on this installation. It's created
     * when the account connects the first time, until then there's none.
     */
    public OmemoDevice? get_own_omemo_device() {
        var db = client.omemo.db;
        Dino.Qlite.Row? row = db.identity.row_with(db.identity.account_id, dino.id).inner;
        if (row == null) return null;

        return new OmemoDevice(jid, row[db.identity.device_id], row[db.identity.identity_key_public_base64],
                               OmemoTrust.VERIFIED, true);
    }

    /**
     * The OMEMO devices of @jid we have the keys of. For the address of the
     * account these are its other devices. Items are #ChattyDinoOmemoDevice.
     */
    public GLib.ListStore get_omemo_devices(string jid) {
        var devices = new GLib.ListStore(typeof(OmemoDevice));
        var db = client.omemo.db;

        int identity_id = db.identity.get_id(dino.id);
        if (identity_id < 0) return devices;

        int own_device_id = -1;
        if (jid == this.jid) {
            Dino.Qlite.Row? own = db.identity.row_with(db.identity.account_id, dino.id).inner;
            if (own != null) own_device_id = own[db.identity.device_id];
        }

        var meta = db.identity_meta;
        foreach (Dino.Qlite.Row row in meta.with_address(identity_id, jid).without_null(meta.identity_key_public_base64)) {
            int device_id = row[meta.device_id];
            if (device_id == own_device_id) continue;

            OmemoTrust trust;
            switch ((Dino.Plugins.Omemo.TrustLevel) row[meta.trust_level]) {
                case Dino.Plugins.Omemo.TrustLevel.VERIFIED: trust = OmemoTrust.VERIFIED; break;
                case Dino.Plugins.Omemo.TrustLevel.TRUSTED: trust = OmemoTrust.TRUSTED; break;
                case Dino.Plugins.Omemo.TrustLevel.UNTRUSTED: trust = OmemoTrust.UNTRUSTED; break;
                default: trust = OmemoTrust.UNKNOWN; break;
            }
            devices.append(new OmemoDevice(jid, device_id, row[meta.identity_key_public_base64], trust, row[meta.now_active]));
        }
        return devices;
    }

    internal Conversation? find_conversation(Dino.Entities.Conversation dino_conversation) {
        for (uint i = 0; i < conversations.get_n_items(); i++) {
            var conversation = (Conversation) conversations.get_item(i);
            if (conversation.dino.equals(dino_conversation)) return conversation;
        }
        return null;
    }

    internal void add_conversation(Dino.Entities.Conversation dino_conversation) {
        if (find_conversation(dino_conversation) != null) return;
        /* Private messages to group chat occupants aren't handled */
        if (dino_conversation.type_ == Dino.Entities.Conversation.Type.GROUPCHAT_PM) return;

        conversations.append(new Conversation(client, this, dino_conversation));
    }

    internal void remove_conversation(Dino.Entities.Conversation dino_conversation) {
        for (uint i = 0; i < conversations.get_n_items(); i++) {
            var conversation = (Conversation) conversations.get_item(i);
            if (conversation.dino.equals(dino_conversation)) {
                conversations.remove(i);
                return;
            }
        }
    }

    /* libdino (re)loaded the conversations of the account from its database */
    internal void reload_conversations() {
        conversations.remove_all();

        var conversation_manager = client.stream_interactor.get_module(Dino.ConversationManager.IDENTITY);
        foreach (Dino.Entities.Conversation dino_conversation in conversation_manager.get_active_conversations(dino)) {
            add_conversation(dino_conversation);
        }
    }

    internal void on_state_changed(Dino.ConnectionManager.ConnectionState new_state) {
        switch (new_state) {
            case Dino.ConnectionManager.ConnectionState.CONNECTED:
                error = AccountError.NONE;
                state = AccountState.CONNECTED;
                break;
            case Dino.ConnectionManager.ConnectionState.CONNECTING:
                state = AccountState.CONNECTING;
                break;
            default:
                state = AccountState.DISCONNECTED;
                break;
        }
    }

    internal void on_error(Dino.ConnectionManager.ConnectionError connection_error) {
        switch (connection_error.source) {
            case Dino.ConnectionManager.ConnectionError.Source.SASL:
                error = AccountError.AUTHENTICATION;
                break;
            case Dino.ConnectionManager.ConnectionError.Source.TLS:
                error = AccountError.TLS;
                break;
            case Dino.ConnectionManager.ConnectionError.Source.CONNECTION:
                error = AccountError.NETWORK;
                break;
            default:
                error = AccountError.OTHER;
                break;
        }
    }
}

}
