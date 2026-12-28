+++
id = "identity"
title = "Device identity"
section = "service"
summary = "Set the device username, hostname, and password for network jobs"
aliases = ["hostname", "user"]
keywords = "python lua identity hostname user username nvs wifi advertised device name password authentication telnet ftp"
packages_any = []
+++
# Device identity

The device user and hostname are saved across reboots without an SD card. The shell prompt uses both values. Gateway Chat uses both values when it
connects, and network services use the hostname when advertising the device.
The default BLE device name also uses this hostname. A BLE peripheral app can
use its own name while active; the device hostname is restored when it closes.

## Inspect and change identity

From the shell:

```text
identity status
identity user nils
identity hostname solarterm
identity password
identity password clear
```

`identity password` prompts twice with masked input. Use 1–63 printable ASCII
characters. SolarOS stores a salted password verifier in NVS and shows only
whether a password is set. `identity password clear` removes it.

From Python:

```python
import solaros

print(solaros.identity.format())
solaros.identity.set_hostname("solarterm")
```

If Wi-Fi or BLE is already initialized, reboot before expecting every
advertisement or DHCP hostname to use a changed value.

If Gateway Chat is already connected, run `gateway connect` to reconnect with
the changed identity.

## Authenticate network jobs

Jobs can opt into device identity authentication, including in startup scripts:

```text
job start telnetd --identity
job start ftpd /shared --identity
```

FTP uses the identity user as its login name. A configured identity password
is required to start either job in identity mode. Password changes apply to
subsequent logins, and clearing the password prevents new identity logins.
Telnet and FTP transmit passwords without encryption, so use them on a trusted
network. Keep the identity password dedicated to device access.

## Quick reference

solaros.identity provides user(), hostname(), set_user(name),
set_hostname(name), and format(). Values are NVS-backed. Reboot before
expecting an already initialized Wi-Fi or BLE interface to advertise a changed
hostname.
