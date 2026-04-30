#!/usr/bin/env python3
import os
import sys
import struct

PAK_MODE_Q2 = 0
PAK_MODE_SIN = 1
PAK_MODE_DK = 2

PAK_MODE_NAMES = [
    "Quake(2)",
    "Sin",
    "Daikatana",
]

HDR_LEN = [
    64,   # Q2
    128,  # Sin
    72,   # DK
]

DIR_FILENAME_LEN = [
    56,   # Q2
    120,  # Sin
    56,   # DK
]

pak_mode = PAK_MODE_Q2


class PakHeader:
    def __init__(self, sig, dir_offset, dir_length):
        self.signature = sig
        self.dir_offset = dir_offset
        self.dir_length = dir_length


class DirectoryEntry:
    def __init__(self):
        self.file_name = ""
        self.file_pos = 0
        self.file_length = 0
        self.compressed_length = 0
        self.is_compressed = 0


def mktree(path):
    d = os.path.dirname(path)
    if d:
        os.makedirs(d, exist_ok=True)


def read_header(f):
    global pak_mode

    sig = f.read(4)
    if len(sig) != 4:
        raise RuntimeError("Could not read header")

    dir_offset, dir_length = struct.unpack("<ii", f.read(8))

    if sig == b"SPAK":
        pak_mode = PAK_MODE_SIN
    elif sig != b"PACK":
        raise RuntimeError("Not a valid pak")

    entry_len = HDR_LEN[pak_mode]
    if dir_length % entry_len != 0:
        raise RuntimeError("Corrupt pak or incorrect format")

    return PakHeader(sig, dir_offset, dir_length)


def read_dir_entry(f):
    e = DirectoryEntry()

    name_len = DIR_FILENAME_LEN[pak_mode]
    raw = f.read(name_len)
    e.file_name = raw.split(b"\x00", 1)[0].decode("utf-8", errors="ignore")

    e.file_pos, e.file_length = struct.unpack("<ii", f.read(8))

    if pak_mode == PAK_MODE_DK:
        e.compressed_length, e.is_compressed = struct.unpack("<ii", f.read(8))
    else:
        e.compressed_length = 0
        e.is_compressed = 0

    return e


def read_directory(f, header, list_only):
    f.seek(header.dir_offset)

    count = header.dir_length // HDR_LEN[pak_mode]
    entries = []

    for _ in range(count):
        e = read_dir_entry(f)
        entries.append(e)

        if list_only:
            msg = f"{e.file_name} ({e.file_length} bytes"
            if pak_mode == PAK_MODE_DK and e.is_compressed:
                msg += f", {e.compressed_length} compressed"
            msg += ")"
            print(msg)

    return entries


def extract_raw(f, e):
    mktree(e.file_name)
    with open(e.file_name, "wb") as out:
        f.seek(e.file_pos)
        remaining = e.file_length
        while remaining > 0:
            chunk = f.read(min(2048, remaining))
            if not chunk:
                break
            out.write(chunk)
            remaining -= len(chunk)


def extract_compressed(f, e):
    mktree(e.file_name)

    f.seek(e.file_pos)
    in_buf = f.read(e.compressed_length)
    out_buf = bytearray(e.file_length)

    r = 0
    w = 0

    while r < len(in_buf):
        x = in_buf[r]
        r += 1

        if x < 64:
            out_buf[w:w+x+1] = in_buf[r:r+x+1]
            r += x + 1
            w += x + 1
        elif x < 128:
            count = x - 62
            out_buf[w:w+count] = b"\x00" * count
            w += count
        elif x < 192:
            count = x - 126
            out_buf[w:w+count] = bytes([in_buf[r]]) * count
            r += 1
            w += count
        elif x < 254:
            count = x - 190
            offset = in_buf[r] + 2
            r += 1
            out_buf[w:w+count] = out_buf[w-offset:w-offset+count]
            w += count
        elif x == 255:
            break

    with open(e.file_name, "wb") as out:
        out.write(out_buf)


def extract_files(f, entries, lowercase=False):
    for e in entries:
        if lowercase:
            e.file_name = e.file_name.lower()
        if e.is_compressed:
            extract_compressed(f, e)
        else:
            extract_raw(f, e)


def usage():
    print("Usage:")
    print("  pakextract.py [-l] [-lc] [-dk] [-o outdir] archivo1.pak [archivo2.pak ...]")
    print("  -lc: Lowercase extracted filenames")



def extract_pak(filename, out_dir, mode=PAK_MODE_Q2):
    global pak_mode
    pak_mode = mode

    with open(filename, "rb") as f:
        header = read_header(f)
        entries = read_directory(f, header, list_only=False)

        if out_dir:
            os.makedirs(out_dir, exist_ok=True)
            original_cwd = os.getcwd()
            os.chdir(out_dir)
            try:
                extract_files(f, entries)
            finally:
                os.chdir(original_cwd)
        else:
             extract_files(f, entries)

def main():
    global pak_mode

    args = sys.argv[1:]
    if not args:
        usage()
        sys.exit(1)

    list_only = False
    lowercase = False
    out_dir = None
    filenames = []

    i = 0
    while i < len(args):
        a = args[i]
        if a == "-l":
            list_only = True
        elif a == "-lc":
            lowercase = True
        elif a == "-dk":
            pak_mode = PAK_MODE_DK
        elif a == "-o":
            i += 1
            if i >= len(args):
                usage()
                sys.exit(1)
            out_dir = args[i]
        else:
            filenames.append(a)
        i += 1

    if not filenames:
        usage()
        sys.exit(1)

    for filename in filenames:
        print(f"Processing {filename}...")
        try:
            with open(filename, "rb") as f:
                header = read_header(f)
                entries = read_directory(f, header, list_only)
                
                if not list_only:
                    if out_dir:
                        os.makedirs(out_dir, exist_ok=True)
                        original_cwd = os.getcwd()
                        os.chdir(out_dir)
                        try:
                            extract_files(f, entries, lowercase=lowercase)
                        finally:
                            os.chdir(original_cwd)
                    else:
                        extract_files(f, entries, lowercase=lowercase)
        except Exception as e:
            print(f"Error processing {filename}: {e}")

if __name__ == "__main__":
    main()
