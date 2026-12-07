"""Find the Pico on USB without the user guessing the COM number.

A Raspberry Pi Pico (RP2040) / Pico 2 (RP2350) shows up as a USB serial port with vendor id 0x2E8A.
Nothing here opens the port or talks to the board; it only LISTS ports.
"""

PICO_VID = 0x2E8A


def list_serial_ports():
    """[(device, description, vid, pid)] for every serial port. Empty list if pyserial is missing."""
    try:
        from serial.tools import list_ports
    except ImportError:
        return []
    return [(p.device, p.description or "", p.vid, p.pid) for p in list_ports.comports()]


def pick_pico_port(ports):
    """Choose the Pico from the list. Returns (device, why) or (None, why_not).

    Exactly one Pico-looking port -> use it. None or several -> do not guess."""
    pico = [p for p in ports if p[2] == PICO_VID]
    if len(pico) == 1:
        return pico[0][0], "USB vendor id 2E8A (Raspberry Pi) on %s" % pico[0][0]
    if len(pico) > 1:
        names = ", ".join(p[0] for p in pico)
        return None, "several Pico-like ports found (%s): choose one with --port COMx" % names
    if not ports:
        return None, "no serial ports found: is the Pico plugged in with a DATA USB cable?"
    names = ", ".join("%s (%s)" % (p[0], p[1] or "?") for p in ports)
    return None, "no Raspberry Pi port among: %s. Choose one with --port COMx" % names


def find_pico_port():
    return pick_pico_port(list_serial_ports())
