src_inc += include_directories('.')

# The glue between libdino and Chatty.  libdino is written in Vala and has
# no stable C API, so the code that talks to it is Vala too.  It exposes a
# small GObject API to the rest of Chatty.
chatty_dino_deps = [
  dependency('gee-0.8'),
  dependency('gio-2.0'),
  dependency('glycin-2'),
  dependency('gmodule-2.0'),
  dependency('gtk4'),
  dependency('libadwaita-1'),
  dependency('libomemo-c'),
  dependency('libsecret-1'),
  dependency('libsoup-3.0'),
  dependency('sqlite3'),
  libdino_dep,
  libxmpp_vala_dep,
]

libchatty_dino = static_library(
  'chatty-dino',
  files([
    'chatty-dino-account.vala',
    'chatty-dino-application.vala',
    'chatty-dino-client.vala',
    'chatty-dino-contact.vala',
    'chatty-dino-conversation.vala',
    'chatty-dino-member.vala',
    'chatty-dino-message.vala',
    'chatty-dino-notifier.vala',
    'chatty-dino-omemo.vala',
    'chatty-dino-secrets.vala',
  ]),
  vala_header: 'chatty-dino.h',
  vala_vapi: 'chatty-dino.vapi',
  vala_args: [
    # libdino's API uses libomemo-c which has no system wide Vala bindings
    '--vapidir', libdino_dep.get_variable('vapidir'),
    '--pkg', 'libomemo-c',
  ],
  # We don't control the C code valac generates
  c_args: [
    '-w',
    '-DG_LOG_DOMAIN="chatty-dino"',
    '-DGETTEXT_PACKAGE="purism-chatty"',
  ],
  dependencies: chatty_dino_deps,
)

chatty_deps += declare_dependency(
  link_with: libchatty_dino,
  include_directories: include_directories('.'),
  dependencies: chatty_dino_deps,
)

libsrc += files([
  'chatty-xmpp.c',
  'chatty-xmpp-account.c',
  'chatty-xmpp-buddy.c',
  'chatty-xmpp-chat.c',
])
