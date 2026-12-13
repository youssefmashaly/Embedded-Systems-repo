# Real Pico W dashboard over iPhone hotspot

The Pico W is the TCP client. It joins the hotspot, receives an address by DHCP, then connects **outbound** to the Windows laptop at the IP and port stored in its configuration. The laptop website listens on TCP 5005. The same USB JSON-line command, acknowledgment and state protocol is used on this TCP session. Normal camera validation can use the same session. The old `--pico-listen` camera-only option and USB dashboard remain available separately.

## Prepare the local secrets file

From the repository root in PowerShell:

```powershell
Copy-Item .\MS_03\MS_03_Team_71_Code\config\wifi_secrets.h.example .\MS_03\MS_03_Team_71_Code\config\wifi_secrets.h
notepad .\MS_03\MS_03_Team_71_Code\config\wifi_secrets.h
```

Replace `TEAM71_WIFI_SSID` and `TEAM71_WIFI_PASSWORD` with the iPhone hotspot's **exact** name and password. Replace `TEAM71_LAPTOP_IP` with the Windows Wi-Fi adapter IPv4 address from `ipconfig`. Leave `TEAM71_LAPTOP_PORT` at `5005`. Keep the file local: `.gitignore` excludes `config/wifi_secrets.h`. Do not paste credentials into chat, a screenshot, Git or a ZIP. If the hotspot password changes, update the local file and rebuild. A previously saved Pico flash Wi-Fi record takes priority over this header; with USB connected, use `wifi show` to inspect the source, and `wifi clear` to fall back to the header.

## Reconfigure and build after creating or changing the file

```powershell
cd C:\Users\ASUS\Desktop\Emb-MS3\Embedded-Systems-repo
$P = "$env:USERPROFILE\.pico-sdk"
& "$P\cmake\v4.3.4\bin\cmake.exe" -S MS_03/MS_03_Team_71_Code -B b -G Ninja -DCMAKE_MAKE_PROGRAM="$P\ninja\v1.13.2\ninja.exe" -DPICO_TOOLCHAIN_PATH="$P\toolchain\15_2_Rel1" -Dpicotool_DIR="$P\picotool\2.3.1\picotool" -Dpioasm_DIR="$P\tools\2.3.1\pioasm" -DTEAM71_MOTOR_DRIVER=MD10C -DPICO_BOARD=pico_w
& "$P\cmake\v4.3.4\bin\cmake.exe" --build b --target team71_final -j 4
```

The UF2 is `b/team71_final.uf2`. Manually flash it with BOOTSEL. Flashing reboots the Pico and resets RAM-held manual-demo counters. The firmware never enables the MD10C rail just because Wi-Fi joins.

## Run the real Wi-Fi website

1. Enable iPhone Personal Hotspot and Maximize Compatibility if present. Connect the Windows laptop to that hotspot. Find its Wi-Fi IPv4 address with `ipconfig`; it must match `TEAM71_LAPTOP_IP`.
2. Allow inbound TCP 5005 for the Python backend in Windows Firewall. Start the website from `pair-c-web-vision-main`:

```powershell
cd C:\Users\ASUS\Desktop\Emb-MS3\Embedded-Systems-repo\pair-c-web-vision-main
& .\.venv\Scripts\python.exe -m backend.app --wifi-listen 0.0.0.0:5005 --no-vision
```

3. Power the Pico W independently. The website waits for the outbound Pico connection, then displays **LIVE · real Pico · WI-FI** and the Pico IP reported by the socket. Log in with the configured access code. Wait for live sonar readings; the backend refuses actions until it receives the Pico `hello` and a fresh `state`.
4. With motor 12 V OFF, click **TEST BUZZER** and verify the physical tone. For **TEST DROP**, keep the gate path clear and observe the 2000 → 1000 → 2000 us command cycle. For **TEST RESET SERVO**, follow `RESET_SERVO_WEB_TEST.md`: 12 V OFF, physical 5 V cutoff ready, explicit confirmation, watch the still unverified full return and use STOP or the physical cutoff for strain.

The Pico's USB console can report `wifi show`, `wifi test`, `rtos` and the assigned IP (`[WIFI] IP=...`). `wifi test` temporarily restarts the TCP link, so run it before the live website test. TCP connection attempts are logged as `[WIFI] laptop TCP attempt N`. If the hotspot disappears, the Pico reconnects with backoff; pending web commands are not retried, and a Wi-Fi-owned reset test disarms on TCP loss. Camera validation errors never become wins.

## Fall back to USB

Stop the Wi-Fi website with Ctrl+C. Close the serial monitor, then run:

```powershell
cd C:\Users\ASUS\Desktop\Emb-MS3\Embedded-Systems-repo\pair-c-web-vision-main
& .\.venv\Scripts\python.exe -m backend.app --port COM6 --no-vision
```

COM numbers can change. The USB console remains available for diagnostics and provisioning. While a Wi-Fi dashboard is subscribed, USB actuation requests are refused; USB STOP commands remain available. A camera-only Wi-Fi listener does not take USB dashboard ownership. Neither browser STOP nor Wi-Fi loss is a safety-rated motor or servo power cutoff.

If TCP 5005 never connects despite Wi-Fi join and DHCP, check the laptop IP, firewall and whether the iPhone hotspot allows traffic between its connected clients. The physical hotspot path cannot be certified by a firmware build; USB dashboard mode is the tested fallback.
