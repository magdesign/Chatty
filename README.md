# Chatty

This is the projects of the "Chats" application:
A simple to use messaging app for 1:1 communication and small groups supporting
SMS/MMS using [ModemManager] and [mmsd-tng], matrix via [libcmatrix] and XMPP
via [libdino].

XMPP chats are end-to-end encrypted with OMEMO by default.

![Playing a voice message, and recording one](data/screenshots/voice-messages.png)

## Voice messages

XMPP and Matrix chats can send and play voice messages:

- Tap the microphone next to the text field to start recording. It's
  there as long as no text is entered.
- Then send the recording with the button on the right, or delete it with
  the one on the left. If the chat is encrypted, so is the recording.
- Recording stops by itself when you leave the chat or when another window
  comes to the front, for example for a call. You can still send what was
  recorded until then.
- Voice messages and other sounds play in the chat. Drag the slider to
  change the position.

They are recorded as Opus in Ogg, about 190 kB per minute. Matrix clients
show them as voice messages, XMPP clients get them as a sound file.
Recording needs the "base" and "good" plugins of GStreamer
(`gstreamer1.0-plugins-base` and `gstreamer1.0-plugins-good` on Debian,
`gstreamer1-plugins-base` and `gstreamer1-plugins-good` on Fedora).

## Build and install

### Getting the source

```sh
git clone https://gitlab.gnome.org/World/Chatty
cd Chatty/
```

### Install dependencies

On a Debian based system run

``` bash
    sudo apt-get -y install build-essential
    sudo apt-get -y build-dep .
```

For an explicit list of dependencies check the Build-Depends entry in the
[debian/control](https://gitlab.gnome.org/World/Chatty/blob/main/debian/control#5)
file.

Plugins are optional and can often be installed from your distribution sources.
Installation from source is required only if you want to debug the plugin itself,
or you have any reason to do so.

### Build and install mmsd-tng (Optional)
mmsd-tng provides MMS support.  On Debian and derivatives you
can install `mmsd-tng` package.

To build from source see [mmsd-tng](https://gitlab.com/kop316/mmsd)

This can be skipped if MMS is not needed.

### Build Chatty
``` bash
meson setup build # From chatty source directory
meson compile -C build
```

### Fedora Silverblue and other image based Fedora systems (aarch64 phones)

On Fedora Silverblue, Kinoite, the bootc images for phones and the like,
`/usr` is read-only and there's no compiler. Build in a toolbox and
either install into your home directory, or make a package and put that
into the image. This is how it's built for the OnePlus 6 and the Poco F1
(Fedora 45, aarch64); nothing in it is specific to the architecture.

libdino and libcmatrix are built into Chats from `subprojects/`, with the
patches in `subprojects/packagefiles/`. meson fetches both, so the first
`meson setup` needs network access.

``` bash
toolbox create build
toolbox enter build

# inside the toolbox
sudo dnf -y install dnf5-plugins meson ninja-build gcc gcc-c++ vala git patch
sudo dnf -y builddep chatty
sudo dnf -y install 'pkgconfig(gee-0.8)' 'pkgconfig(glycin-2)' \
     'pkgconfig(gnutls)' 'pkgconfig(icu-uc)' 'pkgconfig(libomemo-c)' \
     'pkgconfig(libsrtp2)' 'pkgconfig(nice)' 'pkgconfig(libsecret-1)' \
     'pkgconfig(camel-1.2)'
# libomemo-c wants to be linked with protobuf-c, but Fedora 45 has the
# link for the linker only in a package that pulls in an old protobuf,
# which libphonenumber can't be built with
sudo ln -s libprotobuf-c.so.1 /usr/lib64/libprotobuf-c.so

git clone https://github.com/magdesign/Chatty
cd Chatty
# A release build: a debug build fails to link against Fedora's
# libphonenumber (undefined references to abseil)
meson setup _build --prefix=$HOME/.local/chatty --buildtype=release \
      -Db_ndebug=true -Dtests=false
meson compile -C _build
```

**Into your home directory**, to try it without touching the system:

``` bash
# still inside the toolbox. The last file is a systemd unit that meson
# wants in /usr: that fails, and isn't needed to run Chats.
meson install -C _build || true
glib-compile-schemas ~/.local/chatty/share/glib-2.0/schemas
# The system doesn't have libomemo-c, the toolbox does
mkdir -p ~/.local/chatty/lib64
cp -a /usr/lib64/libomemo-c.so.0* ~/.local/chatty/lib64/
exit

# on the system itself
P=$HOME/.local/chatty
GSETTINGS_SCHEMA_DIR=$P/share/glib-2.0/schemas \
XDG_DATA_DIRS=$P/share:/usr/local/share:/usr/share \
LD_LIBRARY_PATH=$P/lib64 $P/bin/chatty
```

Quit the Chats of the system first (`chatty --quit`, or `pkill -x chatty`):
only one can run, and both use the same data in `~/.local/share/chatty`
and `~/.purple`.

**As a package**, to replace the Chats of the system: `chatty.spec` and
the scripts to build it in a container are in the `chatty/` folder of
[magi](https://codeberg.org/magdesign/magi). On a running system the
result is installed with

``` bash
sudo rpm-ostree override replace chatty-*.rpm   # then reboot
```

and for an image it's installed with `dnf` in the Containerfile like any
other package: its version is higher than the one of Fedora's `chatty`,
so it replaces that.

## Running from the source tree
To run Chatty from source tree (without installing) do:

``` bash
build/run
# or
build/run -vvvv # To run with (verbose) logs
# or to start Chatty under `gdb`
CHATTY_GDB=1 build/run -vv
```

## Backup and Restore

Chatty stores data in the following locations:
- `~/.purple` - chat history
- `~/.purple/chatty/db/chatty-history.db` - SMS and MMS chat history
- `~/.purple/chatty/db/matrix.db` - Matrix chat history and related data
- `~/.local/share/chatty/` - Downloaded files and avatars are stored here
- `~/.cache/chatty/voice/` - Recorded voice messages, deleted at the next start
- `~/.local/share/chatty/xmpp/` - XMPP accounts, chat history and OMEMO keys
- `~/.cache/chatty` - Cached data and temporary files are stored here

Also, Matrix account secrets and XMPP passwords are stored with `libsecret`,
those details can be retrieved using `GNOME Passwords`.

To backup, simply copy all of these locations. To restore, place all of the
contents back in those respective folders.

If you want to modify/delete any of the above data, you should first close
all running instance of chatty by running `killall chatty` multiple times
until it says `chatty: no process found`.

## Debugging

If you want to debug chatty, you should first close all running instance
of chatty by running `killall chatty` multiple times until it says
`chatty: no process found`.

To run chatty with verbose logs, you can run `chatty -vvvv`
(or `./run -vvvv` from the build directory). In case of crashes,
a `gdb` log is printed if `gdb` debugger is present on the system.

Please note that if you remove `~/.purple/chatty/db/matrix.db`,
your matrix account token will be renewed, resulting in your
account been seen as a new device for others.

To get better logs,
you should use debug symbols for chatty and related libraries.
You can do this either by setting `DEBUGINFOD_URLS=https://debuginfod.debian.net`
(adjust URL for your distribution)
which should result in `gdb` prompting you to download the symbols **or**
on Debian and derivates, [enable debug repo][0] and run:

```sh
sudo apt-get install chatty-dbgsym libglib2.0-0-dbgsym libgtk-4-1-dbgsym libsoup-3.0-0-dbgsym
```

See [GLib][1] and [Gtk][2] documentations to know more debugging details
related to `GLib` and `Gtk`.

## Translations

You can contribute translations via [GNOME Damned Lies](https://l10n.gnome.org/module/chatty/).

## Guidelines for Maintainers

We follow [Phosh's Guidelines for Maintainers](https://dev.phosh.mobi/docs/maintainers/)

### Experimental Features

Sometimes things are hidden behind experiemental features. Do not enable
unless you know what you are doing! To activate:
```bash
gsettings set sm.puri.Chatty experimental-features true
```

# Getting in Touch

* Issue tracker: https://gitlab.gnome.org/World/Chatty/issues
* Matrix: https://matrix.to/#/#chatty:phosh.mobi

[ModemManager]: https://modemmanager.org/
[mmsd-tng]: https://gitlab.com/kop316/mmsd
[libcmatrix]: https://gitlab.gnome.org/guidog/libcmatrix
[libdino]: https://github.com/dino/dino
