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

    /* Set while we wait for the password, which takes as long as the keyring is locked */
    private Cancellable? password_lookup = null;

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
    /**
     * The contact list of the account, as it's stored on the server.
     * The items are Contact.
     */
    public GLib.ListStore contacts { get; private set; default = new GLib.ListStore(typeof(Contact)); }

    /**
     * Emitted when @jid asks to see when the user is online, which is
     * what adding somebody as contact does. Answer with
     * answer_contact_request(). Unanswered requests come again when the
     * account connects the next time.
     */
    public signal void contact_request(string jid);

    /**
     * Emitted when @inviter invites the user to the group chat @room_jid.
     * @inviter is an XMPP address, or the name somebody uses in the group
     * chat if it doesn't tell the addresses of its members. @reason is
     * what the inviter wrote, if anything. Join with accept_invitation(),
     * or do nothing.
     */
    public signal void invitation(string room_jid, string inviter, string? reason);

    /* The passwords that came with invitations, by group chat */
    private Gee.HashMap<string, string?> invitations = new Gee.HashMap<string, string?>();

    internal void on_invitation(Xmpp.Jid room_jid, Xmpp.Jid from_jid, string? password, string? reason) {
        string room = room_jid.bare_jid.to_string();

        /* Invitations passed on by the group chat come from room@server/name */
        string inviter = (from_jid.equals_bare(room_jid) && from_jid.resourcepart != null) ?
                from_jid.resourcepart : from_jid.bare_jid.to_string();

        invitations[room] = password;
        invitation(room, inviter,
                   (reason != null && reason.strip().length > 0) ? reason.strip() : null);
    }

    /**
     * Join the group chat @room_jid the user was invited to.
     */
    public async Conversation accept_invitation(string room_jid) throws Error {
        if (!invitations.has_key(room_jid)) {
            throw new IOError.NOT_FOUND("There's no invitation to %s", room_jid);
        }

        string? password = invitations[room_jid];
        Conversation conversation = yield join_room(room_jid, null, password);
        invitations.unset(room_jid);

        return conversation;
    }

    /**
     * Emitted when the picture of @jid changed or got available.
     * @jid is the address of a contact, of a group chat, of somebody in
     * a group chat (room@server/name) or of the account itself.
     */
    public signal void avatar_changed(string jid);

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
        if (!enable) stop_password_lookup();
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
        stop_password_lookup();

        /* The stream modules got the old password when they were created */
        if (managed) {
            yield client.stream_interactor.disconnect_account(dino);
            managed = false;
        }
        yield apply_enabled();
    }

    private void stop_password_lookup() {
        if (password_lookup != null) password_lookup.cancel();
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
                string? found = null;
                password_lookup = new Cancellable();
                try {
                    found = yield client.secrets.lookup(jid, password_lookup);
                    if (found == null) warning("There's no password of %s in the keyring", jid);
                } catch (IOError.CANCELLED e) {
                    /* The account was disabled or got a new password */
                    continue;
                } catch (Error e) {
                    warning("Failed to get the password of %s: %s", jid, e.message);
                } finally {
                    password_lookup = null;
                }

                /* Don't replace one that was set in the meantime */
                if (dino.password == null) dino.password = found;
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
        stop_password_lookup();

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

    /**
     * Add @jid to the contact list of the account and ask to see when the
     * contact is online. Needs the account to be connected.
     */
    public void add_contact(string jid, string? name) throws Error {
        Xmpp.Jid parsed;

        try {
            parsed = Xmpp.Jid.from_string(jid).bare_jid;
        } catch (Xmpp.InvalidJidError e) {
            throw new IOError.INVALID_ARGUMENT("“%s” isn't a valid XMPP address: %s", jid, e.message);
        }
        if (parsed.localpart == null) {
            throw new IOError.INVALID_ARGUMENT("“%s” isn't a valid XMPP address", jid);
        }
        if (state != AccountState.CONNECTED) {
            throw new IOError.NOT_CONNECTED("The account %s isn't connected", this.jid);
        }

        string? handle = (name != null && name.strip().length > 0) ? name.strip() : null;
        client.stream_interactor.get_module(Dino.RosterManager.IDENTITY).add_jid(dino, parsed, handle);
        client.stream_interactor.get_module(Dino.PresenceManager.IDENTITY).request_subscription(dino, parsed);
    }

    /**
     * The file with the picture of @jid, or null if @jid has none or if
     * it isn't downloaded yet. In the latter case it's fetched and
     * avatar_changed tells when it's there. The pictures come from the
     * XMPP servers, as the users published them.
     */
    public string? get_avatar_path(string jid) {
        Xmpp.Jid parsed;

        try {
            parsed = Xmpp.Jid.from_string(jid);
        } catch (Xmpp.InvalidJidError e) {
            return null;
        }

        File? file = client.stream_interactor.get_module(Dino.AvatarManager.IDENTITY).get_avatar_file(dino, parsed);
        return file != null ? file.get_path() : null;
    }

    /**
     * Publish @png, a PNG image of @width x @height pixels, as picture of
     * the account. Contacts get to see it. Needs the account to be connected.
     */
    public async void publish_avatar(Bytes png, int width, int height) throws Error {
        if (png.get_size() == 0 || width <= 0 || height <= 0) {
            throw new IOError.INVALID_ARGUMENT("Not an image");
        }
        if (state != AccountState.CONNECTED) {
            throw new IOError.NOT_CONNECTED("The account %s isn't connected", this.jid);
        }

        yield client.stream_interactor.get_module(Dino.AvatarManager.IDENTITY).publish_png_bytes(dino, png.get_data(), width, height);
    }

    /**
     * Remove @jid from the contact list of the account. The contact and the
     * user no longer see when the other one is online.
     */
    public void remove_contact(string jid) throws Error {
        Xmpp.Jid parsed;

        try {
            parsed = Xmpp.Jid.from_string(jid).bare_jid;
        } catch (Xmpp.InvalidJidError e) {
            throw new IOError.INVALID_ARGUMENT("“%s” isn't a valid XMPP address: %s", jid, e.message);
        }
        if (state != AccountState.CONNECTED) {
            throw new IOError.NOT_CONNECTED("The account %s isn't connected", this.jid);
        }

        client.stream_interactor.get_module(Dino.RosterManager.IDENTITY).remove_jid(dino, parsed);
    }

    /**
     * Accept or deny the contact request of @jid. Accepting lets @jid see
     * when the user is online and asks for the same in return.
     */
    public void answer_contact_request(string jid, bool accept) throws Error {
        Xmpp.Jid parsed;

        try {
            parsed = Xmpp.Jid.from_string(jid).bare_jid;
        } catch (Xmpp.InvalidJidError e) {
            throw new IOError.INVALID_ARGUMENT("“%s” isn't a valid XMPP address: %s", jid, e.message);
        }
        if (state != AccountState.CONNECTED) {
            throw new IOError.NOT_CONNECTED("The account %s isn't connected", this.jid);
        }

        var presence_manager = client.stream_interactor.get_module(Dino.PresenceManager.IDENTITY);
        if (!presence_manager.exists_subscription_request(dino, parsed)) {
            throw new IOError.NOT_FOUND("There's no contact request of %s", parsed.to_string());
        }

        if (accept) {
            presence_manager.approve_subscription(dino, parsed);
            presence_manager.request_subscription(dino, parsed);
        } else {
            presence_manager.deny_subscription(dino, parsed);
        }
    }

    /**
     * Join the group chat @room_jid. If it doesn't exist and the server
     * allows that, it's created as private group chat: one that can be
     * joined by invitation only and can be encrypted. @nick defaults to the
     * user name of the account.
     */
    public async Conversation join_room(string room_jid, string? nick, string? password) throws Error {
        Xmpp.Jid parsed;

        try {
            parsed = Xmpp.Jid.from_string(room_jid).bare_jid;
        } catch (Xmpp.InvalidJidError e) {
            throw new IOError.INVALID_ARGUMENT("“%s” isn't a valid group chat address: %s", room_jid, e.message);
        }
        if (parsed.localpart == null) {
            throw new IOError.INVALID_ARGUMENT("“%s” isn't a valid group chat address", room_jid);
        }
        if (state != AccountState.CONNECTED) {
            throw new IOError.NOT_CONNECTED("The account %s isn't connected", this.jid);
        }

        string? nick_ = (nick != null && nick.strip().length > 0) ? nick.strip() : null;
        string? password_ = (password != null && password.length > 0) ? password : null;

        var muc_manager = client.stream_interactor.get_module(Dino.MucManager.IDENTITY);
        Xmpp.Xep.Muc.JoinResult? result;
        bool created = false;

        if ((yield muc_manager.probe_muc(dino, parsed)) == Dino.MucManager.ProbeMucResult.MUC_NOT_EXISTS) {
            /* A group chat that was just created lets nobody else in until
             * it's set up. Make it a private one: for invited members only,
             * who see the addresses of each other. That's what OMEMO needs. */
            string own_nick = nick_ ?? (dino.localpart ?? dino.domainpart);
            result = yield muc_manager.create_muc(dino, parsed, own_nick, true, null);

            if (result == null) {
                /* We may be in the group chat we failed to set up */
                muc_manager.part(dino, parsed);
                throw new IOError.FAILED(_("The group chat couldn't be created"));
            }

            /* What libdino knows about the group chat is from before it was set up */
            yield client.stream_interactor.get_module(Dino.EntityInfo.IDENTITY).get_info_result(dino, parsed);
            created = true;
        } else {
            result = yield muc_manager.join(dino, parsed, nick_, password_);
        }

        if (result == null) {
            throw new IOError.NOT_CONNECTED("The account %s isn't connected", this.jid);
        }
        if (result.nick == null) {
            if (result.muc_error != null) {
                switch (result.muc_error) {
                    case Xmpp.Xep.Muc.MucEnterError.PASSWORD_REQUIRED:
                        throw new IOError.PERMISSION_DENIED(_("The group chat needs a password"));
                    case Xmpp.Xep.Muc.MucEnterError.BANNED:
                        throw new IOError.PERMISSION_DENIED(_("You are banned from the group chat"));
                    case Xmpp.Xep.Muc.MucEnterError.NOT_IN_MEMBER_LIST:
                        throw new IOError.PERMISSION_DENIED(_("The group chat is for members only"));
                    case Xmpp.Xep.Muc.MucEnterError.ROOM_DOESNT_EXIST:
                    case Xmpp.Xep.Muc.MucEnterError.CREATION_RESTRICTED:
                        throw new IOError.NOT_FOUND(_("The group chat doesn't exist"));
                    case Xmpp.Xep.Muc.MucEnterError.USE_RESERVED_ROOMNICK:
                    case Xmpp.Xep.Muc.MucEnterError.NICK_CONFLICT:
                        throw new IOError.EXISTS(_("The nickname is in use, choose another one"));
                    case Xmpp.Xep.Muc.MucEnterError.OCCUPANT_LIMIT_REACHED:
                        throw new IOError.FAILED(_("The group chat is full"));
                }
            }
            throw new IOError.FAILED(_("Joining the group chat failed"));
        }

        /* libdino opened the conversation when the join completed */
        var conversation_manager = client.stream_interactor.get_module(Dino.ConversationManager.IDENTITY);
        Dino.Entities.Conversation? dino_conversation = conversation_manager.get_conversation(parsed, dino, Dino.Entities.Conversation.Type.GROUPCHAT);
        Conversation? conversation = dino_conversation != null ? find_conversation(dino_conversation) : null;
        if (conversation == null) {
            throw new IOError.FAILED(_("Joining the group chat failed"));
        }
        /* libdino took it for a public group chat when it opened the conversation */
        if (created) conversation.encrypted = true;
        return conversation;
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

    private int find_contact(string jid) {
        for (uint i = 0; i < contacts.get_n_items(); i++) {
            if (((Contact) contacts.get_item(i)).jid == jid) return (int) i;
        }
        return -1;
    }

    /* A contact was added on the server or changed there, from here or elsewhere */
    internal void on_roster_item_updated(Xmpp.Roster.Item item) {
        if (item.jid == null) return;

        string jid = item.jid.bare_jid.to_string();
        string? name = (item.name != null && item.name.strip().length > 0) ? item.name.strip() : null;
        int position = find_contact(jid);

        if (position < 0) {
            contacts.append(new Contact(jid, name));
        } else {
            var contact = (Contact) contacts.get_item(position);
            if (contact.name != name) contact.name = name;
        }

        /* A server without roster versioning sends the whole list on every
         * login and doesn't tell what was removed meanwhile */
        if (prune_contacts_id == 0) {
            prune_contacts_id = Idle.add(() => {
                prune_contacts_id = 0;
                prune_contacts();
                return Source.REMOVE;
            });
        }
    }

    private uint prune_contacts_id = 0;

    private void prune_contacts() {
        if (client == null) return;

        var roster_manager = client.stream_interactor.get_module(Dino.RosterManager.IDENTITY);

        for (uint i = contacts.get_n_items(); i > 0; i--) {
            var contact = (Contact) contacts.get_item(i - 1);
            try {
                if (roster_manager.get_roster_item(dino, Xmpp.Jid.from_string(contact.jid)) == null) contacts.remove(i - 1);
            } catch (Xmpp.InvalidJidError e) {
                contacts.remove(i - 1);
            }
        }
    }

    internal void on_roster_item_removed(Xmpp.Jid jid) {
        int position = find_contact(jid.bare_jid.to_string());
        if (position >= 0) contacts.remove(position);
    }

    /* libdino has the contact list of the last session in its database */
    internal void reload_contacts() {
        contacts.remove_all();

        var roster_manager = client.stream_interactor.get_module(Dino.RosterManager.IDENTITY);
        foreach (Xmpp.Roster.Item item in roster_manager.get_roster(dino)) {
            on_roster_item_updated(item);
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

        /* Which message can be corrected depends on being connected, and
         * nobody is known to be in a group chat while offline */
        for (uint i = 0; i < conversations.get_n_items(); i++) {
            ((Conversation) conversations.get_item(i)).update_editable();
            ((Conversation) conversations.get_item(i)).on_members_changed();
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
