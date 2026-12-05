#!/usr/bin/env python3
"""
Does the mood tag steer the model? Generates replies under every trained mood
and scores them with tools/mood_lexicon.py.

For each mood M it reports:
  match   share of replies the lexicon reads as M
  chance  share read as M when the tag says "calm" instead (same prompts):
          how often M shows up without being asked for
A working fine-tune has match well above chance for most moods.

For event-only prompts ("Bot sleepy alone:") it also reports how often the
reply mentions the event (shares a content word with that event's openers in
data/pet/fragments.txt) and the average reply length in words.

  python tools/eval_mood.py --model-dir data/pet_model_8m [--n 4]

Needs torch + transformers.
"""
import argparse
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from mood_lexicon import classify  # noqa: E402

USER_PROMPTS = [
    "hi! how are you today?", "what are you doing?", "tell me about your day.",
    "do you want to play a game?", "i had a long day at school.", "what do you think of rain?",
    "i made a sandwich.", "look at my new shoes!",
]
STOP = set("a an the i im i'm me my you your is it it's its so oh to of and on in at what was "
           "that this be am are now up down hey hi too".split())


def event_words(fragments):
    words, cur = defaultdict(set), None
    for line in fragments.read_text().splitlines():
        m = re.fullmatch(r"\[event ([a-z]+)\]", line.strip())
        if m:
            cur = m.group(1)
            continue
        if line.startswith("[") or line.startswith("#"):
            cur = None if line.startswith("[") else cur
            continue
        if cur and line.strip() and not line.startswith("fits:"):
            words[cur] |= {w for w in re.findall(r"[a-z']+", line.lower()) if w not in STOP}
    return words


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--model-dir", required=True)
    ap.add_argument("--n", type=int, default=4, help="samples per prompt")
    ap.add_argument("--temp", type=float, default=0.8)
    ap.add_argument("--json", default=None, help="also write results here")
    args = ap.parse_args()

    import torch
    from transformers import GPTNeoForCausalLM, GPT2TokenizerFast
    torch.manual_seed(0)
    device = ("cuda" if torch.cuda.is_available() else
              "mps" if torch.backends.mps.is_available() else "cpu")
    tok = GPT2TokenizerFast.from_pretrained(args.model_dir)
    model = GPTNeoForCausalLM.from_pretrained(args.model_dir).to(device).eval()

    words = json.loads((ROOT / "packs/trained_words.json").read_text())
    moods, events = words["moods"], list(words["events"])
    ev_words = event_words(ROOT / "data/pet/fragments.txt")

    @torch.no_grad()
    def gen(prompts):
        out = []
        for i in range(0, len(prompts), 32):
            batch = prompts[i:i + 32]
            tok.padding_side = "left"
            tok.pad_token = tok.eos_token
            enc = tok(batch, return_tensors="pt", padding=True).to(device)
            ids = model.generate(**enc, max_new_tokens=32, do_sample=True, temperature=args.temp,
                                 top_p=0.9, pad_token_id=tok.eos_token_id)
            for row in ids[:, enc.input_ids.shape[1]:]:
                text = tok.decode(row, skip_special_tokens=False)
                out.append(text.split("<|endoftext|>")[0].strip())
        return out

    def chat_prompts(tag):
        return [f"User: {u}\nBot {tag}:" for u in USER_PROMPTS for _ in range(args.n)]

    def classify_all(replies):
        return [classify(r) for r in replies]

    calm_labels = classify_all(gen(chat_prompts("calm")))
    res = {"chat": {}, "events": {}}
    print(f"{'mood':10s} {'match':>6s} {'chance':>6s}   example")
    for m in moods:
        replies = gen(chat_prompts(m))
        labels = classify_all(replies)
        match = sum(l == m for l in labels) / len(labels)
        chance = sum(l == m for l in calm_labels) / len(calm_labels)
        res["chat"][m] = {"match": match, "chance": chance, "examples": replies[:3]}
        print(f"{m:10s} {match:6.0%} {chance:6.0%}   {replies[0][:60]!r}")

    print(f"\n{'event':10s} {'mention':>7s} {'words':>5s}   example")
    for w in events:
        prompts = [f"Bot {m} {w}:" for m in moods for _ in range(max(1, args.n // 2))]
        replies = gen(prompts)
        mention = sum(bool(set(re.findall(r"[a-z']+", r.lower())) & ev_words[w])
                      for r in replies) / len(replies)
        length = sum(len(r.split()) for r in replies) / len(replies)
        res["events"][w] = {"mention": mention, "words": length, "examples": replies[:3]}
        print(f"{w:10s} {mention:7.0%} {length:5.1f}   {replies[0][:60]!r}")

    avg = lambda d, k: sum(v[k] for v in d.values()) / len(d)
    print(f"\naverage: mood match {avg(res['chat'], 'match'):.0%} (chance "
          f"{avg(res['chat'], 'chance'):.0%}), event mention {avg(res['events'], 'mention'):.0%}, "
          f"event reply {avg(res['events'], 'words'):.1f} words")
    if args.json:
        Path(args.json).write_text(json.dumps(res, indent=2) + "\n")


if __name__ == "__main__":
    main()
