/* chatty-dino-client.vala
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace ChattyDino {

/**
 * The entry point to XMPP: starts libdino and lists the accounts.
 */
public class Client : Object {
    public Application app { get; construct; }

    /** The accounts, items are #ChattyDinoAccount */
    public GLib.ListStore accounts { get; private set; default = new GLib.ListStore(typeof(Account)); }
    public bool loaded { get; private set; default = false; }

    /** Whether contacts are told when the user is typing */
    public bool send_typing {
        get { return loaded && app.settings.send_typing; }
        set { if (loaded && app.settings.send_typing != value) app.settings.send_typing = value; }
    }

    /** Whether contacts are told when the user has read their messages */
    public bool send_read_receipts {
        get { return loaded && app.settings.send_marker; }
        set { if (loaded && app.settings.send_marker != value) app.settings.send_marker = value; }
    }

    internal Dino.StreamInteractor stream_interactor { get { return app.stream_interactor; } }
    internal Dino.Database db { get { return app.db; } }
    internal Dino.Plugins.Omemo.Backend omemo;
    internal Secrets secrets;
    private Notifier notifier;

    public Client(Application app) {
        Object(app: app);
    }

    /**
     * Start libdino. The databases are kept in @data_dir, the passwords in
     * the keyring using the schema @secret_schema.
     *
     * No account is connected until it's enabled with
     * chatty_dino_account_set_enabled().
     */
    public void load(string data_dir, string cache_dir, string secret_schema) throws Error {
        if (loaded) return;

        /* Never share the directories with Dino and keep passwords out of the database */
        Dino.set_directories(data_dir, cache_dir);
        Dino.Entities.Account.store_passwords = false;

        app.init_services();
        omemo = new Dino.Plugins.Omemo.Backend(stream_interactor, Path.build_filename(data_dir, "omemo.db"));
        secrets = new Secrets(secret_schema);

        var connection_manager = stream_interactor.connection_manager;
        connection_manager.connection_state_changed.connect((dino_account, state) => {
            Account? account = find_account(dino_account);
            if (account != null) account.on_state_changed(state);
        });
        connection_manager.connection_error.connect((dino_account, error) => {
            Account? account = find_account(dino_account);
            if (account != null) account.on_error(error);
        });

        stream_interactor.account_added.connect((dino_account) => {
            Account? account = find_account(dino_account);
            if (account != null) account.reload_conversations();
            if (account != null) account.reload_contacts();

            /* libdino marks messages that bounce as failed but drops the
             * reason. The modules are new on every connect. */
            stream_interactor.module_manager.get_module(dino_account, Xmpp.MessageModule.IDENTITY).received_error.connect((stream, stanza, error) => {
                on_delivery_error(dino_account, stanza, error);
            });
        });
        stream_interactor.account_removed.connect((dino_account) => {
            Account? account = find_account(dino_account);
            if (account != null) account.conversations.remove_all();
        });

        var conversation_manager = stream_interactor.get_module(Dino.ConversationManager.IDENTITY);
        conversation_manager.conversation_activated.connect((dino_conversation) => {
            Account? account = find_account(dino_conversation.account);
            if (account != null) account.add_conversation(dino_conversation);
        });
        conversation_manager.conversation_deactivated.connect((dino_conversation) => {
            Account? account = find_account(dino_conversation.account);
            if (account != null) account.remove_conversation(dino_conversation);
        });

        stream_interactor.get_module(Dino.ContentItemStore.IDENTITY).new_item.connect((item, dino_conversation) => {
            Conversation? conversation = find_conversation(dino_conversation);
            if (conversation != null) conversation.on_new_item(item);
        });
        stream_interactor.get_module(Dino.MessageCorrection.IDENTITY).received_correction.connect((item) => {
            var message_item = item as Dino.MessageItem;
            if (message_item == null) return;

            Conversation? conversation = find_conversation(message_item.conversation);
            if (conversation != null) conversation.on_correction(message_item);
        });
        stream_interactor.get_module(Dino.MessageDeletion.IDENTITY).item_deleted.connect((item) => {
            var message_item = item as Dino.MessageItem;
            if (message_item == null) return;

            Conversation? conversation = find_conversation(message_item.conversation);
            if (conversation != null) conversation.on_item_deleted(message_item);
        });
        stream_interactor.get_module(Dino.CounterpartInteractionManager.IDENTITY).received_state.connect((dino_conversation, state) => {
            Conversation? conversation = find_conversation(dino_conversation);
            if (conversation != null) conversation.on_chat_state(state);
        });

        /* The name of a conversation is the one of the contact or the group chat */
        var roster_manager = stream_interactor.get_module(Dino.RosterManager.IDENTITY);
        roster_manager.updated_roster_item.connect((dino_account, jid, item) => {
            Account? account = find_account(dino_account);
            if (account != null) account.on_roster_item_updated(item);
            on_name_changed(dino_account, jid);
        });
        roster_manager.removed_roster_item.connect((dino_account, jid, item) => {
            Account? account = find_account(dino_account);
            if (account != null) account.on_roster_item_removed(jid);
            on_name_changed(dino_account, jid);
        });
        stream_interactor.get_module(Dino.MucManager.IDENTITY).room_info_updated.connect(on_name_changed);

        stream_interactor.get_module(Dino.PresenceManager.IDENTITY).received_subscription_request.connect((jid, dino_account) => {
            /* Who the user added as contact may see the user as well: that's
             * the answer to the request the user sent */
            Xmpp.Roster.Item? item = stream_interactor.get_module(Dino.RosterManager.IDENTITY).get_roster_item(dino_account, jid);
            if (item != null && (item.subscription == Xmpp.Roster.Item.SUBSCRIPTION_TO || item.subscription_requested)) {
                stream_interactor.get_module(Dino.PresenceManager.IDENTITY).approve_subscription(dino_account, jid);
                return;
            }

            Account? account = find_account(dino_account);
            if (account != null) account.contact_request(jid.bare_jid.to_string());
        });

        /* Who is in a group chat is known from the presence of its occupants */
        var presence_manager = stream_interactor.get_module(Dino.PresenceManager.IDENTITY);
        presence_manager.show_received.connect(on_presence_changed);
        presence_manager.received_offline_presence.connect(on_presence_changed);

        var muc_manager = stream_interactor.get_module(Dino.MucManager.IDENTITY);
        muc_manager.subject_set.connect((dino_account, jid, subject) => {
            Conversation? conversation = find_groupchat(dino_account, jid);
            if (conversation != null) conversation.notify_property("topic");
        });
        muc_manager.invite_received.connect((dino_account, room_jid, from_jid, password, reason) => {
            Account? account = find_account(dino_account);
            if (account != null) account.on_invitation(room_jid, from_jid, password, reason);
        });

        var avatar_manager = stream_interactor.get_module(Dino.AvatarManager.IDENTITY);
        avatar_manager.received_avatar.connect(on_avatar_changed);
        avatar_manager.fetched_avatar.connect(on_avatar_changed);

        notifier = new Notifier(this);
        stream_interactor.get_module(Dino.NotificationEvents.IDENTITY).register_notification_provider.begin(notifier);

        foreach (Dino.Entities.Account dino_account in db.get_accounts()) {
            accounts.append(new Account(this, dino_account));
        }

        loaded = true;
    }

    /**
     * Add the account @jid. It's not enabled.
     */
    public async Account add_account(string jid, string password) throws Error {
        Xmpp.Jid parsed;

        try {
            parsed = Xmpp.Jid.from_string(jid);
        } catch (Xmpp.InvalidJidError e) {
            throw new IOError.INVALID_ARGUMENT("“%s” isn't a valid XMPP address: %s", jid, e.message);
        }
        if (!parsed.is_bare() || parsed.localpart == null) {
            throw new IOError.INVALID_ARGUMENT("“%s” isn't a valid XMPP address", jid);
        }
        if (find_account_by_jid(parsed.to_string()) != null) {
            throw new IOError.EXISTS("The account “%s” exists already", parsed.to_string());
        }

        /* Don't create an account we can't keep the password of */
        yield secrets.store(parsed.to_string(), password);

        /* The account may have been added while we waited for the keyring */
        if (find_account_by_jid(parsed.to_string()) != null) {
            throw new IOError.EXISTS("The account “%s” exists already", parsed.to_string());
        }

        var dino_account = new Dino.Entities.Account(parsed, password);
        dino_account.persist(db);

        var account = new Account(this, dino_account);
        accounts.append(account);
        return account;
    }

    /**
     * Disconnect @account and remove it and its password.
     */
    public async void delete_account(Account account) throws Error {
        uint position;

        if (!accounts.find(account, out position)) {
            throw new IOError.NOT_FOUND("No such account");
        }

        yield account.shut_down();

        try {
            yield secrets.clear(account.jid);
        } catch (Error e) {
            warning("Failed to remove the password of %s from the keyring: %s", account.jid, e.message);
        }

        if (accounts.find(account, out position)) accounts.remove(position);
        account.dino.remove();
    }

    public Account? find_account_by_jid(string jid) {
        for (uint i = 0; i < accounts.get_n_items(); i++) {
            var account = (Account) accounts.get_item(i);
            if (account.jid == jid) return account;
        }
        return null;
    }

    private void on_delivery_error(Dino.Entities.Account dino_account, Xmpp.MessageStanza stanza, Xmpp.ErrorStanza error) {
        if (stanza.id == null || stanza.from == null) return;
        /* Like libdino: the recipient being offline is no failure */
        if (error.condition == Xmpp.ErrorStanza.CONDITION_RECIPIENT_UNAVAILABLE && error.type_ == Xmpp.ErrorStanza.TYPE_CANCEL) return;

        /* Without a text there's only the name of the error, like "service-unavailable" */
        string text = (error.text != null && error.text.strip().length > 0) ? error.text.strip() : error.condition.replace("-", " ");

        var conversation_manager = stream_interactor.get_module(Dino.ConversationManager.IDENTITY);
        var message_storage = stream_interactor.get_module(Dino.MessageStorage.IDENTITY);
        foreach (Dino.Entities.Conversation dino_conversation in conversation_manager.get_conversations(stanza.from, dino_account)) {
            Dino.Entities.Message? dino_message = message_storage.get_message_by_stanza_id(stanza.id, dino_conversation);
            if (dino_message == null) continue;

            Conversation? conversation = find_conversation(dino_conversation);
            if (conversation != null) conversation.on_delivery_error(dino_message, text);
            return;
        }
    }

    private Conversation? find_groupchat(Dino.Entities.Account dino_account, Xmpp.Jid jid) {
        Dino.Entities.Conversation? dino_conversation = stream_interactor.get_module(Dino.ConversationManager.IDENTITY)
                .get_conversation(jid.bare_jid, dino_account, Dino.Entities.Conversation.Type.GROUPCHAT);
        return dino_conversation != null ? find_conversation(dino_conversation) : null;
    }

    private void on_presence_changed(Xmpp.Jid jid, Dino.Entities.Account dino_account) {
        if (jid.resourcepart == null) return;

        Conversation? conversation = find_groupchat(dino_account, jid);
        if (conversation != null) conversation.on_members_changed();
    }

    private void on_avatar_changed(Xmpp.Jid jid, Dino.Entities.Account dino_account) {
        Account? account = find_account(dino_account);
        if (account != null) account.avatar_changed(jid.to_string());
    }

    private void on_name_changed(Dino.Entities.Account dino_account, Xmpp.Jid jid) {
        Account? account = find_account(dino_account);
        if (account == null) return;

        for (uint i = 0; i < account.conversations.get_n_items(); i++) {
            var conversation = (Conversation) account.conversations.get_item(i);
            if (conversation.dino.counterpart.equals_bare(jid)) {
                conversation.notify_property("name");
                /* Whether a group chat can be encrypted depends on how it's set up */
                if (conversation.is_groupchat) conversation.notify_property("can-encrypt");
            }
        }
    }

    internal Conversation? find_conversation(Dino.Entities.Conversation dino_conversation) {
        Account? account = find_account(dino_conversation.account);
        if (account == null) return null;
        return account.find_conversation(dino_conversation);
    }

    internal Account? find_account(Dino.Entities.Account dino_account) {
        for (uint i = 0; i < accounts.get_n_items(); i++) {
            var account = (Account) accounts.get_item(i);
            if (account.dino.equals(dino_account)) return account;
        }
        return null;
    }
}

}
