"""!Win31's setup: the Windows 3.1 machine, made from the user's own installed Windows disc image (ADR 0126).

    !Run [<disc image>]   the first time: asks for the disc image, makes the machine, starts Windows
    !Run --setup          asks again (another disc image, or the same one used another way)
    !Run --mouse          offers the seamless mouse driver (VBMOUSE.DRV) for the machine's copy

The machine is ~/DOS/Windows: `disc` names the disc image (Windows.img, a copy beside it, or the image where it is),
dosbox.conf is this machine's settings, read after OSSys's and ~/DOS/dosbox.conf, and drives/d is drive D: (for
drivers' files and Windows' own disks). DOSBox Staging's front end reads
`disc` (`dosbox --ossys-windows`), mounts the image as C: and runs WIN.

A disc image is a whole PC hard disc, as DOSBox Staging's MOUNT reads one: a master boot record whose first partition
is FAT12 or FAT16, raw (.img, a RISC OS DOSDisc file, any name) or a fixed-size .vhd (raw, with a footer). FAT32 and
dynamic .vhd files are not read. Nothing of Windows is in OSSys: the user supplies it.

Nothing here changes the user's image without asking. The mouse driver is installed only into the machine's own copy,
each time with the user's leave, and what was changed is said: C:\\WINDOWS\\SYSTEM\\VBMOUSE.DRV added and SYSTEM.INI's
mouse.drv set to it (what Windows Setup does for "Other mouse" with VBMOUSE's OEMSETUP.INF), the old SYSTEM.INI kept as
C:\\WINDOWS\\SYSTEM.OSS. The disc is read here (a small FAT reader) and written only by DOSBox's own DOS.
"""

import os
import shutil
import struct
import subprocess
import sys
import tempfile

from ossys import wimp

HOME = os.environ.get("HOME", "/home")
MACHINE = os.path.join(HOME, "DOS", "Windows")
COPY = "Windows.img"
DOSBOX = "/usr/systems/dos/bin/dosbox"
SETTINGS = "/usr/systems/dos/dosbox-ossys.conf"
DRIVER = "/usr/systems/dos/win31/VBMOUSE.DRV"
MOUSE_NAME = "VBMouse int33 absolute mouse driver"
TITLE = "Windows 3.1"


class Disc:
    """A PC hard disc's image, read: its first FAT12 or FAT16 partition's files, by DOS path."""

    def __init__(self, path):
        self.path = path
        self.f = open(path, "rb")
        mbr = self.read(0, 512)
        if mbr[510:512] != b"\x55\xaa":
            raise ValueError("it has no PC partition table (a master boot record)")
        entries = [mbr[446 + 16 * i:462 + 16 * i] for i in range(4)]
        used = [e for e in entries if struct.unpack_from("<I", e, 12)[0]]
        if not used:
            raise ValueError("its partition table is empty")
        e = used[0]
        self.heads, self.sectors = e[5] + 1, e[6] & 0x3F
        self.start = struct.unpack_from("<I", e, 8)[0] * 512
        bpb = self.read(self.start, 512)
        bps, self.spc, reserved, fats, roots, total16, _, spf = struct.unpack_from("<HBHBHHBH", bpb, 11)
        if bps != 512 or not self.spc or not spf:
            raise ValueError("its first partition is not FAT12 or FAT16 (FAT32 is not read by DOSBox)")
        total = total16 or struct.unpack_from("<I", bpb, 32)[0]
        self.fat = self.start + reserved * 512
        self.root = self.fat + fats * spf * 512
        self.roots = roots
        self.data = self.root + roots * 32
        clusters = (total - reserved - fats * spf - (roots * 32 + 511) // 512) // self.spc
        self.fat12 = clusters < 4085

    def read(self, at, n):
        self.f.seek(at)
        return self.f.read(n)

    def next(self, cluster):
        if self.fat12:
            v = struct.unpack("<H", self.read(self.fat + cluster * 3 // 2, 2))[0]
            v = v >> 4 if cluster & 1 else v & 0xFFF
            return None if v >= 0xFF8 else v
        v = struct.unpack("<H", self.read(self.fat + cluster * 2, 2))[0]
        return None if v >= 0xFFF8 else v

    def chain(self, cluster):
        size = self.spc * 512
        while cluster and cluster >= 2:
            yield self.read(self.data + (cluster - 2) * size, size)
            cluster = self.next(cluster)

    def entries(self, cluster):
        raw = self.read(self.root, self.roots * 32) if cluster is None else b"".join(self.chain(cluster))
        for i in range(0, len(raw), 32):
            d = raw[i:i + 32]
            if d[0] == 0:
                return
            if d[0] == 0xE5 or d[11] == 0x0F or d[11] & 0x08:
                continue
            name = d[0:8].decode("latin-1").rstrip()
            ext = d[8:11].decode("latin-1").rstrip()
            yield (name + ("." + ext if ext else "")).upper(), d[11], struct.unpack_from("<H", d, 26)[0], struct.unpack_from("<I", d, 28)[0]

    def find(self, path):
        cluster, found = None, None
        for part in path.upper().replace("/", "\\").strip("\\").split("\\"):
            found = next((e for e in self.entries(cluster) if e[0] == part), None)
            if not found:
                return None
            cluster = found[2]
        return found

    def file(self, path):
        e = self.find(path)
        if not e or e[1] & 0x10:
            return None
        return b"".join(self.chain(e[2]))[:e[3]]

    def geometry(self):
        """MOUNT's -size words, as the front end works them out (hdd_geometry in ossys_front.cpp)."""
        size = os.path.getsize(self.path)
        if size % (512 * 16 * 63) == 0:
            return ""
        return " -size 512,%d,%d,%d" % (self.sectors, self.heads, size // (512 * self.heads * self.sectors))


def ask(message, buttons=("OK",), field=None):
    """A box: the button chosen (its index, -1 if closed) and what was typed."""
    box = wimp.create_box(TITLE, message, field, list(buttons))
    while True:
        e = wimp.poll()
        if e["target"] == box.id():
            if e["kind"] == "box-choice":
                return e["index"], e["text"]
            if e["kind"] == "window-closed":
                return -1, ""
        elif e["kind"] == "quit-request":
            wimp.answer_quit(True)
            sys.exit(0)


def look_at(path):
    """What is wrong with a disc image for this ("" if nothing), and the disc."""
    if not os.path.isfile(path):
        return "There is no file %s." % path, None
    try:
        disc = Disc(path)
    except (OSError, ValueError, struct.error) as e:
        return "%s is not a disc image that can be used: %s." % (path, e), None
    if not disc.find("WINDOWS\\WIN.COM") or not disc.find("WINDOWS\\SYSTEM.INI"):
        return "%s has no Windows installed in C:\\WINDOWS (WIN.COM and SYSTEM.INI)." % path, None
    return "", disc


def conf(seamless):
    return f"""# This Windows 3.1 machine's settings for DOSBox Staging, read after OSSys's own and ~/DOS/dosbox.conf: a
# setting here wins over theirs. !Win31 wrote it; edit it as you like. `disc` beside it names the disc image, C:.

[mouse]
# {"VBMOUSE.DRV is installed: the pointer follows the desktop's, with no capture." if seamless else
   "Windows' own mouse driver needs the pointer held: a click in the window captures it, Escape lets it go. With"}
# {"" if seamless else "VBMOUSE.DRV (!Win31 --mouse) it follows the desktop's instead."}
mouse_capture = {"seamless" if seamless else "onclick"}

# [cpu]
# cpu_cycles_protected = 25000
# (Windows runs in protected mode: lower this if the machine cannot keep up, raise it if it can.)
#
# [sblaster]
# sbtype = sb16
# (Windows 3.1 itself has drivers for the Sound Blaster 1.5, AdLib and the Roland MPU-401: Control Panel, Drivers.)
#
# (An [autoexec] here is not run: DOSBox runs the commands that start Windows first, and the window closes when it
# ends. drives/d beside this file is drive D:.)
"""


def write_machine(disc_path, copied):
    # (drives/d is drive D: in Windows, which DOSBox mounts from the machine's folder: for the files of drivers and
    # of Windows' own disks, which Setup and Control Panel ask for.)
    os.makedirs(os.path.join(MACHINE, "drives", "d"), exist_ok=True)
    with open(os.path.join(MACHINE, "disc"), "w") as f:
        f.write((COPY if copied else disc_path) + "\n")
    with open(os.path.join(MACHINE, "dosbox.conf"), "w") as f:
        f.write(conf(False))


def machine_disc():
    try:
        with open(os.path.join(MACHINE, "disc")) as f:
            name = f.readline().strip()
    except OSError:
        return ""
    return name if os.path.isabs(name) else os.path.join(MACHINE, name)


def dos(disc_path, geometry, lines, folder):
    """DOSBox's own DOS, with no window or sound, the disc as C: and a folder as D:, running the lines given."""
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    words = [DOSBOX, "--noprimaryconf", "--conf", SETTINGS, "-c", 'mount c "%s" -t hdd%s' % (disc_path, geometry),
             "-c", 'mount d "%s"' % folder]
    for line in lines + ["exit"]:
        words += ["-c", line]
    return subprocess.run(words, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=600).returncode


def with_mouse(ini):
    """SYSTEM.INI with VBMOUSE.DRV as Windows' mouse driver (OEMSETUP.INF's entry: the driver, its name, *vmd)."""
    out, section, done = [], "", set()
    for line in ini.split("\r\n"):
        s = line.strip()
        if s.startswith("[") and "]" in s:
            section = s[1:s.index("]")].lower()
        key = s.split("=", 1)[0].strip().lower() if "=" in s else ""
        if section == "boot" and key == "mouse.drv":
            line = "mouse.drv=vbmouse.drv"
            done.add("boot")
        elif section == "boot.description" and key == "mouse.drv":
            line = "mouse.drv=" + MOUSE_NAME
            done.add("description")
        elif section == "386enh" and key == "mouse":
            line = "mouse=*vmd"
        out.append(line)
    if "boot" not in done:
        raise ValueError("its SYSTEM.INI has no mouse.drv in [boot]")
    return "\r\n".join(out)


def put_mouse(disc, ini):
    """VBMOUSE.DRV and the SYSTEM.INI that names it written onto the disc by DOSBox's own DOS (the old SYSTEM.INI kept
    as SYSTEM.OSS), then read back: whether both are there as meant, and DOSBox's status."""
    new = with_mouse(ini)
    work = tempfile.mkdtemp(prefix="win31-", dir="/tmp")
    try:
        with open(os.path.join(work, "SYSTEM.INI"), "wb") as f:
            f.write(new.encode("latin-1"))
        shutil.copyfile(DRIVER, os.path.join(work, "VBMOUSE.DRV"))
        disc.f.close()
        # (COPY /Y: an existing file is replaced without asking, which nobody would answer here.)
        status = dos(disc.path, disc.geometry(), [
            "if not exist c:\\windows\\system.oss copy c:\\windows\\system.ini c:\\windows\\system.oss",
            "copy /y d:\\vbmouse.drv c:\\windows\\system\\vbmouse.drv",
            "copy /y d:\\system.ini c:\\windows\\system.ini"], work)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    after = Disc(disc.path)
    with open(DRIVER, "rb") as f:
        ok = after.file("WINDOWS\\SYSTEM\\VBMOUSE.DRV") == f.read() and after.file("WINDOWS\\SYSTEM.INI") == new.encode("latin-1")
    after.f.close()
    return ok, status


def install_mouse():
    disc_path = machine_disc()
    if not disc_path.startswith(MACHINE + "/"):
        ask("The seamless mouse driver goes only into the machine's own copy of your disc image, and this machine "
            "uses your image where it is. Run !Win31 --setup and choose to copy it first.")
        return False
    disc = Disc(disc_path)
    ini = disc.file("WINDOWS\\SYSTEM.INI").decode("latin-1")
    if "vbmouse.drv" in ini.lower():
        ask("VBMOUSE.DRV is already Windows' mouse driver in %s." % disc_path)
        return True
    choice, _ = ask(
        "Install the seamless mouse driver into your Windows?\n\n"
        "VBMOUSE.DRV (of VBADOS, by Javier S. Pedro, under the GNU GPL: its source and licence are in "
        "/usr/systems/dos/doc/vbados) lets the pointer move in and out of the Windows window freely, following the "
        "desktop's, where Windows' own driver needs it captured.\n\n"
        "This changes the copy of your disc image in %s (never your original): it adds "
        "C:\\WINDOWS\\SYSTEM\\VBMOUSE.DRV and sets mouse.drv in C:\\WINDOWS\\SYSTEM.INI to it, keeping the old "
        "SYSTEM.INI as C:\\WINDOWS\\SYSTEM.OSS." % MACHINE, ("Not now", "Install"))
    if choice != 1:
        return False
    ok, status = put_mouse(disc, ini)
    if not ok:
        ask("The mouse driver could not be installed (DOSBox ended with %d): your Windows is as it was, but for "
            "anything DOSBox's COPY wrote before it stopped." % status)
        return False
    with open(os.path.join(MACHINE, "dosbox.conf"), "w") as f:
        f.write(conf(True))
    ask("Done. In %s:\n\n"
        "- C:\\WINDOWS\\SYSTEM\\VBMOUSE.DRV was added;\n"
        "- C:\\WINDOWS\\SYSTEM.INI now says mouse.drv=vbmouse.drv in [boot] and names it in [boot.description] "
        "(its [386Enh] mouse=*vmd stays);\n"
        "- the SYSTEM.INI it had is C:\\WINDOWS\\SYSTEM.OSS: copy that back over SYSTEM.INI to undo this;\n"
        "- the machine's dosbox.conf now lets the pointer move freely (mouse_capture = seamless)." % disc_path)
    return True


def setup(given):
    path = given or os.path.join(HOME, "")
    while True:
        choice, typed = ask(
            "Windows 3.1 runs here from your own installed Windows: a PC hard disc's image with Windows in "
            "C:\\WINDOWS (a raw .img, a RISC OS DOSDisc file, or a fixed-size .vhd), which you have put in your "
            "home folder.\n\nWhere is it? (Drop it on !Win31 to have it filled in.)\n\n"
            "Copying it into %s keeps your original as it is, and is needed for the seamless mouse driver; "
            "using it where it is saves the space (on Dropbox, every change Windows makes to the image is sent "
            "again whole)." % MACHINE,
            ("Cancel", "Use it where it is", "Copy it"), path)
        if choice not in (1, 2):
            return False
        copied = choice == 2
        path = os.path.abspath(os.path.expanduser(typed.strip()))
        wrong, disc = look_at(path)
        if wrong:
            ask(wrong)
            continue
        disc.f.close()
        if copied:
            os.makedirs(MACHINE, exist_ok=True)
            copy = os.path.join(MACHINE, COPY)
            if os.path.exists(copy) and os.path.realpath(copy) != os.path.realpath(path):
                again, _ = ask("There is already a copy, %s. Replace it with a copy of %s?" % (copy, path), ("Cancel", "Replace"))
                if again != 1:
                    continue
            note = wimp.create_text(TITLE)
            note.set_text("Copying %s into %s ..." % (path, MACHINE))
            try:
                if os.path.realpath(copy) != os.path.realpath(path):
                    shutil.copyfile(path, copy + ".part")
                    os.replace(copy + ".part", copy)
            finally:
                note.close()
        write_machine(path, copied)
        if copied:
            install_mouse()
        return True


def main():
    args = sys.argv[1:]
    if args[:1] == ["--mouse"]:
        if not machine_disc():
            ask("There is no Windows 3.1 machine yet: run !Win31 first.")
            return 1
        install_mouse()
        return 0
    if args[:1] == ["--setup"]:
        args = args[1:]
    given = args[0] if args else ""
    if not setup(given):
        return 0
    os.execv(DOSBOX, [DOSBOX, "--ossys-windows"])


if __name__ == "__main__":
    sys.exit(main())
