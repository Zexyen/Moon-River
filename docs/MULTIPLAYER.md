# Online & LAN Multiplayer (Tag Climax)

Moon River bridges *Bayonetta 2*'s built-in **Tag Climax Local Play** netcode (`nn::ldn` + Nintendo PIA over UDP `nn::socket`) onto **Steamworks** (Steam Lobbies + Valve Steam Datagram Relay) and **LAN / localhost UDP**.

---

## How It Works

On Nintendo Switch, Tag Climax **Local Play** connects 2 consoles over an ad-hoc virtual LAN (`nn::ldn`) carrying encrypted Nintendo PIA UDP datagrams (`nn::socket` + `nn::crypto::detail::AesImpl<16>`). Moon River implements this layer natively in the runtime:

- **Steamworks transport (`affogato/runtime/steam_flat.h`, `affogato/runtime/mp_net.c`):**
  - Dynamically loads `libsteam_api.so` (Linux), `steam_api64.dll` (Windows), or `libsteam_api.dylib` (macOS) at runtime via the flat C API (`SteamAPI_ManualDispatch_*`) — no proprietary Steamworks binaries or headers are bundled in this GPL-3.0 repository.
  - Defaults to Steam AppID **480 (Spacewar)**, configurable via `steam_appid` in `config/graphics.ini` or `MR_STEAM_APPID`.
  - Uses `ISteamMatchmaking` lobbies filtered by `mr_game = bayo2_100` (so Moon River rooms never mix with other Spacewar lobbies) and stores a compact Base64 snapshot of `nn::ldn::NetworkInfo` + `AdvertiseData` in lobby metadata.
  - Routes `nn::ldn` control packets (join handshake, passphrase validation, `NodeInfo` table updates, `AdvertiseData` sync, reject/kick, heartbeats) on `ISteamNetworkingMessages` channel 0 (reliable) and PIA virtual-LAN UDP packets (`10.114.0.0/16`) on channel 1 (unreliable, no-Nagle) over Valve's SDR relay — **no port forwarding required**.
  - Supports Steam Rich Presence (`+connect_lobby`), native Steam Friends **Invite Friends** overlay, **Join Game** requests (`GameLobbyJoinRequested_t`), shareable `MR-XXXXXXXX` lobby codes, and automatically uses your Steam display name (`ISteamFriends::GetPersonaName`) as your in-game username (`MR_NICKNAME` still overrides it).
- **LAN / Localhost transport (`multiplayer = lan`):**
  - Discovers hosts via UDP broadcast (`255.255.255.255:<lan_port>`, default `39886`) and localhost port range (`127.0.0.1:39886..39893`) so multiple instances on the same PC or local network find each other automatically.
  - Supports direct IP connections (`lan_host = ip[:port]`, `MR_LAN_HOST`, or pasting `ip:port` in the F1 Multiplayer menu) for VPNs such as Tailscale or ZeroTier.
- **Offline fallback (`multiplayer = off`, or Steam unavailable):**
  - Keeps solo offline `nn::ldn` (`127.0.0.1`, `Scan` returns 0 rooms) so the game always boots and plays cleanly even without Steam.

## Setup (Steam)

1. Have the Steam desktop client running and logged in (launching Moon River directly or as a Non-Steam Game both work).
2. Moon River **automatically discovers** Valve's 64-bit Steamworks library (`steam_api64.dll` / `libsteam_api.so` / `libsteam_api.dylib`, SDK 1.50+) from your local Steam library folders (`libraryfolders.vdf` -> `steamapps/common`) and caches the path for fast startup.
   - If none of your games has a usable one, Moon River downloads it the first time you open **Local Play** with `multiplayer = steam`. It comes from a pinned version of [Steamworks.NET](https://github.com/rlabrecque/Steamworks.NET) on GitHub, is checked before it's used, and goes into your Moon River folder. Local Play can pause for up to 15 seconds while that happens.
   - If the download fails, restart the game to try it again, or put `steam_api64.dll` / `libsteam_api.so` / `libsteam_api.dylib` into your Moon River folder yourself (beside `moon-river-game.exe` / `moon-river-game`, or inside `build/`, or set `MR_STEAM_API=/path/to/lib`). Installing Spacewar doesn't help on Windows, as it only comes with the 32-bit `steam_api.dll`.
   - If you build from source, run `build/agbuild runtimes --steam` or `affogato/tools/agbuild/target/release/agbuild runtimes --steam` from the repository's folder, as the game only starts the download when `agbuild` is in `build/`.
   - **F1 → Multiplayer → Status** says what's wrong: `steam_api64.dll not found`, `is too old`, `didn't load`, `Couldn't download`, or `Can't reach Steam`. Once it's fixed, open **Tag Climax → Local Play** again and Moon River tries again.
3. Ensure `multiplayer = steam` in `config/graphics.ini` (the default; you can also switch live in the **F1 → Multiplayer** menu).
   - Steamworks initializes lazily when you enter **Tag Climax → Local Play**, join a Steam lobby code from **F1 → Multiplayer**, or launch with a Steam invite (`+connect_lobby` / `MR_JOIN_LOBBY`), so opening **F1 → Multiplayer** or switching **Multiplayer mode** to **Off** does not attach Steamworks.
   - **Windows controllers & Steam Input:** Once Steam attaches on AppID `480` (Spacewar), Valve's Spacewar Steam Input profile can intercept Xbox or other controllers on Windows whether Moon River is launched through Steam or directly from Windows. If your controller stops responding in Tag Climax while `multiplayer = steam` is active:
     - Open **Spacewar → Properties → Controller** in Steam (run `steam://install/480` if Spacewar is not in your library) and set **Override for Spacewar** to **Disable Steam Input**.
     - If you launch Moon River through Steam as a Non-Steam Game, also set **Override for Moon River** to **Disable Steam Input** on Moon River's own Steam shortcut (leaving Steam Input on for Moon River while disabling it on Spacewar still drops Steam's virtual controller when AppID `480` attaches), or disable Steam Input globally in Steam.
     - For solo Tag Climax (CPU Partner), setting `multiplayer = off` in **F1 → Multiplayer** or `config/graphics.ini` skips Steamworks completely.

## Hosting and Joining Tag Climax

The game has no "Create Room" button. The host starts a game with the CPU, and the friend joins it.

- **Host:**
  1. In-game, open **Tag Climax → Local Play**, confirm your character, then pick **With CPU** and confirm the CPU's character.
  2. The room opens when you reach **Verse Select**. In Steam mode Moon River creates a Steam lobby for it (respecting `steam_lobby_privacy = friends | public | private`).
  3. Press **F1 → Multiplayer** to:
     - Check live room status (`Steam host (1/2)`),
     - Click **Invite Steam friends** to open the Steam Friends invite overlay, or
     - Click **Copy lobby code** to copy your `MR-...` code to the clipboard.
  4. When "You have received a co-op request" appears, press **Plus** and pick **Answer co-op request**, then confirm your character. Your friend replaces the CPU.
- **Join** (once the host is at Verse Select):
  1. In Steam mode, queue the host's room first. **Find Partner** only finds rooms by itself when the host sets `steam_lobby_privacy = public`, because Steam doesn't list friends-only and private lobbies.
     - **Via Steam Invite / Join Game:** Accept a friend's Steam invite or right-click **Join Game** on their profile (works both while the game is running and when launching via `+connect_lobby`).
     - **Via Lobby Code:** Copy the host's `MR-...` code (or `steam://joinlobby/...` URL) and press **F1 → Multiplayer → Join from clipboard**.
  2. Open **Tag Climax → Local Play**, confirm your character and pick **Find Partner**. An invited room is at the top of the list, and LAN hosts show up without an invite.
  3. Pick the host and wait for them to answer. If it says "Couldn't find a partner", the host isn't at Verse Select yet, so go back and pick **Find Partner** again.

## Configuration (`config/graphics.ini` and Environment Variables)

| Key | Default | Env Override | Description |
|---|---|---|---|
| `multiplayer` | `steam` | `MR_MULTIPLAYER` | `steam`, `lan`, or `off` (applies live) |
| `steam_lobby_privacy` | `friends` | — | `friends`, `public`, or `private` (applies live) |
| `steam_appid` | `480` | `MR_STEAM_APPID` | Steam AppID (`480` = Spacewar; applies at next start) |
| `lan_port` | `39886` | `MR_LAN_PORT` | Base UDP port for LAN discovery & transport |
| `lan_host` | *(empty)* | `MR_LAN_HOST` | Optional direct LAN host (`ip` or `ip:port`) |
| — | — | `MR_STEAM_API` | Explicit path to `libsteam_api.so` / `steam_api64.dll` |
| — | — | `MR_JOIN_LOBBY` | Pre-queue a Steam lobby code / ID at startup |

## Automated Verification

Run the standalone unit, PIA AES-128/SHA-1, and 2-process end-to-end LAN LDN + virtual UDP test (no game dump required):

```sh
clang -O2 -Wall -Wextra -Werror -D_GNU_SOURCE -DMP_NET_STANDALONE -D'__declspec(x)=' \
  -Igames/bayonetta2/runtime -Iaffogato/runtime/posix -Iaffogato/runtime affogato/tests/mp_net_test.c affogato/runtime/mp_net.c affogato/runtime/plat_posix.c \
  -lpthread -ldl -o /tmp/mp_net_test && /tmp/mp_net_test
```
