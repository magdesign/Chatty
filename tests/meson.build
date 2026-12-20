if not get_option('tests') == true
  subdir_done()
endif

tests_inc = [
  top_inc,
  src_inc,
]

env = environment()
env.set('G_TEST_SRCDIR', meson.current_source_dir())
env.set('G_TEST_BUILDDIR', meson.current_build_dir())
env.set('GSETTINGS_BACKEND', 'memory')
env.set('GSETTINGS_SCHEMA_DIR', join_paths(meson.project_build_root(), 'data'))
env.set('MALLOC_CHECK_', '2')

# Those show windows and care which one is active
focus_tests = [
  'chat-page',
  'menu-touch',
  'message-bar',
]

test_items = [
  'chat',
  'clock',
  'history',
  'settings',
  'mentions',
  'menu-touch',
  'mm-account',
  'sms-uri',
  'voice-recorder',
  'pgp',
  # Skipped unless XMPP test accounts are configured, see the file
  'xmpp-live',
]

foreach item: test_items
  t = executable(
    item,
    item + '.c',
    include_directories: tests_inc,
    link_with: libchatty.get_static_lib(),
    dependencies: chatty_deps,
  )
  test(item, t, env: env, timeout: 300, is_parallel: item not in focus_tests)
endforeach

test_items_shared_lib = [
  'audio-player',
  'chat-page',
  'message-bar',
  'message-row',
  'utils',
]

foreach item: test_items_shared_lib
  t = executable(
    item,
    item + '.c',
    include_directories: tests_inc,
    link_with: libchatty.get_static_lib(),
    dependencies: libchatty_dep,
  )
  test(item, t, env: env, timeout: 300, is_parallel: item not in focus_tests)
endforeach
