ALIEN: ISOLATION CO-OP, build {build} (an early alpha)

INSTALL (Windows; the Steam or the Epic version of the game)
  1. Close the game.
  2. Unzip everything into a folder, then double-click Install.cmd in it. Windows warns about files from the internet: More info > Run
     anyway. Nothing of the game's own is changed: the mod is dxgi.dll and the folder "coop", next to AI.exe.
  3. Start the game with the shortcut "Alien Isolation Co-op" on your desktop. It gets new builds by itself.
  By hand instead: unzip everything into the game's folder, next to AI.exe, and start coop\coop_play.cmd there. For a newer build, run
  Install.cmd there after unzipping it.

  The first start takes up to a minute longer: the mod builds its files from your copy of the game. Each level takes a few seconds longer
  the first time you play it. All of it needs up to 4.5 GB, in coop\gen.

PLAY
  One of you: main menu > Multiplayer > Host game, and give your friend the code on that page.
  The other: Multiplayer > Join game, then type the code or paste it (Ctrl+V).
  The host chooses what you play: a new game, Continue, or any mission from its start. When both have set Ready to On, it starts for both.
  A new game or a mission replaces your Continue save, as a new game always does.
  Voice chat uses the microphone that Windows uses for calls. The M key switches your microphone off and on.
  Enemies hear you talk, too. The host can switch that off on the Multiplayer page. Wear headphones: with loudspeakers, your microphone
  picks up the voices in the game, and enemies may come for those too.
  Started from Steam or Epic as usual, the game is as it always was (on Linux, only without the line in the launch options).

LINUX, STEAM DECK (through Proton)
  Unzip the download, then in a terminal in that folder:  python3 coop/coop.py install
  It prints one line to paste into the game's launch options in Steam. From then on Steam starts the game in co-op.

IF SOMETHING GOES WRONG
  The lobby says that the game's files were changed: let the store repair them. Steam: Properties > Installed Files > Verify. Epic: Library,
  the three dots at the game, Manage, Verify.
  The mod's log is coop\logs\coop.log; the starts before it are coop.1.log and so on. Report it with both players' logs:
  https://github.com/Lannom-Studios/alien-isolation-coop/issues
  A virus scanner may take dxgi.dll, since it is not signed: allow it there. Windows 11's Smart App Control blocks it altogether while it is
  on (Windows Security > App & browser control).
  If there already is a dxgi.dll next to AI.exe, it belongs to another mod (ReShade, for example), and only one of them can be there.

UNINSTALL
  Double-click coop\Uninstall.cmd, or delete dxgi.dll, the folder "coop" and the shortcut. If Windows asked you during the install to let
  your account change files in the game's folder, that right stays.
  Linux, Steam Deck: in the game's folder  python3 coop/coop.py remove  and clear the game's launch options in Steam, or it won't start.

Settings are in coop\coop.ini. Both players need the same build. This is a free fan project, made without the game's makers.
