project(
  'chatty', 'c', 'cpp', 'vala',
  version: '1.0.0-magi',
  meson_version: '>= 1.4.0',
)

i18n = import('i18n')
gnome = import('gnome')
cc = meson.get_compiler('c')

top_inc = include_directories('.')
src_inc = []

gtk_version = '4.12'
gtk_version_arr = gtk_version.split('.')
gtk_major = gtk_version_arr[0]
gtk_minor = gtk_version_arr[1]

adw_version = '1.5'
adw_version_arr = adw_version.split('.')
adw_major = adw_version_arr[0]
adw_minor = adw_version_arr[1]

libspell_dep = dependency('libspelling-1', required: false)

app_id = 'sm.puri.Chatty'
if get_option('profile') == 'devel'
  app_id = app_id + '.Devel'
endif

config_h = configuration_data()
config_h.set('LIBSPELL_ENABLED', libspell_dep.found())
config_h.set_quoted('GETTEXT_PACKAGE', 'purism-chatty')
config_h.set_quoted('LOCALEDIR', join_paths(get_option('prefix'), get_option('localedir')))
config_h.set_quoted('PACKAGE_NAME', meson.project_name())
config_h.set_quoted('PACKAGE_VERSION', meson.project_version())
config_h.set_quoted('BUILD_DIR', meson.current_build_dir())
config_h.set_quoted('SOURCE_DIR', meson.current_source_dir())
config_h.set_quoted('CHATTY_APP_ID', app_id)

configure_file(
  output: 'config.h',
  configuration: config_h,
)
add_project_arguments([
  '-I' + meson.project_build_root(),
  '-DHAVE_CONFIG_H',
  '-DG_LOG_USE_STRUCTURED',
  '-DGDK_VERSION_MIN_REQUIRED=GDK_VERSION_@0@_@1@'.format(gtk_major, gtk_minor),
  '-DGDK_VERSION_MAX_ALLOWED=GDK_VERSION_@0@_@1@'.format(gtk_major, gtk_minor),
  '-DADW_VERSION_MIN_REQUIRED=ADW_VERSION_@0@_@1@'.format(adw_major, adw_minor),
  '-DADW_VERSION_MAX_ALLOWED=ADW_VERSION_@0@_@1@'.format(adw_major, adw_minor),

], language: 'c')

global_c_args = []
test_c_args = [
  '-Wcast-align',
  '-Wdate-time',
  '-Wdeclaration-after-statement',
  ['-Werror=format-security', '-Werror=-format-nonliteral'],
  '-Wendif-labels',
  '-Werror=incompatible-pointer-types',
  '-Werror=missing-declarations',
  '-Werror=overflow',
  '-Werror=return-type',
  '-Werror=shift-count-overflow',
  '-Werror=shift-overflow=1',
  '-Werror=implicit-fallthrough=3',
  '-Wfloat-equal',
  '-Wformat-nonliteral',
  '-Wformat-security',
  '-Winit-self',
  '-Wmaybe-uninitialized',
  '-Wmissing-field-initializers',
  '-Wmissing-include-dirs',
  '-Wmissing-noreturn',
  '-Wnested-externs',
  '-Wno-missing-field-initializers',
  '-Wno-sign-compare',
  '-Wno-strict-aliasing',
  '-Wno-unused-parameter',
  '-Wold-style-definition',
  '-Wpointer-arith',
  '-Wredundant-decls',
  '-Wshadow',
  '-Wstrict-prototypes',
  '-Wswitch-default',
  '-Wswitch-enum',
  '-Wtype-limits',
  '-Wundef',
  '-Wunused-function',
]
if get_option('buildtype') != 'plain'
  test_c_args += '-fstack-protector-strong'
endif

foreach arg: test_c_args
  if cc.has_multi_arguments(arg)
    global_c_args += arg
  endif
endforeach
add_project_arguments(
  global_c_args,
  language: 'c'
)

run_data = configuration_data()
run_data.set('ABS_BUILDDIR', meson.current_build_dir())
run_data.set('ABS_SRCDIR', meson.current_source_dir())
configure_file(
  input: 'run.in',
  output: 'run',
  configuration: run_data)

libebook_dep = dependency('libebook-contacts-1.2')
libm_dep = cc.find_library('m')

# Key verification needs fixes libcmatrix 0.1.0 doesn't have, see
# subprojects/libcmatrix.wrap. Until they are in a release, the patched
# version is built into Chatty even if the system has a libcmatrix.
libcmatrix_proj = subproject('libcmatrix',
  default_options: [
    'build-examples=false',
    'gtk_doc=false',
  ])
libcmatrix_dep = libcmatrix_proj.get_variable('libcmatrix_dep')

# libdino has no stable API and can't be used as is by other applications,
# so a known good version is built into Chatty. Only the libraries are built.
dino_proj = subproject('dino',
  default_options: [
    'default_library=static',
    'gui=false',
    'omemo=enabled',
    'openpgp=disabled',
    'rtp=disabled',
    'voice-processing=disabled',
    'plugin-notification-sound=disabled',
  ])
libdino_dep = dino_proj.get_variable('dep_dino')
libxmpp_vala_dep = dino_proj.get_variable('dep_xmpp_vala')

subdir('completion')
subdir('data')
subdir('help')
subdir('src')
subdir('tests')
subdir('po')
subdir('docs')

system = target_machine.system()
if system == 'linux'
  system = 'GNU/Linux'
endif

summary({'Target': system,
         'Target arch': target_machine.cpu(),
         'Compiler': cc.get_id(),
         'Version': cc.version(),
         'Linker': cc.get_linker_id(),
        },
        bool_yn: true,
        section: 'Toolchain')

summary({'Build type': get_option('buildtype'),
         'libspelling': libspell_dep.found(),
         'Documentation:': get_option('gtk_doc'),
        },
        bool_yn: true,
        section: 'Configuration')

gnome.post_install(
  glib_compile_schemas: true,
  gtk_update_icon_cache: true,
)
