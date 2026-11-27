#!/usr/bin/env python3
"""Yumu Studio local ASR bridge for transcribe.cpp.

Two modes share one engine and one model layout:

    local_asr_runner.py transcribe.cpp MODEL_PATH AUDIO_WAV OUTPUT_SRT \
        LANGUAGE DEVICE PRECISION [GLOSSARY_JSON]

    local_asr_runner.py --serve            (newline-delimited JSON on stdin/stdout)

The one-shot form is the outward-compatible contract kept for manual runners.
The serve form keeps the model resident across jobs so a new video does not pay
the model-load cost again, and it streams segments/progress instead of buffering
a whole SRT file.

Serve requests:
    {"op":"transcribe","wav":...,"model":...,"device":...,"threads":N,
     "language":...,"translate":false,"prompt":...,"glossary":...}
    {"op":"unload"} / {"op":"shutdown"}

Serve events (one per line, each prefixed with `YUMU_EVENT:`):
    YUMU_EVENT:{"op":"ready","proto":1}
    YUMU_EVENT:{"op":"progress","pct":37,"eta":42.5}
    YUMU_EVENT:{"op":"seg","t0":1200,"t1":3000,"text":"...","conf":-0.21}
    YUMU_EVENT:{"op":"warning","text":"..."}
    YUMU_EVENT:{"op":"done","count":123}
    YUMU_EVENT:{"op":"error","text":"..."}
"""
import array
import json
import math
import os
import re
import sys
import time
import wave
from pathlib import Path

PROTO_VERSION = 1
# Per-chunk RMS target for quiet recordings; capped by the chunk peak so the
# normaliser can never clip.
TARGET_RMS = 0.08


def _emit(obj):
    # Prefix lets the Qt side ignore anything the native runtime prints on
    # stdout: only our own lines are ever parsed as events.
    sys.stdout.buffer.write(b"YUMU_EVENT:" + json.dumps(obj, ensure_ascii=False).encode("utf-8") + b"\n")
    sys.stdout.buffer.flush()


def write_srt(segments, output):
    def stamp(seconds):
        ms = max(0, int(float(seconds) * 1000))
        h, ms = divmod(ms, 3600000)
        m, ms = divmod(ms, 60000)
        s, ms = divmod(ms, 1000)
        return f"{h:02d}:{m:02d}:{s:02d},{ms:03d}"

    with open(output, "w", encoding="utf-8") as f:
        cue_index = 1
        for segment in segments:
            start, end, text = segment[0], segment[1], segment[2]
            text = _clean_asr_text(text)
            if not text:
                continue
            start = max(0.0, float(start))
            end = max(start + 0.001, float(end))
            f.write(f"{cue_index}\n{stamp(start)} --> {stamp(end)}\n{text}\n\n")
            cue_index += 1


def _load_glossary_terms(path):
    if not path:
        return []
    try:
        with open(path, "r", encoding="utf-8") as f:
            data = json.load(f)
    except Exception:
        return []
    terms = []
    for item in data if isinstance(data, list) else []:
        if not isinstance(item, dict):
            continue
        term = str(item.get("replacement") or item.get("term") or "").strip()
        if term:
            terms.append(term)
    return terms


def _select_top_glossary_terms(terms, max_terms):
    """Lightweight H-PRM: prioritize CJK/long terms, preserve original order."""
    if max_terms <= 0 or len(terms) <= max_terms:
        return terms
    scored = []
    for idx, term in enumerate(terms):
        t = term.strip()
        cjk = sum(1 for ch in t if ('\u4e00' <= ch <= '\u9fff')
                  or ('\u3400' <= ch <= '\u4dbf')
                  or ('\u3000' <= ch <= '\u303f'))
        scored.append((cjk * 10 + len(t), idx, term))
    scored.sort(key=lambda x: (-x[0], x[1]))
    keep = {idx for _, idx, _ in scored[:max_terms]}
    return [terms[i] for i in range(len(terms)) if i in keep]


def _load_glossary_terms_limited(path, max_terms):
    raw = _load_glossary_terms(path)
    if not raw:
        return []
    if len(raw) > max_terms:
        raw = _select_top_glossary_terms(raw, max_terms)
        print(f"Glossary: truncated to {len(raw)} terms", file=sys.stderr)
    seen = set()
    out = []
    for term in raw:
        key = term.strip().lower()
        if not key or key in seen:
            continue
        seen.add(key)
        out.append(term.strip())
    return out


def _natural_prompt(terms):
    if not terms:
        return ""
    joined = "、".join(terms[:30])
    prompt = f"這段音訊涉及以下專有名詞與關鍵術語，請保持拼寫一致：{joined}。"
    return prompt[:800]


def _clean_asr_text(text):
    normalized = re.sub(r"<\|[^>]+\|>", "", str(text))
    return re.sub(r"\s+", " ", normalized).strip()


def _split_sentences(text):
    normalized = _clean_asr_text(text)
    if not normalized:
        return []
    parts = re.findall(r".+?(?:[。！？!?；;]+|$)", normalized)
    return [part.strip() for part in parts if part.strip()]


def _estimated_sentence_segments(text, duration):
    sentences = _split_sentences(text)
    if not sentences:
        return []
    if len(sentences) == 1:
        return [(0.0, duration, sentences[0])]
    weights = [max(1, len(re.sub(r"\s+", "", sentence))) for sentence in sentences]
    total = float(sum(weights))
    out = []
    start = 0.0
    for index, (sentence, weight) in enumerate(zip(sentences, weights)):
        end = duration if index == len(sentences) - 1 else start + duration * weight / total
        out.append((start, end, sentence))
        start = end
    return out


def _speech_regions(samples, rate, max_region_seconds=30.0, fallback_to_full=True):
    """Find speech-like regions with an energy pass; no extra model needed.

    Chunks are balanced for the decoder: a quiet cut point near the target
    length, a 0.35 s pad so boundary words survive, and very short islands are
    folded back into their neighbour instead of becoming one-word cues.
    """
    frame_size = max(1, int(rate * 0.03))
    energies = []
    for start in range(0, len(samples), frame_size):
        frame = samples[start:start + frame_size]
        if frame:
            energies.append(math.sqrt(sum(float(value) * float(value) for value in frame) / len(frame)))
    if not energies:
        return [(0, len(samples))] if fallback_to_full else []

    ordered = sorted(energies)
    noise_count = max(1, len(ordered) // 5)
    noise_floor = sum(ordered[:noise_count]) / noise_count
    peak = max(energies)
    threshold = max(0.008, noise_floor * 2.5, peak * 0.08)
    voiced = [energy >= threshold for energy in energies]

    gap_frames = max(1, int(0.30 / 0.03))
    short_frames = max(1, int(0.15 / 0.03))
    index = 0
    while index < len(voiced):
        if voiced[index]:
            index += 1
            continue
        end = index
        while end < len(voiced) and not voiced[end]:
            end += 1
        if index > 0 and end < len(voiced) and end - index <= gap_frames:
            voiced[index:end] = [True] * (end - index)
        index = end

    regions = []
    index = 0
    while index < len(voiced):
        if not voiced[index]:
            index += 1
            continue
        end = index
        while end < len(voiced) and voiced[end]:
            end += 1
        if end - index >= short_frames:
            pad = int(0.35 * rate)
            regions.append((max(0, index * frame_size - pad),
                            min(len(samples), end * frame_size + pad)))
        index = end

    if not regions:
        return [(0, len(samples))] if fallback_to_full else []

    merged = []
    merge_gap = int(0.45 * rate)
    for start, end in regions:
        if merged and start - merged[-1][1] <= merge_gap:
            merged[-1] = (merged[-1][0], end)
        else:
            merged.append((start, end))

    max_region = max(1, int(max_region_seconds * rate))
    split_regions = []
    for start, end in merged:
        while end - start > max_region:
            target = start + max_region
            search_start = max(start + int(4 * rate), target - int(2.0 * rate))
            search_end = min(end - int(1.0 * rate), target + int(2.0 * rate))
            if search_start >= search_end:
                cut = target
            else:
                first = max(0, search_start // frame_size)
                last = min(len(energies) - 1, search_end // frame_size)
                quiet = min(range(first, last + 1), key=lambda item: energies[item])
                cut = max(start + int(2 * rate), quiet * frame_size)
            split_regions.append((start, cut))
            start = cut
        if end > start:
            split_regions.append((start, end))

    # Fold tiny islands into a neighbour so the decoder never sees one-word
    # chunks (a common source of boundary duplication).
    min_region = int(1.0 * rate)
    balanced = []
    for start, end in split_regions:
        if (balanced and (end - start < min_region or start - balanced[-1][1] <= int(0.3 * rate))
                and end - balanced[-1][0] <= max_region):
            balanced[-1] = (balanced[-1][0], end)
        else:
            balanced.append((start, end))
    return balanced or ([(0, len(samples))] if fallback_to_full else [])


def _normalize(chunk, rate):
    """Per-chunk RMS normalisation with a peak guard (accuracy, cheap)."""
    if not chunk or len(chunk) > rate * 90:
        return chunk
    peak = max(abs(value) for value in chunk)
    if peak <= 1e-4:
        return chunk
    rms = math.sqrt(sum(value * value for value in chunk) / len(chunk))
    if rms <= 1e-5:
        return chunk
    gain = min(TARGET_RMS / rms, 0.97 / peak)
    gain = max(0.25, min(gain, 8.0))
    if abs(gain - 1.0) < 0.02:
        return chunk
    return array.array("f", (value * gain for value in chunk))


def _overlap_strip(tail, text):
    """Drop the duplicated head produced by overlapping chunks."""
    if not tail or not text:
        return text
    head = text[:30]
    for size in range(min(len(tail), len(head)), 3, -1):
        if tail.endswith(head[:size]):
            return text[size:].lstrip()
    return text


def _confidence(segment):
    for name in ("avg_logprob", "logprob"):
        try:
            return float(getattr(segment, name))
        except Exception:
            continue
    return None


def _read_wav(path):
    with wave.open(str(path), "rb") as f:
        if f.getnchannels() != 1 or f.getsampwidth() != 2:
            raise RuntimeError("runner requires mono 16-bit WAV")
        raw = f.readframes(f.getnframes())
        rate = f.getframerate()
    values = array.array("h")
    values.frombytes(raw)
    return array.array("f", (value / 32768.0 for value in values)), rate


def _normalize_device(value):
    value = (value or "auto").strip().lower()
    aliases = {"automatic": "auto", "gpu": "auto", "gpu/cuda": "auto",
               "cuda": "auto", "gpu/vulkan": "vulkan"}
    value = aliases.get(value.replace(" ", ""), value)
    if value not in {"auto", "cpu", "vulkan"}:
        raise RuntimeError(f"unknown compute device: {value}")
    return value


def _runtime_language(capabilities, language):
    """Some families (Nemotron) take BCP-47 locales rather than bare codes."""
    code = (language or "").strip()
    if not code or code == "auto":
        return None
    languages = list(capabilities.languages or [])
    if code in languages:
        return code
    prefix = code.lower() + "-"
    for candidate in languages:
        if candidate.lower().startswith(prefix):
            return candidate
    return code


def _load_model(transcribe_cpp, model_path, requested_device):
    try:
        return transcribe_cpp.Model(str(model_path), backend=requested_device)
    except Exception as exc:
        if requested_device == "cpu":
            raise
        print(f"YUMU_WARNING: transcribe.cpp could not start the GPU backend; using CPU: {exc}",
              file=sys.stderr)
        return transcribe_cpp.Model(str(model_path), backend="cpu")


def _run_model(session, model, samples, rate, capabilities, language, task,
               prompt, vocabulary, sink=None):
    """Decode the audio and stream events through sink(kind, *args).

    sink is None for the one-shot CLI, which just collects the segments.
    """
    timestamp_kind = capabilities.max_timestamp_kind
    max_audio_ms = capabilities.max_audio_ms or 0
    needs_chunks = timestamp_kind == "none" or max_audio_ms > 0
    max_region_seconds = 30.0
    if max_audio_ms > 0:
        max_region_seconds = min(max_region_seconds, max_audio_ms / 1000.0)
    max_region_seconds = max(1.0, max_region_seconds)

    if needs_chunks:
        regions = _speech_regions(samples, rate, max_region_seconds=max_region_seconds)
    else:
        regions = [(0, len(samples))]

    base_options = {
        "task": task,
        "language": _runtime_language(capabilities, language),
        "timestamps": "segment" if timestamp_kind != "none" else "none",
    }
    if vocabulary and model.supports("vocabulary"):
        base_options["vocabulary"] = vocabulary

    segments = []
    tail = ""
    last_end = 0.0
    total = max(1, len(samples))
    started = time.monotonic()

    for start, end in regions:
        if end <= start:
            continue
        chunk = _normalize(samples[start:end], rate)
        options = dict(base_options)
        if prompt and model.supports("context_prompt"):
            # Carry the previous cue into the next chunk: Whisper conditions on
            # preceding text, so this keeps sentences coherent across a cut.
            options["prompt"] = prompt if not tail else (prompt[:600] + " " + tail[-200:])[:800]

        result = session.run(chunk, **options)
        chunk_start = start / rate
        duration = (end - start) / rate
        produced = []
        for segment in list(result.segments or []):
            text = _clean_asr_text(segment.text)
            if not text:
                continue
            produced.append((
                chunk_start + max(0, segment.t0_ms) / 1000.0,
                chunk_start + max(segment.t0_ms, segment.t1_ms) / 1000.0,
                text,
                _confidence(segment),
            ))
        if not produced:
            produced = [
                (chunk_start + local_start, chunk_start + local_end, text, None)
                for local_start, local_end, text in _estimated_sentence_segments(result.text, duration)
            ]

        for position, (t0, t1, text, conf) in enumerate(produced):
            if position == 0 and tail:
                text = _overlap_strip(tail, text)
                if not text:
                    continue
            if segments and text == segments[-1][2]:
                continue
            t0 = max(t0, last_end)
            if t1 <= t0:
                t1 = t0 + 0.4
            segments.append((t0, t1, text, conf))
            last_end = t1
            if sink:
                sink("seg", t0, t1, text, conf)
        if segments:
            tail = segments[-1][2][-200:]

        elapsed = time.monotonic() - started
        fraction = min(1.0, max(start, end) / total)
        pct = 5 + int(90 * fraction)
        eta = (elapsed / fraction - elapsed) if fraction > 0.02 else -1.0
        if sink:
            sink("progress", pct, max(0.0, eta))
    return segments


def _run_one_shot(transcribe_cpp, argv):
    engine, model_path, audio, output, language = argv[1:6]
    requested_device = argv[6] if len(argv) >= 7 else "auto"
    glossary_path = argv[8] if len(argv) >= 9 else None
    if engine.strip().lower() not in {"transcribe.cpp", "transcribe-cpp"}:
        raise RuntimeError(f"unsupported engine: {engine}")

    model_path = Path(model_path)
    if not model_path.is_file():
        raise RuntimeError(f"model file not found: {model_path}")

    device = _normalize_device(requested_device)
    model = _load_model(transcribe_cpp, model_path, device)
    try:
        capabilities = model.capabilities
        on_gpu = model.device.device_type in {"gpu", "igpu"}
        threads = 1 if on_gpu else max(1, int(os.environ.get("YUMU_ASR_THREADS", "4") or 4))
        prompt = (os.environ.get("YUMU_ASR_PROMPT") or "").strip()[:800]
        terms = _load_glossary_terms_limited(glossary_path, 30)
        if not prompt and terms and model.supports("context_prompt"):
            prompt = _natural_prompt(terms)

        task = "transcribe"
        if os.environ.get("YUMU_ASR_TRANSLATE", "").strip() == "1":
            if capabilities.supports_translate:
                task = "translate"
            else:
                print("YUMU_WARNING: the selected model does not support translation; transcribing instead.",
                      file=sys.stderr)

        samples, rate = _read_wav(audio)
        with model.session(n_threads=threads) as session:
            segments = _run_model(session, model, samples, rate, capabilities, language,
                                  task, prompt, terms)
        write_srt(segments, output)
    finally:
        model.close()


def _serve(transcribe_cpp):
    """Resident mode: keep the model loaded, decode one request at a time."""
    model = None
    model_key = None
    _emit({"op": "ready", "proto": PROTO_VERSION})

    for raw in sys.stdin.buffer:
        line = raw.decode("utf-8", "replace").strip()
        if not line:
            continue
        try:
            request = json.loads(line)
        except Exception:
            continue
        op = request.get("op")

        if op == "shutdown":
            break
        if op == "unload":
            if model is not None:
                model.close()
                model = None
                model_key = None
            _emit({"op": "ok"})
            continue
        if op != "transcribe":
            continue

        try:
            key = (request.get("model"), (request.get("device") or "auto").lower())
            if model is None or key != model_key:
                if model is not None:
                    model.close()
                    model = None
                model = _load_model(transcribe_cpp, request["model"],
                                    _normalize_device(request.get("device")))
                model_key = key

            capabilities = model.capabilities
            on_gpu = model.device.device_type in {"gpu", "igpu"}
            threads = 1 if on_gpu else max(1, int(request.get("threads") or 4))
            prompt = (request.get("prompt") or "").strip()[:800]
            terms = _load_glossary_terms_limited(request.get("glossary"), 30)
            if not prompt and terms and model.supports("context_prompt"):
                prompt = _natural_prompt(terms)

            task = "transcribe"
            if request.get("translate"):
                if capabilities.supports_translate:
                    task = "translate"
                else:
                    _emit({"op": "warning",
                           "text": "the selected model does not support translation; transcribing instead."})

            samples, rate = _read_wav(request["wav"])

            def sink(kind, *args):
                if kind == "seg":
                    t0, t1, text, conf = args
                    event = {"op": "seg", "t0": int(t0 * 1000), "t1": int(t1 * 1000), "text": text}
                    if conf is not None:
                        event["conf"] = conf
                    _emit(event)
                elif kind == "progress":
                    pct, eta = args
                    _emit({"op": "progress", "pct": pct, "eta": eta})

            with model.session(n_threads=threads) as session:
                segments = _run_model(session, model, samples, rate, capabilities,
                                      request.get("language") or "auto", task,
                                      prompt, terms, sink=sink)
            count = len(segments)
            # Free the per-job PCM buffer; the model stays warm for the next job.
            del samples
            del segments
            _emit({"op": "done", "count": count})
        except Exception as exc:
            _emit({"op": "error", "text": f"{type(exc).__name__}: {exc}"[:1000]})

    if model is not None:
        model.close()


def main(argv):
    # --serve must be checked before the positional contract: in that mode the
    # remaining argv is ignored and everything travels over stdin/stdout.
    serve_mode = len(argv) >= 2 and argv[1] == "--serve"
    if not serve_mode and len(argv) not in {8, 9}:
        raise SystemExit(
            "usage: local_asr_runner.py transcribe.cpp MODEL_PATH AUDIO_WAV OUTPUT_SRT "
            "LANGUAGE DEVICE PRECISION [GLOSSARY_JSON]\n"
            "       local_asr_runner.py --serve"
        )

    try:
        import transcribe_cpp
    except Exception as exc:
        raise RuntimeError(
            "transcribe.cpp runtime is not installed. Open Settings -> Engines and install it."
        ) from exc

    if serve_mode:
        _serve(transcribe_cpp)
    else:
        _run_one_shot(transcribe_cpp, argv)


if __name__ == "__main__":
    try:
        main(sys.argv)
    except Exception as exc:
        print(f"local ASR runner error: {exc}", file=sys.stderr)
        raise
