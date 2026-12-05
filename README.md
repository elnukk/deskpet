# Cardputer Pet

Built on [cardputer-ai](https://github.com/therezor/cardputer-ai) by REZOR (MIT), which provides the on-device inference engine, tokenizer and chat model. See `LICENSE` and `NOTICE.md`.

This runs a very small AI chatbot on an M5Stack Cardputer ADV with no internet. The Cardputer is limited with about 512 KB of working memory and 8 MB of storage (flash). The model works in tokens and knows about 13k of them. It is TinyTalk, built on a model trained on simple children's-story English, with about 8M parameters.

Even 8M parameters would take 32 MB, so this is what the original repo does:

- Normally each parameter is stored as a precise 32-bit number. Here each one is rounded to 4 bits. It's like turning a photo with millions of colors into one with 16 colors per patch. Rougher, but clearly the same picture!
- The model never gets loaded. The chip can read flash directly as if it were memory, so the model is streamed for each token.
  - The catch: one token means reading through about 5 MB of flash. Flash is slow, which is why it manages about 4-5 tokens per second.

**Memory.** To guess the next word, the model has to consider the earlier words. Reworking every earlier word each time is wasteful, so after processing a word it saves a compact summary of it in RAM (the KV cache). There's room for about 80 tokens of notes. When it fills up, older notes are dropped.

## My changes

On each new message, the program used to:

- wipe the cache,
- build a fresh prompt with the recent conversation + the new message,
- process that whole prompt to rebuild the cache,
- then write the reply.

Most of that prompt was text it had already processed, so re-reading 50 tokens took 10 seconds.

**Fix 1: keep the cache.** When a reply finishes, keep the existing notes and process only the new tokens. Reading went from about 50 tokens in 10.6 s to 12 tokens in 1.7 s.

**Fix 2: skip the guessing step while reading.** While reading my message the program doesn't need guesses, because it already knows the next word is what I typed. Reading got about a third faster per token.

## The desk pet

Here is my goal: turn the chatbot into a desk pet that senses the world around it, has moods, reacts to me and makes sounds.

First I needed to know how much RAM and flash each feature costs, so nothing runs out. I tried different ways of telling the model the pet's mood and what just happened. Quirk: a word costs more tokens at the start of a line, so the mood and event are folded into the reply cue: `Bot sleepy alone:`.

The model isn't good enough to pick moods, so a small mood engine of plain rules does it nstead. shaken = dizzy and confused, left alone for 30 minutes = sleepy. The model still pauses before replying, so the pause will be filled with things that don't need it such as face changes and a little chirp.

**Personality has 3 layers:**

1. Behavior packs: a JSON file defining moods, reactions and sounds (`packs/newborn/pack.json`).
2. Persona tags: an experiment in steering the model's style with a word in the prompt.
3. Voice packs: retraining the model on new example dialogue (`data/pet/fragments.txt`).

The model was retrained so the mood and event in the cue steer what it says, and the pet now speaks up by itself after an event.

<p>
  <img src="media/held.png" width="32%" alt="picked up: Um, okay. Just be gentle.">
  <img src="media/shaken.png" width="32%" alt="shaken: What was that?">
  <img src="media/back.png" width="32%" alt="back after 10 minutes: Hi again!">
</p>

Moods (15): calm, happy, sad, sleepy, scared, curious, confused, annoyed, excited, bored, lonely, silly, shy, proud, cozy

Events (21): held, down, tilted, shaken, bumped, loud, applause, alone, quiet, back, hungry, plus dark, bright, night, morning, close, away, home, bed, magnet, found for the planned sensors (light, IR, dock switch, magnet)

## Build and flash

Edit the pack JSON if you like, then build and flash over USB with PlatformIO:

```sh
pio run -t upload
```

## TODO

- Animated UI
- Voice: SAM, a retro robot speech (TBD)
- Code-generated babble and chirps
