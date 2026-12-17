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

/**
 * A text message of a conversation.
 */
public class Message : Object {
    internal Dino.ContentItem item;

    /** Unique within the conversation */
    public string uid { owned get { return item.id.to_string(); } }
    public string body { get; private set; default = ""; }
    /** Seconds since the Unix epoch */
    public int64 time { get { return item.time.to_unix(); } }
    public bool outgoing { get; private set; }
    public bool encrypted { get { return item.encryption != Dino.Entities.Encryption.NONE; } }
    public MessageState state { get; private set; }
    /** The address of the sender, in group chats the one of the occupant */
    public string sender { owned get { return item.jid.to_string(); } }
    /** What to show as name of the sender */
    public string sender_name { get; private set; default = ""; }

    /* Messages are only created from libdino's content items */
    private Message() {
    }

    internal Message.from_message_item(Dino.StreamInteractor stream_interactor, Dino.MessageItem message_item) {
        this.item = message_item;

        string? text = Dino.message_body_without_reply_fallback(message_item.message);
        this.body = text ?? "";
        this.outgoing = message_item.message.direction == Dino.Entities.Message.DIRECTION_SENT;
        this.sender_name = Dino.get_participant_display_name(stream_interactor, message_item.conversation, message_item.jid);

        update_state();
        message_item.notify["mark"].connect(update_state);
    }

    private void update_state() {
        MessageState new_state;

        if (!outgoing) {
            new_state = MessageState.RECEIVED;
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

        if (new_state != state) state = new_state;
    }
}

}
