#!/bin/bash
# PSP2i recomp setup for macOS (Apple Silicon): builds the Mac version on this
# Mac from your own disc image, through the repository's build_macos.sh.
#
#   1. checks this Mac, takes your ISO and the version to build (--target):
#        mac       built here (this script)
#        windows   built on Windows with setup_recomp.bat
#        android   not available from the setup yet
#   2. checks the build tools and gets the missing ones (each skipped when present):
#        Xcode Command Line Tools (Apple's compiler, Git, Python; system-wide, asked first)
#        Homebrew (system-wide, asked first) and from it cmake, ninja, sdl3, ffmpeg
#   3. gets or updates the sources (the recomp repository and its submodules)
#   4. takes PSP_GAME/SYSDIR/EBOOT.BIN out of YOUR ISO (only read, never changed)
#      and checks it is the release the recomp supports (NPJH50332)
#   5. runs build_macos.sh (generates the C code and compiles the game)
#   6. puts the game in <folder>/Game, then offers to delete the build files and
#      to uninstall the Homebrew packages this setup installed
#
#   setup_recomp.sh --iso FILE --target mac [--dest FOLDER] [--repo URL] [--branch NAME]
#                   [--non-interactive] [--install-clt] [--install-homebrew]
#                   [--clean-build] [--delete-tools]
#
# --non-interactive (for a front end): nothing is asked; --iso and --target must
# be given; each question takes its switch's answer (absent = no). The Homebrew
# installer itself still asks for the administrator password on the console.
#
# Progress on stdout, one line each (the same format as setup_recomp.ps1):
#   PSP2I STEP <n>/<total> <id> <text>   (ids: pc, iso, target, folder, tools, sources, recompiler, eboot, build, done)
#   PSP2I TARGET <windows|mac|android>
#   PSP2I TOOL <name> <found|installing|installed> <path or package>   (names: clt, brew, cmake, ninja, sdl3, ffmpeg)
#   PSP2I ASK <id> <question> / PSP2I ANSWER <id> <yes|no>   (ids: install-clt, install-homebrew, clean-build, delete-tools)
#   PSP2I INFO / WARN / ERROR <text>     ERROR: the setup stopped (exit code 1)
#   PSP2I DONE <game folder>             (exit code 0)

set -u
ISO=""; TARGET=""; DEST=""; BRANCH=""
REPO="https://github.com/zmbkilla/PSP2I_Recomp.git"
NONINT=0; A_CLT=0; A_BREW=0; A_CLEAN=0; A_DELTOOLS=0
while [ $# -gt 0 ]; do
    case "$1" in
        --iso) ISO="$2"; shift ;;
        --target) TARGET="$2"; shift ;;
        --dest) DEST="$2"; shift ;;
        --repo) REPO="$2"; shift ;;
        --branch) BRANCH="$2"; shift ;;
        --non-interactive) NONINT=1 ;;
        --install-clt) A_CLT=1 ;;
        --install-homebrew) A_BREW=1 ;;
        --clean-build) A_CLEAN=1 ;;
        --delete-tools) A_DELTOOLS=1 ;;
        *) echo "PSP2I ERROR unknown option '$1'"; exit 1 ;;
    esac
    shift
done

TOTAL=10
emit() { echo "PSP2I $1 $2"; }
say()  { emit INFO "$1"; }
warn() { emit WARN "$1"; }
fail() { emit ERROR "$1"; exit 1; }
step() { echo ""; emit STEP "$1/$TOTAL $2 $3"; }
tool() { emit TOOL "$1 $2 $3"; }
# ask <id> <question> <preset 0/1>: the switch's answer with --non-interactive, else asked.
ask() {
    local yes=0 a
    if [ "$NONINT" = 1 ]; then yes="$3"
    else emit ASK "$1 $2"; read -r -p "$2 [y/N] " a; case "$a" in [yY]*) yes=1 ;; esac
    fi
    if [ "$yes" = 1 ]; then emit ANSWER "$1 yes"; return 0; fi
    emit ANSWER "$1 no"; return 1
}
run() { local what="$1"; shift; "$@" || fail "$what failed (exit code $?)."; }

# ---- 1. this Mac ------------------------------------------------------------------

step 1 pc "Checking this Mac"
[ "$(uname -s)" = "Darwin" ] || fail "this script runs on macOS; on Windows use setup_recomp.bat."
[ "$(uname -m)" = "arm64" ] || fail "the Mac version is for Apple Silicon (arm64) Macs only."
say "macOS, Apple Silicon."

# ---- the disc image (required) -----------------------------------------------------

step 2 iso "Your disc image"
if [ -z "$ISO" ] && [ "$NONINT" = 0 ]; then
    say "Choose your Phantasy Star Portable 2 Infinity disc image (.iso, NPJH50332)."
    ISO=$(osascript -e 'POSIX path of (choose file with prompt "Your PSP2i disc image (.iso)" of type {"iso", "public.iso-image"})' 2>/dev/null || true)
    [ -n "$ISO" ] || read -r -p "Path of your .iso: " ISO
fi
[ -n "$ISO" ] || fail "no disc image given. The game is built from your own ISO: give it with --iso FILE (or choose it when asked, without --non-interactive)."
[ -f "$ISO" ] || fail "no file at '$ISO'."
case "$ISO" in *.iso|*.ISO) ;; *) fail "only .iso disc images are supported (got '$ISO')." ;; esac
ISO="$(cd "$(dirname "$ISO")" && pwd)/$(basename "$ISO")"
say "Disc image: $ISO"

# ---- the version to build -----------------------------------------------------------

step 3 target "Which version to build"
if [ -z "$TARGET" ] && [ "$NONINT" = 0 ]; then
    say "1 = Mac (built on this Mac)"
    say "2 = Windows (built on Windows, with setup_recomp.bat)"
    say "3 = Android (not available from the setup yet)"
    read -r -p "Version to build [1]: " a
    case "$a" in 2) TARGET=windows ;; 3) TARGET=android ;; *) TARGET=mac ;; esac
fi
[ -n "$TARGET" ] || fail "no version given: --target mac, windows or android."
TARGET=$(echo "$TARGET" | tr '[:upper:]' '[:lower:]')
case "$TARGET" in mac|windows|android) ;; *) fail "unknown version '$TARGET': mac, windows or android." ;; esac
emit TARGET "$TARGET"
[ "$TARGET" = windows ] && fail "the Windows version is built on Windows: run setup\\setup_recomp.bat there."
[ "$TARGET" = android ] && fail "the Android version is not available from the setup yet."

# ---- where to put it ----------------------------------------------------------------

step 4 folder "Where to set it up"
if [ -z "$DEST" ]; then
    DEST="$PWD/PSP2I_Recomp"
    if [ "$NONINT" = 0 ]; then read -r -p "Folder to set up the recomp in [$DEST]: " a; [ -n "$a" ] && DEST="$a"; fi
fi
mkdir -p "$DEST" || fail "cannot create '$DEST'."
DEST="$(cd "$DEST" && pwd)"
SRC="$DEST/source"; WORK="$DEST/work"; GAME="$DEST/Game"; LIST="$DEST/work/brew-installed.txt"
mkdir -p "$WORK"
say "Folder: $DEST"

# ---- 2. build tools -------------------------------------------------------------------

step 5 tools "Checking the build tools"
if xcode-select -p >/dev/null 2>&1; then tool clt found "$(xcode-select -p)"
else
    warn "Apple's Command Line Tools (compiler, Git, Python) are missing. Installing them is SYSTEM-WIDE:"
    warn "  they go to /Library/Developer/CommandLineTools (macOS asks for an administrator password)."
    warn "  Undo: sudo rm -rf /Library/Developer/CommandLineTools"
    ask install-clt "Install the Command Line Tools now (macOS shows its own installer)?" "$A_CLT" ||
        fail "no compiler. Install them with: xcode-select --install, then run the setup again."
    tool clt installing /Library/Developer/CommandLineTools
    xcode-select --install >/dev/null 2>&1 || true
    say "Finish the installer macOS opened; the setup waits for it."
    n=0
    until xcode-select -p >/dev/null 2>&1; do
        n=$((n + 1)); [ $n -gt 360 ] && fail "the Command Line Tools did not appear within an hour; run the setup again after installing them."
        sleep 10
    done
    tool clt installed "$(xcode-select -p)"
fi

BREW=$(command -v brew || true)
[ -z "$BREW" ] && [ -x /opt/homebrew/bin/brew ] && BREW=/opt/homebrew/bin/brew
if [ -n "$BREW" ]; then tool brew found "$BREW"
else
    warn "Homebrew (which build_macos.sh gets cmake, ninja, SDL3 and FFmpeg from) is missing."
    warn "Installing it is SYSTEM-WIDE: it goes to /opt/homebrew and asks for an administrator password."
    warn "  Undo: Homebrew's uninstaller, https://github.com/Homebrew/install#uninstall-homebrew"
    ask install-homebrew "Install Homebrew now?" "$A_BREW" ||
        fail "no Homebrew. Install it from https://brew.sh, then run the setup again."
    tool brew installing /opt/homebrew
    /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)" ||
        fail "the Homebrew install failed."
    BREW=/opt/homebrew/bin/brew
    [ -x "$BREW" ] || fail "Homebrew installed but $BREW is missing."
    tool brew installed "$BREW"
fi
eval "$("$BREW" shellenv)"
for p in cmake ninja sdl3 ffmpeg; do
    if "$BREW" list --versions "$p" >/dev/null 2>&1; then tool "$p" found "$p"
    else
        tool "$p" installing "$p"
        run "Installing $p" "$BREW" install "$p"
        echo "$p" >> "$LIST"
        tool "$p" installed "$p"
    fi
done

# ---- 3. the sources -------------------------------------------------------------------

step 6 sources "Getting the sources"
if [ -d "$SRC/.git" ]; then
    say "Already there: updating."
    run "Updating the repository" git -C "$SRC" pull --ff-only
else
    if [ -n "$BRANCH" ]; then run "Cloning $REPO" git clone --depth 1 --branch "$BRANCH" "$REPO" "$SRC"
    else run "Cloning $REPO" git clone --depth 1 "$REPO" "$SRC"; fi
fi
[ -f "$SRC/build_macos.sh" ] || fail "the sources have no build_macos.sh."

# ---- 4. the recompiler and the EBOOT --------------------------------------------------

step 7 recompiler "Building the recompiler"
run "Getting the submodules" git -C "$SRC" submodule update --init --recursive
run "Configuring the recompiler" cmake -S "$SRC/psprecomp" -B "$SRC/psprecomp/build" -G Ninja -DCMAKE_BUILD_TYPE=Release
run "Building the recompiler" cmake --build "$SRC/psprecomp/build" --target allegrexrecomp -j 4
RECOMP="$SRC/psprecomp/build/tools/allegrexrecomp/allegrexrecomp"
[ -x "$RECOMP" ] || fail "the recompiler was not built ($RECOMP)."

step 8 eboot "Taking the EBOOT out of your disc image (the ISO is only read)"
rm -f "$WORK"/*SYSDIR_EBOOT.BIN
run "Reading the ISO" "$RECOMP" extract "$ISO" PSP_GAME/SYSDIR/EBOOT.BIN "$WORK"
EBOOT=$(ls "$WORK"/*SYSDIR_EBOOT.BIN 2>/dev/null | head -n 1)
[ -n "$EBOOT" ] || fail "the ISO has no PSP_GAME/SYSDIR/EBOOT.BIN. Is it a PSP game disc?"
# The same check the game makes at start (port/host/prod.c): a plain ELF whose
# code region hashes (FNV-1a 64) to the NPJH50332 code this source was made for.
WHY=$(python3 - "$EBOOT" <<'PY'
import struct, sys
b = open(sys.argv[1], 'rb').read()
bad = "it is not the NPJH50332 (Phantasy Star Portable 2 Infinity) EBOOT"
if b[:4] == b'~PSP': print("it is encrypted (~PSP); this disc is not the release the recomp supports"); sys.exit()
if len(b) < 52 or b[:4] != b'\x7fELF': print("it is not a PSP ELF"); sys.exit()
LO, HI = 0x08804040, 0x08DFC170
phoff, = struct.unpack_from('<I', b, 0x1C); phentsize, phnum = struct.unpack_from('<HH', b, 0x2A)
for i in range(phnum):
    p = phoff + i * phentsize
    if p + phentsize > len(b): break
    typ, off, vaddr = struct.unpack_from('<III', b, p); filesz, = struct.unpack_from('<I', b, p + 16)
    if typ != 1 or vaddr > LO or HI > vaddr + filesz: continue
    lo, hi = off + (LO - vaddr), off + (HI - vaddr)
    if hi > len(b): break
    h = 0xCBF29CE484222325
    for c in b[lo:hi]: h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    print("" if h == 0xE94D5451B49E4AB4 else bad); sys.exit()
print(bad)
PY
) || fail "checking the EBOOT failed."
[ -z "$WHY" ] || fail "the disc's EBOOT cannot be used: $WHY."
say "EBOOT OK: Phantasy Star Portable 2 Infinity (NPJH50332)."
cp "$EBOOT" "$SRC/EBOOT.BIN"      # where build_macos.sh reads it (git-ignored)

# ---- 5. build ---------------------------------------------------------------------------

step 9 build "Generating and compiling the game with build_macos.sh (this takes a while)"
(cd "$SRC" && /bin/zsh ./build_macos.sh) || fail "build_macos.sh failed."
[ -x "$SRC/port/build-macos/psp2i" ] || fail "the build finished but port/build-macos/psp2i is missing."
mkdir -p "$GAME/GameData" "$GAME/licenses"
cp "$SRC/port/build-macos/psp2i" "$GAME/"
cp "$SRC/port/build-macos/"*.dylib "$GAME/" 2>/dev/null || true
cp "$EBOOT" "$GAME/EBOOT.BIN"
cp "$SRC/LICENSE" "$GAME/licenses/PSP2I_Recomp-LICENSE.txt" 2>/dev/null || true
cp "$SRC/psprecomp/LICENSE" "$GAME/licenses/psprecomp-LICENSE.txt" 2>/dev/null || true
cp "$SRC/psprecomp/THIRD_PARTY.md" "$GAME/licenses/psprecomp-THIRD_PARTY.md" 2>/dev/null || true
cat > "$GAME/Launch-PSP2i.command" <<'SH'
#!/bin/zsh
set -e
cd "${0:A:h}"
export PSP2I_DATA="$PWD"
exec ./psp2i
SH
chmod +x "$GAME/Launch-PSP2i.command"
[ -f "$GAME/psp2i.ini" ] || printf 'iso=game.iso\nfps=30\ntouch=off\n' > "$GAME/psp2i.ini"

# ---- 6. done; optional clean-up ---------------------------------------------------------

step 10 done "Done"
say "The game is in: $GAME"
say "To play: copy your .iso into $GAME as game.iso, put your PSP fonts in $GAME/GameData/flash/font, then open Launch-PSP2i.command."
say "(The setup does not copy the ISO, to save disk space.)"
if ask clean-build "Delete the build files? The game stays; a later update rebuilds them." "$A_CLEAN"; then
    rm -rf "$SRC/port/build-macos" "$SRC/psprecomp/build" "$SRC/port/gen"
    say "Build files deleted."
fi
if [ -s "$LIST" ]; then
    say "Homebrew packages this setup installed: $(tr '\n' ' ' < "$LIST")"
    say "The game uses Homebrew's SDL3 and FFmpeg libraries: uninstalling them stops it from starting."
    if ask delete-tools "Uninstall them anyway?" "$A_DELTOOLS"; then
        "$BREW" uninstall $(cat "$LIST") && rm -f "$LIST" && say "Uninstalled."
    fi
fi
emit DONE "$GAME"
exit 0
