from pathlib import Path
from pydub import AudioSegment
import wave

BASE_DIR = Path(__file__).resolve().parent
DATA_DIR = BASE_DIR / "data"

# Candidate locations for the Reminders folder:
cand1 = DATA_DIR / "Reminders"          # data/Reminders
cand2 = BASE_DIR / "Reminders"          # project-root Reminders

# Supported input extensions (lowercase)
INPUT_EXTS = {".wav", ".mp3", ".m4a", ".aac", ".ogg", ".flac"}

def _folder_has_audio(path: Path) -> bool:
    if not path.exists():
        return False
    for p in path.rglob("*"):
        if p.is_file() and p.suffix.lower() in INPUT_EXTS:
            return True
    return False

# Prefer cand1 if it exists AND contains audio; otherwise prefer cand2 if present.
if _folder_has_audio(cand1):
    REMINDERS_DIR = cand1
    DEST_ROOT = DATA_DIR / "Reminders_converted"
elif _folder_has_audio(cand2):
    REMINDERS_DIR = cand2
    DEST_ROOT = BASE_DIR / "Reminders_converted"
else:
    REMINDERS_DIR = cand1
    DEST_ROOT = DATA_DIR / "Reminders_converted"

print(f"Using data dir: {DATA_DIR}")
print(f"Scanning reminders at: {REMINDERS_DIR}")
print(f"Converted files will be placed in: {DEST_ROOT}")

def iter_input_files():
    """Yield audio files under REMINDERS_DIR, recursing into subfolders."""
    if not REMINDERS_DIR.exists():
        return
    for p in REMINDERS_DIR.rglob("*"):
        if p.is_file() and p.suffix.lower() in INPUT_EXTS:
            yield p

def convert(src_path: Path, dst_path: Path):
    print(f"[convert] {src_path.name} -> {dst_path.name}")
    audio = AudioSegment.from_file(src_path)
    # enforce: mono, 22050 Hz, 16-bit (2 bytes)
    audio = audio.set_channels(1).set_frame_rate(22050).set_sample_width(2)
    # Export WAV as PCM s16le (pydub defaults to PCM 16-bit for wav)
    audio.export(dst_path, format="wav")

def verify_wav(path: Path):
    with wave.open(str(path), "rb") as w:
        nch = w.getnchannels()
        fr = w.getframerate()
        sw = w.getsampwidth()
        nf = w.getnframes()
        dur = nf / float(fr) if fr else 0
        print(f"[verify] {path.name}: {nch} ch, {fr} Hz, {sw*8}-bit, {nf} frames (~{dur:.2f}s)")
        assert nch == 1, "Expected mono"
        assert fr == 22050, "Expected 22050 Hz"
        assert sw == 2, "Expected 16-bit (2-byte) samples"

def _unique_destination(base: Path) -> Path:
    """If base exists, append numeric suffix to make unique."""
    if not base.exists():
        return base
    parent = base.parent
    stem = base.stem
    suffix = base.suffix
    i = 1
    while True:
        candidate = parent / f"{stem}_{i}{suffix}"
        if not candidate.exists():
            return candidate
        i += 1

def main():
    # Ensure directories exist
    DATA_DIR.mkdir(exist_ok=True)
    REMINDERS_DIR.mkdir(parents=True, exist_ok=True)
    DEST_ROOT.mkdir(parents=True, exist_ok=True)

    any_found = False
    for src in iter_input_files():
        any_found = True
        # FLATTEN: put everything directly into DEST_ROOT (no subfolders)
        dst_name = f"{src.stem}_converted.wav"
        dst = DEST_ROOT / dst_name
        if dst.exists():
            dst = _unique_destination(dst)

        try:
            convert(src, dst)
            verify_wav(dst)
        except Exception as e:
            print(f"[error] Failed to convert {src}: {e}")

    if not any_found:
        print(f"No input audio files found in {REMINDERS_DIR} with extensions: {sorted(INPUT_EXTS)}")
    else:
        print("Conversion complete. Converted files are in:", DEST_ROOT)

if __name__ == "__main__":
    main()
