# Alien: Isolation Co-op

Play the campaign of Alien: Isolation with a friend.

![Your partner in a transit car, in the light of your flashlight](docs/partner.jpg)

You're both in the same level, and the Alien hunts both of you. You see each other, hear each other, open doors for each other and share what you find. One of you hosts and gets a six-character code, the other types it in. No VPN, no port forwarding, and neither of you can see the other's internet address. The Steam and the Epic version play together.

> **This is an early alpha.** The whole campaign can be played, and every mission has been started and checked with two copies of the game on one PC. But hardly anybody has played it with two people yet, so expect bugs. Finding them is what this release is for: [tell us what happened](https://github.com/Lannom-Studios/alien-isolation-coop/issues).

## Install

You each need your own copy of the game, from Steam or Epic, and up to 4.5 GB of free space. The GOG version doesn't work yet.

1. Download the newest build from the [releases page](https://github.com/Lannom-Studios/alien-isolation-coop/releases/latest). There are [two editions](#the-two-editions), and they play together. Please take the one with **telemetry** if you can: it sends us the mod's log, so that we can find bugs nobody reports.
2. Close the game. Unzip the download into a folder and double-click `Install.cmd` in it. Windows warns about files from the internet: choose **More info > Run anyway**. (If there's no such choice, see [Smart App Control](#questions).)
3. Start the game with the new desktop shortcut, **Alien Isolation Co-op**. It fetches new builds by itself.

The first start takes up to a minute longer, because the mod builds some files from your copy of the game. Each level takes a few seconds longer the first time you play it.

**Linux and Steam Deck** (through Proton): unzip the download, open a terminal in that folder and run `python3 coop/coop.py install`. It prints one line to paste into the game's launch options in Steam. From then on Steam starts the game in co-op.

**Uninstall:** double-click `coop\Uninstall.cmd` in the game's folder. On Linux, run `python3 coop/coop.py remove` there and clear the launch options in Steam.

## Play

1. In the main menu, open **Multiplayer**. One of you chooses **Host game** and gives the other the code.
2. The other chooses **Join game** and types or pastes the code.
3. The host picks what you play: a new game, Continue, or any mission from its start.
4. When you both set **Ready** to On, it starts for both.

Good to know:
- A new co-op game or a mission replaces the save behind your Continue button, as a new game always does. Finish or back up your own playthrough first. Epic's version keeps its saves in `%LOCALAPPDATA%\The Creative Assembly\Alien Isolation`, and Steam's in `userdata\<a number>\214490\remote` in Steam's own folder.
- Voice chat works like a voice in the game: close by it's clear, and it fades with distance and walls. Wear headphones. **M** switches your microphone off and on.
- **Enemies hear you talk, too.** Talking carries about as far as running, shouting as far as a gunshot, and a whisper about 12 metres. While the Alien is in the vents, it doesn't hear you. With loudspeakers instead of headphones, your microphone picks up the voices in the game, and enemies may come for those too. The host can switch all this off in the **Multiplayer** menu.
- Cutscenes that take you somewhere else, the end of a level, lifts and trains wait until you're both there. If your partner leaves the game, you go on alone.
- If one of you dies, it's game over for both. The other one watches it happen, then you both go on from your last save. Either of you can save, and it saves for both.
- On Windows, the game is the normal single-player one when you start it from Steam or Epic as usual.

## What works, and what doesn't yet

**Shared by both players:** the Alien, androids and people (moving, hunting, fighting, grabbing and killing either of you), doors and lifts and trains, switches, terminals and tasks, containers and items, hiding places, story progress, saving.

**Known gaps:**
- Opening the pause menu doesn't pause your partner's game.
- If only one of you skips a movie, you're apart until the other's has ended.
- The Alien's ambush from a drooling vent only catches the host.
- Pipe bombs and other explosives aren't fully shared yet.
- In a few story scenes your partner just stands there, and in Mission 9 they wear no spacesuit.
- The DLC and Survivor Mode aren't co-op.

## Report a problem

[Open an issue](https://github.com/Lannom-Studios/alien-isolation-coop/issues/new/choose) and say which mission it was, who hosted, what you did, and what each of you saw. A clip or a screenshot helps a lot.

Please attach the log from both PCs: `coop\logs\coop.log` in the game's folder. The five starts before it are in `coop.1.log` to `coop.5.log`. The log says what the mod did. It doesn't contain your name, your account, the lobby code or any internet address.

## The two editions

They're the same mod. The only difference is whether it sends us that log by itself.

- **Standard** sends nothing.
- **Telemetry** sends its log to our server while you play, so that we can find bugs nobody reports. The installer asks you first, and no is a fine answer. The log goes under a random name that changes with every start of the game. We delete it after 60 days at the latest. To change your mind, open `coop\reports.txt` and write `no` or `yes` in it. That counts from the next start of the game.

Each is built from its own branch, `main` and `telemetry`, and they differ in a single file: [`src/core/telemetry.h`](src/core/telemetry.h).

## Questions

**Does it change my game?** The mod is one file, `dxgi.dll`, and the folder `coop`, both next to `AI.exe`. It doesn't touch the game's own files. If Windows protects the game's folder, it asks you during the install to let your account change files there, and that permission stays.

**Windows doesn't offer "Run anyway".** Then Smart App Control is on, which some Windows 11 PCs have. It blocks every program that isn't signed, with no exceptions, so you'd have to turn it off as a whole (Windows Security > App & browser control). If you'd rather keep it, the mod can't run on that PC.

**My virus scanner takes `dxgi.dll` away.** The file isn't signed, and some scanners distrust that. You can allow it, or [build it yourself](docs/building.md).

**There already is a `dxgi.dll` in my game's folder.** It belongs to another mod, such as ReShade. Only one of them can be there.

**Why does my partner look different on my friend's PC?** Your partner is Ellen Ripley if you have the Crew Expendable DLC, and Taylor if you don't. It only changes what you see.

**What does the server see?** It knows that a lobby exists, and it hands out access to the relay that carries the game between you. What the two games say to each other is encrypted, voice included. [server/](server/README.md) has the details and the source.

## For developers

- [How it works](docs/how-it-works.md)
- [Building the mod](docs/building.md)
- [The recipes](docs/recipes.md): how the mod makes its files from yours

## Licence

[PolyForm Strict 1.0.0](LICENSE): you may use the mod and read its source, for anything that isn't commercial. You may not pass on copies or changed versions. If you'd like to contribute or use a part of it, open an issue and ask.

The libraries it uses have their own licences: [THIRD-PARTY.md](THIRD-PARTY.md). Thanks to [OpenCAGE](https://opencage.co.uk) and its CathodeLib, whose work on the game's files made much of this possible.

This is a free fan project. It isn't connected to Sega, Creative Assembly or 20th Century Studios, and it contains none of the game's files.
