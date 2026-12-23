# Z-Wave

Both Toons have a Z-Wave controller: a 500-series chip in the Toon 2, an
older one (SDK 4.55) in the Toon 1. ReToon offers it on the network, so the
software that knows Z-Wave devices can run elsewhere: Z-Wave JS in Home
Assistant. Z-Wave JS drives both; the Toon 1's controller was checked with
Z-Wave JS 15.31 (driver ready, controller read out).

## Switching it on

Web interface, Connections, Z-Wave: tick the box and save. The card
then shows the address, `tcp://<address of the Toon>:6639`. In Home Assistant
add the Z-Wave integration and give it that address where it asks for the
USB path of a stick.

The connection has no password and no encryption (Z-Wave JS has neither for
this kind of connection). Fill in the address of Home Assistant under "Only
from this address", so nothing else on the network can use the radio.

## The network stays

The Z-Wave network (its identity, the devices in it, their routes) is kept by
the chip, not by software. Devices that were added with the Toon's original
software are still there under ReToon, and stay when the setting is switched
off and on. Their names are not: Z-Wave JS finds the devices again by asking
them. A device that was added with encryption needs the network's keys:
the setup app takes those over from the original software at install
(`config/zwave-keys.xml`; ReToon also reads them from the original
software's own place on the data partition), and the Z-Wave card shows them.
Fill them in under the Z-Wave JS integration's security keys: S0 legacy, and
S2 unauthenticated, authenticated and access control.

## Meter adapters

The Toon's meter adapter (Quby 6500-1400-6000, for the P1 port of a smart
meter, a pulse or laser sensor and gas) sends its readings with the Meter
Table Monitor command class, which Z-Wave JS does not know yet: in Home
Assistant they do not show up. ReToon reads them on the side: while the
Z-Wave radio is on, every adapter that sends a reading is listed on the
Z-Wave card. Tick one, and its readings become the ReToon's own values:

- on the screen as `toon.meter_n<node>_<what>` (for example
  `toon.meter_n17_import_t1`), to be put on any card;
- over MQTT to Home Assistant, as sensors of the ReToon: the totals as energy
  (kWh) or gas (m³) that only go up, for the energy dashboard, and the power
  (kW) or gas flow (m³/h) now;
- on the Toon's own broker as `retoon/meter`.

What each endpoint of the Toon's adapter is: 1 gas, 2 and 3 electricity in and
out of a pulse or laser sensor (solar panels), 4 and 5 electricity in and out
on tariff 2, 6 and 7 on tariff 1 (the P1 meter's 1.8.2, 2.8.2, 1.8.1 and
2.8.1), 8 heat. The older adapter (HAE_METER_v2, found with some Toon 1s) has
no second pulse endpoint, so its electricity is one lower: 3 and 4 in and
out on tariff 2, 5 and 6 on tariff 1. Each reading says whether it is
electricity in or out, so ReToon gives both kinds the same names. The Engie version of the adapter (EN00, part number
2000-0000-15-00) has a ninth endpoint, water, for a water meter on the
gas/heat port; its readings are `water` (m³) and `water_flow` (m³/h). The
adapter sends a reading every 10 seconds, but only of what changed: a value
that stands still (the other tariff, the export) would not come for days.
So when you tick an adapter, ReToon asks it once for all its values. A port
with nothing on it answers 0 and becomes a sensor at 0 too; disable the ones
you do not use in Home Assistant.
This is the only thing ReToon ever sends to an adapter, and only while no
Z-Wave JS is connected: with one, the question waits until it has left.
After that, Home Assistant's MQTT broker keeps the values: after a restart
of ReToon or Home Assistant they are all there, and ReToon takes back from
the broker what it does not have yet, so the Z-Wave tab shows them too.
Unticking an adapter takes its sensors and their values away in Home
Assistant. With Z-Wave JS connected nothing else changes for it: ReToon
only listens. Without a client, ReToon answers the radio's frames itself so
the readings still come.
Untick the adapter once Z-Wave JS shows the readings itself, or Home Assistant
gets them twice.

A meter total only goes up, and only as fast as a house can use energy. A
reading that goes down, or rises more than 30 kWh per hour (gas 10 m³, water
6 m³ per hour), is held back: the last good reading stays. Only when three
readings in a row agree with it does the new value count, as after a new
meter. One wrong reading from an adapter therefore never reaches Home
Assistant, where a total that jumps up and back would count twice as usage.
A held-back reading is written to `/var/log/messages` with the adapter's
report, as `toon-zwaved: node <n> <what> held back`. An adapter added with encryption (S0, S2) cannot be read on
the side.

### Changing what is on the adapter's ports

ReToon does not change an adapter's settings: they are kept in the adapter
itself, and one that came with a Toon is already set for the meters it was
installed with. To change them (another sensor, solar panels added), connect
Z-Wave JS to the ReToon (Home Assistant, Z-Wave integration, address
`tcp://<ReToon>:6639`), set the parameter on the adapter's device page, and
disconnect again if Z-Wave JS was only there for this. The parameters:

| Parameter | What | Values |
|---|---|---|
| 1 | gas/heat port | 0 off, 1 gas, 2 heat, 3 water (only the EN00 has water) |
| 2 | its divider | the meter's pulses per unit; note the old value first |
| 3 | pulse port (electricity) | 0 off, 1 import, 2 export (solar panels) |
| 4 | its divider | the meter's pulses per kWh |
| 5 | P1/laser port | 1 P1 (smart meter), 2 laser sensor |

Parameter 5 is not in Z-Wave JS's description of the adapter yet: set it
with the action `zwave_js.set_config_parameter` (parameter 5, value size 1).
A wrong setting makes the adapter stop measuring that port, so note the old
values first.

## How it works

`toon-zwaved` (package `toon-zwave`) opens `/dev/ttymxc1` on a Toon 2 or
`/dev/ttymxc2` on a Toon 1 (115200 8N1, the chip's Serial API; the init
script picks the port by the device-tree model) and passes the bytes to one
TCP client on port 6639. A new
client takes the place of the one before it. `config/zwave.conf` on the data
partition holds `mode=remote` (or `local`: only for software on the Toon
itself, which does not exist yet), `allow=<address>` and `meters=<nodes>`
(the meter adapters that are read); without the file the daemon does not run.
State is in `retoon/zwave` on the Toon's own MQTT broker; the meter adapters
seen are in `retoon/meters`, the readings in `retoon/meter` (`meter.c`: it takes
the Serial API's ApplicationCommandHandler frames as they pass, unpacks
CRC-16 encapsulation (a report with a wrong CRC is dropped) and Multi Channel
encapsulation and decodes Current Data Reports). The question when an
adapter is ticked is a Current Data Get for all datasets to each endpoint 1
to 9 (SendData, Multi Channel), one at a time. `toon-mqttd` publishes the
readings retained, reads its own kept ones back when it connects, and sends
what `retoon/meter` lacks to `toon-zwaved` on `retoon/meter/restore`
(`n<node>_<what>=<value>` lines, not retained).
