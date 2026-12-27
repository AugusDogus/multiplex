# Xbox One, One S and One X

Any retail Xbox One can switch to Developer Mode and run apps you made. It needs no exploit, and one package serves all three models.

## Put it on your own Xbox

Steps 1 to 3 are Microsoft's, from their [activation](https://learn.microsoft.com/en-us/windows/uwp/xbox-apps/devkit-activation) and [Device Portal](https://learn.microsoft.com/en-us/windows/uwp/xbox-apps/device-portal-xbox) pages. Nobody has tried this package on a console yet.

1. On the Xbox, install **Xbox Dev Mode** from the Microsoft Store and open it. It shows a code. In a browser, enter the code at `partner.microsoft.com/xboxconfig/devices`, signed in with a registered app developer account.
2. Back in Xbox Dev Mode, choose **Switch and restart**. Retail games and apps do not run until you choose **Leave Dev Mode** in Dev Home.
3. In **Dev Home**, open **Remote Access Settings**, check **Enable Xbox Device Portal**, and set a user name and password. Dev Home then shows the portal's address, like `https://192.168.1.20:11443`.
4. On GitHub, open the newest green **CI** run on `main` and download **xbox-one-developer-mode**. Unzip it to get `Multiplex.msix`.
5. Open the portal's address on a computer on the same network, continue past the certificate warning, and add `Multiplex.msix` under **My games & apps**. Or run:

   ```sh
   XBOX_IP=192.168.1.20 XBOX_USER=you XBOX_PASS=secret \
     apps/consoles/xbox-one/scripts/deploy-xbox-device-portal.sh Multiplex.msix
   ```

6. In the portal's **Settings**, check **Treat UWP apps as games by default**. Games get more of the processor and memory.
7. Start **Multiplex** from Dev Home and sign in with the code it shows.

If it does not start, the portal's file explorer has its log: `LocalAppData`, `Multiplex.Console`, `LocalState`, `multiplex.log`.

## What works

|                         | Seen working                                                                                         | Not there yet                                                                                  |
| ----------------------- | ---------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| Console app (UWP)       | On Windows, in CI: installs, starts, signs in to the test server, loads the libraries and draws Home | Any run on an Xbox. Video and sound: there is no decoder, so a title opens to an empty picture |
| Desktop version (Win32) | Builds with MSVC and MinGW-w64                                                                       |                                                                                                |

The interface is drawn at 1080p on the CPU, and only the parts that changed. Its speed on the console is unknown.

## Build

The console app needs Visual Studio 2022 with C++ and a Windows 10 or 11 SDK:

```powershell
cmake -S apps/consoles/xbox-one -B build/uwp -A x64 -DMPX_XBOX_UWP=ON
cmake --build build/uwp --config Release
apps/consoles/xbox-one/package.ps1 -Exe build/uwp/Release/multiplex.exe -Out build/Multiplex.msix
```

`package.ps1` signs with a certificate it makes and deletes, since Developer Mode accepts any. Mbed TLS 3.6.3 is downloaded by checksum. `scripts/smoke-uwp.ps1` installs a package on the PC and waits for it to draw.

The desktop version is for testing without a console: the same `cmake` command without `-DMPX_XBOX_UWP=ON`, or `make -C apps/consoles/xbox-one run` on Linux with MinGW-w64 and Wine.
