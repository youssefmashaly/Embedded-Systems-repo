# Team 71 web controls: USB-first runbook

## Software setup on Windows PowerShell

From `pair-c-web-vision-main` with a working Python installation (the Windows `py` launcher is optional):

```powershell
$Python = "$env:LOCALAPPDATA\Programs\Python\Python312\python.exe"
& $Python -m venv .venv
& .\.venv\Scripts\python.exe -m pip install -r requirements.txt
& .\.venv\Scripts\python.exe -m pytest
$env:PAIRC_ACCESS_CODE = "your-team-code"
& .\.venv\Scripts\python.exe -m serial.tools.list_ports
& .\.venv\Scripts\python.exe -m backend.app --port COM6 --no-vision
```

Use the Python path actually installed on the laptop if the example path differs. COM6 is only an example.
Close VS Code Serial Monitor before starting the backend; Windows permits one owner of the COM port.
`--port auto` accepts a unique Raspberry Pi USB serial device and resolves it again after a disconnect,
so a changed COM number can reconnect; otherwise supply the observed COM port.
Open `http://127.0.0.1:8000/`, log in, select Start, and check the `LIVE USB` control label,
Pico W hello, fresh state, and connection badge. The server rejects another firmware or a stale link.
For a software-only demonstration omit `--port`; the label is `SIMULATED`, and actions reach only SimPico.

## Hardware order

1. Keep external motor and servo power disconnected. Check wiring, independent motor cutoff, GP18 NC
   released LOW, the HC-SR04 echo divider, and that both gates are closed. Connect USB only. The Pico
   must show `HOMING` / calibration required; web column and Drop controls must be disabled. Run `rtos`,
   `selftest`, `motion status`, and `motion observe` with a serial terminal before opening the web backend.
2. In simulator mode, click all six controls through a complete simulated game. The badge must say
   `SIMULATED`; this says nothing about physical alignment or gate travel.
3. With motor mechanically uncoupled, follow the firmware `CURRENT_HARDWARE_RUNBOOK.md` to establish
   HOME sonar distance and sensor direction, then verify MD10C direction with controlled low duty pulses.
   Confirm the sensor actually follows the carriage. Preserve independent motor cutoff and end protection.
4. Only after the physical calibration and end-protection gates are satisfied, use `LIVE USB`. Click
   Column 1/2/3 in nonsequential order and compare actual ultrasonic position to 4/11/18 cm. Watch
   `MOVING` then `READY` and aligned before attempting Drop. A `control_ack` saying accepted means
   the FSM accepted a request; it does not certify movement completion.
5. Check Drop only with the gate mechanism safe and pieces retrievable. Observe SG90 open, hold, close;
   the Pico counter must increment once only after closure. Check duplicate clicks and a held physical
   button do not add a second piece. Fill three pieces per column only after reset mechanics have been
   verified. Confirm must remain disabled before 9/9; at 9/9, camera unavailable or `--no-vision`
   produces CAMERA_ERROR, never WIN. Test Start Over only with the safe reset mechanism verified.
6. Verify each GP2–GP7 physical button as a backup through the same Pico FSM; no browser connection
   is required for physical operation. A reconnect must show current state and never trigger motion.
7. Calibrate the real camera with correctly sized frames and real reference photos last. The firmware
   already routes camera validation on USB when the saved link mode is `usb` or `both` and USB is open.
   Wi-Fi TCP port 5005 remains supported for later testing. A live USB control link does not by itself
   prove that real camera validation works.

The only far-end protection is GP18 NC; there is no HOME-end switch. A browser is not an emergency stop.
Do not enable unattended rail travel until independent end protection and physical direction/sonar
calibration have been verified. No test or backend command may override a Pico fault or calibration gate.
