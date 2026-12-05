#!/usr/bin/env python3
"""
Build the desk pet's personality training data from data/pet/fragments.txt.

Standard library only: no install needed. Writes samples in the chat corpus
format, with the pet's state tag after "Bot":

  Bot confused shaken: Whoa! My head feels funny.<|endoftext|>
  User: Are you okay?
  Bot sleepy: Sleepy. So sleepy.<|endoftext|>

An event-only turn has no "User:" line. The tag is the mood name, then the
event word if an event happened recently (see promptTag in main/pet/mood.cpp).
Mood names and event words come from packs/trained_words.json.

Sample kinds:
  event   an event reply: opener + tail, or a [pair] line for that mood+event
  ask     a user question about the pet, answered in a mood, sometimes with a
          recent event word in the tag
  multi   2-4 turns mixing events and questions, as the firmware's history
          would hold them

Usage:
  python3 tools/build_pet_data.py                    # writes data/pet/pet_{train,val}.txt
  python3 tools/build_pet_data.py --sample 20        # print 20 random samples, write nothing
  python3 tools/build_pet_data.py --check-tokens     # also check tag words with validate-pack
"""
import argparse
import json
import random
import re
import subprocess
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EOS = "<|endoftext|>"


def load_fragments(path):
    ev, mood, pair = defaultdict(list), defaultdict(list), defaultdict(list)
    ask, answer = defaultdict(list), defaultdict(list)
    fits = {}
    cur, errors = None, []
    for n, raw in enumerate(path.read_text().splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        m = re.fullmatch(r"\[(event|mood|pair|ask|answer)((?: [a-z]+)+)\]", line)
        if m:
            kind, args = m.group(1), m.group(2).split()
            want = {"event": 1, "mood": 1, "pair": 2, "ask": 1, "answer": 2}[kind]
            if len(args) != want:
                errors.append(f"{path.name}:{n}: [{kind}] takes {want} word(s)")
                cur = None
                continue
            cur = {"event": ev, "mood": mood, "pair": pair, "ask": ask, "answer": answer}[kind], \
                  args[0] if want == 1 else tuple(args), n
            continue
        if line.startswith("fits:"):
            if cur is None or cur[0] is not ev:
                errors.append(f"{path.name}:{n}: fits: belongs right under an [event] header")
            else:
                fits[cur[1]] = line[len("fits:"):].split()
            continue
        if line.startswith("["):
            errors.append(f"{path.name}:{n}: bad section header {line!r}")
            continue
        if cur is None:
            errors.append(f"{path.name}:{n}: text outside a section")
            continue
        words = len(line.split())
        if words > 12:
            errors.append(f"{path.name}:{n}: {words} words; keep fragments short")
        cur[0][cur[1]].append(line)
    return ev, mood, pair, ask, answer, fits, errors


def check(frag, words):
    ev, mood, pair, ask, answer, fits, errors = frag
    moods, events = words["moods"], list(words["events"])
    for w in events:
        if w not in ev: errors.append(f"event word {w!r} has no [event {w}] openers")
    for m in moods:
        if m not in mood: errors.append(f"mood {m!r} has no [mood {m}] tails")
    for w in ev:
        if w not in events: errors.append(f"[event {w}]: not in trained_words.json")
    for m in mood:
        if m not in moods: errors.append(f"[mood {m}]: not in trained_words.json")
    for w in ev:
        if w not in fits: errors.append(f"[event {w}]: missing fits: line")
        for m in fits.get(w, []):
            if m not in moods: errors.append(f"[event {w}] fits: unknown mood {m!r}")
    for (m, w) in pair:
        if m not in moods or w not in events: errors.append(f"[pair {m} {w}]: unknown word")
    for (k, m) in answer:
        if k not in ask: errors.append(f"[answer {k} {m}]: no [ask {k}]")
        if m not in moods: errors.append(f"[answer {k} {m}]: unknown mood")
    return errors


def check_tokens(words):
    exe = ROOT / "tools/validate-pack/build/validate-pack"
    if not exe.exists():
        return ["validate-pack is not built (tools/validate-pack/build.sh); skipped token check"]
    all_words = words["moods"] + list(words["events"])
    out = subprocess.run([str(exe), "--tokens", *all_words], capture_output=True, text=True).stdout
    bad = [l for l in out.splitlines() if l.split()[-1] != "1"]
    return [f"not 1 token: {l}" for l in bad]


def join(a, b):
    return f"{a} {b}"


class Gen:
    def __init__(self, frag, words, rng):
        self.ev, self.mood, self.pair, self.ask, self.answer, self.fits, _ = frag
        self.moods, self.events = words["moods"], list(words["events"])
        self.rng = rng
        self.ask_moods = defaultdict(list)
        for (k, m) in self.answer:
            self.ask_moods[k].append(m)

    def event_reply(self, m, w):
        r = self.rng
        if (m, w) in self.pair and r.random() < 0.35:
            return r.choice(self.pair[(m, w)])
        if m in self.fits[w]:
            return join(r.choice(self.ev[w]), r.choice(self.mood[m])) if r.random() < 0.8 \
                else r.choice(self.ev[w])
        # A mood that doesn't fit the event (rare on the device): say one or
        # the other, never a clashing mix like "Bonk! What a good day!".
        return r.choice(self.ev[w]) if r.random() < 0.5 else r.choice(self.mood[m])

    def pick_mood(self, w, prev=None):
        r = self.rng
        if prev and r.random() < 0.6:                       # moods persist across turns
            return prev
        return r.choice(self.fits[w]) if r.random() < 0.85 else r.choice(self.moods)

    def event_turn(self, prev=None):
        w = self.rng.choice(self.events)
        m = self.pick_mood(w, prev)
        return m, f"Bot {m} {w}: {self.event_reply(m, w)}{EOS}"

    def ask_turn(self, prev=None):
        r = self.rng
        k = r.choice(list(self.ask_moods))
        m = prev if prev in self.ask_moods[k] and r.random() < 0.6 else r.choice(self.ask_moods[k])
        tag = m
        if r.random() < 0.25:                                # a recent event is still in the tag
            tag = f"{m} {r.choice(self.events)}"
        return m, f"User: {r.choice(self.ask[k])}\nBot {tag}: {r.choice(self.answer[(k, m)])}{EOS}"

    def multi(self):
        turns, m = [], None
        for _ in range(self.rng.randint(2, 4)):
            m, s = self.event_turn(m) if self.rng.random() < 0.6 else self.ask_turn(m)
            turns.append(s)
        return None, "\n".join(turns)

    def sample(self, kind):
        return {"event": self.event_turn, "ask": self.ask_turn, "multi": self.multi}[kind]()[1]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--fragments", default=ROOT / "data/pet/fragments.txt", type=Path)
    ap.add_argument("--words", default=ROOT / "packs/trained_words.json", type=Path)
    ap.add_argument("--out-dir", default=ROOT / "data/pet", type=Path)
    ap.add_argument("--n", type=int, default=12000, help="training samples")
    ap.add_argument("--val", type=int, default=600, help="validation samples")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--max-mood-share", type=float, default=0.12,
                    help="no mood may tag more than this share of bot turns (calm fits most events)")
    ap.add_argument("--sample", type=int, default=0, help="print N samples and exit")
    ap.add_argument("--check-tokens", action="store_true")
    args = ap.parse_args()

    words = json.loads(args.words.read_text())
    frag = load_fragments(args.fragments)
    errors = check(frag, words)
    if args.check_tokens:
        errors += check_tokens(words)
    for e in errors:
        print("error:", e, file=sys.stderr)
    if errors:
        return 1

    rng = random.Random(args.seed)
    gen = Gen(frag, words, rng)
    kinds, weights = ["event", "ask", "multi"], [0.55, 0.20, 0.25]

    if args.sample:
        for _ in range(args.sample):
            print(gen.sample(rng.choices(kinds, weights)[0]))
            print()
        return 0

    args.out_dir.mkdir(parents=True, exist_ok=True)
    for name, n in (("pet_train.txt", args.n), ("pet_val.txt", args.val)):
        seen, out, tries = set(), [], 0
        tag_count, turns = Counter(), 0
        while len(out) < n and tries < n * 50:
            tries += 1
            s = gen.sample(rng.choices(kinds, weights)[0])
            if s in seen:
                continue
            ms = re.findall(r"^Bot ([a-z]+)", s, re.M)
            if turns > 200 and any(tag_count[m] + 1 > args.max_mood_share * (turns + len(ms)) for m in ms):
                continue
            seen.add(s)
            out.append(s)
            tag_count.update(ms)
            turns += len(ms)
        (args.out_dir / name).write_text("\n\n".join(out) + "\n")
        tags = Counter(re.findall(r"^Bot ([a-z]+)", "\n".join(out), re.M))
        total = sum(tags.values())
        print(f"{name}: {len(out)} samples, {total} bot turns; moods: " +
              ", ".join(f"{m} {100 * c / total:.0f}%" for m, c in tags.most_common()))
    ev, mood, pair, ask, answer, _, _ = frag
    print(f"fragments: {sum(map(len, ev.values()))} openers, {sum(map(len, mood.values()))} tails, "
          f"{sum(map(len, pair.values()))} pair lines, {sum(map(len, answer.values()))} answers")
    return 0


if __name__ == "__main__":
    sys.exit(main())
