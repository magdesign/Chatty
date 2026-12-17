/* chatty-dino-conversation.vala
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace ChattyDino {

/**
 * A chat with a contact or a group chat.
 */
public class Conversation : Object {
    internal weak Client client;
    internal Dino.Entities.Conversation dino;

    public weak Account account { get; private set; }

    /** The address of the contact or the group chat */
    public string jid { owned get { return dino.counterpart.bare_jid.to_string(); } }
    public string name { owned get { return Dino.get_conversation_display_name(client.stream_interactor, dino, null); } }
    public bool is_groupchat { get { return dino.type_ == Dino.Entities.Conversation.Type.GROUPCHAT; } }

    /**
     * The messages we know of, the oldest first. Items are #ChattyDinoMessage.
     * Use load_older() to get more of the history.
     */
    public GLib.ListStore messages { get; private set; default = new GLib.ListStore(typeof(Message)); }
    /** Whether load_older() can't load anything anymore */
    public bool history_complete { get; private set; default = false; }

    /**
     * Emitted when the last message of the conversation deserves a
     * notification.
     */
    public signal void message_notification();
    /** Emitted when the notifications of the conversation are outdated. */
    public signal void withdraw_notification();

    public int unread_count { get; private set; default = 0; }
    /** Whether the contact is typing. Always false for group chats. */
    public bool counterpart_typing { get; private set; default = false; }

    /**
     * Whether messages are sent end-to-end encrypted with OMEMO.
     * It can't be turned on if !can_encrypt.
     */
    public bool encrypted {
        get { return dino.encryption == Dino.Entities.Encryption.OMEMO; }
        set {
            if (value == encrypted) return;
            if (value && !can_encrypt) return;
            dino.encryption = value ? Dino.Entities.Encryption.OMEMO : Dino.Entities.Encryption.NONE;
        }
    }

    /**
     * Group chats can only be encrypted if they are private, as the
     * addresses of all members have to be known.
     */
    public bool can_encrypt {
        get {
            if (!is_groupchat) return true;
            return client.stream_interactor.get_module(Dino.MucManager.IDENTITY).is_private_room(dino.account, dino.counterpart);
        }
    }

    internal Conversation(Client client, Account account, Dino.Entities.Conversation dino) {
        this.client = client;
        this.account = account;
        this.dino = dino;

        /* Have the latest message at hand, the chat list shows it */
        load_older(1);
        update_unread();
    }

    private Message? wrap(Dino.ContentItem item) {
        var message_item = item as Dino.MessageItem;
        if (message_item != null) {
            return new Message.from_message_item(client.stream_interactor, message_item);
        }
        var file_item = item as Dino.FileItem;
        if (file_item != null) {
            return new Message.from_file_item(client, file_item);
        }
        /* Calls and groups of files aren't handled */
        return null;
    }

    /**
     * Load up to @count messages that are older than the ones in `messages`.
     */
    public void load_older(int count) {
        if (history_complete || count <= 0) return;

        var store = client.stream_interactor.get_module(Dino.ContentItemStore.IDENTITY);
        Gee.List<Dino.ContentItem> items;

        if (messages.get_n_items() == 0) {
            items = store.get_n_latest(dino, count);
        } else {
            var oldest = (Message) messages.get_item(0);
            items = store.get_before(dino, oldest.item, count);
        }

        if (items.size < count) history_complete = true;

        Object[] loaded = {};
        foreach (Dino.ContentItem item in items) {
            Message? message = wrap(item);
            if (message != null) loaded += message;
        }
        if (loaded.length > 0) messages.splice(0, 0, loaded);
        update_editable();
    }

    internal void on_new_item(Dino.ContentItem item) {
        uint n_items = messages.get_n_items();

        /* Items older than what's loaded are found by load_older() */
        if (n_items > 0 && !history_complete) {
            var oldest = (Message) messages.get_item(0);
            if (item.compare(oldest.item) < 0) return;
        }

        uint position = n_items;
        while (position > 0) {
            var other = (Message) messages.get_item(position - 1);
            if (other.item.id == item.id) return;
            if (other.item.compare(item) < 0) break;
            position--;
        }

        Message? message = wrap(item);
        if (message != null) messages.insert(position, message);

        update_unread();
        update_editable();
    }

    /* A message was corrected, by its sender or from here */
    internal void on_correction(Dino.MessageItem item) {
        for (uint i = messages.get_n_items(); i > 0; i--) {
            var message = (Message) messages.get_item(i - 1);
            if (message.item.id == item.id && !message.is_file) {
                message.replace_item(item);
                break;
            }
        }
        update_editable();
    }

    private weak Message? editable;

    /*
     * Only the last message sent from here can be corrected, which is what
     * XEP-0308 asks for and what libdino allows. So it's the newest sent
     * message or none.
     */
    internal void update_editable() {
        Message? candidate = null;

        for (uint i = messages.get_n_items(); i > 0; i--) {
            var message = (Message) messages.get_item(i - 1);
            if (!message.outgoing) continue;

            if (!message.is_file && message.dino_message != null && message.state != MessageState.FAILED &&
                client.stream_interactor.get_module(Dino.MessageCorrection.IDENTITY).is_own_correction_allowed(dino, message.dino_message)) {
                candidate = message;
            }
            break;
        }

        if (editable != null && editable != candidate) editable.can_edit = false;
        if (candidate != null && !candidate.can_edit) candidate.can_edit = true;
        editable = candidate;
    }

    /* The server or the recipient's server refused a message we sent */
    internal void on_delivery_error(Dino.Entities.Message dino_message, string text) {
        for (uint i = messages.get_n_items(); i > 0; i--) {
            var message = (Message) messages.get_item(i - 1);
            if (message.dino_message_id == dino_message.id) {
                message.set_delivery_error(text);
                return;
            }
        }
    }

    internal void update_unread() {
        int count = client.stream_interactor.get_module(Dino.ChatInteraction.IDENTITY).get_num_unread(dino);
        if (count != unread_count) unread_count = count;
    }

    internal void on_chat_state(string chat_state) {
        if (is_groupchat) return;

        bool typing = chat_state == Xmpp.Xep.ChatStateNotifications.STATE_COMPOSING;
        if (typing != counterpart_typing) counterpart_typing = typing;
    }

    /**
     * The user has seen all messages: reset the unread count and tell the
     * contact (if sending read receipts is enabled).
     */
    public void mark_read() {
        var stream_interactor = client.stream_interactor;

        Dino.ContentItem? latest = stream_interactor.get_module(Dino.ContentItemStore.IDENTITY).get_latest(dino);
        if (latest != null && dino.read_up_to_item != latest.id) {
            dino.read_up_to_item = latest.id;
        }

        Dino.Entities.Message? last = stream_interactor.get_module(Dino.MessageStorage.IDENTITY).get_last_message(dino);
        if (last != null &&
                last.direction == Dino.Entities.Message.DIRECTION_RECEIVED &&
                last.id != dino.read_up_to_message_id) {
            stream_interactor.get_module(Dino.ChatInteraction.IDENTITY).send_and_mark_message_displayed.begin(dino, last);
        }

        update_unread();
    }

    /**
     * Send @text. libdino stores the message and sends it now or when the
     * account is online again.
     *
     * In an encrypted conversation nothing is sent and an error is thrown if
     * a recipient can't receive OMEMO encrypted messages. Sending in plain
     * text instead is up to the user: by turning encryption off.
     */
    public async void send_text(string text) throws Error {
        if (text.length == 0) return;

        yield check_can_encrypt();

        Dino.send_message(dino, text, 0, null, new Gee.ArrayList<Xmpp.Xep.MessageMarkup.Span>());
    }

    /**
     * Replace the text of the sent message @message with @text, for the
     * user and for everybody in the conversation. The message has to be
     * one with can_edit set. The new text is encrypted like a new message.
     */
    public async void edit_text(Message message, string text) throws Error {
        if (text.strip().length == 0) {
            throw new IOError.INVALID_ARGUMENT(_("A message can't be empty"));
        }

        yield check_can_encrypt();

        /* Things may have changed while looking for keys */
        update_editable();
        Dino.Entities.Message? dino_message = message.dino_message;
        if (!message.can_edit || dino_message == null) {
            throw new IOError.NOT_SUPPORTED(_("Only the last message you sent from this device can be edited"));
        }
        if (message.body == text) return;

        Dino.send_message(dino, text, dino_message.quoted_item_id, dino_message, new Gee.ArrayList<Xmpp.Xep.MessageMarkup.Span>());
    }

    /* In an encrypted conversation, throw if a recipient can't decrypt */
    private async void check_can_encrypt() throws Error {
        if (!encrypted) return;

        var omemo_manager = client.stream_interactor.get_module(Dino.Plugins.Omemo.Manager.IDENTITY);
        if (yield omemo_manager.ensure_get_keys_for_conversation(dino)) return;

        if (is_groupchat) {
            throw new IOError.NOT_SUPPORTED(_("A member of the group chat can't receive encrypted messages. Turn off encryption in the chat details to send unencrypted messages."));
        }
        /* TRANSLATORS: %s is the name of a contact */
        throw new IOError.NOT_SUPPORTED(_("%s can't receive encrypted messages. Turn off encryption in the chat details to send unencrypted messages.").printf(name));
    }

    /**
     * Send @file. Like text it's encrypted if the conversation is, and
     * refused if a recipient can't decrypt it. The file shows up in
     * `messages`, its state tells whether the upload worked.
     */
    public async void send_file(File file) throws Error {
        yield check_can_encrypt();

        var file_manager = client.stream_interactor.get_module(Dino.FileManager.IDENTITY);
        if (!(yield file_manager.is_upload_available(dino))) {
            throw new IOError.NOT_SUPPORTED(_("The server of your account doesn't allow sending files"));
        }

        /* Returns when the upload is done, which nobody has to wait for */
        file_manager.send_file.begin(file, dino);
    }

    /**
     * Tell the contact whether the user is typing (if sending typing
     * notifications is enabled).
     */
    public void set_typing(bool typing) {
        var chat_interaction = client.stream_interactor.get_module(Dino.ChatInteraction.IDENTITY);
        if (typing) {
            chat_interaction.on_message_entered(dino);
        } else {
            chat_interaction.on_message_cleared(dino);
        }
    }

    /**
     * Remove the conversation from the list. Group chats are left. The
     * history is kept.
     */
    public void close() {
        client.stream_interactor.get_module(Dino.ConversationManager.IDENTITY).close_conversation(dino);
    }
}

}
