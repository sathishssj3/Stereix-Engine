"""LoRA fine-tuning pipeline for Qwen2.5-1.5B/3B or Llama-3.2-3B Edge Repair.

Usage:
  1. Validate dataset & ChatML formatting offline:
       python scripts/ai_training/train_lora_repair.py --dry-run
  2. Train LoRA adapter on GPU (requires transformers, peft, trl, datasets):
       python scripts/ai_training/train_lora_repair.py --base-model Qwen/Qwen2.5-3B-Instruct --output-dir models/lora_repair
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
from typing import Any, Dict, List


def load_jsonl(path: Path) -> List[Dict[str, Any]]:
    rows: List[Dict[str, Any]] = []
    for i, line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        line = line.strip()
        if not line:
            continue
        obj = json.loads(line)
        msgs = obj.get("messages")
        if not isinstance(msgs, list) or len(msgs) != 3:
            raise ValueError(f"Line {i}: expected 3-message ChatML record")
        for role_expected, msg in zip(("system", "user", "assistant"), msgs):
            if msg.get("role") != role_expected or not isinstance(msg.get("content"), str):
                raise ValueError(f"Line {i}: invalid role/content for {role_expected}")
        # Verify assistant target parses cleanly as JSON
        json.loads(msgs[2]["content"])
        rows.append(obj)
    return rows


def format_chatml(messages: List[Dict[str, str]]) -> str:
    parts = []
    for m in messages:
        parts.append(f"<|im_start|>{m['role']}\n{m['content']}<|im_end|>")
    return "\n".join(parts)


def main() -> None:
    parser = argparse.ArgumentParser(description="Fine-tune Qwen/Llama LoRA for Stereix Profile v2 edge repair")
    parser.add_argument(
        "--dataset",
        type=Path,
        default=Path(__file__).resolve().parent / "data" / "lora_repair_dataset.jsonl",
    )
    parser.add_argument("--base-model", default="Qwen/Qwen2.5-3B-Instruct")
    parser.add_argument("--output-dir", type=Path, default=Path("models/stereix_lora_repair"))
    parser.add_argument("--epochs", type=int, default=3)
    parser.add_argument("--lora-r", type=int, default=16)
    parser.add_argument("--lora-alpha", type=int, default=32)
    parser.add_argument("--load-in-4bit", action="store_true", help="Enable 4-bit NF4 QLoRA (required for 7B/8B on L4/T4)")
    parser.add_argument("--dry-run", action="store_true", help="Validate dataset & ChatML schema without downloading weights")
    args = parser.parse_args()

    rows = load_jsonl(args.dataset)
    formatted = [{"text": format_chatml(r["messages"])} for r in rows]

    if args.dry_run:
        print(f"[DRY-RUN PASS] Validated {len(formatted)} LoRA SFT records from {args.dataset}")
        print(f"  -> Base model target: {args.base_model} (r={args.lora_r}, alpha={args.lora_alpha}, 4bit={args.load_in_4bit})")
        print(f"  -> Sample formatted tokens chars: {len(formatted[0]['text'])}")
        return

    try:
        import torch
        from datasets import Dataset
        from peft import LoraConfig, prepare_model_for_kbit_training
        from transformers import AutoModelForCausalLM, AutoTokenizer, BitsAndBytesConfig
        from trl import SFTConfig, SFTTrainer
    except ImportError as exc:
        raise RuntimeError(
            "Full LoRA training requires torch, transformers, peft, trl, and datasets (plus bitsandbytes for --load-in-4bit). "
            "Run with --dry-run to validate offline or install those packages in Colab."
        ) from exc

    use_bf16 = torch.cuda.is_available() and torch.cuda.is_bf16_supported()
    compute_dtype = torch.bfloat16 if use_bf16 else torch.float16

    tokenizer = AutoTokenizer.from_pretrained(args.base_model, use_fast=True)
    if tokenizer.pad_token is None:
        tokenizer.pad_token = tokenizer.eos_token

    model_kwargs = {"device_map": "auto", "torch_dtype": compute_dtype}
    if args.load_in_4bit:
        model_kwargs["quantization_config"] = BitsAndBytesConfig(
            load_in_4bit=True,
            bnb_4bit_quant_type="nf4",
            bnb_4bit_use_double_quant=True,
            bnb_4bit_compute_dtype=compute_dtype,
        )

    model = AutoModelForCausalLM.from_pretrained(args.base_model, **model_kwargs)
    if args.load_in_4bit:
        model = prepare_model_for_kbit_training(model)

    peft_cfg = LoraConfig(
        r=args.lora_r,
        lora_alpha=args.lora_alpha,
        lora_dropout=0.05,
        bias="none",
        task_type="CAUSAL_LM",
        target_modules=["q_proj", "k_proj", "v_proj", "o_proj", "gate_proj", "up_proj", "down_proj"],
    )
    train_ds = Dataset.from_list(formatted)
    sft_cfg = SFTConfig(
        output_dir=str(args.output_dir),
        num_train_epochs=args.epochs,
        per_device_train_batch_size=2,
        gradient_accumulation_steps=2,
        learning_rate=3e-4,
        warmup_steps=10,
        lr_scheduler_type="cosine",
        logging_steps=20,
        save_strategy="no",
        bf16=use_bf16,
        fp16=not use_bf16 and torch.cuda.is_available(),
        gradient_checkpointing=True,
        dataset_text_field="text",
    )
    trainer = SFTTrainer(model=model, args=sft_cfg, train_dataset=train_ds, peft_config=peft_cfg, processing_class=tokenizer)
    trainer.train()
    trainer.save_model(str(args.output_dir))
    print(f"[DONE] Saved LoRA adapter weights for Cloudflare Workers AI upload -> {args.output_dir}")


if __name__ == "__main__":
    main()
