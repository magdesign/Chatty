/* chatty-dino-message.vala
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace ChattyDino {

public enum MessageState {
    RECEIVED,
    SENDING,
    SENT,
    DELIVERED,
    READ,
    FAILED
}

public enum FileState {
    /* The message is no file */
    NONE,
    /* A received file that has to be downloaded with download_file() */
    PENDING,
    TRANSFERRING,
    COMPLETE,
    FAILED
}

/**
 * A text message or a file of a conversation.
 */
public class Message : Object {
    internal Dino.ContentItem item;
    private weak Client? client;
    private Dino.Entities.FileTransfer? file_transfer;
    private Dino.StreamInteractor? stream_interactor;

    /** Unique within the conversation */
    public string uid { owned get { return item.id.to_string(); } }
    public string body { get; private set; default = ""; }
    /** Seconds since the Unix epoch */
    public int64 time { get { return item.time.to_unix(); } }
    public bool outgoing { get; private set; }
    public bool encrypted { get { return item.encryption != Dino.Entities.Encryption.NONE; } }
    public MessageState state { get; private set; }
    /**
     * Why sending failed, as far as it's known: what the server answered
     * or why a file couldn't be uploaded. Only set if state is FAILED.
     */
    public string? error_text { get; private set; }
    /** Whether the message was deleted: by its sender, or by a moderator of the group chat */
    public bool deleted { get; private set; }
    /**
     * Whether the user can delete the message for everybody with
     * Conversation.delete_message(): the messages the user sent to a
     * contact, and any message of a group chat the user moderates.
     */
    public bool can_delete {
        get {
            var message_item = item as Dino.MessageItem;
            if (deleted || message_item == null || stream_interactor == null) return false;
            if (outgoing && (state == MessageState.SENDING || state == MessageState.FAILED)) return false;

            var deletion = stream_interactor.get_module(Dino.MessageDeletion.IDENTITY);
            return deletion.is_deletable(message_item.conversation, message_item) &&
                    deletion.can_delete_for_everyone(message_item.conversation, message_item);
        }
    }
    /** Whether the sender changed the text after sending */
    public bool edited { get; private set; }
    /**
     * Whether the user can change the text with Conversation.edit_text().
     * Like in Dino that's the last message sent from this device.
     */
    public bool can_edit { get; internal set; }
    /** The address of the sender, in group chats the one of the occupant */
    public string sender { owned get { return item.jid.to_string(); } }
    /** What to show as name of the sender */
    public string sender_name { get; private set; default = ""; }

    public bool is_file { get { return file_transfer != null; } }
    public FileState file_state { get; private set; default = FileState.NONE; }
    public string? file_name { get { return file_transfer != null ? file_transfer.file_name : null; } }
    public string? file_mime_type {
        owned get {
            if (file_transfer == null || file_transfer.content_type == null) return null;
            return file_transfer.content_type.get_mime_type();
        }
    }
    /** The size in bytes or -1 if it's not known */
    public int64 file_size { get { return file_transfer != null ? file_transfer.size : -1; } }
    public int file_width { get { return file_transfer != null ? file_transfer.width : -1; } }
    public int file_height { get { return file_transfer != null ? file_transfer.height : -1; } }
    /**
     * Where the file is stored locally. It's there once file_state is
     * COMPLETE, for sent files right away.
     */
    public string? file_path {
        owned get {
            if (file_transfer == null) return null;
            File? file = file_transfer.get_file();
            return file != null ? file.get_path() : null;
        }
    }

    /* Messages are only created from libdino's content items */
    private Message() {
    }

    internal Message.from_message_item(Dino.StreamInteractor stream_interactor, Dino.MessageItem message_item) {
        this.item = message_item;
        this.stream_interactor = stream_interactor;

        string? text = Dino.message_body_without_reply_fallback(message_item.message);
        this.body = text ?? "";
        /* libdino keeps deleted messages, without their text */
        this.deleted = message_item.message.body == "";
        this.outgoing = message_item.message.direction == Dino.Entities.Message.DIRECTION_SENT;
        this.sender_name = Dino.get_participant_display_name(stream_interactor, message_item.conversation, message_item.jid);

        this.edited = message_item.message.edit_to != null;

        update_state();
        message_item.notify["mark"].connect(update_state);
    }

    /* The message got corrected: @new_item is the same item with another message */
    internal void replace_item(Dino.MessageItem new_item) {
        item.notify["mark"].disconnect(update_state);
        item = new_item;

        string? text = Dino.message_body_without_reply_fallback(new_item.message);
        body = text ?? "";
        edited = true;
        error_text = null;

        update_state();
        new_item.notify["mark"].connect(update_state);
    }

    /* libdino removed the text already */
    internal void mark_deleted() {
        if (deleted) return;

        body = "";
        can_edit = false;
        deleted = true;
        notify_property("can-delete");
    }

    internal Dino.Entities.Message? dino_message {
        get {
            var message_item = item as Dino.MessageItem;
            return message_item != null ? message_item.message : null;
        }
    }

    internal Message.from_file_item(Client client, Dino.FileItem file_item) {
        this.item = file_item;
        this.client = client;
        this.file_transfer = file_item.file_transfer;

        this.outgoing = file_transfer.direction == Dino.Entities.FileTransfer.DIRECTION_SENT;
        this.sender_name = Dino.get_participant_display_name(client.stream_interactor, file_item.conversation, file_item.jid);

        update_state();
        update_file_state();
        file_item.notify["mark"].connect(update_state);
        file_transfer.notify["state"].connect(update_file_state);
        file_transfer.notify["path"].connect(() => notify_property("file-path"));
    }

    /**
     * Download a received file whose file_state is PENDING or FAILED.
     * libdino downloads small files of contacts on its own.
     */
    public void download_file() {
        if (file_transfer == null || client == null || outgoing) return;
        if (file_state != FileState.PENDING && file_state != FileState.FAILED) return;

        client.stream_interactor.get_module(Dino.FileManager.IDENTITY).download_file.begin(file_transfer);
    }

    private void update_file_state() {
        FileState new_state;

        switch (file_transfer.state) {
            case Dino.Entities.FileTransfer.State.COMPLETE:
                new_state = FileState.COMPLETE;
                break;
            case Dino.Entities.FileTransfer.State.IN_PROGRESS:
                new_state = FileState.TRANSFERRING;
                break;
            case Dino.Entities.FileTransfer.State.FAILED:
                new_state = FileState.FAILED;
                break;
            default:
                new_state = FileState.PENDING;
                break;
        }

        if (new_state == FileState.FAILED && outgoing && file_transfer.error_text != null) {
            error_text = file_transfer.error_text;
        }
        if (new_state != file_state) file_state = new_state;
        /* A file that couldn't be uploaded wasn't sent */
        if (outgoing) update_state();
    }

    /* The id libdino has for the message, -1 for files */
    internal int dino_message_id {
        get {
            var message_item = item as Dino.MessageItem;
            return message_item != null ? message_item.message.id : -1;
        }
    }

    internal void set_delivery_error(string text) {
        error_text = text;
        update_state();
    }

    private void update_state() {
        MessageState new_state;

        if (!outgoing) {
            new_state = MessageState.RECEIVED;
        } else if (file_transfer != null && file_transfer.state == Dino.Entities.FileTransfer.State.FAILED) {
            new_state = MessageState.FAILED;
        } else if (file_transfer != null && file_transfer.state != Dino.Entities.FileTransfer.State.COMPLETE) {
            new_state = MessageState.SENDING;
        } else {
            switch (item.mark) {
                case Dino.Entities.Message.Marked.UNSENT:
                case Dino.Entities.Message.Marked.SENDING:
                    new_state = MessageState.SENDING;
                    break;
                case Dino.Entities.Message.Marked.RECEIVED:
                    new_state = MessageState.DELIVERED;
                    break;
                case Dino.Entities.Message.Marked.READ:
                case Dino.Entities.Message.Marked.ACKNOWLEDGED:
                    new_state = MessageState.READ;
                    break;
                case Dino.Entities.Message.Marked.WONTSEND:
                case Dino.Entities.Message.Marked.ERROR:
                    new_state = MessageState.FAILED;
                    break;
                default:
                    new_state = MessageState.SENT;
                    break;
            }
        }

        if (new_state != state) {
            state = new_state;
            notify_property("can-delete");
        }
    }
}

}
