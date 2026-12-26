# Chatterino Noctis

**English** · [Русский](README.ru.md)

<img src="resources/icon.png" alt="Chatterino Noctis" width="112">

A Twitch chat client for Windows with channel tabs, 7TV, BetterTTV and FrankerFaceZ emotes, user cards, and customizable highlights. The interface is available in English and Russian.

Noctis is an unofficial build based on [Chatterino 2](https://github.com/Chatterino/chatterino2), [Chatterino7](https://github.com/SevenTV/chatterino7), [Leafyrino](https://github.com/Leafyzito/leafyrino), [Technorino](https://github.com/2547techno/technorino), and [Moltorino7](https://github.com/EEVA-inc/Moltorino7). It is independent of those projects and Twitch. See [CREDITS.md](CREDITS.md) for attribution and licensing.

## Download and install

1. Open the [latest release](https://github.com/Mist10X/Chatterino-Noctis/releases/latest) and download the installer. Look for an `.exe` file with `-Setup-` in its name.
2. Run the installer. You can install it for your Windows account without administrator rights.
3. Windows SmartScreen may show a warning because the installer is unsigned. Compare the file's SHA-256 hash with the value in `SHA256SUMS.txt` on the same release page. Once you have verified the download, choose **More info** → **Run anyway** if you want to proceed.

For a portable installation, extract `*-portable.zip` to a folder you can write to and run `Chatterino Noctis.exe`.

Requires 64-bit Windows 10 or 11. The package includes the required runtime libraries.

## Getting started

1. **Sign in to Twitch.** Open the account menu in the top-right corner and choose **Manage accounts** → **Add new account** → **Log in (Opens in browser)**.
2. **Open a channel.** Click the empty tab and enter the channel name. Use **+** to add another tab.
3. The [full user guide (Russian)](tools/release/Руководство.html) is available from the Windows Start menu after installation.

## Features

| Feature | What it does |
|---|---|
| Noctis Dark | Graphite theme, Noctis Montserrat font, and smooth transitions |
| Channel avatars | A channel avatar on each tab, with a ring while the channel is live |
| Emotes while typing | Emote names display as images as you type |
| Slow mode | A countdown in the input box, with early messages queued for automatic delivery |
| Timeouts and bans | A red input box with a countdown during your timeout, and a green indicator when it ends |
| Read-only chat while banned | View chat in channels where you're banned through a guest connection |
| User cards | Profile details, badges, channel activity, message history, and current or former moderator and VIP roles |
| Whispers | A dedicated tab, separate conversations, and history saved between sessions |
| Previews | Link previews on hover and Twitch clip cards beneath messages |
| Rewards and predictions | A compact channel points menu and details of the current prediction |
| Notification sounds | Volume controls and a preview of the selected sound in highlight settings |
| Chat banners | Raids, large subscription gifts, and highlights from other channels |
| Connection status | A single updating status line for connection changes |
| Portable mode | Settings, sign-in data, and cache are stored in the application folder |

Settings are grouped by feature, including Chat, Input, and User Cards. Use the search field at the top to find a setting.

## Privacy

The app connects to Twitch and to services that provide emotes, badges, and recent chat history, including 7TV, BetterTTV, and FrankerFaceZ. It fetches public logs when you select **History** on a user card or request earlier data in chat statistics. In the latter case, the history mirror receives the channel name and time range. Moddex supplies role information.

The app checks for updates at startup and every ten minutes. You choose when to install an update. On first launch, the app may increment the public installation counter at `abacus.jasoncameron.dev` without sending your username, account, or an identifier. You can disable this under **Settings** → **System** → **Updates** → **Count this installation**.

Participation in the Noctis users list and requests for Noctis Server access are configured separately. Server access requires approval.

## Building from source

See [BUILDING_ON_WINDOWS.md](BUILDING_ON_WINDOWS.md) for Windows build instructions. Public sources build independently. The following official packaging step requires a build with Noctis Automation, the corresponding Qt source bundle and [Inno Setup 6](https://jrsoftware.org/isinfo.php).

```powershell
$version = Read-Host 'Version from src/common/Mist1XVersion.hpp'
.\tools\release\build-release.ps1 -Version $version -Exe 'build\bin\Chatterino Noctis.exe' -Runtime '<folder containing Qt, OpenSSL, and the VC runtime>' -QtSourceBundle '<Qt source archive>' -Out '<output folder>'
```

## License

The public client source is distributed under [MIT](LICENSE). Official builds also include Noctis Automation for automatic replies and moderation. The proprietary portions of that module and its host integration have [separate terms](LICENSES/NoctisAutomation.txt). A source build works without those features and never downloads their implementation. Existing MIT releases and third-party licenses are unchanged. See [LICENSES](LICENSES) and [README-Leafyrino.md](README-Leafyrino.md).

Official packaging requires a clean release commit and the private SDK preflight. It compares the Git tree, source ZIP, signed policy, compiler inputs and packaged files before recording checksums outside the repository.

The official matcher runs locally in NoctisAutomation.dll. The signed access policy on main retains a fixed legacy payload solely for older clients. Current clients never execute it.
