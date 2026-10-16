import wave
import struct

def analyze_audio(filename):
    w = wave.open(filename, 'rb')
    num_frames = w.getnframes()
    rate = w.getframerate()
    width = w.getsampwidth()
    channels = w.getnchannels()
    raw_data = w.readframes(num_frames)
    w.close()
    
    fmt = {1: 'b', 2: 'h', 4: 'i'}[width]
    samples = struct.unpack(f'<{num_frames * channels}{fmt}', raw_data)
    mono = samples[::channels]
    
    threshold = 1000
    glitches = []
    for i in range(1, len(mono)):
        if abs(mono[i] - mono[i-1]) > threshold:
            glitches.append(i)

    clean_glitches = []
    if len(glitches) > 0:
        clean_glitches.append(glitches[0])
        for i in range(1, len(glitches)):
            if glitches[i] - clean_glitches[-1] > 10:
                clean_glitches.append(glitches[i])
            
    intervals = [clean_glitches[i] - clean_glitches[i-1] for i in range(1, len(clean_glitches))]
    
    # Analyze the periodicity of jitter
    # We ignore the massive drops for a moment
    jitter_spots = []
    for i in range(len(intervals)):
        if 20 < intervals[i] < 500: # Ignore noise and drops
             # We expect ~50 or ~100
             if abs(intervals[i] - 50) > 10 and abs(intervals[i] - 100) > 10:
                 jitter_spots.append(clean_glitches[i+1])
                 
    print(f"Detected {len(jitter_spots)} jitter points (phase shifts)")
    
    if len(jitter_spots) > 1:
        diffs = [jitter_spots[i] - jitter_spots[i-1] for i in range(1, len(jitter_spots))]
        # Find the most common interval between jitters
        counts = {}
        for d in diffs:
            rounded = round(d / 100) * 100
            counts[rounded] = counts.get(rounded, 0) + 1
            
        print("\nMost common distances between phase jumps:")
        for d in sorted(counts.keys(), key=lambda x: counts[x], reverse=True)[:10]:
            print(f"Interval ~{d} samples (~{d/rate:.4f}s) count: {counts[d]}")

if __name__ == "__main__":
    analyze_audio('dreamcast.wav')
