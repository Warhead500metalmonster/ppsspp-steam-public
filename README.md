<p align="center">
  <img src="docs/steam/hero.png" width="100%" alt="PPSSPP Steam: PSP ad hoc multiplayer with your Steam friends">
</p>

<h3 align="center">Play PSP games online with a friend, as if you sat next to each other.</h3>

<p align="center">
  <a href="../../releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/Warhead500metalmonster/ppsspp-steam-public?style=for-the-badge&label=release&color=2a8db5&labelColor=0b2438"></a>
  <img alt="Status: in development" src="https://img.shields.io/badge/status-in%20development-e0a030?style=for-the-badge&labelColor=0b2438">
  <a href="LICENSE.TXT"><img alt="License: GPL-2.0-or-later" src="https://img.shields.io/badge/license-GPL--2.0--or--later-2a8db5?style=for-the-badge&labelColor=0b2438"></a>
</p>

<p align="center">
  <a href="../../releases/latest"><img src="docs/steam/download.svg" height="56" alt="Download for Windows"></a>
</p>

<p align="center">
  Free and open source &nbsp;·&nbsp; Windows 10 and 11 (64-bit) &nbsp;·&nbsp; No ads, no tracking
</p>

<p align="center">
  <b>English</b> &nbsp;·&nbsp; <a href="README.tr.md">Türkçe</a>
</p>

<p align="center">
  <a href="#what-it-does"><b>What it does</b></a> &nbsp;·&nbsp;
  <a href="#getting-started"><b>Getting started</b></a> &nbsp;·&nbsp;
  <a href="#games"><b>Games</b></a> &nbsp;·&nbsp;
  <a href="#questions"><b>Questions</b></a> &nbsp;·&nbsp;
  <a href="#how-it-works"><b>How it works</b></a> &nbsp;·&nbsp;
  <a href="#building"><b>Building</b></a>
</p>

> [!NOTE]
> This is an unofficial build of [PPSSPP](https://github.com/hrydgard/ppsspp), the PSP emulator. It isn't affiliated with the PPSSPP project, Valve or Sony. Please report problems with it [here](../../issues), not to them.

---

## What it does

Many PSP games have an ad hoc mode, for players in the same room. PPSSPP can take it online, but that usually means a VPN or port forwarding. This build carries it over Steam instead: host a game, invite a friend, play.

<table>
  <tr>
    <td width="33%" valign="top"><h3>🌐 Nothing to set up</h3>No VPN, no port forwarding and no server address. The networking settings are made for you, and put back when you leave.</td>
    <td width="33%" valign="top"><h3>✉️ Steam invites</h3>Invite friends from inside the emulator, or join one who is hosting from the list.</td>
    <td width="33%" valign="top"><h3>📶 Made for real connections</h3>A lost packet doesn't hold up the ones after it, so other players stop and jump less.</td>
  </tr>
  <tr>
    <td valign="top"><h3>👀 See who's there</h3>Every player's ping, packet loss and open game, with a warning if yours is a different game or region.</td>
    <td valign="top"><h3>🔒 Friends only</h3>Lobbies are open to your Steam friends, and to nobody else.</td>
    <td valign="top"><h3>🔄 Updates itself</h3>From this page's releases, checked against a checksum, and never in the middle of a game.</td>
  </tr>
</table>

<p align="center">
  <img src="docs/steam/multiplayer.png" width="100%" alt="The Steam multiplayer window, with a player connected">
</p>

<table>
  <tr>
    <td width="50%"><img src="docs/steam/menu.png" alt="The main menu with the Steam multiplayer button"></td>
    <td width="50%"><img src="docs/steam/networking.png" alt="The Steam section of the networking settings"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>Main menu</b>: one button to host, join and invite</sub></td>
    <td align="center"><sub><b>Settings</b>: the same, next to PPSSPP's own options</sub></td>
  </tr>
</table>

## Getting started

Everyone who plays needs this build, a Steam account, and their own copy of the same game from the same region.

1. **Download** `PPSSPP-Steam.zip` from [Releases](../../releases/latest) and extract it to a folder of its own.
2. **Start Steam** and log in, then run `PPSSPPWindows64.exe`.
3. **Host:** choose **Steam multiplayer > Host a Steam game**, then **Invite Steam friends**.
4. **Friend:** accept the invite in Steam, or choose **Steam multiplayer > Join**.
5. When the window says your friend is **connected**, both start the game and go to its ad hoc or wireless mode. One hosts there, the other joins.

> [!TIP]
> Make the Steam session before you start the game. If a game is already open, restart it.

## Games

Any game with an ad hoc mode that works in PPSSPP should work. These have been played over Steam so far:

| Game | Result |
|---|---|
| Ridge Racer 2 | ✅ Works |
| Grand Theft Auto: Vice City Stories | ✅ Works |
| OutRun 2006: Coast 2 Coast | 🟡 Works. Cars jumped at times in an early version, and the fix made since then still needs testing |

Tried another one? [Tell how it went](../../issues). Games that used Sony's own servers (infrastructure mode) don't go through Steam.

## Questions

<details>
<summary><b>Why does Steam say I'm playing Spacewar?</b></summary>

Spacewar is the example app Valve provides for trying out Steam's features, and this build uses it to reach your friends. To not show it all the time, turn off **Settings > Networking > Connect to Steam at startup**. Invites then only arrive after you've opened the Steam window in PPSSPP.

</details>

<details>
<summary><b>My gamepad stops working when I host</b></summary>

Steam Input may have taken it over. Run `steam://install/480` from the Windows Run box, then right-click **Spacewar** in your Steam library and choose **Properties > Controller > Disable Steam Input**.

</details>

<details>
<summary><b>Windows warns about the file</b></summary>

The build isn't signed, because a code-signing certificate costs money every year. Choose **More info > Run anyway** if you trust it, or [build it yourself](#building).

</details>

<details>
<summary><b>Other players jump around</b></summary>

- Look at the ping and packet loss next to their name in the Steam window.
- Both of you should run at 100% speed. A lower rendering resolution helps slower PCs.
- Use a cable, or 5 GHz Wi-Fi.

If it goes on, [open an issue](../../issues) and add `memstick/PSP/SYSTEM/steam_log.txt`. It has the numbers from your last sessions, and the Steam names of the players.

</details>

<details>
<summary><b>Will it use my saves from PPSSPP?</b></summary>

Saves are kept in the `memstick` folder next to the program. Copy the `PSP` folder from your other PPSSPP's memory stick into it to bring yours along. Updates never touch it.

</details>

## How it works

Steam runs in a small helper process, `PPSSPPSteam.exe`, which PPSSPP starts and talks to. The host's PPSSPP runs its built-in ad hoc server and relay, and the helpers carry the other players' connections to them over Steam's network.

Games send positions as many small datagrams a second. The helper sends each one right away together with the two before it, plus a reliable copy in case all of those get lost, and puts them back in order on the other side. Measured on one PC with simulated bad connections, 60 datagrams a second for 20 seconds, one direction:

| Connection | Stops of over 50 ms, one stream | With this |
|---|---|---|
| 30 ms, 2% loss | 23 (longest 183 ms) | 0 |
| 50 ms, 6% loss | 48 (longest 334 ms) | 2 (longest 108 ms) |

The code is in [`Windows/SteamHelper`](Windows/SteamHelper) and [`UI/Steam*.cpp`](UI). [`Tools/steam_tunnel_test.py`](Tools/steam_tunnel_test.py) runs the measurements above.

## Building

1. Get the [Steamworks SDK](https://partner.steamgames.com/downloads/list) and copy its `public` and `redistributable_bin/win64` folders into `ext/steamworks_sdk`. It isn't included, because its license doesn't allow that.
2. Check out the submodules, and build `Windows/PPSSPP.sln` for x64 with Visual Studio.
3. Build the helper. [`steam-windows.yml`](.github/workflows/steam-windows.yml) has the exact commands for everything.

Without the SDK you get a normal PPSSPP. For everything about the emulator itself, see [PPSSPP's README](README_PPSSPP.md).

## Credits

- [PPSSPP](https://www.ppsspp.org/) by Henrik Rydgård and its contributors. Nearly everything here is their work. If you enjoy it, [support them](https://www.ppsspp.org/buygold).
- [aemu_postoffice](https://github.com/Kethen/aemu_postoffice) by Kethen, the ad hoc relay in PPSSPP that this builds on.
- Steamworks by Valve.

Made by [Anıl](https://github.com/Warhead500metalmonster) together with AI coding assistants.

## Legal

- **License.** Free software under the [GPL 2.0 or later](LICENSE.TXT), like PPSSPP, and without any warranty. The source of every release is in this repository. The Steam helper has an [additional permission](Windows/SteamHelper/LICENSE-EXCEPTION.md) to be linked with the Steamworks SDK. `steam_api64.dll` in the download is Valve's and stays under Valve's own terms.
- **Games.** No games are included, and please don't ask for them. Use copies you made from games you own, and follow the law where you live.
- **Trademarks.** An unofficial build, not affiliated with or endorsed by the PPSSPP project, Sony or Valve. PSP and PlayStation are trademarks of Sony Interactive Entertainment, and Steam of Valve Corporation. Game names belong to their owners.
- **Privacy.** This build adds no analytics, ads or tracking.
  - **Steam** carries the sessions. Your friends see your Steam name, that you're hosting and which game is open, and Valve's own privacy policy applies. Depending on your Steam settings the connection can be direct, and then the other players' computers can see your IP address.
  - **GitHub** is asked for new versions, and sees your IP address like any website.
  - **On your PC**, `steam_log.txt` in the `memstick` folder keeps the measurements of your sessions and the players' Steam names. It isn't sent anywhere.
  - PPSSPP's own online features work as they do in PPSSPP.
