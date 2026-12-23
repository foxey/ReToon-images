# SPDX-License-Identifier: GPL-2.0-or-later
"""toon-firewall: the rules it makes, and confirm or revert of a change.
nft itself is a stub that keeps the file it was given, so this checks what the
script does, not whether the kernel accepts the rules."""
import os, shutil, subprocess, tempfile, time
from pathlib import Path

script = Path(__file__).parent / '../firewall/toon-firewall'
ENV = {'PATH': os.environ['PATH'], 'TOON_FW_LOCAL4': '192.168.178.0/24', 'TOON_FW_LOCAL6': 'fe80::/10',
       'TOON_FW_HA_ADDR': '192.168.178.10', 'TOON_FW_NO_NOTICE': '1', 'TOON_FW_STATUS_TTL': '0', 'TOON_FW_TIMEOUT': '2'}


def make(folder):
    cfg, run = folder / 'cfg', folder / 'run'
    cfg.mkdir(); run.mkdir()
    stub = folder / 'nft'
    stub.write_text('#!/bin/sh\necho "$@" >> %s/nft.log\n[ "$1" = -f ] && cp "$2" %s/nft.last\nexit 0\n' % (folder, folder))
    stub.chmod(0o755)
    return dict(ENV, TOON_FW_DIR=str(cfg), TOON_FW_RUN=str(run), TOON_FW_NFT=str(stub)), cfg


def fw(env, *args):
    return subprocess.run(['busybox', 'sh', str(script), *args], env=env, capture_output=True, text=True)


def status(env):
    return dict(l.split('=', 1) for l in fw(env, 'status').stdout.splitlines())


with tempfile.TemporaryDirectory() as d:
    folder = Path(d)
    env, cfg = make(folder)
    conf, prop, notice = cfg / 'firewall.conf', cfg / 'firewall.proposed', cfg / 'firewall.notice'

    # baseline and the local network for web and SSH
    conf.write_text('enabled=1\n')
    rules = fw(env, 'rules').stdout
    assert 'policy drop' in rules and 'iif lo accept' in rules and 'ct state established,related accept' in rules
    assert 'ip saddr 192.168.178.0/24 tcp dport { 80, 443 } accept' in rules
    assert 'ip saddr 192.168.178.0/24 tcp dport { 22 } accept' in rules
    assert 'ip6 saddr fe80::/10 tcp dport { 22 } accept' in rules
    assert 'ip saddr 192.168.178.0/24 udp dport { 5353 } accept' in rules
    assert '{ 192' not in rules.replace('{ 5353', '').replace('{ 80', '').replace('{ 22', '')  # no source lists in one set
    assert 'dport { 6639 }' not in rules and 'dport { 1883 }' not in rules   # not switched on
    assert 'tcp dport { 6053 }' in rules    # the ESPHome proxy is on unless mode=off

    # several ranges, IPv4 and IPv6, in one list: one rule each, next to the local network that is always there
    conf.write_text('enabled=1\nssh=10.0.0.0/20, 192.168.178.0/24, fd00::/8\n')
    rules = fw(env, 'rules').stdout
    assert 'ip saddr 10.0.0.0/20 tcp dport { 22 } accept' in rules
    assert rules.count('ip saddr 192.168.178.0/24 tcp dport { 22 } accept') == 2   # listed again: harmless
    assert 'ip6 saddr fd00::/8 tcp dport { 22 } accept' in rules and 'ip6 saddr fe80::/10 tcp dport { 22 } accept' in rules
    assert 'ip saddr 10.0.0.0/20 tcp dport { 80, 443 }' not in rules   # web did not ask for it

    # IGMP queries from the router: unanswered, a switch with IGMP snooping stops sending multicast (mDNS)
    assert 'ip protocol igmp accept' in fw(env, 'rules').stdout
    # MLD (queries, reports) has a hop-by-hop header: matching nexthdr would let it fall through
    r = fw(env, 'rules').stdout
    assert 'icmpv6 type { destination-unreachable' in r and 'mld2-listener-report' in r
    assert not [l for l in r.splitlines() if 'nexthdr icmpv6' in l and not l.strip().startswith('#')]
    # mDNS queries from hosts with a Thread-prefix address (not a local network) must be answered
    assert 'ip6 daddr ff02::fb udp dport 5353 accept' in fw(env, 'rules').stdout

    # the local network cannot be taken away
    conf.write_text('enabled=1\nweb=10.9.0.0/16\n')
    rules = fw(env, 'rules').stdout
    assert 'ip saddr 10.9.0.0/16 tcp dport { 80, 443 } accept' in rules and 'ip saddr 192.168.178.0/24 tcp dport { 80, 443 } accept' in rules

    # Home Assistant: its own address, or the resolved one, or the local network
    (cfg / 'zwave.conf').write_text('mode=remote\n')
    (cfg / 'radio.conf').write_text('mode=thread\n')
    conf.write_text('enabled=1\nha=192.168.178.99\n')
    assert 'ip saddr 192.168.178.99 tcp dport { 6639 } accept' in fw(env, 'rules').stdout
    conf.write_text('enabled=1\nha=192.168.178.99\nha_follow=1\notbr_follow=1\n')
    rules = fw(env, 'rules').stdout
    assert 'ip saddr 192.168.178.10 tcp dport { 6639 } accept' in rules
    assert 'ip saddr 192.168.178.10 tcp dport { 8081 } accept' in rules
    # toon-ui reports "ip:port": only the address is a source (a port made nft refuse the rules)
    withport = dict(env, TOON_FW_HA_ADDR='192.168.178.10:443')
    rules = fw(withport, 'rules').stdout
    assert 'ip saddr 192.168.178.10 tcp dport { 8081 } accept' in rules and ':443 ' not in rules
    (cfg / 'zwave.conf').write_text('mode=remote\nallow=192.168.178.55\n')   # the service's own address wins
    assert 'ip saddr 192.168.178.55 tcp dport { 6639 } accept' in fw(env, 'rules').stdout
    nores = dict(env, TOON_FW_HA_ADDR='')    # nothing resolved: the local network, not everyone
    assert 'ip saddr 192.168.178.0/24 tcp dport { 8081 } accept' in fw(nores, 'rules').stdout

    # no local network found (no address yet): the private ranges, never nothing
    noaddr = dict(env, TOON_FW_LOCAL4='', TOON_FW_LOCAL6='')
    rules = fw(noaddr, 'rules').stdout
    for net in ['10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16', '169.254.0.0/16']:
        assert 'ip saddr %s tcp dport { 22 } accept' % net in rules
    assert 'ip6 saddr fc00::/7 tcp dport { 22 } accept' in rules and 'ip6 saddr fe80::/10 tcp dport { 22 } accept' in rules

    # bad lists are refused and change nothing
    conf.write_text('enabled=1\n')
    for bad in ['web=192.168.1.300', 'web=1.2.3.4, ::zz', 'ssh=300::1/200', 'ha=10.0.0.0/33', 'otbr=a.b.c.d', 'enabled=2']:
        (folder / 'bad').write_text(bad + '\n')
        r = fw(env, 'propose', str(folder / 'bad'))
        assert r.returncode != 0 and not prop.exists(), bad

    # propose, confirm
    (folder / 'new').write_text('enabled=1\nweb=10.0.0.0/20\n')
    assert fw(env, 'propose', str(folder / 'new')).returncode == 0
    assert prop.exists() and 'enabled=1' in conf.read_text() and 'web=' not in conf.read_text()
    s = status(env)
    assert s['pending'] == '1' and 0 < int(s['seconds']) <= 2
    assert 'ip saddr 10.0.0.0/20 tcp dport { 80, 443 } accept' in (folder / 'run/firewall.nft').read_text()
    assert fw(env, 'confirm').returncode == 0
    assert not prop.exists() and 'web=10.0.0.0/20' in conf.read_text() and status(env)['pending'] == '0'

    # propose, then nobody confirms: back after the timeout, with a note
    conf.write_text('enabled=1\n')
    (folder / 'new').write_text('enabled=1\nweb=10.0.0.0/20\n')
    fw(env, 'propose', str(folder / 'new'))
    time.sleep(4)
    assert not prop.exists() and 'web=' not in conf.read_text()
    assert status(env)['reverted'] == 'timeout'
    assert 'ip saddr 10.0.0.0/20' not in (folder / 'run/firewall.nft').read_text()
    fw(env, 'ack'); assert not notice.exists() and 'reverted' not in status(env)

    # a late confirm of a change that already went back does nothing
    fw(env, 'propose', str(folder / 'new')); fw(env, 'revert'); fw(env, 'confirm')
    assert 'web=' not in conf.read_text() and status(env)['reverted'] == 'manual'
    fw(env, 'ack')

    # undo from the web interface: back at once, no note
    fw(env, 'propose', str(folder / 'new')); fw(env, 'revert', 'undo')
    assert not prop.exists() and not notice.exists() and status(env)['pending'] == '0'

    # status tells the web interface the settings in force, and who may use each service
    (cfg / 'zwave.conf').write_text('mode=remote\n'); (cfg / 'radio.conf').write_text('mode=thread\n')
    conf.write_text('enabled=1\nssh=10.0.0.0/20, 192.168.178.0/24\nha_follow=1\n')
    out = status(env)
    assert out['ssh'] == '10.0.0.0/20, 192.168.178.0/24' and out['ha_follow'] == '1' and out['configured'] == '1'
    assert out['local4'] == '192.168.178.0/24' and out['ha_addr'] == '192.168.178.10'
    assert out['svc_zwave'] == '192.168.178.10' and out['svc_otbr'] == '192.168.178.0/24' and out['svc_mqtt'] == ''
    conf.write_text('enabled=1\n')

    # a reboot with a change waiting: it goes back
    prop.write_text('enabled=1\nweb=10.0.0.0/20\n')
    fw(env, 'start')
    assert not prop.exists() and status(env)['reverted'] == 'reboot' and 'web=' not in conf.read_text()

    # the popup after a restart is shown once: the screen gets it, the note is gone, a second boot is quiet
    stubs = folder / 'stubs'; stubs.mkdir()
    # "pidof toon-ui" finds a process of that name (busybox's own pidof, so a stub on PATH would not be used)
    shutil.copy(shutil.which('sleep'), stubs / 'toon-ui')
    screen = subprocess.Popen([str(stubs / 'toon-ui'), '60'])
    (stubs / 'toon-bus').write_text('#!/bin/sh\necho "$@" >> %s/bus.log\n' % folder)
    for f in stubs.iterdir(): f.chmod(0o755)
    env2 = {k: v for k, v in env.items() if k != 'TOON_FW_NO_NOTICE'}
    env2['PATH'] = str(stubs) + ':' + env['PATH']
    prop.write_text('enabled=1\nweb=10.0.0.0/20\n')
    fw(env2, 'start')
    for _ in range(100):
        if not notice.exists(): break
        time.sleep(0.1)
    bus = (folder / 'bus.log').read_text()
    assert 'tag' in bus and 'firewall' in bus and 'restarted before the change was confirmed' in bus
    assert not notice.exists() and 'reverted' not in status(env)
    (folder / 'bus.log').unlink()
    fw(env2, 'start'); time.sleep(0.3)
    assert not (folder / 'bus.log').exists()
    # a revert while running keeps the note until it is answered (a restart may come first)
    prop.write_text('enabled=1\nweb=10.0.0.0/20\n')
    fw(env2, 'revert', 'timeout'); time.sleep(3)
    assert notice.exists() and 'reverted' in status(env)
    fw(env, 'ack')
    screen.terminate(); screen.wait()
    conf.write_text('enabled=1\n')

    # off at once, and off by default
    fw(env, 'off')
    assert status(env)['enabled'] == '0' and not (folder / 'run/firewall.nft').exists()
    assert 'delete table inet toon_input' in (folder / 'nft.log').read_text()
    os.remove(conf); assert status(env)['enabled'] == '0'
    fw(env, 'start'); assert not (folder / 'run/firewall.nft').exists()

    # the Zigbee radio (TCP 6638) is on by default: its own sources, Home Assistant, or the local network
    for f in ('radio.conf', 'zwave.conf'):
        if (cfg / f).exists(): os.remove(cfg / f)
    conf.write_text('enabled=1\nzigbee=192.168.178.77\n')
    rules = fw(env, 'rules').stdout
    assert 'ip saddr 192.168.178.77 tcp dport { 6638 } accept' in rules and 'wpan0' not in rules
    conf.write_text('enabled=1\nzigbee_follow=1\n')
    assert 'ip saddr 192.168.178.10 tcp dport { 6638 } accept' in fw(env, 'rules').stdout
    assert status(env)['svc_zigbee'] == '192.168.178.10'
    conf.write_text('enabled=1\n')
    assert 'ip saddr 192.168.178.0/24 tcp dport { 6638 } accept' in fw(env, 'rules').stdout
    conf.write_text('enabled=1\nzigbee=300.1.1.1\n')
    assert fw(env, 'rules').returncode == 1 and fw(env, 'propose', str(conf)).returncode == 1
    conf.write_text('enabled=1\n')
    (cfg / 'radio.conf').write_text('mode=zigbee\n')
    assert '6638' in fw(env, 'rules').stdout
    # Thread mode: no Zigbee port; the Thread network may reach the SRP server and DNS
    (cfg / 'radio.conf').write_text('mode=thread\n')
    rules = fw(env, 'rules').stdout
    assert '6638' not in rules and 'iifname "wpan0" meta l4proto udp counter accept' in rules
    assert 'iifname "wpan0" tcp dport 53 counter accept' in rules and 'dport { 8081 } accept' in rules
    (cfg / 'radio.conf').write_text('mode=off\n')
    rules = fw(env, 'rules').stdout
    assert '6638' not in rules and 'wpan0' not in rules and '8081' not in rules
    os.remove(cfg / 'radio.conf')

    # trial: everything is accepted and what would be dropped is logged; nothing is saved
    conf.write_text('enabled=0\n')
    assert fw(env, 'trial').returncode == 0
    last = (folder / 'run/firewall.nft').read_text()
    assert 'policy accept' in last and 'log prefix "toon-fw would drop: "' in last and 'policy drop' not in last
    assert 'ip saddr 192.168.178.10 tcp dport { 6638 } accept' in last      # unconfigured: follows Home Assistant
    assert status(env)['trial'] == '1' and status(env)['enabled'] == '0' and conf.read_text() == 'enabled=0\n'
    fw(env, 'check'); assert status(env)['trial'] == '1'                  # the watcher leaves it alone
    assert fw(env, 'trial', 'stop').returncode == 0
    assert status(env)['trial'] == '0' and not (folder / 'run/firewall.nft').exists()
    conf.write_text('enabled=1\nweb=10.5.0.0/16\n')
    fw(env, 'trial'); last = (folder / 'run/firewall.nft').read_text()
    assert 'ip saddr 10.5.0.0/16 tcp dport { 80, 443 } accept' in last and 'policy accept' in last   # the settings in use
    fw(env, 'check'); assert status(env)['trial'] == '1' and 'policy accept' in (folder / 'run/firewall.nft').read_text()
    fw(env, 'off'); assert status(env)['trial'] == '0'                    # real rules end a trial
    assert not (folder / 'run/firewall.nft').exists()

    # a build without nft (the Toon 1): nothing happens
    r = fw(dict(env, TOON_FW_NFT=str(folder / 'missing')), 'start')
    assert r.returncode == 0 and r.stdout == ''

    # status is reused for a few seconds, but any command that changes something drops it
    cached = dict(env, TOON_FW_STATUS_TTL='30')
    fw(cached, 'ack')                                      # any command drops an earlier answer
    conf.write_text('enabled=1\n')
    assert status(cached)['enabled'] == '1'
    conf.write_text('enabled=0\n')                       # written behind its back: the old answer
    assert status(cached)['enabled'] == '1'
    fw(cached, 'off')                                      # a command: fresh again
    assert status(cached)['enabled'] == '0'
    assert status(env)['enabled'] == '0'                   # ttl 0: never reused

print('ok: rules, several ranges, follow Home Assistant, bad lists, confirm, timeout, reboot, off, no nft, status cache')
