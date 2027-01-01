#!/usr/bin/env python3
# docs/PORT_STANDARDS.md as data, and what holds a port to it. The document explains a rule, this file names it: every rule there ends in its tag, tests/test_standards.py keeps the two in step.
# A rule is proven in one of three ways:
#   build    the tools see to it in every app they make (app_faults for the APK, profile_faults for the profile and its README): nothing to record
#   device   devtools/standards_check.py measures it on a device and writes the row
#   person   somebody has to play, listen or hold a controller
# Evidence: games/<id>/standards.tsv, one row a rule: rule <TAB> result <TAB> date <TAB> device <TAB> build <TAB> what was seen. result: pass, n/a (the game has nothing the rule is about), open (not done
#   yet, or done and not met; the last column says what is missing).
# playable needs pass or n/a for every must; wip needs a row for every must of sections 3 to 7, open ones included. experimental and boots promise nothing.
# Usage: standards.py (one line a game) | standards.py <id> (its open rules) | standards.py gate <id> (exit 1 unless it holds what its status says)
import re, sys
from pathlib import Path
from typing import NamedTuple

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import android_profile   # noqa: E402


class Rule(NamedTuple):
    section: int
    must: bool
    proof: str
    what: str


RULES = {k: Rule(int(s), lv == 'must', how, what) for k, s, lv, how, what in (l.split(None, 4) for l in '''
fps-30          1  must    device  30 FPS held on every benchmark route, the heaviest scene too
fps-60          1  should  device  60 FPS held, or the README says why not
speed           1  must    person  the game runs at 98 to 102% of the wall clock at every rate offered
smooth-warm     2  must    device  no gap over 50 ms in a warm run of at least 45 seconds
smooth-first    2  must    device  first 10 minutes on a fresh install: at most 5 gaps over 50 ms, none over 250 ms
smooth-30min    2  must    device  30 minutes: at most 1 gap over 50 ms in 10 minutes, no freeze
loading         2  must    person  no freeze over 1 second without a loading picture
prepared        2  must    person  shaders and pipelines are ready before play, not at first use
sound           2  must    person  no gap in the sound in 30 minutes, speech in time with the picture
pad-controls    3  must    person  the gamepad is there at first start with every control the game uses
pad-clear       3  must    person  it covers no health, map, prompt or subtitle
pad-menu        3  must    device  the menu button stays while no controller is attached, the gamepad off too
pad-choice      3  must    device  on or off is the player's choice and is kept
pad-look        3  should  device  size and opacity are the player's choice and are kept
ctl-connect     4  must    device  a controller coming or going never restarts or closes the game
ctl-hide        4  must    device  the gamepad hides within 2 seconds of one connecting and comes back after the last one
ctl-keys        4  must    device  every stick, button and trigger reaches the game, confirm and back in the Switch's places
ctl-real        4  must    person  tried with a real controller over Bluetooth and USB-C, which the row names
ctl-rumble      4  should  person  rumble on a controller that has it
ctl-two         4  should  person  a second controller is player 2 where the game has local multiplayer
ctl-drop        4  must    device  a controller that drops out leaves nothing held
menu-use        5  must    device  the menu and its pages work with a controller alone and with touch alone
menu-chord      5  must    device  Select and Start together open the menu, or the README says what does
menu-pause      5  must    device  the game and its sound stop while the menu is open
cheats          5  must    person  every known cheat that works on this build is in the menu, checked or marked as not checked
cheats-form     5  must    build   cheats belong to the exact build, start off, and have plain names and a way back
cheats-none     5  must    build   without cheats the README says which sources were searched, and when
options         5  must    person  every enhancement is in the menu, none needs a file or a computer
save-warning    5  must    build   what changes the save for good says so before it is switched on
fps-counter     6  must    device  Show FPS turns the counter on and off and the choice is kept
fps-off         6  must    build   the counter is off at first start once the port is playable
fps-shown       6  must    build   it counts pictures shown, not pictures drawn
fps-free        6  must    person  hidden, the counter and the detailed view cost nothing measurable
icon            7  must    build   the game's own icon and name
launch          7  must    device  a launch screen with the icon until the game draws
launch-busy     7  should  build   it shows that work goes on when the first picture takes over 10 seconds
save            8  must    person  a save written before a force-stop loads afterwards
resume          8  must    device  the game comes back from Home and a locked screen after 10 seconds and 10 minutes, with its sound
config          8  must    device  turning, folding, dark mode, language and font size do not close the game
update          8  must    device  an update over the old app keeps saves and settings
stable          8  must    person  60 minutes of play without a crash or freeze, memory steady
heat            8  should  person  after 30 minutes the last 5 are within 5% of the first 5
picture         9  must    person  no missing model, wrong colour or flicker on the tested route
shape           9  must    person  the picture keeps its shape on 16:9, 16:10 and phone-wide screens
text            9  must    person  text can be typed with touch and with a controller
language        9  should  build   the game starts in the device's language if it has it
movies          9  must    person  movies play with sound and can be skipped where the game allows it
install         10 must    person  someone who never built one gets from a dump to the running game with the README alone
readme-size     10 must    build   the README gives the size, the free space needed and whether a microSD card will do
refuse          10 must    build   a device that cannot run it is told before the long copy
legal           10 must    build   no keys, game files or FPSLocker configs are shipped
benchmark       11 must    build   a benchmark row covers normal play
untested        11 must    person  what was not tested is listed
'''.strip().splitlines())}
RESULTS = ('pass', 'n/a', 'open')


class Row(NamedTuple):
    result: str
    date: str
    device: str
    build: str
    seen: str


def evidence(folder):   # {rule: Row} of a game's standards.tsv, empty without one; a row that proves nothing is an error, not a gap
    f = Path(folder) / 'standards.tsv'; out = {}
    if not f.is_file(): return out
    for n, line in enumerate(f.read_text(encoding='utf-8').splitlines(), 1):
        if not line.strip() or line.startswith('#'): continue
        c = [x.strip() for x in line.split('\t')]; bad = None
        if len(c) != 6: bad = f'{len(c)} columns, 6 needed: rule, result, date, device, build, what was seen'
        elif c[0] not in RULES: bad = f'no rule {c[0]!r} in docs/PORT_STANDARDS.md'
        elif RULES[c[0]].proof == 'build': bad = f'{c[0]} is checked by the tools in every build and needs no row'
        elif c[0] in out: bad = f'{c[0]} given twice'
        elif c[1] not in RESULTS: bad = f'result {c[1]!r}: one of {", ".join(RESULTS)}'
        elif not re.fullmatch(r'\d{4}-\d\d-\d\d', c[2]): bad = f'date {c[2]!r}: YYYY-MM-DD'
        elif not c[5] or c[1] == 'pass' and not (c[3] and c[4]): bad = f'{c[0]}: a claim counts only with its record (device, build, what was seen)'
        if bad: raise android_profile.ProfileError(f'{f}:{n}: {bad}')
        out[c[0]] = Row(*c[1:])
    return out


def record(folder, rows):   # {rule: Row} into standards.tsv, over older rows of the same rules, in the document's order
    have = evidence(folder) | rows; f = Path(folder) / 'standards.tsv'
    head = '# What docs/PORT_STANDARDS.md asks and what was seen (porttools/android/standards.py): rule, result, date, device, build, what was seen\n'
    f.write_text(head + ''.join('\t'.join((k, *have[k])) + '\n' for k in RULES if k in have), encoding='utf-8', newline='\n')


def test_build(package): return bool({'test', 'probe'} & set(package.split('.')))


def app_faults(package, label, icon):   # what an APK must not be built with; a test build may
    if test_build(package): return []
    out = []
    if not icon: out.append('icon: no picture of the game. Name a square PNG in NX2A_ICON, or build a test app (package org.nx2a.<name>.test)')
    if not label.strip() or label == 'NX2A Probe': out.append("icon: no name: pass the game's as --label")
    return out


def profile_faults(p):   # what a profile and its README say against the build rules, for the status it has
    try: readme = (p.game.dir / 'README.md').read_text(encoding='utf-8')
    except OSError: readme = ''
    out, done = [], p.status == 'playable'
    cheats = sorted((p.game.dir / 'cheats').glob('*.txt')) if (p.game.dir / 'cheats').is_dir() else []
    out += [f'cheats-form: {f.name} is not named by a build ID (16 hex digits)' for f in cheats if not re.fullmatch(r'[0-9a-f]{16}', f.stem)]
    if any(e == 'DM_MENU_CHORD=0' for e in p.env) and 'pause menu' not in readme.lower(): out.append('menu-chord: DM_MENU_CHORD=0, and the README does not say how to open the pause menu')
    if p.settings.get('overlay') == '0' and 'touch' not in readme.lower(): out.append('pad-controls: the gamepad starts off, and the README does not say the game is played by touch')
    if done:
        if test_build(p.package): out.append(f'update: playable as a test package ({p.package})')
        if not cheats and not re.search(r'cheat', readme, re.I): out.append('cheats-none: no cheats, and the README does not say where they were searched and when')
        if not re.search(r'\d\s*(GB|GiB|MB)\b', readme) or not re.search(r'microSD', readme, re.I): out.append('readme-size: the README gives no size, or not whether a microSD card will do')
        if not p.benchmarks: out.append('benchmark: no benchmark row')
    return out


def gaps(p, strict=True):   # [(rule, what is missing)]: why the profile may not have its status. strict=False: what stands between it and playable, whatever its status
    have = evidence(p.game.dir); out = []
    status = p.status if strict else 'playable'
    for k, r in RULES.items():
        row = have.get(k)
        if r.proof == 'build' or not r.must: continue
        if status == 'playable' and (not row or row.result == 'open'): out.append((k, row.seen if row else 'no record'))
        elif status == 'wip' and 3 <= r.section <= 7 and not row: out.append((k, 'no record'))
    return out + [tuple(f.split(': ', 1)) for f in profile_faults(p)]


def by_package(package):   # the game an app belongs to: its own package, or a test build of it; None for no game's, and when a profile cannot be read (the tests name that one)
    try: return next((p for _, p in android_profile.all_profiles() if p and p.package in (package, re.sub(r'\.test$', '', package))), None)
    except android_profile.ProfileError as e: print(f'[RED] {e}'); return None


def summary(p):   # one line for a build's output
    left = gaps(p, strict=False)
    return f'port standards: {p.name} is {p.status}, ' + (f'{len(left)} rules of docs/PORT_STANDARDS.md are not proven yet (python porttools/android/standards.py {p.id})' if left else 'every must is proven')


def main(a):
    try:
        if not a:
            for g, p in android_profile.all_profiles():
                if p: print(f'{g.id}\t{p.status}\t{len(gaps(p, strict=False))} to playable\t{len(gaps(p))} missing for its status\t{p.name}')
            return 0
        p = android_profile.load(a[-1])
        if not p: sys.exit(f'{a[-1]} has no android.tsv: not ported to Android')
        left = gaps(p, strict=a[0] == 'gate')
        for k, why in left: print(f'{k}\t{RULES[k].proof}\t{RULES[k].what}\t{why}')
        return int(a[0] == 'gate' and bool(left))
    except android_profile.ProfileError as e: sys.exit(f'[RED] {e}')


if __name__ == '__main__': sys.exit(main(sys.argv[1:]))
