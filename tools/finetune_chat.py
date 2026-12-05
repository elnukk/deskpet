#!/usr/bin/env python3
"""
Fine-tune roneneldan/TinyStories-Instruct-3M on the chat corpus produced by
tools/prepare_chat_data.py. Runs on Apple Silicon (MPS) or CPU.

  venv/bin/python tools/finetune_chat.py --epochs 2

Writes the checkpoint to data/chat_model/ (HF format, pytorch_model.bin) —
feed that to convert_tinystories_instruct.py --model-dir data/chat_model.

Desk pet fine-tune (continues from the existing chat model; CUDA, MPS or CPU):

  python tools/finetune_chat.py --init data/chat_model_8m --data-dir data/pet_mix \
      --out-dir data/pet_model_8m --epochs 2 --lr 2e-4 \
      --sample-prompt "Bot confused shaken:" --sample-prompt "User: hi!\nBot happy:"

--resume continues an interrupted run from <out-dir>/ckpt.pt.
"""

import argparse
import math
import re
import time
from pathlib import Path

import torch
from torch.utils.data import DataLoader, TensorDataset


EOS_LIT = "<|endoftext|>"
# A bot line: "Bot: reply" (original format) or "Bot <mood> [event]: reply"
# (desk pet format, see tools/build_pet_data.py and main/pet/mood.cpp).
BOT_LINE = re.compile(r"^Bot((?: [a-z]+)*): (.*)$")


def is_chat(s: str) -> bool:
    return s.startswith("User: ") or BOT_LINE.match(s.split("\n", 1)[0]) is not None


def chat_turns(s: str):
    """Split a chat sample into (prompt, reply) turns. The prompt is exactly
    what the firmware encodes before a reply: "User: u\nBot happy:" for a
    typed message, "Bot happy held:" for an event-only turn (no User line).
    The reply has its leading space and no EOS. Stops at the first line that
    doesn't fit the format."""
    turns, lines, i = [], s.split("\n"), 0
    while i < len(lines):
        user = None
        if lines[i].startswith("User: "):
            user, i = lines[i], i + 1
            if i >= len(lines):
                break
        m = BOT_LINE.match(lines[i])
        if not m:
            break
        reply = m.group(2)
        reply = reply[:-len(EOS_LIT)] if reply.endswith(EOS_LIT) else reply
        prompt = f"Bot{m.group(1)}:"
        turns.append((f"{user}\n{prompt}" if user else prompt, " " + reply))
        i += 1
    return turns


def encode_sample(s: str, tokenizer):
    """Tokenize one sample into (ids, labels). Labels are -100 (no loss) on
    everything the model never has to produce — user turns, "Bot:" triggers,
    instruction headers — and real ids on bot replies / story bodies + EOS.

    Chat samples are encoded segment-by-segment in exactly the shapes the
    firmware feeds at inference ("User: u\\nBot happy:" or the event-only
    "Bot happy held:", then " reply", then eos; turns joined by "\\n"), so
    train- and run-time tokenizations match byte for byte."""
    eos = tokenizer.eos_token_id
    enc = lambda t: tokenizer(t, add_special_tokens=False).input_ids
    ids, labels = [], []

    def put(toks, train):
        ids.extend(toks)
        labels.extend(toks if train else [-100] * len(toks))

    if is_chat(s):
        for i, (prompt, reply) in enumerate(chat_turns(s)):
            if i > 0:
                put([198], False)                      # "\n" joiner
            put(enc(prompt), False)
            put(enc(reply), True)
            put([eos], True)                           # learn to stop
    else:
        # Story record: mask the instruction header through "Story:", train
        # on the story body. Falls back to training on everything.
        body_at = s.find("\nStory:")
        s = s[:-len(EOS_LIT)] if s.endswith(EOS_LIT) else s
        if body_at >= 0:
            cut = body_at + len("\nStory:")
            put(enc(s[:cut]), False)
            put(enc(s[cut:]), True)
        else:
            put(enc(s), True)
        put([eos], True)
    return ids, labels


def load_blocks(path: Path, tokenizer, seq_len: int):
    """Tokenize blank-line-separated samples and pack into seq_len blocks of
    (input ids, masked labels)."""
    text = path.read_text()
    samples = [s for s in text.split("\n\n") if s.strip()]
    ids, labels = [], []
    for s in samples:
        i, l = encode_sample(s, tokenizer)
        ids.extend(i)
        labels.extend(l)
    n_blocks = len(ids) // seq_len
    x = torch.tensor(ids[:n_blocks * seq_len], dtype=torch.long).view(n_blocks, seq_len)
    y = torch.tensor(labels[:n_blocks * seq_len], dtype=torch.long).view(n_blocks, seq_len)
    trained = (y != -100).float().mean().item()
    print(f"    {path.name}: {n_blocks:,} blocks, {trained*100:.0f}% of tokens in loss")
    return x, y


@torch.no_grad()
def evaluate(model, loader, device):
    model.eval()
    total, n = 0.0, 0
    for x, y in loader:
        x, y = x.to(device), y.to(device)
        out = model(x, labels=y)
        total += out.loss.item() * x.size(0)
        n += x.size(0)
    model.train()
    return total / max(n, 1)


@torch.no_grad()
def sample(model, tokenizer, device, prompt, max_new=60):
    model.eval()
    ids = tokenizer(prompt, return_tensors="pt").input_ids.to(device)
    out = model.generate(ids, max_new_tokens=max_new, do_sample=True,
                         temperature=0.8, top_k=50,
                         pad_token_id=tokenizer.eos_token_id)
    model.train()
    return tokenizer.decode(out[0][ids.shape[1]:])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data-dir", default="data")
    ap.add_argument("--out-dir", default="data/chat_model")
    ap.add_argument("--base", default="3M", choices=["1M", "3M", "8M"],
                    help="TinyStories-Instruct base model size")
    ap.add_argument("--epochs", type=int, default=2)
    ap.add_argument("--seq-len", type=int, default=256)
    ap.add_argument("--batch-size", type=int, default=32)
    ap.add_argument("--lr", type=float, default=5e-4)
    ap.add_argument("--warmup", type=int, default=200)
    ap.add_argument("--cache", default=str(Path.home() / ".cache" / "cardputer_ai"))
    ap.add_argument("--init", default=None,
                    help="start from this HF checkpoint dir instead of the base model")
    ap.add_argument("--sample-prompt", action="append", default=None,
                    help="prompt to sample after each epoch (repeatable)")
    ap.add_argument("--ckpt-every", type=int, default=500,
                    help="save <out-dir>/ckpt.pt every N steps (0 = off)")
    ap.add_argument("--resume", action="store_true", help="continue from <out-dir>/ckpt.pt")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--max-steps", type=int, default=0, help="stop early (smoke test)")
    args = ap.parse_args()
    torch.manual_seed(args.seed)

    from transformers import GPTNeoForCausalLM, GPT2TokenizerFast
    from huggingface_hub import snapshot_download

    device = ("cuda" if torch.cuda.is_available() else
              "mps" if torch.backends.mps.is_available() else "cpu")
    print(f"[+] device: {device}")

    if args.init:
        snap = args.init
        print(f"[+] starting from {snap}")
    else:
        snap = snapshot_download(repo_id=f"roneneldan/TinyStories-Instruct-{args.base}",
                                 cache_dir=args.cache,
                                 allow_patterns=["*.bin", "*.json", "merges.txt", "vocab.json"])
    tokenizer = GPT2TokenizerFast.from_pretrained(snap)
    assert tokenizer("<|endoftext|>").input_ids == [tokenizer.eos_token_id]
    model = GPTNeoForCausalLM.from_pretrained(snap).to(device)
    model.train()
    n_params = sum(p.numel() for p in model.parameters())
    print(f"[+] params: {n_params/1e6:.1f}M")

    data_dir = Path(args.data_dir)
    train_x, train_y = load_blocks(data_dir / "chat_train.txt", tokenizer, args.seq_len)
    val_x, val_y = load_blocks(data_dir / "chat_val.txt", tokenizer, args.seq_len)
    print(f"[+] train blocks: {len(train_x):,} ({len(train_x)*args.seq_len/1e6:.1f}M tokens), "
          f"val blocks: {len(val_x):,}")

    shuffle_gen = torch.Generator().manual_seed(args.seed)
    train_loader = DataLoader(TensorDataset(train_x, train_y),
                              batch_size=args.batch_size, shuffle=True, generator=shuffle_gen)
    val_loader = DataLoader(TensorDataset(val_x, val_y), batch_size=args.batch_size)

    steps_total = len(train_loader) * args.epochs
    opt = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=0.01)

    def lr_at(step):
        if step < args.warmup:
            return args.lr * step / args.warmup
        p = (step - args.warmup) / max(1, steps_total - args.warmup)
        return 1e-5 + 0.5 * (args.lr - 1e-5) * (1 + math.cos(math.pi * p))

    out = Path(args.out_dir)
    out.mkdir(parents=True, exist_ok=True)
    ckpt = out / "ckpt.pt"
    step, start_epoch, skip = 0, 0, 0
    if args.resume and ckpt.exists():
        st = torch.load(ckpt, map_location="cpu")  # optimizer state moves to the params; the RNG must stay on CPU
        model.load_state_dict(st["model"])
        opt.load_state_dict(st["opt"])
        step, start_epoch = st["step"], st["epoch"]
        skip = step - start_epoch * len(train_loader)
        shuffle_gen.set_state(st["rng"])
        print(f"[+] resumed at step {step} (epoch {start_epoch + 1})")

    prompts = args.sample_prompt or ["User: hi! how are you today?\nBot:"]
    print(f"[+] {steps_total} steps total")
    print(f"[+] initial val loss: {evaluate(model, val_loader, device):.4f}")

    t0 = time.time()
    done0 = step
    for epoch in range(start_epoch, args.epochs):
        rng_state = shuffle_gen.get_state()                  # the shuffle this epoch will use
        for bi, (x, y) in enumerate(train_loader):
            if bi < skip:
                continue
            skip = 0
            lr = lr_at(step)
            for g in opt.param_groups:
                g["lr"] = lr
            x, y = x.to(device), y.to(device)
            loss = model(x, labels=y).loss
            opt.zero_grad(set_to_none=True)
            loss.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0)
            opt.step()
            step += 1
            if step % 50 == 0:
                tok_s = (step - done0) * args.batch_size * args.seq_len / (time.time() - t0)
                print(f"    step {step}/{steps_total} loss {loss.item():.4f} "
                      f"lr {lr:.2e} ({tok_s/1e3:.0f}K tok/s)", flush=True)
            if args.max_steps and step - done0 >= args.max_steps:
                break
            if args.ckpt_every and step % args.ckpt_every == 0:
                torch.save({"model": model.state_dict(), "opt": opt.state_dict(),
                            "step": step, "epoch": epoch, "rng": rng_state}, ckpt)
        vl = evaluate(model, val_loader, device)
        print(f"[+] epoch {epoch+1}: val loss {vl:.4f}")
        for p in prompts:
            print(f"    {p!r} ->", sample(model, tokenizer, device, p).replace("\n", " | "))

    model.cpu().save_pretrained(out, safe_serialization=False)  # pytorch_model.bin
    tokenizer.save_pretrained(out)
    # Newer transformers save only tokenizer.json; the converter reads the
    # GPT-2 vocab.json + merges.txt, which fine-tuning never changes.
    import shutil
    for f in ("vocab.json", "merges.txt"):
        if not (out / f).exists() and (Path(snap) / f).exists():
            shutil.copy(Path(snap) / f, out / f)
    print(f"[+] saved to {out}")


if __name__ == "__main__":
    main()
