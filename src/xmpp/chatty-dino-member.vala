/* chatty-dino-member.vala
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace ChattyDino {

/**
 * Somebody who is in a group chat right now.
 */
public class Member : Object {
    /** The address within the group chat: room@server/name */
    public string jid { get; private set; }
    /** The name used in the group chat */
    public string name { get; private set; }
    /** The address of the person, if the group chat tells */
    public string? real_jid { get; private set; }
    /** Whether it's the user */
    public bool is_self { get; private set; }

    internal Member(string jid, string name, string? real_jid, bool is_self) {
        this.jid = jid;
        this.name = name;
        this.real_jid = real_jid;
        this.is_self = is_self;
    }
}

}
