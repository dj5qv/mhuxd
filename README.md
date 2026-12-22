# mhuxd MicroHam Keyer Device Router
(C) 2012-2026 Matthias Moeller, DJ5QV


![Mhuxd daemon summary](images/mhuxd_daemon_summary.png)

## New in v0.90

- Web UI migrated to a JS/Svelte based version. New UI is served under http://localhost:5052. The old ClearSilver based UI
  has been removed.

- Rest-API interface, used by the Web-UI to interact with mhuxd.

- Internal Clearsilver/HDF based configuration management migrated to JSON. Clearsilver still included for backward compatibility with
  the old config file. If mhuxd doesn't find a json format config file, it will attempt to load the hdf config and migrate it to json.
  (mhuxd-state.hdf -> mhuxd-state.json)

- Websocket interface, providing status changes.

- Native rig mode sync (Icom, Kenwood, Elecraft, Yaesu, Flex/ANAN): mhuxd reads the CAT traffic of the
  applications using the keyer's CAT port and keeps keyer mode and frequency in sync with the radio.
  Previously the keyer had to poll the radio on its own to keep its status up to date, which can
  interfere with applications like WSJT-X. If the applications don't send the required CAT commands,
  mhuxd sends its own queries.

- Several applications can share the radio, each on a port of its
  own: mhuxd lets them take turns and sends each answer to the application that asked. With a
  CAT monitor for troubleshooting.

- Can optionally manage rigctld: when the keyer comes online, mhuxd starts rigctld, and stops it
  when the keyer goes offline. This can also be used for rig mode sync, if the native rig mode sync
  above doesn't work for your rig.

- PTT is tracked per application: if an application closes its port or its TCP connection
  drops while it holds PTT, mhuxd releases PTT.

- Keyers can be given custom names, and keyers no longer in use can be removed from the configuration.

- Virtual serial ports get a symlink in /dev/serial/by-id/, so applications list them in their
  port selection.

- micro KEYER, CW KEYER and DIGI KEYER (first generation): keyer settings and PTT options now
  match microHAM's router.

- WebUI and TCP connector support IPv6 now.

---

## ABOUT

**Homepage:** [http://mhuxd.dj5qv.de](http://mhuxd.dj5qv.de)

Mhuxd is a device router for microHam keyers for the Linux operating system. Supported microHam keyers are:

- micro KEYER
- micro KEYER II
- micro KEYER III
- DIGI KEYER
- DIGI KEYER II
- MK2R & MK2R+
- CW KEYER
- Experimental: Station Master (DeLuxe)

mhuxd provides a web interface for configuration. It allows performing keyer configuration changes, including Winkey configuration. Once mhuxd is running, the web interfaces can be accessed at:

[http://localhost:5052](http://localhost:5052)

This can be changed by the `-w` option.

Similar to the microHam device router, mhuxd can create virtual serial ports. This allows ham radio applications like CQRLOG or Fldigi to send rig commands or utilize the K1EL Winkey chip. These ports can be created using the web interface.



## INSTALLATION

### Binary packages

Binary packages are available for Debian (and derived distributions, Ubuntu, Mint), Fedora and AlmaLinux. Refer to [mhuxd.dj5qv.de](https://mhuxd.dj5qv.de/) for details.

Packages for Debian 12/13 and the Ubuntu LTS releases 22.04/24.04/26.04 (amd64 and arm64, e.g.
Raspberry Pi OS 64-bit) are attached to each release on the
[GitHub releases page](https://github.com/dj5qv/mhuxd/releases).
Pick the one matching your distribution and install it with `sudo apt install ./mhuxd_<version>_<distribution>_<arch>.deb`.
For an interim Ubuntu release (e.g. 26.10) take the package of the LTS release before it.

RPM packages for Fedora 44/45 (`fc44`, `fc45`) and AlmaLinux 10 (`el10`, should also work on Rocky Linux and
RHEL 10), x86_64 and aarch64, are there as well:

```bash
sudo dnf install ./mhuxd-<version>-1.<distribution>.<arch>.rpm
# As usual on these distributions, services are not started automatically:
sudo systemctl enable --now mhuxd
```

The package also installs `kernel-modules-extra`, which contains the `cuse` kernel module needed for the
virtual serial ports. If that brings in a newer kernel, reboot before starting mhuxd.

Installing from these packages is the easiest way, like almost plug & play. Everything is handled automatically: systemd integration, permissions, account creation, etc.

### Compile from source code

The steps here are a little more complex than for usual programs. mhuxd will run
under the mhuxd account, which will be created below. Though possible, I'd advise against running it under your normal user.

Install required packages:


```bash
## Install required packages
# for Debian and Ubuntu:
sudo apt install acl git pkgconf automake autoconf make gcc libev-dev libfuse-dev libudev-dev libjansson-dev

# for Fedora:
sudo dnf install acl git pkgconf automake autoconf make gcc libev-devel fuse-devel systemd-devel jansson-devel kernel-modules-extra

# for Arch Linux
pacman -S --needed pkgconf git automake autoconf make gcc libev fuse systemd-libs jansson

# for Alpine Linux (you might need to compile the kernel with cuse support, the provided ones seem to lack cuse/CONFIG_CUSE)
apk add pkgconf git automake autoconf make gcc libev-dev fuse-dev libudev-zero-dev jansson-dev musl-dev acl

# Get the source code from github:
git clone https://github.com/dj5qv/mhuxd.git
cd mhuxd

# Create configure script:
./autogen.sh

# Build mhuxd
mkdir build && cd build
../configure --prefix=/usr/local/mhuxd
make

# create mhuxd user and group. These will be the owners of virtual serial ports in /dev/mhuxd/
sudo useradd --system --home-dir /nonexistent --no-create-home --user-group mhuxd
sudo usermod -G dialout mhuxd # for Arch Linux use 'uucp' instead of 'dialout'

# Install it into your $HOME directory, mhuxd folder:
sudo make install

# Make var writable for mhuxd user:
sudo chown -R mhuxd:mhuxd /usr/local/mhuxd/var

# Allow read/write on /dev/cuse for mhuxd user. This will not survive a reboot, next step will fix that.
sudo /usr/bin/setfacl -m u:mhuxd:rw /dev/cuse

# Do set acl for /dev/cuse and the right ownership for virtual serial ports in /dev/mhuxd,
# copy the udev file into the appropriate system directory:
sudo cp ../debian/mhuxd.udev /usr/lib/udev/rules.d/59-mhuxd.rules

# Make sure kernel module get's loaded after boot
echo cuse | sudo tee /etc/modules-load.d/cuse.conf

# And reload the udev rules (or reboot):
sudo udevadm control --reload-rules

```

To build Debian packages, run `./make_deb.sh` in the source tree, no configure needed (needs `dpkg-dev` and `debhelper`).
To build an RPM package, run `./make_rpm.sh` (needs `rpm-build` and `sudo dnf builddep rpm/mhuxd.spec`).

## Run it
### When installed from package
When installed from a Debian package, mhuxd **should already be running**. With an RPM package, start it with
`sudo systemctl enable --now mhuxd`.
Access the Web UI via browser at: http://localhost:5052/  
Check the log file in /var/log/mhuxd/mhuxd.log for any errors.

```bash
# Stop mhuxd:
systemctl stop mhuxd
# Start mhuxd:
systemctl start mhuxd

# Or, if you use init scripts instead of systemd:
/etc/init.d/mhuxd stop
/etc/init.d/mhuxd start
```

### When self compiled
If you compiled mhuxd yourself, it can be started "manually" on the command line. 
As described in the compile section, mhuxd should run under account mhuxd:
```bash

# make sure, kernel module cuse is loaded:
sudo modprobe cuse

# Start mhuxd in foreground, output goes to the terminal, not the log file.
# Terminate with Ctrl-C:
sudo su - mhuxd -c "exec /usr/local/mhuxd/sbin/mhuxd"

# Start mhuxd in background, output goes into the log file:
sudo su - mhuxd -c "exec /usr/local/mhuxd/sbin/mhuxd -b"


# With relaxed sudo settings, this should work, too:
sudo -u mhuxd /usr/local/mhuxd/sbin/mhuxd 

# Or in background:
sudo -u mhuxd /usr/local/mhuxd/sbin/mhuxd -b

# To stop the daemon, when running in background:
kill `cat /usr/local/mhuxd/var/run/mhuxd/mhuxd.pid`
```

## Quick setup

## Make sure mhuxd has recognized your keyer

If your keyer is connected to the computer and turned on, mhuxd should have recognized it 
immediately. In the Web-UI a dedicated tab should show up for that keyer:

![Mhuxd summary tab log](images/mhuxd_summary_tab_log.png)

If the keyer tab is not showing up, check the log file for any errors.


## Create virtual serial ports (VSP)


Readily configured set of VSP and TCP ports for the MKIII:

![Mhuxd summary tab log](images/mhuxd_ports_page.png)

You'd likely see an empty list here. Click the add button:

![Mhuxd add port](images/mhuxd_add_port.png)

Click "Create" and the VSP will be created. If an error is indicated, check the log to see what went wrong.
For a PTT port you'd want to select RTS and / or DTR.

### Configure CAT / radio

![Mhuxd keyer radio](images/mhuxd_keyer_radio.png)

- Select your radio model and serial settings that match your radio.
- "Use decoder if connected" would enable internal CAT polling from keyer to radio. 
   That is used to keep the keyer in sync with the rig's operating mode and frequency.
- "Don't interfere USB control": This should prevent CAT polls from the keyer while the
   computer is connected; the keyer then only reads the radio's answers to the programs'
   queries. That works with the older Yaesu radios (checked with a DIGI KEYER II and an
   FT-1000MP), but not with Icom: with an Icom radio selected the keyer polls anyway
   (DIGI KEYER II, IC-7300), probably to keep CI-V accessories like the PW1 informed. So with
   my setup (IC-7300, MKIII, WSJTX) I have disabled both.  

- Section "Rig Mode Sync", this enables the use of hamlib's rigctld. With this 
  feature mhuxd can run CAT queries to identify the current operating mode and QRG.
  It can then set mode and QRG in the keyer accordingly.
- rigctld allows multiple applications to connect to it and run CAT queries simultaneously, 
  without interference. So WSJTX, fldigi, QLog can, when configured to use rigctld, at the
  same time run CAT queries.
- mhuxd can "manage" rigctld (section "rigctld", auto-start rigctld enabled). Whenever the 
  corresponding keyer gets turned on or connected to the computer, mhuxd will start a rigctld 
  instance. Once the keyer gets disconnected or turned off, mhuxd will terminate rigctld.
  This works with either Rig Mode Sync backend, and without Rig Mode Sync: with backend
  "native", mhuxd decodes the CAT traffic rigctld sends through the keyer's CAT port.
- When enabling "auto-start rigctld", you need to provide the correct rigctld parameters
  in field "rigctld options". mhuxd adds "-t" with the port from field "Port" (4532 for 
  radio 1, 4533 for radio 2), Rig Mode Sync's rigctld backend must use the same port:

```
-m 3073 -p /dev/mhuxd/ptt1 -P RTS -r /dev/mhuxd/cat1 -vv
```
**-m 3073** => is the hamlib rig model number, IC-7300 in this case. rigctld -l prints a list.  
**-p /dev/mhuxd/ptt1 -P RTS** => this tells rigctld the PTT port and to use RTS to toggle PTT.  
**-r /dev/mhuxd/cat1** => the CAT port to connect to.  


Example, WSJTX CAT setting to connect to a locally running rigctld:

![WSJTX with rigctld](images/WSJTX_with_rigctld.png)

Although CAT PTT is enabled, that is not really CAT PTT from the rig's perspective. rigctld
will translate this to RTS via /dev/mhuxd/ptt1, if configured like shown above. The keyer will
then trigger PTT via PTT line, not CAT.

Of course WSJTX could also be configured completely without rigctld, directly accessing the virtual
serial ports provided by mhuxd. In that case, no other application can open these ports anymore:

![WSJTX direct](images/WSJTX_direct.png)

For this to work, "Rig mode sync" must be disabled or use the backend "native" (see below).
Otherwise /dev/mhuxd/cat1 would be occupied by rigctld already.

### Rig Mode Sync, backend "native"

With backend "native", mhuxd doesn't need rigctld. It reads the CAT traffic between your
applications and the radio on the keyer's CAT port, decodes frequency and mode, and sets the
keyer mode (CW, VOICE, FSK, DIGITAL) from it. Applications keep using the virtual serial port
directly, e.g. WSJTX configured like in the "WSJTX direct" example above.

- Supported: Icom (CI-V; the Ten-Tec OMNI VI speaks it too), Kenwood, Elecraft K2/K3, the
  newer Yaesu radios with ASCII CAT (FT-450, FT-950, FT-991, FT-2000, FTdx1200/3000/5000/9000),
  the older Yaesu radios with binary CAT (FT-757GXII, FT-817/818, FT-840, FT-847, FT-857,
  FT-890, FT-897, FT-900, FT-920, FT-990, FT-1000/1000D, FT-1000MP/MARK-V/Field), the Ten-Tec
  OMNI VII, Flex, ANAN (PowerSDR/Thetis) and other SDRs emulating a TS-2000. Only Icom is tested on a real radio so
  far, the others against Hamlib's backends and simulators: reports welcome, a CAT monitor
  trace (see below) helps most. Not supported: Yaesu FT-767GX, the other Ten-Tecs (ORION,
  JUPITER, ARGONAUT V), JRC, Hilberling: use rigctld for these.
- Ten-Tec OMNI VII: needs "Protocol: auto". The radio has no data mode, so USB and LSB count as
  voice, also with FT8 and the like; FSK counts as FSK.
- Older Yaesu radios: their answers carry no start or end marker, mhuxd frames them by the
  model's answer lengths, so the radio type in the keyer's "Radio" section must match the
  radio exactly. A memory dump (several seconds) keeps the CAT line for the application that
  asked for it. The FT-1000/1000D doesn't report which VFO is selected; mhuxd assumes VFO A
  until an application selects one. The FT-847 ignores all commands until CAT ON: mhuxd sends
  it before its first query and again when the radio stops answering (switched off and on, or
  an application sent CAT OFF, as Hamlib does when it closes).
- Select the radio type (and CI-V address) in the keyer's "Radio" section as usual. "Protocol:
  auto" takes the protocol from the radio type, "CI-V address" overrides the channel's address.
- Kenwood: the data mode (USB-D, ...) is known on the TS-590, TS-950 and TS-990. The older
  Kenwoods have none, so their USB counts as voice.
- Elecraft K3: DATA A, PSK D and AFSK A count as digital, FSK D as FSK. Until the radio has
  reported the data sub mode (DT), DATA counts as DATA A.
- Keep the keyer option "Use decoder if connected" off. The keyer's own CAT polls interfere with
  the applications' commands (measured with an IC-7300: collisions on the CI-V bus), and with
  an Icom radio "Don't interfere USB control" doesn't stop them. With the other radios it does,
  but mhuxd sets the keyer mode anyway.
- While an application polls the radio (WSJTX, fldigi and loggers do), mhuxd takes frequency
  and mode from its traffic and sends nothing itself. When values are older than 1.5 s
  (nobody polls, or the application doesn't ask for the data mode), mhuxd asks the radio
  itself ("Query the radio", on by default): one command at a time, when the CAT line has been
  quiet for a moment or right after the radio answered an application. Commands of the
  applications wait meanwhile (a few ten ms), and the radio's answers to mhuxd don't reach
  them. On Icom mhuxd uses the CI-V controller address
  E5, the applications E0. Without the queries ("Query the radio" off), front panel changes
  are only seen from the radio's own messages: CI-V transceive on Icom ("CI-V Transceive",
  default on on the IC-7300), Auto Information on the others when an application turned it
  on (AI).
- Several applications on one radio (like the Router's "2nd CAT port"): give each application
  a port of its own on the radio's CAT channel, e.g. `/dev/mhuxd/cat1` for WSJTX and a second
  virtual serial port `/dev/mhuxd/cat1_2` for the logger, or a TCP port. mhuxd then sends one
  command at a time to the radio: an application's command waits until the radio has answered
  the other's (a few ten ms), so they don't collide on the CI-V bus. Echo and answers go only to
  the application that sent the command, CI-V transceive and Auto Information to all (unless
  switched off for a port, see "Transceive / AI" below). Without an answer within 0.5 s, mhuxd
  gives the command up and lets the next application go on. A port takes one application at a
  time: applications sharing a port couldn't be told apart. An application that only listens
  on its port, to follow the frequency from another application's polls, gets only
  transceive and AI messages this way; the decoded radio state is available from mhuxd's REST
  API and WebSocket instead.
- "Transceive / AI" (per port, when adding a CAT port, on by default): switched off, the port
  doesn't get CI-V transceive and Auto Information messages, only the answers to its own
  commands. Hamlib and rigctld don't cope well with transceive messages between their
  commands, so this lets the radio's CI-V transceive stay on for the other applications (and
  for mhuxd, which still follows the radio from them). Works with a single port too.
- "Resend after collisions" (Icom, on by default): with CI-V transceive on, an application's
  command can collide with the radio's transceive message on the CI-V bus, especially while
  the VFO knob turns (a message every 30-50 ms). The radio then drops the command and answers
  with FC. Hamlib doesn't recover from that and reports a "Communication bus error" after 2 s.
  mhuxd sends such a command again itself once the bus is free, and the application only
  sees its answer a few ten ms later.
- When the radio doesn't answer for 10 s (switched off), its state expires and the keyer goes
  back to its configured mode, as with rigctld.
- "Radio state" shows what mhuxd sees, e.g. "14.074.000 Hz PKTUSB → keyer DIGITAL". That's
  the first thing to check when the keyer mode doesn't follow the radio.
- "CAT monitor" shows the decoded CAT traffic live and writes it to
  `cat-<serial>-r1.trace` in mhuxd's log directory. The applications are tagged H1, H2, ... in
  the order they first send; the monitor names their ports. If something isn't decoded right,
  please send that file along with your report: it can be replayed by the tests in
  `tests/cat/` as is.

## ACKNOWLEDGEMENTS

- **microHam** - For providing the protocol specs and support
- **Marc Lehmann and Emanuele Giaquinta** - For libev
- **Brandon Long** - For the ClearSilver template system
- **Igor Sysoev, Joyent Inc. et al.** - For http\_parser
- **Google Inc., Filipe Almeida** - For streamhtmlparser
- **Petri Lehtinen** - For libjansson
- The **Svelte** project