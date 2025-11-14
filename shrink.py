import os, wave, audioop, shutil, argparse, sys

def find_biggest_wav(root):
    best_path, best_size = None, -1
    for dirpath, _, filenames in os.walk(root):
        for fn in filenames:
            if fn.lower().endswith(".wav"):
                p = os.path.join(dirpath, fn)
                try:
                    sz = os.path.getsize(p)
                except OSError:
                    continue
                if sz > best_size:
                    best_size, best_path = sz, p
    return best_path, best_size

def load_wav(path):
    with wave.open(path, "rb") as wf:
        nch = wf.getnchannels()
        sw  = wf.getsampwidth()
        fr  = wf.getframerate()
        nf  = wf.getnframes()
        data = wf.readframes(nf)
    return data, nch, sw, fr

def save_wav(path, data, rate):
    tmp = path + ".tmp"
    with wave.open(tmp, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(rate)
        wf.writeframes(data)
    return tmp

def ensure_pcm16_mono(data, nch, sw):
    # Make mono if needed (average L+R)
    if nch > 1:
        data = audioop.tomono(data, sw, 0.5, 0.5)
        nch = 1
    # Convert to 16-bit if needed
    if sw != 2:
        data = audioop.lin2lin(data, sw, 2)
        sw = 2
    return data, nch, sw

def resample_to(data, sw, inrate, outrate):
    if inrate == outrate:
        return data
    if inrate <= 0 or outrate <= 0:
        raise ValueError("Invalid sample rates")
    converted, _ = audioop.ratecv(data, sw, 1, inrate, outrate, None)
    return converted

def main():
    ap = argparse.ArgumentParser(description="Shrink biggest WAV by resampling to target rate (default 16 kHz)")
    ap.add_argument("root", help="Root folder to scan (e.g. ...\\sound\\data\\Reminders_converted)")
    ap.add_argument("--rate", type=int, default=16000, help="Target sample rate (default 16000)")
    ap.add_argument("--no-backup", action="store_true", help="Do not create .bak of original")
    args = ap.parse_args()

    root = os.path.abspath(args.root)
    if not os.path.exists(root):
        print(f"Root not found: {root}")
        sys.exit(1)

    biggest, size_bytes = find_biggest_wav(root)
    if not biggest:
        print("No .wav files found.")
        sys.exit(1)

    print(f"Biggest: {biggest} ({size_bytes} bytes)")
    data, nch, sw, fr = load_wav(biggest)
    print(f"Format: {fr} Hz, {nch} ch, {sw*8}-bit")

    data, nch, sw = ensure_pcm16_mono(data, nch, sw)
    data = resample_to(data, sw, fr, args.rate)

    tmp = save_wav(biggest, data, args.rate)
    new_size = os.path.getsize(tmp)
    print(f"New size: {new_size} bytes @ {args.rate} Hz mono 16-bit")

    bak = biggest + ".bak"
    if not args.no_backup:
        if os.path.exists(bak):
            os.remove(bak)
        shutil.move(biggest, bak)   # keep a backup
    else:
        os.remove(biggest)

    os.replace(tmp, biggest)
    print("Replaced original with resampled file.")
    if not args.no_backup:
        print(f"Backup saved as: {bak}")

if __name__ == "__main__":
    main()
