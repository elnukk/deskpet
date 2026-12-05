#!/usr/bin/env python3
"""
Build the training mix for the desk pet fine-tune. Standard library only.

Inputs (all in the repo):
  data/chat_train.txt, data/chat_val.txt   the existing chat corpus (prepare_chat_data.py)
  data/pet/pet_train.txt, pet_val.txt      the pet's own lines (build_pet_data.py)
  data/eval/val_frozen.txt                 the frozen regression set

Outputs (data/pet_mix/):
  chat_train.txt, chat_val.txt             what finetune_chat.py --data-dir data/pet_mix reads
  val_frozen_tagged.txt                    val_frozen.txt in the new format, for eval_chat.py
  meta.json                                counts and settings

Every chat reply "Bot: x" becomes "Bot <mood>: x", with the mood read off the
reply by tools/mood_lexicon.py, so the tag in the prompt agrees with the
reply's tone. Some tagged replies also get a recent event word ("Bot happy
held:") that the reply does not mention, as happens on the device when you
type within a few seconds of an event.

Most chat replies have no clear mood and come out "calm". To keep calm from
drowning the other moods, dialogues are trimmed to the part around their
non-calm replies, and all-calm dialogues are added only while calm stays
under --calm-share of all bot turns. Fact and "I don't know"
samples (tools/qa_facts.py) are always kept, so those skills don't regress.
"""
import argparse
import json
import random
import re
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from mood_lexicon import classify          # noqa: E402
from qa_facts import qa_pairs, DEFLECTIONS  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
EOS = "<|endoftext|>"
BOT = re.compile(r"^Bot: ", re.M)


def read_samples(path):
    return [s.strip("\n") for s in path.read_text().split("\n\n") if s.strip()]


def mood_fits(fragments):
    """{mood: [event words whose fits: line lists that mood]} from fragments.txt."""
    fits, cur = {}, None
    for line in fragments.read_text().splitlines():
        m = re.fullmatch(r"\[event ([a-z]+)\]", line.strip())
        if m:
            cur = m.group(1)
        elif line.startswith("fits:") and cur:
            for mood in line[5:].split():
                fits.setdefault(mood, []).append(cur)
        elif line.startswith("["):
            cur = None
    return fits


class Tagger:
    def __init__(self, fits, rng, event_frac):
        self.fits, self.rng, self.event_frac = fits, rng, event_frac

    def tag(self, sample, events=True):
        """Rewrite every "Bot: reply" line; returns (text, [moods]).
        events=False never adds an event word (used for fact and "I don't
        know" samples, so the model doesn't learn to answer events with facts)."""
        moods = []

        def one(line):
            if not line.startswith("Bot: "):
                return line
            reply = line[5:]
            mood = classify(reply.replace(EOS, ""))
            moods.append(mood)
            tag = mood
            if events and self.event_frac and self.fits.get(mood) and self.rng.random() < self.event_frac:
                tag += " " + self.rng.choice(self.fits[mood])
            return f"Bot {tag}: {reply}"

        return "\n".join(one(l) for l in sample.split("\n")), moods


def trim(text, moods):
    """Cut a tagged dialogue to the part around its moods: at most one
    exchange of lead-in before the first non-calm reply, nothing after the
    last one. Exchanges are "User:" + "Bot ...:" line pairs."""
    lines = text.split("\n")
    if len(lines) != 2 * len(moods):
        return text, moods
    hot = [i for i, m in enumerate(moods) if m != "calm"]
    if not hot:
        return text, moods
    a, b = max(0, hot[0] - 1), hot[-1] + 1
    return "\n".join(lines[2 * a:2 * b]), moods[a:b]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data-dir", default=ROOT / "data", type=Path)
    ap.add_argument("--out-dir", default=ROOT / "data/pet_mix", type=Path)
    ap.add_argument("--calm-share", type=float, default=0.30,
                    help="target share of calm among all bot turns")
    ap.add_argument("--pet-repeat", type=int, default=3, help="copies of the pet data")
    ap.add_argument("--stories", type=int, default=6000, help="story samples kept (story mode)")
    ap.add_argument("--event-frac", type=float, default=0.10,
                    help="share of chat replies that also get a recent event word")
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()
    rng = random.Random(args.seed)
    d = args.data_dir

    fits = mood_fits(d / "pet/fragments.txt")
    tagger = Tagger(fits, rng, args.event_frac)
    qa_answers = {a for _, a in qa_pairs(random.Random(0))} | set(DEFLECTIONS)

    def protected(s):
        return any(line[5:].replace(EOS, "") in qa_answers
                   for line in s.split("\n") if line.startswith("Bot: "))

    def build(chat_file, pet_file, pet_repeat, n_stories):
        stories, keep, calm_only = [], [], []
        for s in read_samples(chat_file):
            if not s.startswith("User: "):
                stories.append(s)
                continue
            if protected(s):
                keep.append(tagger.tag(s, events=False))
                continue
            text, moods = tagger.tag(s)
            if any(m != "calm" for m in moods):
                keep.append(trim(text, moods))
            else:
                calm_only.append((text, moods))
        pet = read_samples(pet_file)
        pet_moods = [m for s in pet for m in re.findall(r"^Bot ([a-z]+)", s, re.M)]

        turns = Counter(pet_moods * pet_repeat)
        for _, ms in keep:
            turns.update(ms)
        # Add all-calm dialogues while calm stays under the target share.
        rng.shuffle(calm_only)
        added = 0
        for text, ms in calm_only:
            if turns["calm"] + len(ms) > args.calm_share * (sum(turns.values()) + len(ms)):
                break
            keep.append((text, ms))
            turns.update(ms)
            added += 1
        rng.shuffle(stories)
        out = [t for t, _ in keep] + pet * pet_repeat + stories[:n_stories]
        rng.shuffle(out)
        stats = {"samples": len(out), "chat_kept": len(keep), "calm_only_kept": added,
                 "calm_only_dropped": len(calm_only) - added, "pet": len(pet) * pet_repeat,
                 "stories": min(n_stories, len(stories)),
                 "bot_turns": sum(turns.values()),
                 "moods": {m: round(100 * c / sum(turns.values()), 1) for m, c in turns.most_common()}}
        return out, stats

    args.out_dir.mkdir(parents=True, exist_ok=True)
    meta = {"args": {k: str(v) for k, v in vars(args).items()}}
    train, meta["train"] = build(d / "chat_train.txt", d / "pet/pet_train.txt",
                                 args.pet_repeat, args.stories)
    val, meta["val"] = build(d / "chat_val.txt", d / "pet/pet_val.txt", 1,
                             max(50, args.stories // 100))
    (args.out_dir / "chat_train.txt").write_text("\n\n".join(train) + "\n")
    (args.out_dir / "chat_val.txt").write_text("\n\n".join(val) + "\n")

    # The frozen regression set, tagged the same way (no event words, so
    # it measures plain chat quality in the new format).
    plain = Tagger(fits, rng, 0.0)
    frozen = [plain.tag(s)[0] if s.startswith("User: ") else s
              for s in read_samples(d / "eval/val_frozen.txt")]
    (args.out_dir / "val_frozen_tagged.txt").write_text("\n\n".join(frozen) + "\n")

    (args.out_dir / "meta.json").write_text(json.dumps(meta, indent=2) + "\n")
    for k in ("train", "val"):
        m = meta[k]
        print(f"{k}: {m['samples']:,} samples (chat {m['chat_kept']:,}, of which all-calm "
              f"{m['calm_only_kept']:,}; dropped all-calm {m['calm_only_dropped']:,}; "
              f"pet {m['pet']:,}; stories {m['stories']:,})")
        print("    moods: " + ", ".join(f"{a} {b}%" for a, b in m["moods"].items()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
