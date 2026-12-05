"""
Word-list mood classifier for short English replies. Standard library only.

Used twice:
  - tools/build_pet_mix.py tags the bot replies of the existing chat corpus,
    so the mood in the prompt tag ("Bot sad:") matches what the reply says;
  - tools/eval_mood.py scores generated replies, to measure whether the tag
    actually steers the model.

It is deliberately simple: a reply gets the mood whose phrases it contains
most often; replies with no clear signal are "calm". It will mislabel some
replies (sarcasm, negation), which is fine for steering a tiny model but
means the eval numbers are comparisons between models, not ground truth.
"""
import re

# Phrases per mood, matched on word boundaries in the lowercased reply.
# A trailing * matches any word ending ("irritat*" -> irritated, irritating).
LEXICON = {
    "happy":    ["glad", "happy", "great", "wonderful", "yay", "love it", "fun", "nice",
                 "delighted", "pleased", "fantastic", "good news", "cheer*"],
    "excited":  ["excited", "exciting", "can't wait", "cannot wait", "thrill*", "wow",
                 "woo*", "amazing", "awesome", "let's go"],
    "sad":      ["sad", "unhappy", "cry*", "tears", "upset", "heartbroken", "depress*",
                 "miserable", "terrible", "awful", "sorry to hear", "down today"],
    "scared":   ["scared", "afraid", "frighten*", "terrif*", "scary", "nervous", "worried",
                 "worry", "fear", "panic*", "eek"],
    "sleepy":   ["tired", "sleepy", "sleep*", "nap", "yawn*", "exhausted", "bedtime",
                 "go to bed", "worn out"],
    "curious":  ["wonder*", "curious", "interesting", "tell me more", "how come",
                 "i want to know", "what happened"],
    "confused": ["confused", "confusing", "don't understand", "do not understand",
                 "what do you mean", "huh", "makes no sense", "mixed up", "i'm lost"],
    "annoyed":  ["annoy*", "angry", "mad at", "irritat*", "fed up", "stop it",
                 "leave me alone", "ugh", "hmph", "so rude", "frustrat*", "sick of"],
    "bored":    ["bored", "boring", "nothing to do", "dull"],
    "lonely":   ["lonely", "alone", "miss you", "missed you", "no friends", "by myself",
                 "on my own"],
    "silly":    ["haha*", "hehe*", "lol", "silly", "funny", "joke*", "joking", "kidding",
                 "goofy"],
    "shy":      ["shy", "embarrass*", "blush*", "um", "umm", "uh"],
    "proud":    ["proud", "i did it", "i won", "nailed it", "achiev*", "accomplish*",
                 "best in"],
    "cozy":     ["cozy", "cosy", "comfy", "comfortable", "snug", "warm", "relax*",
                 "blanket"],
}

# Order used to break ties: rarer, more specific moods first, so a reply
# with "funny" and "great" counts as silly rather than happy.
PRIORITY = ["scared", "lonely", "proud", "cozy", "bored", "shy", "confused", "annoyed",
            "sleepy", "silly", "sad", "excited", "curious", "happy"]

# "not happy", "never bored", "don't worry": a negation in the 3 words
# before a phrase cancels it.
_NEG = re.compile(r"\b(not|no|never|don't|dont|isn't|wasn't|aren't|didn't|won't|nothing)\W+(\w+\W+){0,2}$")


def _compile(phrase):
    p = re.escape(phrase.rstrip("*")).replace(r"\ ", r"\s+").replace("'", "['’]")
    return re.compile(r"\b" + p + (r"\w*" if phrase.endswith("*") else r"\b"))


_PATTERNS = {m: [_compile(p) for p in ps] for m, ps in LEXICON.items()}


def scores(text):
    t = text.lower()
    out = {}
    for mood, pats in _PATTERNS.items():
        n = 0
        for p in pats:
            for hit in p.finditer(t):
                if not _NEG.search(t[max(0, hit.start() - 30):hit.start()]):
                    n += 1
        if n:
            out[mood] = n
    return out


def classify(text):
    s = scores(text)
    if not s:
        return "calm"
    best = max(s.values())
    return next(m for m in PRIORITY if s.get(m) == best)


if __name__ == "__main__":
    import sys
    for line in sys.stdin:
        print(classify(line), "\t", line.rstrip())
