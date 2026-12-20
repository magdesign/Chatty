libsrc = []
chatty_sources = []
chatty_deps = []

version_h = vcs_tag(input: 'version.h.in',
		    output: 'version.h')

src_inc += include_directories('.')
src_inc += include_directories('users')

subdir('matrix')
subdir('mm')
subdir('xmpp')

libsrc += [
  'contrib/demotaggedentry.c',
  'dialogs/chatty-chat-info.c',
  'dialogs/chatty-info-dialog.c',
  'dialogs/chatty-ma-account-details.c',
  'dialogs/chatty-ma-chat-info.c',
  'dialogs/chatty-mm-chat-info.c',
  'dialogs/chatty-new-chat-dialog.c',
  'dialogs/chatty-new-muc-dialog.c',
  'dialogs/chatty-settings-dialog.c',
  'dialogs/chatty-user-dialog.c',
  'dialogs/chatty-wrong-pw-dialog.c',
  'dialogs/chatty-xmpp-account-details.c',
  'dialogs/chatty-xmpp-chat-info.c',
  'users/chatty-account.c',
  'users/chatty-contact.c',
  'users/chatty-item.c',
  'chatty-application.c',
  'chatty-attachment.c',
  'chatty-attachments-bar.c',
  'chatty-audio-player.c',
  'chatty-avatar.c',
  'chatty-chat-list.c',
  'chatty-chat-page.c',
  'chatty-chat.c',
  'chatty-clock.c',
  'chatty-contact-list.c',
  'chatty-contact-provider.c',
  'chatty-entry.c',
  'chatty-file-item.c',
  'chatty-file.c',
  'chatty-fp-row.c',
  'chatty-history.c',
  'chatty-invite-page.c',
  'chatty-list-row.c',
  'chatty-log.c',
  'chatty-main-view.c',
  'chatty-manager.c',
  'chatty-media.c',
  'chatty-mentions.c',
  'chatty-menu-touch.c',
  'chatty-message-bar.c',
  'chatty-message-row.c',
  'chatty-message.c',
  'chatty-notification.c',
  'chatty-pgp.c',
  'chatty-phone-utils.cpp',
  'chatty-progress-button.c',
  'chatty-selectable-row.c',
  'chatty-settings.c',
  'chatty-side-bar.c',
  'chatty-utils.c',
  'chatty-verification-page.c',
  'chatty-voice-recorder.c',
  'chatty-window.c',
  version_h,
]

ui_files = files(
  'ui/chatty-chat-page.ui',
  'ui/chatty-contact-row.ui',
  'ui/chatty-dialog-join-muc.ui',
  'ui/chatty-dialog-new-chat.ui',
  'ui/chatty-dialog-wrong-pw.ui',
  'ui/chatty-fp-row.ui',
  'ui/chatty-info-dialog.ui',
  'ui/chatty-list-row.ui',
  'ui/chatty-ma-chat-info.ui',
  'ui/chatty-message-row.ui',
  'ui/chatty-mm-chat-info.ui',
  'ui/chatty-ma-user-row.ui',
  'ui/chatty-settings-dialog.ui',
  'ui/chatty-window.ui',
  'ui/chatty-xmpp-account-details.ui',
  'ui/chatty-xmpp-chat-info.ui',
)

chatty_sources += [
  'main.c',
]

libphonenumber_dep = cc.find_library('phonenumber', required: true)
libadwaita_dep = dependency('libadwaita-1', version: '>= @0@'.format(adw_version))
libgtk_dep = dependency('gtk4', version: '>= @0@'.format(gtk_version))

chatty_deps += [
  dependency('gio-2.0', version: '>= 2.78'),
  dependency('gnome-desktop-4', version: '>= 43'),
  dependency('sqlite3', version: '>=3.0.0'),
  dependency('camel-1.2'),
  dependency('libebook-contacts-1.2'),
  dependency('libebook-1.2'),
  dependency('gsettings-desktop-schemas'),
  dependency('gstreamer-1.0'),
  dependency('gtksourceview-5', version: '>= 5.4.0'),
  libspell_dep,
  libadwaita_dep,
  libgtk_dep,
  libebook_dep,
  libm_dep,
  libphonenumber_dep,
  libcmatrix_dep,
]

gtk_next_version = gtk_minor.to_int() + 1
adw_next_version = adw_minor.to_int() + 1

summary({
    'GTK matches machine version': libgtk_dep.version().version_compare('< @0@.@1@'.format(gtk_major, gtk_next_version.to_string())),
    'Libadwaita matches machine version': libadwaita_dep.version().version_compare('< @0@.@1@'.format(adw_major, adw_next_version.to_string())),
  },
  bool_yn: true,
  section: 'Versions',
)

gnome = import('gnome')

resources = gnome.compile_resources('chatty-resources',
  'chatty.gresource.xml',
  c_name: 'chatty'
)

chatty_enum_headers = files(['chatty-enums.h'])
chatty_enums = gnome.mkenums_simple('enum-types',
                                    sources: chatty_enum_headers)
generated_sources = [
  resources,
  chatty_enums,
]

libchatty = both_libraries(
  'chatty', [libsrc, generated_sources],
  include_directories: src_inc,
  dependencies: chatty_deps,
)

libchatty_dep = declare_dependency(
  sources: generated_sources,
  include_directories: src_inc,
  link_with: libchatty.get_static_lib(),
  dependencies: chatty_deps,
)

 gtk_builder_tool = find_program('gtk4-builder-tool', required: false)
 if gtk_builder_tool.found()
   preload_env = 'LD_PRELOAD=libadwaita-1.so:@0@'.format(libchatty.get_shared_lib().full_path())
   schema_backend_env = 'GSETTINGS_BACKEND=memory'
   schema_dir_env = 'GSETTINGS_SCHEMA_DIR=@0@'.format(join_paths(meson.project_build_root(), 'data'))

   foreach file: ui_files
     test('Validate @0@'.format(file.full_path()), gtk_builder_tool,
          env: [preload_env, schema_backend_env, schema_dir_env],
          args: ['validate', file],
          depends: libchatty.get_shared_lib())
   endforeach
 endif

executable('chatty', chatty_sources,
  install: true,
  dependencies: libchatty_dep,
)


if get_option('gtk_doc')

chatty_gir_sources = [ libsrc,
                       chatty_sources,
                       resources,
                    ]

chatty_gir_extra_args = [
  '--quiet',
]

chatty_gir = gnome.generate_gir(libchatty,
              sources : chatty_gir_sources,
            nsversion : '0',
            namespace : 'Chatty',
      export_packages : 'libchatty-0',
        symbol_prefix : 'chatty',
    identifier_prefix : 'Chatty',
            link_with : libchatty.get_static_lib(),
             includes : ['Gio-2.0', 'Gtk-4.0', 'Adw-1',
                         'GnomeDesktop-4.0', 'Soup-3.0'],
           extra_args : chatty_gir_extra_args,
         dependencies : libchatty_dep,
       fatal_warnings : false,
 )

endif
