import os
import sys
import struct

MD2_IDENT = 844121161

def scan_md2(filepath):
    with open(filepath, 'rb') as f:
        header = struct.unpack('<17i', f.read(68))
        ident, version = header[0], header[1]
        if ident != MD2_IDENT or version != 8:
            return None

        num_frames = header[10]
        ofs_frames = header[14]
        num_xyz = header[6]

        f.seek(ofs_frames)
        names = []
        for _ in range(num_frames):
            f.read(12)  # scale
            f.read(12)  # translate
            name = f.read(16).split(b'\x00')[0].decode('utf-8', errors='ignore').strip()
            names.append(name)
            f.read(num_xyz * 4)  # verts
        return names


def scan_dir(root):
    for dirpath, _, filenames in os.walk(root):
        for fn in sorted(filenames):
            if fn.lower().endswith('.md2'):
                full = os.path.join(dirpath, fn)
                rel = os.path.relpath(full, root)
                names = scan_md2(full)
                if names is not None:
                    yield rel, names


def main():
    if len(sys.argv) < 2:
        print("Usage: python scan_frames.py <md2_directory> [output.txt]")
        return

    root = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else "frame_names.txt"

    with open(out, 'w') as f:
        for rel, names in scan_dir(root):
            f.write(f"{rel}:\n")
            for n in names:
                f.write(f"--{n}\n")
            f.write("\n")

    print(f"Done. Results in {out}")


if __name__ == "__main__":
    main()
