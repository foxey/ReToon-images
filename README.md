# ReToon images

The system images of ReToon, one release per version. The ReToon setup app
([ToonSoftwareCollective/ReToon](https://github.com/ToonSoftwareCollective/ReToon))
always takes the latest release: it reads the file list for its Toon, then
downloads the archive and checks every file against that list. So a new
image reaches Toons without a new version of the app.

Each release has:

- `retoon-toon2.tar.gz`: ReToon for the Toon 2 (kernel, device tree, initrd,
  system image, boot script).
- `retoon-toon1.tar.gz`: ReToon for the Toon 1 (kernel with ReToon's
  start-up built in, system image).
- `files-toon2.sha256` and `files-toon1.sha256`: the files in each archive
  with their checksums.

Each archive also holds its own `files.sha256` and `version.txt`.

The images are kept here and not in the app, because the app is installed
as a whole on a Toon, and a Toon 1 has no room for both images.

## ReToon repositories

| Repository | What is in it |
|---|---|
| [ReToon](https://github.com/ToonSoftwareCollective/ReToon) | The setup app for the original Toon software: installs ReToon on a rooted Toon 2 or Toon 1. Start here. Issues and ideas for ReToon go here too. |
| **ReToon-images** (this one) | ReToon itself: one release per version with the system images that the setup app installs and the Toon's own updates download, plus the documentation and the source. |
| [ReToon-apps](https://github.com/ToonSoftwareCollective/ReToon-apps) | Apps that run on ReToon and draw their own card on the screen, installed from the Toon's web interface. Also how to write your own app. |
| [ReToon-esphome](https://github.com/ToonSoftwareCollective/ReToon-esphome) | ESPHome configurations to use with ReToon, such as OpenTherm over WiFi for the boiler. The Toon's web interface makes the configuration that uses them. |

## Documentation

How to use ReToon (web interface, screen, thermostat, MQTT, apps, Z-Wave,
Bluetooth, Zigbee and Thread, sound) is in [docs](docs/index.md).
