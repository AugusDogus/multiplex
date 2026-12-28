# Xbox One, One S and One X

Any retail Xbox One can switch to Developer Mode and run apps you made. It needs no exploit, and one package serves all three models. Nobody has tried this one on a console yet, so the first thing to do with it is to say how it went.

## Put it on your own Xbox

You need the console with a Microsoft account signed in, a computer on the same network, and about half an hour. While the console is in Developer Mode, your own games and apps do not run. They come back when you leave it.

### 1. Get a developer account (free)

At [storedeveloper.microsoft.com](https://storedeveloper.microsoft.com), choose **Get started for free**, then **Individual developer**. Microsoft checks an identity document and a selfie, and [charges nothing](https://learn.microsoft.com/en-us/windows/apps/publish/partner-center/open-a-developer-account). Other sign-up pages lead to the older form. You are done once the Partner Center overview shows **Apps & Games**.

### 2. Switch the console to Developer Mode

[Microsoft's page](https://learn.microsoft.com/en-us/windows/uwp/xbox-apps/devkit-activation) has pictures of each step.

1. On the Xbox, install **Xbox Dev Mode** from the Microsoft Store and open it. It shows a code.
2. On the computer, sign in to [partner.microsoft.com/xboxconfig/devices](https://partner.microsoft.com/xboxconfig/devices) with the developer account, enter the code and select **Agree and activate**.
3. The Xbox shows its progress. When it is done, open Xbox Dev Mode again and select **Switch and restart**. This restart takes longer than usual and ends in **Dev Home**.
4. In Dev Home, sign in under **Test accounts**. Your usual account will do. Without one, installing fails with `0x87e10008`.

### 3. Open the console's web page

[Microsoft's page](https://learn.microsoft.com/en-us/windows/uwp/xbox-apps/device-portal-xbox) calls it the Xbox Device Portal.

1. In Dev Home, on the **Home** tab under **Remote Access**, select **Remote Access Settings**.
2. Check **Enable Xbox Device Portal**. Under **Authentication**, select **Set username and password**, make up both, and select **Save**, then **Close**.
3. The Home tab now shows an address like `https://192.168.1.20:11443`. Open it on the computer. The browser warns about the certificate, because the console made it itself: go on to the page, and sign in with the name and password from step 2.
4. In the portal's **Settings**, under **Preference Settings**, check **Treat UWP apps as games by default**. Multiplex then gets [six processor cores instead of two to four](https://learn.microsoft.com/en-us/windows/uwp/xbox-apps/system-resource-allocation), which 1080p video needs.

### 4. Download and install Multiplex

1. Sign in to GitHub and open the [CI runs on `main`](https://github.com/AugusDogus/multiplex/actions/workflows/ci.yml?query=branch%3Amain+is%3Asuccess). Open the newest one, and under **Artifacts** at the bottom of its page download **xbox-one-developer-mode**. Unzip it to get `Multiplex.msix`. The folder `licenses` beside it says what the app is made of, and `sources` has the source code of the libraries in it.
2. On the portal's **Home** page, under **My games & apps**, select **Add**, choose `Multiplex.msix`, and go on until it installs. It needs no certificate and no other packages. (Microsoft does not describe this window, so its words may differ.) Or, from a checkout of this repository:

   ```sh
   XBOX_IP=192.168.1.20 XBOX_USER=you XBOX_PASS=secret \
     apps/consoles/xbox-one/scripts/deploy-xbox-device-portal.sh Multiplex.msix
   ```

3. Start **Multiplex** from Dev Home, and enter the code it shows at [plex.tv/link](https://plex.tv/link).

A newer package installs over an older one, and you stay signed in.

### 5. If something goes wrong

Send back the log. In the portal, open **File explorer**, then `LocalAppData`, `Multiplex.Console`, `LocalState`, and download `multiplex.log` before you start the app again, which begins a new one. It names your Plex server and what you played, but holds no password or sign-in. **Media capture** in the portal takes a picture of the screen. If there is no log, send the text of the error instead.

To go back to your games, select **Leave Dev Mode** in Dev Home. To leave for good, open Xbox Dev Mode afterwards and select [**Deactivate**](https://learn.microsoft.com/en-us/windows/uwp/xbox-apps/devkit-deactivation).

## How it plays video

FFmpeg 7.1.1 (LGPL; H.264, MPEG-2 and AAC only) decodes on four threads, in the queue that the other consoles share. Seeking, Live TV and the timing of sound are proven there. Microsoft's Media Foundation would decode on the console's video chip, but no machine in CI has one, so it could not be tried before it reached a console. FFmpeg can drive the same chip through Direct3D 11 if the processor turns out too slow.

- Several cores draw the interface at 1080p, and only the parts that changed.
- The graphics chip scales the picture, converts its colors and lays the interface over it (`xbox_one_screen.cpp`).
- The picture waits for the sound: it is chosen for the sample being heard, not the newest one decoded.
- A PC or console without a sound device plays on in silence at the same speed.

## What works

On Windows, in CI, a script uses the installed app like a viewer, over HTTPS and WSS against the local test server, with a certificate made for the run. The runner has no graphics chip and no sound device, so Windows draws in software and the sound is counted, not heard.

| Seen working there                                                                  | Not there yet or not known                                    |
| ----------------------------------------------------------------------------------- | ------------------------------------------------------------- |
| Signs in with a code, stays signed in after a restart, asks again when refused      | Any run on an Xbox, and with it the speed and the gamepad     |
| Plays a title with moving pictures in the right place and colors, and decoded sound | Sound from a real device                                      |
| Skips, changes quality and goes on from the same place                              | HEVC, AC3 and DTS as they are: the server converts them first |
| Watch Together: the lobby, playing in a room, and its pauses reaching the server    | 4K and HDR                                                    |
| Live TV: tunes, goes back and returns to live                                       |                                                               |

A 1080p film-like clip of 12 Mbps played there at its 24 pictures a second with no errors and no gaps in the sound, on four cores that also did the graphics chip's work. A flash and a beep recorded at the same moment came out within 16 ms of each other.

## Build

It needs Visual Studio 2022 with C++, a Windows 10 or 11 SDK, and MSYS2 with `make`, `nasm` and `diffutils` for FFmpeg. In a Visual Studio x64 PowerShell prompt:

```powershell
$env:MSYS2_PATH_TYPE = 'inherit'
C:\msys64\usr\bin\bash.exe -l "$PWD/apps/consoles/xbox-one/ffmpeg.sh" "$PWD/build/ffmpeg-uwp"
cmake -S apps/consoles/xbox-one -B build/uwp -A x64 -DMPX_XBOX_UWP=ON
cmake --build build/uwp --config Release
apps/consoles/xbox-one/package.ps1 -Exe build/uwp/Release/multiplex.exe -Out build/Multiplex.msix
```

`package.ps1` signs with a certificate it makes and deletes, since Developer Mode accepts any. FFmpeg and Mbed TLS 3.6.3 are downloaded by checksum.

`scripts/smoke-uwp.sh`, in Git Bash, builds the app for the local Plex emulator, installs it on the PC and uses it with a keyboard. The keys are the arrows, Enter (A), Escape (B), Space (X), M (Y), Q and E (the bumpers).

The desktop version is for testing without a console. It has no decoder: the same `cmake` command without `-DMPX_XBOX_UWP=ON`, or `make -C apps/consoles/xbox-one run` on Linux with MinGW-w64 and Wine.

## For engineers

| What      | Xbox One and One S                                                                  | Xbox One X                                             |
| --------- | ----------------------------------------------------------------------------------- | ------------------------------------------------------ |
| Picture   | 1920x1080 at 60 Hz, SDR, with 5% kept free at each edge                             | The same. 4K and HDR are not there                     |
| Memory    | 8 GiB, of which Developer Mode gives 5                                              | 12 GiB, of which it gives 9                            |
| Toolchain | A UWP app: C++/WinRT, Direct3D 11 and XAudio2, with FFmpeg 7.1.1 and Mbed TLS 3.6.3 | The same package, which finds out which model it is on |
| Network   | Winsock (`WSAStartup`)                                                              | The same                                               |
| Random    | `BCryptGenRandom`                                                                   | The same                                               |
| Sign-in   | `LocalState`. If it cannot be written, until the app closes                         | The same                                               |

[ENGINEERING.md](../ENGINEERING.md) has what all consoles share.
