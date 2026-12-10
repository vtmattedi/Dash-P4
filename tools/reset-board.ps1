# Fully restart the Dash-P4 after anything has talked to its USB port.
#
# Opening COM6 (esptool, a serial monitor, a chip_id read) can leave the P4 in a half state: the display goes dark and the
# next boot shows bad or burnt-in-looking images. A plain RTS "hard reset" is not always enough on the USB-Serial-JTAG
# port, so this asks the chip for a watchdog reset, which restarts the whole chip.
#
# Usage: powershell -File tools\reset-board.ps1 [-Port COM6]
param([string]$Port = "COM6")

$py = Join-Path $env:USERPROFILE ".platformio\penv\Scripts\python.exe"
$esptool = Join-Path $env:USERPROFILE ".platformio\packages\tool-esptoolpy\esptool.py"
& $py $esptool --port $Port --after watchdog-reset chip-id
