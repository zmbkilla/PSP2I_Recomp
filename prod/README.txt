Phantasy Star Portable 2 Infinity (NPJH50332) - PC port
=======================================================

This folder is the community build. It contains no game files: you need your
own copy of the game.

Setup
-----
Put these next to psp2i.exe:

  GameData\disc\         your game disc, extracted (the folder that contains
                         PSP_GAME\PARAM.SFO, PSP_GAME\USRDIR, PSP_GAME\SYSDIR).
			 Ex. C:\psp2i\GameData\disc\PSP_GAME
  GameData\flash\font\   optional: the PSP firmware fonts (jpn0.pgf, kr0.pgf,
                         ltn0.pgf ... ltn15.pgf) from your PSP's flash0:/font.
                         Without them the game's text uses a Windows font; other
                         fonts can go in a fonts\ folder next to psp2i.exe and
                         be picked in the Engine Menu (FONT).

The game EBOOT is read from GameData\disc\PSP_GAME\SYSDIR\EBOOT.BIN. It must be
decrypted (a plain ELF, not ~PSP). If you keep it elsewhere, put it next to
psp2i.exe as EBOOT.BIN; that copy is used first. The revival server's patched
EBOOT also works.

Already included here: psp2i.exe, SDL3.dll (controllers and sound), and
psp2i_atrac.dll for the game's music: FFmpeg's ATRAC3plus decoder as a separate
DLL under the LGPL 2.1 or later (licenses\ has the licence and the DLL's
complete source, psp2i_atrac-source.zip, which you may change and rebuild).

Licences (all in licenses\): psp2i.exe contains psprecomp (MIT; its
THIRD_PARTY.md also carries the uOFW notice for the save cipher and the
pspsdk notice for the save encryption steps) and bzip2;
SDL3.dll is under the zlib licence; psp2i_atrac.dll under the LGPL 2.1.
"Open website" uses the webview library (MIT) and Microsoft's WebView2.h
(BSD-style); the page is drawn by Windows' own Edge WebView2, nothing extra
is shipped.
Movies use Cisco's OpenH264, which the game downloads from Cisco on first
start (licenses\OpenH264-NOTICE.txt). Do not put openh264-*.dll into a zip you
share: Cisco's licence covers it only when each player downloads it.

Running
-------
Double-click psp2i.exe. If anything above is missing or unusable, it shows a
message listing exactly what, then closes.

The only command-line option is --console: it opens a console window showing
the engine's messages (e.g. a shortcut to "psp2i.exe --console"). Without it no
console appears. The logs are written either way; please include them with
bug reports.

Created on first run, next to psp2i.exe:
  GameData\ms\           the memory stick (saves go in GameData\ms\PSP\SAVEDATA)
  logs\                  game_log.txt, and after a crash
                         crash_log.txt and crash_dump.dmp
  psp2i_display.ini      the settings menu's choices; website_url= is the
                         page the game's "open website" shows

Saves are written unencrypted. A save from a PSP, PS Vita or another
emulator is usually encrypted, and the game here cannot read it: it starts
as if there were no save, and the encrypted file is left untouched (saving
over it keeps a copy in <save folder>.encrypted-backup first). To use such a
save, decrypt it first, e.g. with
  https://www.save-editor.com/tools/wse_psp_save_encrypter_decrypter.html
(a third-party site: it may upload your save; its terms are its own), then
put the decrypted SAVEDATA.BIN in GameData\ms\PSP\SAVEDATA\NPJH50332\ and
DELETE the PARAM.SFO in that folder -- it still says "encrypted". The next
save from the game writes a new one.

Controls
--------
Engine Menu: Press F1 (keyboard) or right stick (controller) ingame [tested using PS5 controller]