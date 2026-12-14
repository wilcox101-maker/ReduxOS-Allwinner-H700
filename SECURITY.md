# Security Policy

ReduxOS is built ground-up from Ubuntu 24.04 and upstream source. It does not inherit the stock firmware's
defaults and is hardened from the start (see [`docs/risks-eliminated.md`](docs/risks-eliminated.md)).

## Baseline guarantees (design intent)
- **No shared factory credentials.** SSH host keys and `/etc/machine-id` are generated **per unit on first
  boot**; there is no shipped root password or key, and remote root password login is off by default.
- **SSH is key-only and off until the owner turns it on**: first boot enables it only when the owner puts a public
  key on BOOT; after that the owner can switch it on or off (`ssh.enabled`, [settings](docs/settings.md)). No
  setting turns on password login.
- **File sharing (Samba) is off by default.** When the owner switches it on it shares only the games folder, only to
  the player account with a separate Samba password the owner sets, only to local-network addresses (smb.conf and
  the firewall), SMB3 only, no guest access ([samba.md](docs/samba.md)). No Samba password or identity ships.
- **Firewall enabled** with an explicit allow policy (not installed-but-inactive).
- **No world-writable root-owned code paths; no code executed as root from the removable card.**
- **No device-lock / anti-tamper mechanism** and no dependency on one.
- **No telemetry.** Nothing contacts the network unprompted; any networked app is user-launched and documented.

## Reporting a vulnerability
Please open a private advisory (GitHub Security Advisories) or contact the maintainer rather than filing a
public issue for anything exploitable. We practice coordinated disclosure.

## Note on stock-firmware analysis
Any analysis of the *stock* vendor firmware (which motivated several of these defaults) is kept in a separate
private record and is deliberately **not** in this repo; this repo documents only what ReduxOS itself does.
