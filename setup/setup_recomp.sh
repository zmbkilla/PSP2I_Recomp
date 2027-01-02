#!/bin/bash

set -u
ISO=""; TARGET=""; DEST=""; BRANCH=""; JOBS=2
REPO="https://github.com/zmbkilla/PSP2I_Recomp.git"
NONINT=0; A_CLT=0; A_BREW=0; A_PKG=0; A_ALIC=0; A_CLEAN=0; A_DELTOOLS=0; A_DELPKG=0
while [ $# -gt 0 ]; do
    case "$1" in
        --iso) ISO="$2"; shift ;;
        --target) TARGET="$2"; shift ;;
        --dest) DEST="$2"; shift ;;
        --repo) REPO="$2"; shift ;;
        --branch) BRANCH="$2"; shift ;;
        --jobs) JOBS="$2"; shift ;;
        --non-interactive) NONINT=1 ;;
        --install-clt) A_CLT=1 ;;
        --install-homebrew) A_BREW=1 ;;
        --install-packages) A_PKG=1 ;;
        --accept-android-license) A_ALIC=1 ;;
        --clean-build) A_CLEAN=1 ;;
        --delete-tools) A_DELTOOLS=1 ;;
        --remove-packages) A_DELPKG=1 ;;
        *) echo "PSP2I ERROR unknown option '$1'"; exit 1 ;;
    esac
    shift
done

TOTAL=10
AGENT="psp2i-recomp-setup"
NDK_VER="27.0.12077973"
emit() { echo "PSP2I $1 $2"; }
say()  { emit INFO "$1"; }
warn() { emit WARN "$1"; }
fail() { emit ERROR "$1"; exit 1; }
step() { echo ""; emit STEP "$1/$TOTAL $2 $3"; }
tool() { emit TOOL "$1 $2 $3"; }
ask() {
    local yes=0 a
    if [ "$NONINT" = 1 ]; then yes="$3"
    else emit ASK "$1 $2"; read -r -p "$2 [y/N] " a; case "$a" in [yY]*) yes=1 ;; esac
    fi
    if [ "$yes" = 1 ]; then emit ANSWER "$1 yes"; return 0; fi
    emit ANSWER "$1 no"; return 1
}
run() { local what="$1"; shift; "$@" || fail "$what failed (exit code $?)."; }
free_gb() { df -Pk "$1" | awk 'NR==2 { printf "%d", $4 / 1048576 }'; }

dl() {
    say "Downloading $1"
    curl -fL --retry 3 -A "$AGENT" -o "$2" "$1" || fail "downloading $1 failed."
}
gh_asset() {
    curl -fsSL -A "$AGENT" "https://api.github.com/repos/$1/releases/latest" | python3 -c '
import json, re, sys
r = json.load(sys.stdin)
for a in r.get("assets", []):
    if re.search(sys.argv[1], a["name"]):
        print(a["browser_download_url"]); break' "$2"
}
unpack() {
    local tmp="$2.unpack" n from
    rm -rf "$tmp"; mkdir -p "$tmp"
    case "$1" in
        *.zip) python3 -m zipfile -e "$1" "$tmp" ;;
        *) tar -xf "$1" -C "$tmp" ;;
    esac || fail "unpacking $1 failed."
    n=$(ls -A "$tmp" | wc -l)
    from="$tmp"
    if [ "$n" -eq 1 ] && [ -d "$tmp/$(ls -A "$tmp")" ]; then from="$tmp/$(ls -A "$tmp")"; fi
    rm -rf "$2"; mkdir -p "$(dirname "$2")"; mv "$from" "$2"
    rm -rf "$tmp" "$1"
}
remember() { mkdir -p "$TOOLS"; grep -qxF "$1" "$MANIFEST" 2>/dev/null || echo "$1" >> "$MANIFEST"; }

OS=$(uname -s); ARCH=$(uname -m)
step 1 pc "Checking this computer"
case "$OS" in
    Darwin) say "macOS ($ARCH)." ;;
    Linux)  case "$ARCH" in x86_64|aarch64) say "Linux ($ARCH)." ;; *) fail "Linux on $ARCH is not supported (x86_64 or aarch64)." ;; esac ;;
    *) fail "this script runs on macOS or Linux; on Windows use setup_recomp.bat." ;;
esac

step 2 iso "Your disc image"
if [ -z "$ISO" ] && [ "$NONINT" = 0 ]; then
    say "Choose your Phantasy Star Portable 2 Infinity disc image (.iso, NPJH50332)."
    if [ "$OS" = Darwin ]; then
        ISO=$(osascript -e 'POSIX path of (choose file with prompt "Your PSP2i disc image (.iso)" of type {"iso", "public.iso-image"})' 2>/dev/null || true)
    elif [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] && command -v zenity >/dev/null 2>&1; then
        ISO=$(zenity --file-selection --title="Your PSP2i disc image (.iso)" --file-filter="*.iso *.ISO" 2>/dev/null || true)
    elif [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] && command -v kdialog >/dev/null 2>&1; then
        ISO=$(kdialog --title "Your PSP2i disc image (.iso)" --getopenfilename "$HOME" "*.iso *.ISO" 2>/dev/null || true)
    fi
    [ -n "$ISO" ] || read -r -p "Path of your .iso: " ISO
fi
[ -n "$ISO" ] || fail "no disc image given. The game is built from your own ISO: give it with --iso FILE (or choose it when asked, without --non-interactive)."
[ -f "$ISO" ] || fail "no file at '$ISO'."
case "$ISO" in *.iso|*.ISO) ;; *) fail "only .iso disc images are supported (got '$ISO')." ;; esac
ISO="$(cd "$(dirname "$ISO")" && pwd)/$(basename "$ISO")"
say "Disc image: $ISO"

step 3 target "Which version to build"
if [ "$OS" = Darwin ]; then HOSTT=mac; else HOSTT=linux; fi
if [ -z "$TARGET" ] && [ "$NONINT" = 0 ]; then
    if [ "$HOSTT" = mac ]; then say "1 = Mac (built on this Mac)"; else say "1 = Linux (built on this PC)"; fi
    say "2 = Android (an .apk, built on this computer)"
    say "3 = Windows (built on Windows, with setup_recomp.bat)"
    read -r -p "Version to build [1]: " a
    case "$a" in 2) TARGET=android ;; 3) TARGET=windows ;; *) TARGET=$HOSTT ;; esac
fi
[ -n "$TARGET" ] || fail "no version given: --target $HOSTT, android or windows."
TARGET=$(echo "$TARGET" | tr '[:upper:]' '[:lower:]')
case "$TARGET" in mac|linux|android|windows) ;; *) fail "unknown version '$TARGET': $HOSTT, android or windows." ;; esac
emit TARGET "$TARGET"
[ "$TARGET" = windows ] && fail "the Windows version is built on Windows: run setup\\setup_recomp.bat there."
[ "$TARGET" = mac ] && [ "$OS" != Darwin ] && fail "the Mac version is built on a Mac (Apple's tools only run on macOS)."
[ "$TARGET" = linux ] && [ "$OS" != Linux ] && fail "the Linux version is built on Linux."
[ "$TARGET" = mac ] && [ "$ARCH" != arm64 ] && fail "the Mac version is for Apple Silicon (arm64) Macs only."
[ "$TARGET" = android ] && [ "$OS" = Linux ] && [ "$ARCH" != x86_64 ] && fail "Google's Android build tools run on x86_64 Linux only."

step 4 folder "Where to set it up"
if [ -z "$DEST" ]; then
    DEST="$PWD/PSP2I_Recomp"
    if [ "$NONINT" = 0 ]; then read -r -p "Folder to set up the recomp in [$DEST]: " a; [ -n "$a" ] && DEST="$a"; fi
fi
mkdir -p "$DEST" || fail "cannot create '$DEST'."
DEST="$(cd "$DEST" && pwd)"
SRC="$DEST/source"; WORK="$DEST/work"; TOOLS="$DEST/tools"
MANIFEST="$TOOLS/downloaded.txt"; PKGLIST="$TOOLS/system-packages.txt"; LIST="$DEST/work/brew-installed.txt"
if [ "$TARGET" = android ]; then GAME="$DEST/Android"; NEED=9; else GAME="$DEST/Game"; NEED=3; fi
mkdir -p "$WORK" "$TOOLS"
say "Folder: $DEST"
FREE=$(free_gb "$DEST")
say "Free space: $FREE GB (about $NEED GB needed)"
[ "$FREE" -ge "$NEED" ] || fail "not enough free space: $FREE GB free, about $NEED GB needed."
export TMPDIR="$WORK"

step 5 tools "Checking the build tools"

need_clt() {
    if xcode-select -p >/dev/null 2>&1; then tool clt found "$(xcode-select -p)"; return; fi
    warn "Apple's Command Line Tools (compiler, Git, Python) are missing. Installing them is SYSTEM-WIDE:"
    warn "  they go to /Library/Developer/CommandLineTools (macOS asks for an administrator password)."
    warn "  Undo: sudo rm -rf /Library/Developer/CommandLineTools"
    ask install-clt "Install the Command Line Tools now (macOS shows its own installer)?" "$A_CLT" ||
        fail "no compiler. Install them with: xcode-select --install, then run the setup again."
    tool clt installing /Library/Developer/CommandLineTools
    xcode-select --install >/dev/null 2>&1 || true
    say "Finish the installer macOS opened; the setup waits for it."
    local n=0
    until xcode-select -p >/dev/null 2>&1; do
        n=$((n + 1)); [ $n -gt 360 ] && fail "the Command Line Tools did not appear within an hour; run the setup again after installing them."
        sleep 10
    done
    tool clt installed "$(xcode-select -p)"
}

PM=""
if [ "$OS" = Linux ]; then
    if command -v apt-get >/dev/null 2>&1; then PM=apt
    elif command -v dnf >/dev/null 2>&1; then PM=dnf
    elif command -v pacman >/dev/null 2>&1; then PM=pacman
    elif command -v zypper >/dev/null 2>&1; then PM=zypper
    fi
fi
pkg_have() {
    case "$PM" in
        apt) dpkg-query -W -f='${Status}' "$1" 2>/dev/null | grep -q "install ok installed" ;;
        dnf|zypper) rpm -q --whatprovides "$1" >/dev/null 2>&1 ;;
        pacman) pacman -Q "$1" >/dev/null 2>&1 || pacman -Qg "$1" >/dev/null 2>&1 ;;
    esac
}
pkg_known() {
    case "$PM" in
        apt) apt-cache show "$1" >/dev/null 2>&1 ;;
        dnf) dnf -q info "$1" >/dev/null 2>&1 ;;
        pacman) pacman -Si "$1" >/dev/null 2>&1 || pacman -Sg "$1" >/dev/null 2>&1 ;;
        zypper) zypper -q info "$1" 2>/dev/null | grep -q "^Name" ;;
    esac
}
SUDO=""; [ "$(id -u)" = 0 ] || SUDO=sudo
pkg_install() {
    case "$PM" in
        apt) $SUDO apt-get update && $SUDO apt-get install -y "$@" ;;
        dnf) $SUDO dnf install -y "$@" ;;
        pacman) $SUDO pacman -S --needed --noconfirm "$@" ;;
        zypper) $SUDO zypper --non-interactive install "$@" ;;
    esac
}
pkg_remove_cmd() {
    case "$PM" in
        apt) echo "$SUDO apt-get remove -y $*" ;;
        dnf) echo "$SUDO dnf remove -y $*" ;;
        pacman) echo "$SUDO pacman -R --noconfirm $*" ;;
        zypper) echo "$SUDO zypper --non-interactive remove $*" ;;
    esac
}

SDL_SYSTEM=0
linux_packages() {
    local base sdl
    case "$PM" in
        apt) base="build-essential git python3 pkg-config curl ca-certificates"
             sdl="libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libdrm-dev libgbm-dev libgl1-mesa-dev libgles2-mesa-dev libegl1-mesa-dev libdbus-1-dev libibus-1.0-dev libudev-dev libasound2-dev libpulse-dev libpipewire-0.3-dev libwayland-dev wayland-protocols libdecor-0-dev" ;;
        dnf) base="gcc gcc-c++ make git python3 pkgconf-pkg-config curl"
             sdl="libX11-devel libXext-devel libXrandr-devel libXcursor-devel libXfixes-devel libXi-devel libXScrnSaver-devel libXtst-devel libxkbcommon-devel libdrm-devel mesa-libgbm-devel mesa-libGL-devel mesa-libGLES-devel mesa-libEGL-devel dbus-devel ibus-devel systemd-devel alsa-lib-devel pulseaudio-libs-devel pipewire-devel wayland-devel wayland-protocols-devel libdecor-devel" ;;
        pacman) base="base-devel git python pkgconf curl"
             sdl="libx11 libxext libxrandr libxcursor libxfixes libxi libxss libxtst libxkbcommon libdrm mesa dbus ibus systemd-libs alsa-lib libpulse pipewire wayland wayland-protocols libdecor" ;;
        zypper) base="gcc gcc-c++ make git python3 pkg-config curl"
             sdl="libX11-devel libXext-devel libXrandr-devel libXcursor-devel libXfixes-devel libXi-devel libXss-devel libXtst-devel libxkbcommon-devel libdrm-devel libgbm-devel Mesa-libGL-devel Mesa-libGLESv2-devel Mesa-libEGL-devel dbus-1-devel ibus-devel systemd-devel alsa-devel libpulse-devel pipewire-devel wayland-devel wayland-protocols-devel libdecor-devel" ;;
    esac
    if [ "$TARGET" = linux ] && [ "$SDL_SYSTEM" = 0 ]; then echo "$base $sdl"; else echo "$base"; fi
}

if [ "$OS" = Linux ]; then
    if [ "$TARGET" = linux ] && command -v pkg-config >/dev/null 2>&1 && pkg-config --exists sdl3 2>/dev/null; then SDL_SYSTEM=1; fi
    if [ -z "$PM" ]; then
        warn "No known package manager (apt, dnf, pacman, zypper): the setup cannot check the system packages."
        warn "It needs a C/C++ compiler, git, python3, pkg-config and curl$([ "$TARGET" = linux ] && echo ", plus SDL3's X11/Wayland/audio development files")."
        for c in cc c++ git python3 curl; do command -v "$c" >/dev/null 2>&1 || fail "'$c' is missing."; done
    else
        MISSING=""
        for p in $(linux_packages); do
            if pkg_have "$p"; then tool "$p" found system
            elif pkg_known "$p"; then MISSING="$MISSING $p"
            else warn "package $p is not in this distribution's lists; going on without it."
            fi
        done
        if [ -n "$MISSING" ]; then
            warn "These system packages are missing:$MISSING"
            warn "Installing them is SYSTEM-WIDE: $PM installs them for the whole computer (asks for your password)."
            warn "  They are only needed to build. Undo: $(pkg_remove_cmd $MISSING)"
            warn "  The setup lists them in $PKGLIST and offers to remove them at the end."
            ask install-packages "Install them now?" "$A_PKG" ||
                fail "missing build packages. Install them yourself, then run the setup again."
            for p in $MISSING; do tool "$p" installing system; done
            run "Installing the system packages" pkg_install $MISSING
            for p in $MISSING; do grep -qxF "$p" "$PKGLIST" 2>/dev/null || echo "$p" >> "$PKGLIST"; tool "$p" installed system; done
        fi
        [ "$SDL_SYSTEM" = 1 ] && say "SDL3 from the system is used."
    fi
else
    need_clt
fi

if [ "$TARGET" = mac ]; then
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
fi

cmake_ok() {
    command -v cmake >/dev/null 2>&1 || return 1
    local v; v=$(cmake --version | head -n 1 | sed 's/[^0-9]*\([0-9]*\)\.\([0-9]*\).*/\1 \2/')
    set -- $v
    [ "${1:-0}" -gt 3 ] || { [ "${1:-0}" -eq 3 ] && [ "${2:-0}" -ge 22 ]; }
}

if [ "$TARGET" = linux ]; then
    [ -x "$TOOLS/cmake/bin/cmake" ] && export PATH="$TOOLS/cmake/bin:$PATH"
    if cmake_ok; then tool cmake found "$(command -v cmake)"
    else
        tool cmake downloading "$TOOLS/cmake"
        u=$(gh_asset Kitware/CMake "^cmake-[0-9.]+-linux-$ARCH\\.tar\\.gz\$")
        [ -n "$u" ] || fail "no CMake download for linux-$ARCH in its latest release."
        dl "$u" "$TOOLS/cmake.tar.gz"; unpack "$TOOLS/cmake.tar.gz" "$TOOLS/cmake"
        remember "$TOOLS/cmake"; export PATH="$TOOLS/cmake/bin:$PATH"
        tool cmake installed "$TOOLS/cmake/bin/cmake"
    fi
    [ -x "$TOOLS/ninja/ninja" ] && export PATH="$TOOLS/ninja:$PATH"
    if command -v ninja >/dev/null 2>&1; then tool ninja found "$(command -v ninja)"
    else
        tool ninja downloading "$TOOLS/ninja"
        if [ "$ARCH" = x86_64 ]; then pat='^ninja-linux\.zip$'; else pat='^ninja-linux-aarch64\.zip$'; fi
        u=$(gh_asset ninja-build/ninja "$pat")
        [ -n "$u" ] || fail "no Ninja download for linux-$ARCH in its latest release."
        mkdir -p "$TOOLS/ninja"; dl "$u" "$TOOLS/ninja.zip"
        python3 -m zipfile -e "$TOOLS/ninja.zip" "$TOOLS/ninja" || fail "unpacking Ninja failed."
        rm -f "$TOOLS/ninja.zip"; chmod +x "$TOOLS/ninja/ninja"
        remember "$TOOLS/ninja"; export PATH="$TOOLS/ninja:$PATH"
        tool ninja installed "$TOOLS/ninja/ninja"
    fi
    SDL_DIR=""
    if [ "$SDL_SYSTEM" = 0 ]; then
        SDL_DIR="$TOOLS/SDL"
        if [ -f "$SDL_DIR/CMakeLists.txt" ]; then tool sdl3-source found "$SDL_DIR"
        else
            tool sdl3-source downloading "$SDL_DIR"
            u=$(gh_asset libsdl-org/SDL '^SDL3-[0-9.]+\.tar\.gz$')
            [ -n "$u" ] || fail "no SDL3 source in SDL's latest release."
            dl "$u" "$TOOLS/sdl3.tar.gz"; unpack "$TOOLS/sdl3.tar.gz" "$SDL_DIR"
            remember "$SDL_DIR"
            tool sdl3-source installed "$SDL_DIR"
        fi
    fi
fi

if [ "$TARGET" = android ]; then
    JDK="$TOOLS/jdk17"; SDK="$TOOLS/android-sdk"
    if [ "$OS" = Darwin ]; then AOS=mac; SOS=macosx; else AOS=linux; SOS=linux; fi
    case "$ARCH" in x86_64) AARCH=x64 ;; *) AARCH=aarch64 ;; esac
    jhome() { if [ -d "$JDK/Contents/Home" ]; then echo "$JDK/Contents/Home"; else echo "$JDK"; fi; }
    if [ -x "$(jhome)/bin/java" ]; then tool jdk17 found "$JDK"
    else
        tool jdk17 downloading "$JDK"
        dl "https://api.adoptium.net/v3/binary/latest/17/ga/$AOS/$AARCH/jdk/hotspot/normal/eclipse" "$TOOLS/jdk17.tar.gz"
        unpack "$TOOLS/jdk17.tar.gz" "$JDK"
        [ -x "$(jhome)/bin/java" ] || fail "the JDK did not unpack as expected."
        remember "$JDK"
        tool jdk17 installed "$JDK"
    fi
    export JAVA_HOME="$(jhome)"
    SDKM="$SDK/cmdline-tools/latest/bin/sdkmanager"
    if [ -x "$SDKM" ]; then tool android-cmdline-tools found "$SDK"
    else
        tool android-cmdline-tools downloading "$SDK"
        u=$(curl -fsSL -A "$AGENT" https://dl.google.com/android/repository/repository2-3.xml | python3 -c '
import sys, xml.etree.ElementTree as ET
root = ET.fromstring(sys.stdin.buffer.read())
for p in root.iter():
    if p.tag.endswith("remotePackage") and p.get("path") == "cmdline-tools;latest":
        for a in p.iter():
            if a.tag.endswith("archive"):
                os_ = [e.text for e in a.iter() if e.tag.endswith("host-os")]
                url = [e.text for e in a.iter() if e.tag.endswith("url")]
                if os_ and os_[0] == sys.argv[1] and url:
                    print("https://dl.google.com/android/repository/" + url[0]); sys.exit()' "$SOS")
        [ -n "$u" ] || fail "could not find Google's Android command-line tools for $SOS."
        dl "$u" "$TOOLS/cmdline-tools.zip"
        unpack "$TOOLS/cmdline-tools.zip" "$SDK/cmdline-tools/latest"
        chmod +x "$SDK/cmdline-tools/latest/bin/"*
        remember "$SDK"
        tool android-cmdline-tools installed "$SDK"
    fi
    export ANDROID_HOME="$SDK" ANDROID_SDK_ROOT="$SDK" ANDROID_USER_HOME="$TOOLS/android-user" GRADLE_USER_HOME="$TOOLS/gradle"
    remember "$TOOLS/android-user"; remember "$TOOLS/gradle"
    PKGS="platforms;android-35 build-tools;34.0.0 ndk;$NDK_VER cmake;3.22.1"
    have_all=1
    for p in $PKGS; do [ -d "$SDK/$(echo "$p" | tr ';' '/')" ] || have_all=0; done
    if [ "$have_all" = 1 ]; then tool android-sdk found "$SDK"
    else
        say "Google's Android SDK packages ($PKGS) need their licences accepted."
        say "Read them with: \"$SDKM\" --sdk_root=\"$SDK\" --licenses"
        ask android-license "Accept the Android SDK licences and download the packages (about 3 GB, into $SDK)?" "$A_ALIC" ||
            fail "the Android SDK licences were not accepted."
        yes | "$SDKM" --sdk_root="$SDK" --licenses >/dev/null 2>&1
        tool android-sdk installing "$SDK"
        run "Installing the Android SDK packages" "$SDKM" --sdk_root="$SDK" $PKGS
        tool android-sdk installed "$SDK"
    fi
    export PATH="$SDK/cmake/3.22.1/bin:$PATH"
fi

step 6 sources "Getting the sources"
if [ -d "$SRC/.git" ]; then
    say "Already there: updating."
    run "Updating the repository" git -C "$SRC" pull --ff-only
else
    if [ -n "$BRANCH" ]; then run "Cloning $REPO" git clone --depth 1 --branch "$BRANCH" "$REPO" "$SRC"
    else run "Cloning $REPO" git clone --depth 1 "$REPO" "$SRC"; fi
fi
[ "$TARGET" = mac ] && { [ -f "$SRC/build_macos.sh" ] || fail "the sources have no build_macos.sh."; }

step 7 recompiler "Building the recompiler"
run "Getting the submodules" git -C "$SRC" submodule update --init --recursive
RFLAGS=(); [ "$OS" = Linux ] && RFLAGS=("-DCMAKE_C_FLAGS=-pthread" "-DCMAKE_EXE_LINKER_FLAGS=-pthread")
run "Configuring the recompiler" cmake -S "$SRC/psprecomp" -B "$SRC/psprecomp/build" -G Ninja -DCMAKE_BUILD_TYPE=Release ${RFLAGS[@]+"${RFLAGS[@]}"}
run "Building the recompiler" cmake --build "$SRC/psprecomp/build" --target allegrexrecomp -j "$JOBS"
RECOMP="$SRC/psprecomp/build/tools/allegrexrecomp/allegrexrecomp"
[ -x "$RECOMP" ] || fail "the recompiler was not built ($RECOMP)."

step 8 eboot "Taking the EBOOT out of your disc image (the ISO is only read)"
rm -f "$WORK"/*SYSDIR_EBOOT.BIN
run "Reading the ISO" "$RECOMP" extract "$ISO" PSP_GAME/SYSDIR/EBOOT.BIN "$WORK"
EBOOT=$(ls "$WORK"/*SYSDIR_EBOOT.BIN 2>/dev/null | head -n 1)
[ -n "$EBOOT" ] || fail "the ISO has no PSP_GAME/SYSDIR/EBOOT.BIN. Is it a PSP game disc?"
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

emit_gen() {
    mkdir -p "$SRC/port/gen" || fail "cannot create $SRC/port/gen."
    (cd "$SRC/port" && "$RECOMP" emit "$EBOOT" gen recomp --hooks hooks.txt --fixes fixes.txt --switches switches.txt --fps30 fps30.txt --siteload siteload.txt) ||
        fail "generating the code failed."
}
copy_licenses() {
    mkdir -p "$1"
    cp "$SRC/LICENSE" "$1/PSP2I_Recomp-LICENSE.txt" 2>/dev/null || true
    cp "$SRC/psprecomp/LICENSE" "$1/psprecomp-LICENSE.txt" 2>/dev/null || true
    cp "$SRC/psprecomp/THIRD_PARTY.txt" "$1/psprecomp-THIRD_PARTY.txt" 2>/dev/null || true
}

if [ "$TARGET" = mac ]; then
    cp "$EBOOT" "$SRC/EBOOT.BIN"
    step 9 build "Generating and compiling the game with build_macos.sh (this takes a while)"
    (cd "$SRC" && /bin/zsh ./build_macos.sh) || fail "build_macos.sh failed."
    [ -x "$SRC/port/build-macos/psp2i" ] || fail "the build finished but port/build-macos/psp2i is missing."
    mkdir -p "$GAME/GameData"
    cp "$SRC/port/build-macos/psp2i" "$GAME/"
    cp "$SRC/port/build-macos/"*.dylib "$GAME/" 2>/dev/null || true
    mkdir -p "$GAME/licenses"
    cp -R "$SRC/port/build-macos/licenses/." "$GAME/licenses/" 2>/dev/null || true
    cp "$EBOOT" "$GAME/EBOOT.BIN"
    copy_licenses "$GAME/licenses"
    cat > "$GAME/Launch-PSP2i.command" <<'SH'
set -e
cd "${0:A:h}"
export PSP2I_DATA="$PWD"
exec ./psp2i
SH
    chmod +x "$GAME/Launch-PSP2i.command"
    [ -f "$GAME/psp2i.ini" ] || printf 'iso=game.iso\nfps=30\ntouch=off\n' > "$GAME/psp2i.ini"
elif [ "$TARGET" = linux ]; then
    step 9 build "Generating and compiling the game (this takes a while)"
    emit_gen
    B="$SRC/port/build-linux"
    SDLARG=(); [ -n "$SDL_DIR" ] && SDLARG=("-DSDL_DIR=$SDL_DIR")
    run "Configuring the game" cmake -S "$SRC/port/linux" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release ${SDLARG[@]+"${SDLARG[@]}"}
    run "Compiling the game" cmake --build "$B" --target psp2i -j "$JOBS"
    [ -x "$B/psp2i" ] || fail "the build finished but port/build-linux/psp2i is missing."
    mkdir -p "$GAME/GameData" "$GAME/licenses"
    cp "$B/psp2i" "$GAME/"
    cp -P "$B/"*.so* "$GAME/" 2>/dev/null || true
    cp -R "$B/licenses/." "$GAME/licenses/" 2>/dev/null || true
    cp "$EBOOT" "$GAME/EBOOT.BIN"
    copy_licenses "$GAME/licenses"
    [ -f "$GAME/psp2i.ini" ] || printf 'iso=game.iso\nfps=30\ntouch=off\n' > "$GAME/psp2i.ini"
else
    step 9 build "Generating the code and building the APK (this takes a while)"
    emit_gen
    A="$SRC/port/android"
    printf 'sdk.dir=%s\n' "$SDK" > "$A/local.properties"
    (cd "$A" && /bin/bash ./gradlew assembleRelease --no-daemon "-Ppsp2iJobs=$JOBS") || fail "the Android build failed."
    APK="$A/app/build/outputs/apk/release/app-release.apk"
    [ -f "$APK" ] || fail "the build finished but $APK is missing."
    mkdir -p "$GAME/licenses"
    cp "$APK" "$GAME/psp2i-android.apk"
    copy_licenses "$GAME/licenses"
    cp "$A/deps/SDL/LICENSE.txt" "$GAME/licenses/SDL3-LICENSE.txt" 2>/dev/null || true
    cp "$SRC/psp2i_atrac/COPYING.LGPLv2.1" "$GAME/licenses/psp2i_atrac-COPYING.LGPLv2.1" 2>/dev/null || true
fi

step 10 done "Done"
if [ "$TARGET" = android ]; then
    say "The APK is in: $GAME/psp2i-android.apk"
    say "Install it on an arm64 Android 7.0+ device; on first start it asks for your .iso and your GameData folder."
    say "It contains your game's code: keep it to yourself."
else
    say "The game is in: $GAME"
    if [ "$TARGET" = mac ]; then
        say "To play: copy your .iso into $GAME as game.iso, put your PSP fonts in $GAME/GameData/flash/font, then open Launch-PSP2i.command."
    else
        say "To play: copy your .iso into $GAME as game.iso, put your PSP fonts in $GAME/GameData/flash/font, then run $GAME/psp2i."
    fi
    say "(The setup does not copy the ISO, to save disk space.)"
fi
if ask clean-build "Delete the build files? The game stays; a later update rebuilds them." "$A_CLEAN"; then
    rm -rf "$SRC/port/build-macos" "$SRC/port/build-linux" "$SRC/psprecomp/build" "$SRC/port/gen" \
           "$SRC/port/android/app/build" "$SRC/port/android/app/.cxx" "$SRC/port/android/build" "$SRC/port/android/.gradle" \
           "$SRC/port/android/deps"
    say "Build files deleted."
fi
if [ -s "$MANIFEST" ]; then
    say "Tools this setup downloaded (each is only a folder; tools you already had are not listed):"
    while read -r f; do say "  $f"; done < "$MANIFEST"
    say "Keeping them makes the next update faster; without them it downloads them again."
    if ask delete-tools "Delete the downloaded tools?" "$A_DELTOOLS"; then
        while read -r f; do rm -rf "$f"; done < "$MANIFEST"
        rm -f "$MANIFEST"
        say "Deleted."
    fi
fi
if [ -s "$PKGLIST" ]; then
    say "System packages this setup installed (only needed to build): $(tr '\n' ' ' < "$PKGLIST")"
    if ask remove-packages "Remove them?" "$A_DELPKG"; then
        if eval "$(pkg_remove_cmd $(cat "$PKGLIST"))"; then rm -f "$PKGLIST"; say "Removed."
        else warn "removing them failed; the list stays in $PKGLIST."
        fi
    fi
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
